/* misc.c - Execintosh: small Toolbox/OS traps - OS utilities, Gestalt, fixed-point math, rectangle and
 * point arithmetic, and placeholder events/cursor until the real input layer exists. */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "mac.h"
#include "ppc.h"

extern struct ExecBase *SysBase;
#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))
#define BOOLRES(a, v) WW(a, (v) ? 0x0100 : 0)

/* ---- OS utilities ---- */

static void T_StripAddress(Regs *r, UWORD t) { }
/* ADB Manager: no ADB devices (the mouse and keyboard are the Amiga's). Photoshop 4.0's Pressure
 * Support extension asks GetADBInfo for a tablet at start; unimplemented, it stopped Execintosh. */
static void T_CountADBs(Regs *r, UWORD t) { (void)t; r->d[0] = 0; }
static void T_GetIndADB(Regs *r, UWORD t) { (void)t; r->d[0] = (ULONG)-1; }   /* no such device */
/* Slot Manager (A0 = spBlock, selector in D0): the built-in screen in slot 0 is a board with an id and
 * nothing else; no other slot has a card. Oids runs only on video boards of its own list; $280 is one of
 * the plain ones there (no second page, no tricks with its driver) */
static void T_SlotManager(Regs *r, UWORD t)
{
    ULONG b = r->a[0];
    UWORD sel = r->d[0];
    LONG err = -300;                                /* smEmptySlot */
    if (ScrBits != 8 && RB(b + 49) == 0) switch (sel) {
    case 0x10: if (RL(b)) { WL(RL(b), 0); WW(RL(b) + 4, 0); } err = 0; break;      /* SReadInfo: the slot is fine */
    case 0x13: err = 0; break;                      /* SReadFHeader */
    case 0x15: if (RW(b + 40) == 1) { WL(b + 4, b); err = 0; } else err = -344; break;     /* SNextTypeSRsrc: the board */
    case 0x01: if (RB(b + 50) == 32) { WL(b, 0x280); err = 0; } else err = -330; break;     /* SReadWord: board id */
    default: err = -330;                            /* smResrvErr: no such list entry */
    }
    Log("Slot Manager selector $%02X slot %d id %d -> %ld\n", sel, RB(b + 49), RB(b + 50), err);
    r->d[0] = err;
}
static void T_ADBErr(Regs *r, UWORD t) { (void)t; r->d[0] = (ULONG)-1; }      /* GetADBInfo/SetADBInfo/ADBOp: error */
static void T_ADBReInit(Regs *r, UWORD t) { (void)t; r->d[0] = 0; }
static void T_Delay(Regs *r, UWORD t)
{
    ULONG n = r->a[0];
    extern int PpcOn; extern volatile UBYTE TimePoll; void TimeRun(void); int PollAllowed(void);
    if (n && PpcOn) {                           /* a Mac's sound and timer tasks go on meanwhile: Hexen's music had gaps while its title fades in */
        ULONG end = RL(LM_Ticks) + n;
        while ((LONG)(end - RL(LM_Ticks)) > 0) { Delay(1); if (TimePoll && PollAllowed()) TimeRun(); }
    } else if (n) Delay((n * 50 + 59) / 60);
    r->d[0] = RL(LM_Ticks);
}
static UBYTE Lower(UBYTE c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static void T_CmpString(Regs *r, UWORD t)      /* EqualString: 0 = equal */
{
    UBYTE *a = (UBYTE *)r->a[0], *b = (UBYTE *)r->a[1];
    UWORD la = r->d[0] >> 16, lb = r->d[0], i;
    if (la != lb) { RES(r, 1); return; }
    for (i = 0; i < la; i++)
        if ((t & 0x0400) ? a[i] != b[i] : Lower(a[i]) != Lower(b[i])) { RES(r, 1); return; }
    RES(r, 0);
}
static UBYTE CaseChar(UBYTE c, int upper, int strip);
static UBYTE StripChar(UBYTE c);
/* RelString (A0, A1, D0 = lengths as for EqualString): -1/0/1. ,CASE ($0400) = case matters,
 * ,MARKS ($0200) = diacriticals ignored */
static void T_RelString(Regs *r, UWORD t)
{
    const UBYTE *a = (const UBYTE *)r->a[0], *b = (const UBYTE *)r->a[1];
    int la = (UWORD)(r->d[0] >> 16), lb = (UWORD)r->d[0], i, res = 0;
    for (i = 0; i < la && i < lb && !res; i++) {
        UBYTE ca = a[i], cb = b[i];
        if (t & 0x0200) { ca = StripChar(ca); cb = StripChar(cb); }
        if (!(t & 0x0400)) { ca = CaseChar(ca, 1, 0); cb = CaseChar(cb, 1, 0); }
        if (ca != cb) res = ca < cb ? -1 : 1;
    }
    if (!res && la != lb) res = la < lb ? -1 : 1;
    RES(r, res);
}
/* GetString(id): the 'STR ' resource; NewString(s): a new StringHandle holding s */
static ULONG T_GetString(Regs *r, ULONG sp) { WL(sp + 2, ResGet(0x53545220, SW(sp), 0)); return sp + 2; }
static ULONG T_NewString(Regs *r, ULONG sp)
{
    const UBYTE *s = (const UBYTE *)RL(sp);
    ULONG h = MMNewHandle(s[0] + 1, 0);
    if (h) memcpy((void *)RL(h), s, s[0] + 1);
    WL(sp + 4, h);
    return sp + 4;
}
/* SetString(h, s): h takes a copy of s (Warlords) */
static ULONG T_SetString(Regs *r, ULONG sp)
{
    const UBYTE *s = (const UBYTE *)RL(sp);
    ULONG h = RL(sp + 4);
    if (h && !MMSetHandleSize(h, s[0] + 1) && RL(h)) memmove((void *)RL(h), s, s[0] + 1);
    return sp + 8;
}
/* Mac Roman case and diacritics: each accented capital, its small letter, and the plain letter */
static const UBYTE Accents[][3] = {
    { 0x80, 0x8A, 'A' }, { 0x81, 0x8C, 'A' }, { 0x82, 0x8D, 'C' }, { 0x83, 0x8E, 'E' }, { 0x84, 0x96, 'N' },
    { 0x85, 0x9A, 'O' }, { 0x86, 0x9F, 'U' }, { 0xCB, 0x88, 'A' }, { 0xCC, 0x8B, 'A' }, { 0xCD, 0x9B, 'O' },
    { 0xE5, 0x89, 'A' }, { 0xE6, 0x90, 'E' }, { 0xE7, 0x87, 'A' }, { 0xE8, 0x91, 'E' }, { 0xE9, 0x8F, 'E' },
    { 0xEA, 0x92, 'I' }, { 0xEB, 0x94, 'I' }, { 0xEC, 0x95, 'I' }, { 0xED, 0x93, 'I' }, { 0xEE, 0x97, 'O' },
    { 0xEF, 0x99, 'O' }, { 0xF1, 0x98, 'O' }, { 0xF2, 0x9C, 'U' }, { 0xF3, 0x9E, 'U' }, { 0xF4, 0x9D, 'U' },
    { 0xD9, 0xD8, 'Y' }, { 0xCE, 0xCF, 0 }, { 0xAE, 0xBE, 0 }, { 0xAF, 0xBF, 0 }
};
/* upper (or lower) case, and strip the diacritical marks if strip */
static UBYTE CaseChar(UBYTE c, int upper, int strip)
{
    unsigned i;
    if (c >= 'a' && c <= 'z') return upper ? c - 32 : c;
    if (c >= 'A' && c <= 'Z') return upper ? c : c + 32;
    for (i = 0; i < sizeof Accents / sizeof Accents[0]; i++)
        if (c == Accents[i][0] || c == Accents[i][1]) {
            if (strip && Accents[i][2]) return upper ? Accents[i][2] : Accents[i][2] + 32;
            return upper ? Accents[i][0] : Accents[i][1];
        }
    return c;
}
static UBYTE StripChar(UBYTE c)
{
    unsigned i;
    for (i = 0; i < sizeof Accents / sizeof Accents[0]; i++) {
        if (c == Accents[i][0] && Accents[i][2]) return Accents[i][2];
        if (c == Accents[i][1] && Accents[i][2]) return Accents[i][2] + 32;
    }
    return c;
}
/* UprString (A0 text, D0.W length; ,MARKS = $0200 strips diacriticals) */
static void T_UprString(Regs *r, UWORD t)
{
    UBYTE *s = (UBYTE *)r->a[0];
    int i, n = (UWORD)r->d[0];
    for (i = 0; i < n; i++) s[i] = CaseChar(s[i], 1, t & 0x0200);
}
/* the Text Utilities' case trap: LowercaseText $A056, StripDiacritics $A256, UppercaseText $A456,
 * UppercaseStripDiacritics $A656 (A0 text, D0.W length; D0 = noErr). Colonization upper-cases
 * names with it. */
static void T_LwrText(Regs *r, UWORD t)
{
    UBYTE *s = (UBYTE *)r->a[0];
    int i, n = (UWORD)r->d[0];
    for (i = 0; i < n; i++) {
        if ((t & 0x0600) == 0x0200) s[i] = StripChar(s[i]);   /* StripDiacritics keeps the case */
        else s[i] = CaseChar(s[i], t & 0x0400, t & 0x0200);
    }
    RES(r, 0);
}
/* SecondsToDate (D0 = seconds since 1904, A0 = DateTimeRec: year, month, day, hour, minute, second,
 * dayOfWeek with 1 = Sunday) and DateToSeconds (A0 -> D0); Microsoft Word 5.1 */
static int LeapY(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static const UBYTE MonthLen[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
/* ReadDateTime(A0 = VAR seconds): the clock as the Time global has it; SetDateTime is not ours to do.
 * Microsoft Excel 5.0 reads it for a workbook's Summary Info. */
static void T_ReadDateTime(Regs *r, UWORD t) { if (r->a[0]) WL(r->a[0], RL(LM_Time)); r->d[0] = 0; }
static void T_SetDateTime(Regs *r, UWORD t) { r->d[0] = 0; }
static ULONG T_Secs2Date(Regs *r, ULONG sp)
{
    ULONG s = r->d[0], days = s / 86400, rem = s % 86400, p = r->a[0];
    int y = 1904, m = 0, dow = (days + 5) % 7 + 1;                   /* 1 Jan 1904 was a Friday */
    for (;;) { ULONG n = LeapY(y) ? 366 : 365; if (days < n) break; days -= n; y++; }
    for (;;) { ULONG n = MonthLen[m] + (m == 1 && LeapY(y)); if (days < n) break; days -= n; m++; }
    WW(p, y); WW(p + 2, m + 1); WW(p + 4, days + 1);
    WW(p + 6, rem / 3600); WW(p + 8, rem % 3600 / 60); WW(p + 10, rem % 60); WW(p + 12, dow);
    return sp;
}
static ULONG T_Date2Secs(Regs *r, ULONG sp)
{
    ULONG p = r->a[0], days = 0;
    int y = SW(p), m = SW(p + 2), i;
    for (i = 1904; i < y; i++) days += LeapY(i) ? 366 : 365;
    for (i = 0; i < m - 1 && i < 12; i++) days += MonthLen[i] + (i == 1 && LeapY(y));
    days += SW(p + 4) - 1;
    r->d[0] = days * 86400 + (ULONG)SW(p + 6) * 3600 + SW(p + 8) * 60 + SW(p + 10);
    return sp;
}
/* Key1Trans / Key2Trans (low memory $29E, $2A2): the old keyboard translation routines, called
 * directly - D2 = key code, D1 = modifiers (high byte), character back in D0. Microsoft Word 5.1 asks
 * what the Return key gives; with nil there it jumped to address 0. The vectors point at a private
 * trap and an rts. */
#define KEYTRANS 0xAB81
extern ULONG MacKeyChar(UWORD code);
static ULONG T_KeyTrans(Regs *r, ULONG sp)
{
    r->d[0] = MacKeyChar((UWORD)((r->d[2] & 0x7F) | (r->d[1] & 0xFF00)));
    return sp;
}
/* the PPC Toolbox (program linking; selector in D0): there is none. Gestalt 'ppc ' says so, but
 * Microsoft Word 5.1 calls PPCInit all the same; it gets an error and goes on */
static void T_PPC(Regs *r, UWORD t)
{
    static int said;
    if (!said++) Log("PPC Toolbox call %ld: no PPC Toolbox, error -900\n", (long)(WORD)r->d[0]);
    if (r->a[0]) WW(r->a[0] + 16, (UWORD)-900);      /* ioResult */
    RES(r, -900);                                   /* notInitErr */
}
static void T_SysEnvirons(Regs *r, UWORD t)
{
    ULONG p = r->a[0];
    WW(p + 0, 2);                               /* environsVersion */
    WW(p + 2, 36);                              /* machineType: a Quadra-class machine */
    WW(p + 4, RW(LM_SysVersion));                          /* systemVersion */
    WW(p + 6, RB(LM_CPUFlag) + 1);              /* processor: env68020 = 3, env68030 = 4, env68040 = 5 */
    WB(p + 8, (SysBase->AttnFlags & (AFF_68881 | AFF_68882 | AFF_FPU40)) != 0);
    WB(p + 9, 1);                               /* hasColorQD */
    WW(p + 10, 2);                              /* keyBoardType */
    WW(p + 12, 0);
    WW(p + 14, -1);                             /* sysVRefNum */
    RES(r, noErr);
}

#define OST(a,b,c,d) (((ULONG)(a) << 24) | ((ULONG)(b) << 16) | ((c) << 8) | (d))
/* MemoryDispatch ($A05C): the virtual memory calls (HoldMemory, UnholdMemory, LockMemory,
 * UnlockMemory, LockMemoryContiguous, GetPhysical ...). No virtual memory here: they all succeed
 * (GetPhysical: physical = logical, already filled in by the caller's table) */
static void T_MemoryDispatch(Regs *r, UWORD t)
{
    static int said;
    if (!said++) Log("MemoryDispatch selector %ld: no virtual memory, noErr\n", r->d[0] & 0xFFFF);
    RES(r, noErr);
}
/* selectors the program added with NewGestalt/ReplaceGestalt: Gestalt calls its function,
 * FUNCTION f(selector: OSType; VAR response: LONGINT): OSErr. Lemmings 1.4.2 adds 'ADRC' at start
 * and quits with a beep if Gestalt then does not know it. */
#define MAXGPROC 16
static struct { ULONG sel, proc; } GProc[MAXGPROC];
static int NGProc;
static int GProcFind(ULONG sel)
{
    int i;
    for (i = 0; i < NGProc; i++) if (GProc[i].sel == sel) return i;
    return -1;
}
static void T_Gestalt(Regs *r, UWORD t)
{
    extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
    ULONG sel = r->d[0], v = 0;
    int ok = 1, k = GProcFind(sel);
    switch (t & 0x0E00) {
    case 0x0200:                                             /* NewGestalt(sel, proc in A0) */
    case 0x0400:                                             /* ReplaceGestalt(sel, proc in A0): old one in A0 */
        if ((t & 0x0E00) == 0x0200 && k >= 0) { RES(r, -5552); return; }   /* gestaltDupSelectorErr */
        if (k < 0) {
            if (NGProc == MAXGPROC) { RES(r, -108); return; }
            k = NGProc++; GProc[k].sel = sel; GProc[k].proc = 0;
        }
        v = GProc[k].proc; GProc[k].proc = r->a[0];
        Log("%sGestalt '%c%c%c%c' -> function $%lX\n", (t & 0x0E00) == 0x0200 ? "New" : "Replace",
            (int)(sel >> 24), (int)(sel >> 16 & 255), (int)(sel >> 8 & 255), (int)(sel & 255), r->a[0]);
        r->a[0] = v;
        RES(r, noErr);
        return;
    case 0x0600:                                             /* GetGestaltProcPtr */
        if (k < 0) { RES(r, -5551); return; }
        r->a[0] = GProc[k].proc; RES(r, noErr); return;
    }
    if (k >= 0 && GProc[k].proc) {
        static ULONG resp;
        ULONG a[3];
        LONG res;
        resp = 0;
        a[0] = (ULONG)&resp; a[1] = sel; a[2] = 0;           /* response, selector, room for the OSErr */
        res = (LONG)Call68kStack(GProc[k].proc, (ULONG)a, 10) >> 16;
        Log("Gestalt '%c%c%c%c' -> program's function: %ld, $%lX\n", (int)(sel >> 24), (int)(sel >> 16 & 255),
            (int)(sel >> 8 & 255), (int)(sel & 255), res, resp);
        r->a[0] = resp;
        RES(r, (WORD)res);
        return;
    }
    if (PpcGestalt(sel, &v)) { r->a[0] = v; RES(r, noErr); return; }
    switch (sel) {
    case OST('v','e','r','s'): v = 2; break;
    case OST('e','v','n','t'): v = 1; break;                 /* AppleEvents present */
    case OST('q','t','i','m'): v = 0x02108000; break;        /* QuickTime 2.1 (EnterMovies only; see T_Movies) */
    /* always there on System 7.5; Photoshop 4.0 refuses to start ("lacks the required hardware or
     * system software") unless all four answer */
    case OST('s','c','r','i'): v = 0x0750; break;            /* Script Manager version */
    case OST('e','d','t','n'): v = 1; break;                 /* Edition Manager present (Pack11 says initErr) */
    case OST('h','e','l','p'): v = 1; break;                 /* Help Manager present (balloons always off) */
    case OST('a','l','i','s'): v = 1; break;                 /* Alias Manager present */
    case OST('s','t','d','f'): v = 1; break;                 /* StandardGetFile/StandardPutFile/Custom... present
                                                                (Photoshop 4.0 only beeps at Save without it) */
    case OST('s','y','s','v'): v = 0x0755; break;
    case OST('s','y','s','a'): v = 1; break;                 /* 68k */
    case OST('q','d',' ',' '): v = 0x0230; break;            /* 32-bit Color QuickDraw 1.3 */
    case OST('t','h','d','s'):                               /* Thread Manager present, specific match (thread.c) */
        /* not for Warcraft itself yet: with it, Warcraft makes a (suspended) thread after its
         * Comm Toolbox set-up, and its two-player game was only tested without */
        { extern char AppName[]; if (stricmp(AppName, "Warcraft")) v = 0x03; else ok = 0; }
        break;
    case OST('q','d','r','w'): v = 0x0F; break;              /* QuickDraw features: colour, deep GWorlds, direct
                                                                pixmaps, grayish text (Warcraft II needs colour) */
    case OST('p','r','o','c'): v = RB(LM_CPUFlag) + 1; break;
    case OST('c','p','u',' '): v = 0x0000 + RB(LM_CPUFlag) + 1; break;
    case OST('f','p','u',' '): v = (SysBase->AttnFlags & AFF_FPU40) ? 3 : (SysBase->AttnFlags & AFF_68882) ? 2 :
                                    (SysBase->AttnFlags & AFF_68881) ? 1 : 0; break;
    case OST('m','m','u',' '): v = 0; break;
    case OST('m','a','c','h'): v = 36; break;
    case OST('a','d','d','r'): v = 1; break;                 /* 32-bit addressing */
    case OST('v','m',' ',' '): v = 0; break;
    case OST('t','m','g','r'): v = 3; break;                 /* extended Time Manager */
    case OST('f','o','l','d'): v = 1; break;                 /* FindFolder present (SimCity 2000 quits without:
                                                                "Failure to Register" - its prefs file) */
    case OST('r','a','m',' '): case OST('l','r','a','m'): v = HeapHi - HeapLo; break;
    case OST('k','b','d',' '): v = 2; break;
    case OST('o','s',' ',' '): v = 0x0F; break;
    case OST('h','d','w','r'): v = 0; break;
    case OST('s','n','d',' '): v = 0x1C03; break;            /* Sound Manager 3.0: stereo, mixing, SndPlayDoubleBuffer,
                                                                several channels, 16-bit audio (no input). X-Wing says
                                                                "Couldn't find Sound Manager 3.0" with only $803 */
    default: ok = 0;
    }
    Log("Gestalt '%c%c%c%c' -> %s $%lX\n", (int)(sel >> 24), (int)(sel >> 16 & 255), (int)(sel >> 8 & 255),
        (int)(sel & 255), ok ? "" : "undefined", v);
    r->a[0] = v;
    RES(r, ok ? noErr : -5551);
}

/* Notification Manager: NMInstall(A0 = NMRec) / NMRemove. Nothing is shown on screen; the message
 * (nmStr at +24) goes to the log. The response procedure (nmResp at +28) is not called: on a Mac
 * that waits for the user to acknowledge an alert. Lemmings 1.4.2's AutoDoubler stub posts one. */
static void T_NMInstall(Regs *r, UWORD t)
{
    ULONG nm = r->a[0];
    if ((t & 0xFF) == 0x5E) {
        ULONG s = RL(nm + 24);
        char buf[256];
        int n = 0;
        if (s) { n = RB(s); memcpy(buf, (void *)(s + 1), n); }
        buf[n] = 0;
        Log("NMInstall: \"%s\" (response $%lX)\n", buf, RL(nm + 28));
    } else
        Log("NMRemove\n");
    RES(r, noErr);
}
static ULONG T_GetAppParms(Regs *r, ULONG sp)
{
    memcpy((void *)RL(sp + 8), (void *)LM_CurApName, RB(LM_CurApName) + 1);
    WW(RL(sp + 4), RW(LM_CurApRefNum));
    WL(RL(sp), 0);
    return sp + 12;
}

/* ---- events and cursor (placeholders: no input yet) ---- */

int InputEvent(ULONG e, UWORD mask, int peek);
int InputButton(void);
UWORD InputMods(void);
void InputFlush(UWORD mask);
void QDGlobalToLocal(ULONG a);
static void NullEvent(ULONG e)
{
    WW(e, 0); WL(e + 2, 0); WL(e + 6, RL(LM_Ticks)); WL(e + 10, RL(LM_Mouse)); WW(e + 14, InputMods());
}
static void T_FlushEvents(Regs *r, UWORD t) { InputFlush(r->d[0]); RES(r, 0); }
/* Debugger ($A9FF) and DebugStr ($ABFF, a Pascal string on the stack): no debugger here, the message
 * goes to the log and the program goes on */
static ULONG T_Debugger(Regs *r, ULONG sp)
{
    extern void CurTrapInfo(UWORD *trap, ULONG *pc);
    UWORD w; ULONG pc;
    CurTrapInfo(&w, &pc);
    if ((w & 0x3FF) == 0x3FF) {
        ULONG s = RL(sp);
        char buf[256];
        int n = s ? RB(s) : 0;
        memcpy(buf, (void *)(s + 1), n); buf[n] = 0;
        Log("DebugStr at $%08lX: \"%s\"\n", pc, buf);
        return sp + 4;
    }
    Log("Debugger at $%08lX\n", pc);
    return sp;
}
/* PostEvent(A0 = what, D0 = message) - Lemmings posts its own mouse-down */
static void T_PostEvent(Regs *r, UWORD t)
{
    extern int InputPost(UWORD what, ULONG msg);
    extern int InputPPost(UWORD what, ULONG msg, ULONG *el);
    if (t & 0x100) {                            /* PPostEvent ($A12F): A0 = the queue element on return */
        ULONG el;
        int err = InputPPost((UWORD)r->a[0], r->d[0], &el);
        r->a[0] = el;
        RES(r, err);
    } else RES(r, InputPost((UWORD)r->a[0], r->d[0]));
}
/* ReadXPRam (A0 = buffer, D0 = count << 16 | address): parameter RAM as after a reset, all zero.
 * Microsoft Excel 5.0 reads it at start */
static void T_ReadXPRam(Regs *r, UWORD t)
{
    ULONG n = r->d[0] >> 16, i;
    for (i = 0; i < n && i < 256; i++) WB(r->a[0] + i, 0);
    RES(r, noErr);
}
static void T_GetOSEvent(Regs *r, UWORD t)
{
    if (InputEvent(r->a[0], r->d[0], (t & 0xFF) == 0x30)) { RES(r, 0); return; }   /* 0x30 = OSEventAvail */
    NullEvent(r->a[0]);
    RES(r, -1);
}
int AENextEvent(ULONG e);
int WinNextEvent(ULONG e, UWORD mask);
static ULONG T_GetNextEvent(Regs *r, ULONG sp)
{
    /* EventAvail only looks. Which of the two this is: the trap being handled, not the word before the
     * return address - a GetNextEvent patch (one of Photoshop 4.0's plug-ins) calls the original through
     * a stub, and that GetNextEvent was taken for an EventAvail: the mouse-up after OK never left the
     * queue and Photoshop waited for it forever */
    UWORD tr; ULONG tpc;
    extern void CurTrapInfo(UWORD *trap, ULONG *pc);
    int peek;
    CurTrapInfo(&tr, &tpc);
    peek = (tr & 0x0BFF) == 0x0971 ? 1 : (tr & 0x0BFF) == 0x0970 ? 0 : !(r->pc && RW(r->pc - 2) == 0xA970);
    /* the Mac's order: activate events, then the queue (mouse, keys), then update events - an update
     * the program does not clear (SimCity 2000's newspaper loop ignores the other windows' updates)
     * must not hide the mouse clicks behind it */
    /* the high-level event only for a mask that asks for it (bit 10): Microsoft Excel 5.0 lost its 'oapp' to a call without it and then waited for it with EventAvail */
    if (!peek && (((RW(sp + 4) & 0x0400) && AENextEvent(RL(sp))) || WinNextEvent(RL(sp), RW(sp + 4) & (1 << 8)))) { BOOLRES(sp + 6, 1); return sp + 6; }
    { extern int AEPeekEvent(ULONG e); if (peek && (RW(sp + 4) & 0x0400) && AEPeekEvent(RL(sp))) { BOOLRES(sp + 6, 1); return sp + 6; } }
    if (!InputEvent(RL(sp), RW(sp + 4), 1) && !peek && WinNextEvent(RL(sp), RW(sp + 4) & (1 << 6))) { BOOLRES(sp + 6, 1); return sp + 6; }
    if (InputEvent(RL(sp), RW(sp + 4), peek)) {
        extern int TraceOn;
        if (TraceOn) Log("  %s -> event %d at %d,%d (mask $%04X)\n", peek ? "EventAvail" : "GetNextEvent", RW(RL(sp)), SW(RL(sp) + 12), SW(RL(sp) + 10), RW(sp + 4));
        BOOLRES(sp + 6, 1); return sp + 6;
    }
    /* EventAvail sees a pending update event too (it stays until BeginUpdate): Prince of Persia redraws
     * its whole window only on EventAvail(updateMask) - without it a new scene showed just where
     * something moved, over the old picture */
    if (peek && WinNextEvent(RL(sp), RW(sp + 4) & (1 << 6))) { BOOLRES(sp + 6, 1); return sp + 6; }
    NullEvent(RL(sp)); BOOLRES(sp + 6, 0); return sp + 6;
}
static ULONG T_WaitNextEvent(Regs *r, ULONG sp)
{
    /* the Mac's WaitNextEvent gets its event through GetNextEvent - the program's patch of it included.
     * Photoshop 4.0's patch turns an activate event for a palette into one for its front document; past
     * it, the document stayed inactive after a filter's Progress window */
    extern ULONG TrapPatchTB(UWORD trap);
    extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
    ULONG gne = TrapPatchTB(0xA970);
    { extern int TraceOn; static int n; if (TraceOn && n++ < 4) Log("WaitNextEvent mask $%04X%s\n", RW(sp + 12), gne ? " (GetNextEvent patched)" : ""); }
    if (gne) {
        UWORD a[4];
        LONG res;
        a[0] = RL(sp + 8) >> 16; a[1] = RL(sp + 8); a[2] = RW(sp + 12); a[3] = 0;
        res = Call68kStack(gne, (ULONG)a, 8);
        BOOLRES(sp + 14, ((res >> 24) & 0xFF) != 0);
        return sp + 14;
    }
    if (((RW(sp + 12) & 0x0400) && AENextEvent(RL(sp + 8))) || WinNextEvent(RL(sp + 8), RW(sp + 12) & (1 << 8)) || InputEvent(RL(sp + 8), RW(sp + 12), 0)
        || WinNextEvent(RL(sp + 8), RW(sp + 12) & (1 << 6))) {
        extern int TraceOn;
        if (TraceOn) Log("  WaitNextEvent -> event %d at %d,%d (mask $%04X)\n", RW(RL(sp + 8)), SW(RL(sp + 8) + 12), SW(RL(sp + 8) + 10), RW(sp + 12));
        BOOLRES(sp + 14, 1); return sp + 14;
    }
    { extern int TraceOn; static int n; if (TraceOn && !(n++ & 63)) Log("  WaitNextEvent: null (mask $%04X, button %d)\n", RW(sp + 12), InputButton()); }
    NullEvent(RL(sp + 8)); BOOLRES(sp + 14, 0); return sp + 14;
}
static ULONG T_Button(Regs *r, ULONG sp) { BOOLRES(sp, InputButton()); return sp; }
static ULONG T_GetMouse(Regs *r, ULONG sp) { InputButton(); WL(RL(sp), RL(LM_Mouse)); QDGlobalToLocal(RL(sp)); return sp + 4; }
static ULONG T_GetKeys(Regs *r, ULONG sp) { memcpy((void *)RL(sp), (void *)LM_KeyMap, 16); return sp + 4; }
static ULONG T_Pop0(Regs *r, ULONG sp) { return sp; }
void CursorHide(void), CursorShow(void), CursorInit(void);
/* ---- the Mac cursor image: Execintosh draws it (display.c), in the Mac's colours. Kept as RGB and
 * a mask so it can be matched again when the screen's colours change. ---- */
void DisplayCursorImage(const UBYTE *pix, const UBYTE *msk, int hx, int hy);
int Color2Idx(UWORD r, UWORD g, UWORD b);
static UWORD CurRGB[256 * 3];
static UBYTE CurMsk[256];
static int CurHX, CurHY;
void CursorRemap(void)
{
    UBYTE pix[256];
    int i;
    for (i = 0; i < 256; i++) pix[i] = CurMsk[i] ? Color2Idx(CurRGB[i * 3], CurRGB[i * 3 + 1], CurRGB[i * 3 + 2]) : 0;
    DisplayCursorImage(pix, CurMsk, CurHX, CurHY);
}
/* a 1-bit cursor: data and mask (16 words each) and the hot spot (v, h) */
static UWORD LastBW[32];
static int LastHV, LastHH, LastBWOK;     /* the 1-bit cursor now set (0 after a colour cursor) */
static void CursorBW(const UWORD *data, const UWORD *mask, int hv, int hh)
{
    int y, x;
    /* the cursor that is set already: nothing to do. Word 5.1 calls SetCursor on every pass of its
     * main loop; matching 256 pixels to the colour table each time took most of the time of a new
     * document (over 20 seconds on the A4000) */
    if (LastBWOK && hv == LastHV && hh == LastHH && !memcmp(LastBW, data, 32) && !memcmp(LastBW + 16, mask, 32)) return;
    memcpy(LastBW, data, 32); memcpy(LastBW + 16, mask, 32); LastHV = hv; LastHH = hh; LastBWOK = 1;
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++) {
            int i = y * 16 + x, d = data[y] & (0x8000 >> x), m = mask[y] & (0x8000 >> x);
            UWORD c = d ? 0 : 0xFFFF;                   /* data 1 = black; mask without data = white */
            CurMsk[i] = m || d;                         /* (data without mask inverts: shown black) */
            CurRGB[i * 3] = CurRGB[i * 3 + 1] = CurRGB[i * 3 + 2] = c;
        }
    CurHX = hh; CurHY = hv;
    CursorRemap();
}
static void ArrowCursor(void)
{
    static const UWORD d[16] = { 0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7C00, 0x7E00, 0x7F00,
                                 0x7F80, 0x7C00, 0x6C00, 0x4600, 0x0600, 0x0300, 0x0300, 0x0000 };
    static const UWORD m[16] = { 0xC000, 0xE000, 0xF000, 0xF800, 0xFC00, 0xFE00, 0xFF00, 0xFF80,
                                 0xFFC0, 0xFFE0, 0xFE00, 0xEF00, 0xCF00, 0x8780, 0x0780, 0x0380 };
    CursorBW(d, m, 1, 1);
}
static void CursorFromRecord(ULONG c)       /* a Cursor record: data[16], mask[16], hotSpot */
{
    UWORD d[16], m[16];
    int i;
    for (i = 0; i < 16; i++) { d[i] = RW(c + i * 2); m[i] = RW(c + 32 + i * 2); }
    CursorBW(d, m, SW(c + 64), SW(c + 66));
}
static ULONG T_SetCursor(Regs *r, ULONG sp) { if (RL(sp)) CursorFromRecord(RL(sp)); return sp + 4; }
/* SetCCursor(cCrsr): a colour cursor. GetCCursor hands out the 'crsr' resource itself, whose crsrMap,
 * crsrData and pmTable are offsets into the resource; a CCrsr built in memory has handles there. */
static ULONG T_SetCCursor(Regs *r, ULONG sp)
{
    ULONG h = RL(sp), c, pm, pd, ct, sz;
    int y, x, rb, depth, n;
    if (!h || !(c = RL(h))) return sp + 4;
    sz = MMGetHandleSize(h);
    if (RL(c + 2) < sz) { pm = c + RL(c + 2); pd = c + RL(c + 6); }           /* resource layout */
    else { pm = RL(c + 2) ? RL(RL(c + 2)) : 0; pd = RL(c + 6) ? RL(RL(c + 6)) : 0; }
    if (!pm || !pd || !(RW(c) & 0x8000)) { CursorFromRecord(c + 20); return sp + 4; }   /* only the 1-bit image */
    ct = RL(pm + 42);
    ct = ct < sz ? c + ct : (ct ? RL(ct) : 0);
    rb = RW(pm + 4) & 0x3FFF; depth = RW(pm + 32); n = ct ? RW(ct + 6) + 1 : 0;
    if (depth != 1 && depth != 2 && depth != 4 && depth != 8) { CursorFromRecord(c + 20); return sp + 4; }
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++) {
            int i = y * 16 + x, bit = x * depth, v = (RB(pd + y * rb + bit / 8) >> (8 - depth - bit % 8)) & ((1 << depth) - 1), k;
            int m = RW(c + 52 + y * 2) & (0x8000 >> x), d1 = RW(c + 20 + y * 2) & (0x8000 >> x);
            ULONG e = 0;
            for (k = 0; k < n; k++) if (RW(ct + 8 + k * 8) == v) { e = ct + 8 + k * 8; break; }
            if (!e && v < n) e = ct + 8 + v * 8;
            CurMsk[i] = m || d1;
            if (e) { CurRGB[i * 3] = RW(e + 2); CurRGB[i * 3 + 1] = RW(e + 4); CurRGB[i * 3 + 2] = RW(e + 6); }
            else CurRGB[i * 3] = CurRGB[i * 3 + 1] = CurRGB[i * 3 + 2] = d1 ? 0 : 0xFFFF;
        }
    CurHX = SW(c + 86); CurHY = SW(c + 84);
    LastBWOK = 0; CursorRemap();
    return sp + 4;
}
static ULONG T_InitCursor(Regs *r, ULONG sp) { ArrowCursor(); CursorInit(); return sp; }
static ULONG T_HideCursor(Regs *r, ULONG sp) { CursorHide(); return sp; }
/* ShieldCursor(shieldRect, offsetPt): the program is about to write the screen memory inside the
 * rectangle (local coordinates; offsetPt = portBits.bounds.topLeft). It lowers the cursor level like
 * HideCursor, and its rectangle is marked for the next screen refresh - now and again at the
 * ShowCursor that ends the write - so direct drawing goes up as soon as QuickDraw drawing does. */
void ScreenDirty(int l, int t, int r, int b);
static WORD ShL, ShT, ShR, ShB;
static int ShOn;
/* ObscureCursor: hidden until the mouse moves (input.c) */
static ULONG T_ObscureCursor(Regs *r, ULONG sp) { extern void CursorObscure(void); CursorObscure(); return sp; }
static ULONG T_ShieldCursor(Regs *r, ULONG sp)
{
    ULONG rc = RL(sp + 4);
    WORD v = SW(sp), h = SW(sp + 2);
    ShL = SW(rc + 2) - h; ShT = SW(rc) - v; ShR = SW(rc + 6) - h; ShB = SW(rc + 4) - v;
    { static int n; if (n++ < 3) Log("ShieldCursor (%d,%d)-(%d,%d) offset %d,%d -> screen (%d,%d)-(%d,%d)\n", SW(rc + 2), SW(rc), SW(rc + 6), SW(rc + 4), h, v, ShL, ShT, ShR, ShB); }
    ScreenDirty(ShL, ShT, ShR, ShB);
    ShOn = 1;
    CursorHide();
    return sp + 8;
}
static ULONG T_ShowCursor(Regs *r, ULONG sp)
{
    if (ShOn) { ScreenDirty(ShL, ShT, ShR, ShB); ShOn = 0; }
    CursorShow();
    return sp;
}
static ULONG T_Pop4(Regs *r, ULONG sp) { return sp + 4; }

/* CalcMask(srcPtr, dstPtr: Ptr; srcRow, dstRow, height, words: INTEGER): the mask of a 1-bit picture
 * as the lasso would take it - everything except the white that touches the edge (Defender of the
 * Crown makes its sprite masks with it). The white is flooded in from the four edges. */
static ULONG T_CalcMask(Regs *r, ULONG sp)
{
    int words = SW(sp), h = SW(sp + 2), drow = SW(sp + 4), srow = SW(sp + 6);
    UBYTE *dst = (UBYTE *)RL(sp + 8), *src = (UBYTE *)RL(sp + 12);
    int w = words * 16, x, y, top = 0;
    UBYTE *seen;
    ULONG *st;
    if (w <= 0 || h <= 0 || !src || !dst) return sp + 16;
    seen = AllocVec((ULONG)w * h, MEMF_ANY | MEMF_CLEAR);
    st = AllocVec((ULONG)w * h * 4 + 16, MEMF_ANY);
    if (seen && st) {
#define CM_WHITE(X, Y) (!(src[(Y) * srow + ((X) >> 3)] & (0x80 >> ((X) & 7))))
#define CM_PUSH(X, Y) do { if (!seen[(Y) * w + (X)] && CM_WHITE(X, Y)) { seen[(Y) * w + (X)] = 1; st[top++] = ((ULONG)(Y) << 16) | (X); } } while (0)
        for (x = 0; x < w; x++) { CM_PUSH(x, 0); CM_PUSH(x, h - 1); }
        for (y = 0; y < h; y++) { CM_PUSH(0, y); CM_PUSH(w - 1, y); }
        while (top) {
            ULONG v = st[--top];
            x = v & 0xFFFF; y = v >> 16;
            if (x > 0) CM_PUSH(x - 1, y);
            if (x < w - 1) CM_PUSH(x + 1, y);
            if (y > 0) CM_PUSH(x, y - 1);
            if (y < h - 1) CM_PUSH(x, y + 1);
        }
        for (y = 0; y < h; y++) {
            for (x = 0; x < words * 2; x++) dst[y * drow + x] = 0;
            for (x = 0; x < w; x++) if (!seen[y * w + x]) dst[y * drow + (x >> 3)] |= 0x80 >> (x & 7);
        }
#undef CM_WHITE
#undef CM_PUSH
    }
    if (seen) FreeVec(seen);
    if (st) FreeVec(st);
    return sp + 16;
}

/* Munger(h, offset, ptr1, len1, ptr2, len2): LONG (Photoshop's window titles). Finds ptr1/len1 in h
 * from offset (ptr1 NIL: the target is len1 bytes at offset; len1 < 0: up to the end); ptr2 NIL
 * returns where the target is; otherwise it is replaced by ptr2/len2 and the offset after the
 * replacement is returned. Not found / offset past the end: negative. */
static ULONG T_Munger(Regs *r, ULONG sp)
{
    LONG len2 = RL(sp), len1 = RL(sp + 8), off = RL(sp + 16);
    ULONG p2 = RL(sp + 4), p1 = RL(sp + 12), h = RL(sp + 20);
    LONG size = MMGetHandleSize(h), at = -1;
    if (!h || !RL(h) || off < 0 || off > size) { WL(sp + 24, (ULONG)-1); return sp + 24; }
    if (!p1) {
        at = off;
        if (len1 < 0 || off + len1 > size) len1 = size - off;
    } else {
        LONG i;
        if (len1 < 0) len1 = 0;
        if (!len1) at = off;
        else for (i = off; i + len1 <= size; i++)
            if (!memcmp((UBYTE *)RL(h) + i, (UBYTE *)p1, len1)) { at = i; break; }
    }
    if (at < 0 || !p2) { WL(sp + 24, at); return sp + 24; }
    if (len2 < 0) len2 = 0;
    if (len2 != len1) {
        LONG ns = size - len1 + len2;
        if (len2 > len1 && MMSetHandleSize(h, ns)) { WL(sp + 24, (ULONG)-1); return sp + 24; }
        memmove((UBYTE *)RL(h) + at + len2, (UBYTE *)RL(h) + at + len1, size - at - len1);
        if (len2 < len1) MMSetHandleSize(h, ns);
    }
    if (len2) memmove((UBYTE *)RL(h) + at, (UBYTE *)p2, len2);
    WL(sp + 24, at + len2);
    return sp + 24;
}

/* ---- Pack6, International Utilities (Photoshop 2.0), US conventions: no 'itl' resources without a System
 * file, so IUGetIntl builds them ---- */

static ULONG Itl0, Itl1;
static const char *const DayNm[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const MonNm[12] = { "January", "February", "March", "April", "May", "June", "July",
                                       "August", "September", "October", "November", "December" };
static void PStr(UBYTE *d, const char *s) { d[0] = strlen(s); memcpy(d + 1, s, d[0]); }
static ULONG IntlRes(int id)
{
    UBYTE *p;
    int i;
    if (id == 0) {
        static const UBYTE i0[32] = { '.', ',', ';', '$', 0, 0, 0xD0, 0, 0x40, '/', 0xFF, 0, 'A', 'M', 0, 0,
                                      'P', 'M', 0, 0, ':', 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0x00, 0x01 };
        if (!Itl0 && (Itl0 = MMNewHandle(32, 1))) memcpy((UBYTE *)RL(Itl0), i0, 32);
        return Itl0;
    }
    if (id != 1) return 0;
    if (Itl1 || !(Itl1 = MMNewHandle(332, 1))) return Itl1;
    p = (UBYTE *)RL(Itl1);
    for (i = 0; i < 7; i++) PStr(p + 16 * i, DayNm[i]);
    for (i = 0; i < 12; i++) PStr(p + 112 + 16 * i, MonNm[i]);
    p[304] = 0; p[305] = 0x00; p[306] = 0xFF; p[307] = 3;  /* suppressDay, lngDateFmt, dayLeading0, abbrLen */
    p[312] = 1; p[313] = ',';  p[314] = ' ';              /* st1 ", "  (st0..st4 are 4-byte strings) */
    p[316] = 1; p[317] = ' ';                              /* st2 " " */
    p[320] = 2; p[321] = ','; p[322] = ' ';                /* st3 ", " */
    p[328] = 0x00; p[329] = 0x01;                          /* intl1Vers */
    return Itl1;
}
/* Mac seconds since 1904 -> y, m (1-12), d, h, mi, s, weekday (0 = Sunday) */
static void MacDate(ULONG secs, int *y, int *mo, int *d, int *h, int *mi, int *s, int *wd)
{
    static const UBYTE ml[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    ULONG days = secs / 86400, t = secs % 86400;
    int yy = 1904, m = 0;
    *wd = (days + 5) % 7;                                  /* 1 Jan 1904 was a Friday */
    for (;;) { int yl = (yy & 3) ? 365 : 366; if (days < (ULONG)yl) break; days -= yl; yy++; }
    for (;;) { int l = ml[m] + (m == 1 && !(yy & 3)); if (days < (ULONG)l) break; days -= l; m++; }
    *y = yy; *mo = m + 1; *d = days + 1; *h = t / 3600; *mi = t / 60 % 60; *s = t % 60;
}
static ULONG T_Pack6(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    sp += 2;
    switch (sel) {
    case 0: case 14: {                          /* IUDate(P)String(dateTime, form, VAR result) */
        int y, mo, d, h, mi, s, wd;
        UBYTE form = RB(sp + 4);
        char b[64];
        MacDate(RL(sp + (sel ? 10 : 6)), &y, &mo, &d, &h, &mi, &s, &wd);
        if (form == 0) sprintf(b, "%d/%d/%02d", mo, d, y % 100);
        else if (form == 1) sprintf(b, "%.3s, %.3s %d, %d", DayNm[wd], MonNm[mo - 1], d, y);
        else sprintf(b, "%s, %s %d, %d", DayNm[wd], MonNm[mo - 1], d, y);
        PStr((UBYTE *)RL(sp), b);
        return sp + (sel ? 14 : 10);
    }
    case 2: case 16: {                          /* IUTime(P)String(dateTime, wantSeconds, VAR result): 2 has no itl handle, and read as 16
                                                 * it took the time from the wrong place (HyperCard's clock) */
        int y, mo, d, h, mi, s, wd;
        char b[32];
        MacDate(RL(sp + (sel == 16 ? 10 : 6)), &y, &mo, &d, &h, &mi, &s, &wd);
        if (RB(sp + 4)) sprintf(b, "%d:%02d:%02d %s", (h + 11) % 12 + 1, mi, s, h < 12 ? "AM" : "PM");
        else sprintf(b, "%d:%02d %s", (h + 11) % 12 + 1, mi, h < 12 ? "AM" : "PM");
        PStr((UBYTE *)RL(sp), b);
        return sp + (sel == 16 ? 14 : 10);
    }
    case 4: WW(sp, 0); return sp;               /* IUMetric: FALSE */
    case 6: WL(sp + 2, IntlRes(SW(sp))); return sp + 2;   /* IUGetIntl(theID): Handle */
    case 8: return sp + 10;                     /* IUSetIntl(refNum, theID, intlHandle): ignored */
    case 26: case 28: sp += 4;                  /* IUMag(ID)PString(aPtr, bPtr, aLen, bLen, itl2Handle): the same, with the
                                                 * sorting table left out (ClarisWorks 5.0 sorts its window titles) */
    case 10: case 12: case 18: {                /* (18: Microsoft Excel 5.0 calls it with IUMagString's arguments where 10 would do) */                         /* IUMag(ID)String(aPtr, bPtr, aLen, bLen): -1/0/1 */
        const UBYTE *a = (const UBYTE *)RL(sp + 8), *b = (const UBYTE *)RL(sp + 4);
        int la = RW(sp + 2), lb = RW(sp), i, res = 0;
        for (i = 0; i < la && i < lb && !res; i++) {
            int id = sel == 12 || sel == 28, ca = id ? a[i] : CaseChar(a[i], 1, 1), cb = id ? b[i] : CaseChar(b[i], 1, 1);
            if (ca != cb) res = ca < cb ? -1 : 1;
        }
        if (!res && la != lb) res = la < lb ? -1 : 1;
        WW(sp + 12, res);
        return sp + 12;
    }
    case 24: return sp;                         /* IUClearCache */
    case 30: case 32: WW(sp + 4, 0); return sp + 4;   /* IUScriptOrder, IULangOrder: the same script and language */
    }
    Fatal("Pack6 (International Utilities) selector %d not implemented", sel);
    return sp;
}

/* Pack11, the Edition Manager (publish and subscribe): InitEditionPack answers editionMgrInitErr, so a
 * program (Photoshop 2.0) leaves it alone; anything else is an error too */
static ULONG T_Pack11(Regs *r, ULONG sp)
{
    UWORD sel = r->d[0];
    int args = (sel >> 8) * 2;
    /* InitEditionPack (0) succeeds now that Gestalt 'edtn' says present (Photoshop 4.0 stops at
     * start-up otherwise); the rest - publishers and subscribers - say editionMgrInitErr */
    if ((sel & 0xFF) != 0) Log("Pack11 (Edition Manager) selector $%04X: no Edition Manager\n", sel);
    WW(sp + args, (sel & 0xFF) ? (UWORD)-450 : 0);
    return sp + args;
}

/* Pack12, the Color Picker package: the colour-space conversions (Photoshop 2.0's own picker uses them).
 * SmallFract = 0..65535 for 0..1; records go by address: (src, VAR dst) = sp+6, sp+2 */
static double Frac(ULONG a, int i) { return RW(a + 2 * i) / 65535.0; }
static void SetFrac(ULONG a, int i, double v)
{
    if (v < 0) v = 0; else if (v > 1) v = 1;
    WW(a + 2 * i, (UWORD)(v * 65535.0 + 0.5));
}
static void HsvToRgb(double h, double s, double v, double *r, double *g, double *b)
{
    double f, p, q, t;
    int i;
    if (s <= 0) { *r = *g = *b = v; return; }
    h = h * 6.0; if (h >= 6.0) h = 0;
    i = (int)h; f = h - i;
    p = v * (1 - s); q = v * (1 - s * f); t = v * (1 - s * (1 - f));
    switch (i) {
    case 0: *r = v; *g = t; *b = p; break;
    case 1: *r = q; *g = v; *b = p; break;
    case 2: *r = p; *g = v; *b = t; break;
    case 3: *r = p; *g = q; *b = v; break;
    case 4: *r = t; *g = p; *b = v; break;
    default: *r = v; *g = p; *b = q; break;
    }
}
static void RgbToHsv(double r, double g, double b, double *h, double *s, double *v)
{
    double mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    *v = mx; *s = mx > 0 ? d / mx : 0;
    if (d <= 0) { *h = 0; return; }
    if (mx == r) *h = (g - b) / d; else if (mx == g) *h = 2 + (b - r) / d; else *h = 4 + (r - g) / d;
    *h /= 6; if (*h < 0) *h += 1;
}
static ULONG T_Pack12(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    ULONG dst = RL(sp + 2), src = RL(sp + 6);
    double a, b, c, x, y, z;
    switch (sel) {
    case 1: WW(sp + 6, RL(sp + 2) >= 0x10000 ? 0xFFFF : (UWORD)RL(sp + 2)); return sp + 6;   /* Fix2SmallFract */
    case 2: WL(sp + 4, RW(sp + 2)); return sp + 4;                                          /* SmallFract2Fix */
    case 3: case 4:                                     /* CMY2RGB, RGB2CMY: 1 - x */
        SetFrac(dst, 0, 1 - Frac(src, 0)); SetFrac(dst, 1, 1 - Frac(src, 1)); SetFrac(dst, 2, 1 - Frac(src, 2));
        return sp + 10;
    case 7:                                             /* HSV2RGB */
        HsvToRgb(Frac(src, 0), Frac(src, 1), Frac(src, 2), &x, &y, &z);
        SetFrac(dst, 0, x); SetFrac(dst, 1, y); SetFrac(dst, 2, z);
        return sp + 10;
    case 8:                                             /* RGB2HSV */
        RgbToHsv(Frac(src, 0), Frac(src, 1), Frac(src, 2), &x, &y, &z);
        SetFrac(dst, 0, x); SetFrac(dst, 1, y); SetFrac(dst, 2, z);
        return sp + 10;
    case 5: {                                           /* HSL2RGB */
        double h = Frac(src, 0), s = Frac(src, 1), l = Frac(src, 2), v = l <= 0.5 ? l * (1 + s) : l + s - l * s;
        double sv = v > 0 ? 2 * (v - l) / v : 0;
        HsvToRgb(h, sv, v, &x, &y, &z);
        SetFrac(dst, 0, x); SetFrac(dst, 1, y); SetFrac(dst, 2, z);
        return sp + 10;
    }
    case 6:                                             /* RGB2HSL */
        a = Frac(src, 0); b = Frac(src, 1); c = Frac(src, 2);
        RgbToHsv(a, b, c, &x, &y, &z);
        {
            double mx = z, mn = a < b ? (a < c ? a : c) : (b < c ? b : c), l = (mx + mn) / 2, d = mx - mn;
            SetFrac(dst, 0, x);
            SetFrac(dst, 1, d <= 0 ? 0 : l <= 0.5 ? d / (mx + mn) : d / (2 - mx - mn));
            SetFrac(dst, 2, l);
        }
        return sp + 10;
    case 9:                                             /* GetColor(where, prompt, inColor, VAR outColor): cancelled */
        memcpy((void *)RL(sp + 2), (void *)RL(sp + 6), 6);
        WW(sp + 18, 0);
        return sp + 18;
    }
    Fatal("Pack12 (Color Picker) selector %d not implemented", sel);
    return sp;
}

/* ---- Script Manager: just what Warcraft asks for (keyboard layout for its command keys) ---- */

extern ULONG MacKeyChar(UWORD code);
static UBYTE FakeKCHR[16];
static ULONG T_ScriptUtil(Regs *r, ULONG sp)
{
    ULONG sel = RL(sp), args = (sel >> 16) & 0xFF, res = sp + 4 + args;
    static int n;
    if (sel == 0x84020008) {                    /* GetScriptManagerVariable(selector) */
        UWORD v = RW(sp + 4);
        WL(res, v == 0x26 ? (ULONG)FakeKCHR : 0);   /* smKCHRCache: KeyTranslate ignores the table */
    } else if (sel == 0x8404000C) {             /* GetScriptVariable(script, verb): the Roman script's */
        UWORD verb = RW(sp + 4);
        WORD script = SW(sp + 6);
        ULONG v = 0;
        /* only Roman (0; -1 system, -2 current) is installed: Photoshop 4 asks whether Japanese (1) is
         * enabled, and with a yes acts as on a Japanese system */
        if (script == 0 || script == -1 || script == -2) switch (verb) {
        case 0: v = 0x0710; break;                  /* smScriptVersion */
        case 4: v = 1; break;                       /* smScriptEnabled */
        case 12: v = 0; break;                      /* smScriptSysFond: Chicago */
        case 14: v = 3; break;                      /* smScriptAppFond: Geneva */
        case 78: v = (4UL << 16) | 9; break;        /* smScriptMonoFondSize: Monaco 9 */
        case 80: v = (3UL << 16) | 12; break;       /* smScriptPrefFondSize */
        case 82: v = (3UL << 16) | 9; break;        /* smScriptSmallFondSize: Geneva 9 */
        case 84: v = 12; break;                     /* smScriptSysFondSize: Chicago 12 */
        case 86: v = (3UL << 16) | 12; break;       /* smScriptAppFondSize: Geneva 12 */
        case 88: v = (3UL << 16) | 9; break;        /* smScriptHelpFondSize: Geneva 9 */
        case 90: v = 0x7F; break;                   /* smScriptValidStyles */
        }
        WL(res, v);
    } else if (sel == 0x82060010) {             /* CharByte(textBuf, textOffset): smSingleByte in Roman (Warlords) */
        WW(res, 0);
    } else if (sel == 0x820E0018) {
        /* Transliterate(srcHandle, dstHandle, target, srcMask): OSErr - the text copied, with the case
         * changed when target says so (smTransUpper $8000, smTransLower $4000). Microsoft Word 5.1 calls
         * it at start; with nothing in dstHandle it crashed */
        ULONG src = RL(sp + 14), dst = RL(sp + 10), n2, i;
        UWORD target = RW(sp + 8);
        WORD err = -50;
        if (src && dst && RL(src)) {
            n2 = MMGetHandleSize(src);
            if (!MMSetHandleSize(dst, n2) && (RL(dst) || !n2)) {
                for (i = 0; i < n2; i++) {
                    UBYTE c = RB(RL(src) + i);
                    if ((target & 0x8000) && c >= 'a' && c <= 'z') c -= 32;
                    else if ((target & 0x4000) && c >= 'A' && c <= 'Z') c += 32;
                    WB(RL(dst) + i, c);
                }
                err = 0;
            } else err = -108;
        }
        WW(res, err);
    } else {
        ULONG rs = (sel >> 24) & 0x7F, i;           /* result size */
        if (n++ < 16) Log("ScriptUtil $%08lX: not implemented, result 0\n", sel);
        for (i = 0; i < rs; i++) WB(res + i, 0);
    }
    return res;
}
static ULONG T_KeyTranslate(Regs *r, ULONG sp)  /* (transData, keycode, VAR state): LONG */
{
    WL(RL(sp), 0);                              /* state: no dead key pending */
    WL(sp + 10, MacKeyChar(RW(sp + 4)));
    return sp + 10;
}

/* ---- bits and fixed point ---- */

static ULONG T_BitTst(Regs *r, ULONG sp)
{
    LONG n = RL(sp);
    ULONG p = RL(sp + 4) + (n >> 3);
    BOOLRES(sp + 8, RB(p) & (0x80 >> (n & 7)));
    return sp + 8;
}
/* BitAnd/BitXor/BitOr(long1, long2), BitNot(long), BitShift(long, count): LONGINT (Photoshop 4.0's own MDEF) */
static ULONG T_BitAnd(Regs *r, ULONG sp) { WL(sp + 8, RL(sp + 4) & RL(sp)); return sp + 8; }
static ULONG T_BitXor(Regs *r, ULONG sp) { WL(sp + 8, RL(sp + 4) ^ RL(sp)); return sp + 8; }
static ULONG T_BitOr(Regs *r, ULONG sp) { WL(sp + 8, RL(sp + 4) | RL(sp)); return sp + 8; }
static ULONG T_BitNot(Regs *r, ULONG sp) { WL(sp + 4, ~RL(sp)); return sp + 4; }
static ULONG T_BitShift(Regs *r, ULONG sp)
{
    WORD n = SW(sp) % 32;
    ULONG v = RL(sp + 2);
    WL(sp + 6, n >= 0 ? v << n : v >> -n);
    return sp + 6;
}
static ULONG T_BitSet(Regs *r, ULONG sp) { LONG n = RL(sp); ULONG p = RL(sp + 4) + (n >> 3); WB(p, RB(p) | (0x80 >> (n & 7))); return sp + 8; }
static ULONG T_BitClr(Regs *r, ULONG sp) { LONG n = RL(sp); ULONG p = RL(sp + 4) + (n >> 3); WB(p, RB(p) & ~(0x80 >> (n & 7))); return sp + 8; }
static ULONG T_Long2Fix(Regs *r, ULONG sp)
{
    LONG x = RL(sp);
    WL(sp + 4, x > 32767 ? 0x7FFFFFFF : x < -32768 ? 0x80000000 : (ULONG)(x << 16));
    return sp + 4;
}
static ULONG T_Fix2Long(Regs *r, ULONG sp) { LONG x = RL(sp); WL(sp + 4, (x + 0x8000) >> 16); return sp + 4; }
static ULONG T_FixRound(Regs *r, ULONG sp) { LONG x = RL(sp); WW(sp + 4, (x + 0x8000) >> 16); return sp + 4; }
static ULONG T_FixMul(Regs *r, ULONG sp)
{
    long long p = (long long)(LONG)RL(sp) * (LONG)RL(sp + 4);
    WL(sp + 8, (ULONG)(p >> 16));
    return sp + 8;
}
/* Fract (2.30) routines: FracSin/FracCos(x: Fixed radians), FracMul, FracDiv, Fix2Frac, Frac2Fix
 * (MacDraw Pro, Painter) */
static LONG ToFract(double v) { v *= 1073741824.0; return v >= 2147483647.0 ? 0x7FFFFFFF : v <= -2147483648.0 ? (LONG)0x80000000 : (LONG)(v + (v < 0 ? -0.5 : 0.5)); }
static ULONG T_FracSin(Regs *r, ULONG sp) { WL(sp + 4, ToFract(sin((LONG)RL(sp) / 65536.0))); return sp + 4; }
static ULONG T_FracCos(Regs *r, ULONG sp) { WL(sp + 4, ToFract(cos((LONG)RL(sp) / 65536.0))); return sp + 4; }
static ULONG T_FracMul(Regs *r, ULONG sp)
{
    long long v = (long long)(LONG)RL(sp + 4) * (LONG)RL(sp);
    v = (v + (1LL << 29)) >> 30;
    WL(sp + 8, v > 0x7FFFFFFFLL ? 0x7FFFFFFF : v < -0x80000000LL ? 0x80000000 : (ULONG)(LONG)v);
    return sp + 8;
}
static ULONG T_FracDiv(Regs *r, ULONG sp)
{
    LONG y = RL(sp), x = RL(sp + 4);
    long long v = y ? ((long long)x << 30) / y : (x < 0 ? -0x80000000LL : 0x7FFFFFFFLL);
    WL(sp + 8, v > 0x7FFFFFFFLL ? 0x7FFFFFFF : v < -0x80000000LL ? 0x80000000 : (ULONG)(LONG)v);
    return sp + 8;
}
static ULONG T_Fix2Frac(Regs *r, ULONG sp) { long long v = (long long)(LONG)RL(sp) << 14; WL(sp + 4, v > 0x7FFFFFFFLL ? 0x7FFFFFFF : v < -0x80000000LL ? 0x80000000 : (ULONG)(LONG)v); return sp + 4; }
static ULONG T_Frac2Fix(Regs *r, ULONG sp) { LONG v = RL(sp); WL(sp + 4, (ULONG)((v + (1 << 13)) >> 14)); return sp + 4; }
static ULONG T_FixRatio(Regs *r, ULONG sp)
{
    WORD d = SW(sp), n = SW(sp + 2);
    WL(sp + 4, d ? (ULONG)(((LONG)n << 16) / d) : (n < 0 ? 0x80000000 : 0x7FFFFFFF));
    return sp + 4;
}
static ULONG T_FixDiv(Regs *r, ULONG sp)
{
    LONG y = RL(sp), x = RL(sp + 4);
    WL(sp + 8, y ? (ULONG)(((long long)x << 16) / y) : (x < 0 ? 0x80000000 : 0x7FFFFFFF));
    return sp + 8;
}
static ULONG T_SetPt(Regs *r, ULONG sp) { ULONG p = RL(sp + 4); WW(p, RW(sp)); WW(p + 2, RW(sp + 2)); return sp + 8; }   /* (VAR pt, h, v) */
static ULONG T_HiWord(Regs *r, ULONG sp) { WW(sp + 4, RW(sp)); return sp + 4; }
static ULONG T_LoWord(Regs *r, ULONG sp) { WW(sp + 4, RW(sp + 2)); return sp + 4; }

/* ---- points and rectangles: Rect = top, left, bottom, right; Point = v, h ---- */

#define TOP(p) SW(p)
#define LEFT(p) SW((p) + 2)
#define BOT(p) SW((p) + 4)
#define RIGHT(p) SW((p) + 6)
static void SetR(ULONG p, WORD t, WORD l, WORD b, WORD rr) { WW(p, t); WW(p + 2, l); WW(p + 4, b); WW(p + 6, rr); }

static ULONG T_PtInRect(Regs *r, ULONG sp)
{
    ULONG rc = RL(sp);
    WORD v = SW(sp + 4), h = SW(sp + 6);
    BOOLRES(sp + 8, v >= TOP(rc) && v < BOT(rc) && h >= LEFT(rc) && h < RIGHT(rc));
    { extern int TraceOn; if (TraceOn) Log("  PtInRect (%d,%d) in (%d,%d)-(%d,%d) -> %d\n", h, v, LEFT(rc), TOP(rc), RIGHT(rc), BOT(rc), RB(sp + 8)); }
    return sp + 8;
}
static ULONG T_EqualPt(Regs *r, ULONG sp) { BOOLRES(sp + 8, RL(sp) == RL(sp + 4)); return sp + 8; }
static ULONG T_AddPt(Regs *r, ULONG sp)         /* (src, VAR dst): dst += src */
{ ULONG d = RL(sp); WW(d, RW(d) + RW(sp + 4)); WW(d + 2, RW(d + 2) + RW(sp + 6)); return sp + 8; }
static ULONG T_SubPt(Regs *r, ULONG sp)         /* (src, VAR dst): dst -= src */
{ ULONG d = RL(sp); WW(d, RW(d) - RW(sp + 4)); WW(d + 2, RW(d + 2) - RW(sp + 6)); return sp + 8; }
static ULONG T_SetFractEnable(Regs *r, ULONG sp) { WB(0x0BF4, RB(sp)); return sp + 2; }   /* low memory FractEnable */
/* FontDispatch (D0 selector): no outline fonts here, so all bitmap answers */
static ULONG T_FontDispatch(Regs *r, ULONG sp)
{
    static UBYTE outPref, preserve;
    switch ((UWORD)r->d[0]) {
    case 0: WW(sp + 4, 0); return sp + 4;                      /* IsOutline(numer, denom): FALSE */
    case 1: outPref = RB(sp); return sp + 2;                    /* SetOutlinePreferred */
    case 9: WW(sp, outPref ? 0x0100 : 0); return sp;            /* GetOutlinePreferred */
    case 0xA: preserve = RB(sp); return sp + 2;                 /* SetPreserveGlyph */
    case 0xB: WW(sp, preserve ? 0x0100 : 0); return sp;         /* GetPreserveGlyph */
    case 0xC: WW(sp, 0); return sp;                             /* FlushFonts: noErr */
    }
    Fatal("FontDispatch selector %ld not implemented", r->d[0] & 0xFFFF);
    return sp;
}
static ULONG T_InsetRect(Regs *r, ULONG sp)
{
    WORD dv = SW(sp), dh = SW(sp + 2);
    ULONG p = RL(sp + 4);
    SetR(p, TOP(p) + dv, LEFT(p) + dh, BOT(p) - dv, RIGHT(p) - dh);
    if (BOT(p) <= TOP(p) || RIGHT(p) <= LEFT(p)) SetR(p, 0, 0, 0, 0);
    return sp + 8;
}
static ULONG T_OffsetRect(Regs *r, ULONG sp)
{
    WORD dv = SW(sp), dh = SW(sp + 2);
    ULONG p = RL(sp + 4);
    SetR(p, TOP(p) + dv, LEFT(p) + dh, BOT(p) + dv, RIGHT(p) + dh);
    return sp + 8;
}
/* StuffHex(thingPtr, s): the hex digits of s as bytes at thingPtr (Civilization's WDEF 200 makes its
 * title-bar stripes with it) */
static ULONG T_StuffHex(Regs *r, ULONG sp)
{
    const UBYTE *s = (const UBYTE *)RL(sp);
    UBYTE *d = (UBYTE *)RL(sp + 4);
    int i, n = s ? s[0] : 0, hi = -1;
    for (i = 1; i <= n && d; i++) {
        int c = s[i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { *d++ = (UBYTE)(hi << 4 | v); hi = -1; }
    }
    return sp + 8;
}
static ULONG T_SetRect(Regs *r, ULONG sp)
{
    SetR(RL(sp + 8), SW(sp + 4), SW(sp + 6), SW(sp), SW(sp + 2));
    return sp + 12;
}
static int Empty(ULONG p) { return BOT(p) <= TOP(p) || RIGHT(p) <= LEFT(p); }
static ULONG T_SectRect(Regs *r, ULONG sp)
{
    ULONG d = RL(sp), b = RL(sp + 4), a = RL(sp + 8);
    WORD t = TOP(a) > TOP(b) ? TOP(a) : TOP(b), l = LEFT(a) > LEFT(b) ? LEFT(a) : LEFT(b);
    WORD bo = BOT(a) < BOT(b) ? BOT(a) : BOT(b), ri = RIGHT(a) < RIGHT(b) ? RIGHT(a) : RIGHT(b);
    if (bo <= t || ri <= l) { SetR(d, 0, 0, 0, 0); BOOLRES(sp + 12, 0); }
    else { SetR(d, t, l, bo, ri); BOOLRES(sp + 12, 1); }
    return sp + 12;
}
static ULONG T_UnionRect(Regs *r, ULONG sp)
{
    ULONG d = RL(sp), b = RL(sp + 4), a = RL(sp + 8);
    if (Empty(a)) { SetR(d, TOP(b), LEFT(b), BOT(b), RIGHT(b)); return sp + 12; }
    if (Empty(b)) { SetR(d, TOP(a), LEFT(a), BOT(a), RIGHT(a)); return sp + 12; }
    SetR(d, TOP(a) < TOP(b) ? TOP(a) : TOP(b), LEFT(a) < LEFT(b) ? LEFT(a) : LEFT(b),
         BOT(a) > BOT(b) ? BOT(a) : BOT(b), RIGHT(a) > RIGHT(b) ? RIGHT(a) : RIGHT(b));
    return sp + 12;
}
static ULONG T_EqualRect(Regs *r, ULONG sp)
{
    ULONG b = RL(sp), a = RL(sp + 4);
    BOOLRES(sp + 8, RL(a) == RL(b) && RL(a + 4) == RL(b + 4));
    return sp + 8;
}
static ULONG T_EmptyRect(Regs *r, ULONG sp) { BOOLRES(sp + 4, Empty(RL(sp))); return sp + 4; }
static ULONG T_Pt2Rect(Regs *r, ULONG sp)
{
    ULONG d = RL(sp);
    WORD v2 = SW(sp + 4), h2 = SW(sp + 6), v1 = SW(sp + 8), h1 = SW(sp + 10);
    SetR(d, v1 < v2 ? v1 : v2, h1 < h2 ? h1 : h2, v1 > v2 ? v1 : v2, h1 > h2 ? h1 : h2);
    return sp + 12;
}


/* ---- OSDispatch: Process Manager and temporary memory (selector word on top of the stack) ---- */
static ULONG TempUsed;
static ULONG TempLeft(void)
{
    extern ULONG MMAppFree(void);
    ULONG lim = MMAppFree() / 8, left;
    if (lim > 512 * 1024) lim = 512 * 1024;
    left = lim > TempUsed ? lim - TempUsed : 0;
    return left & ~3UL;
}
static ULONG T_OSDispatch(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    ULONG a = sp + 2;
    { extern int TraceOn; if (TraceOn) Log("  OSDispatch selector $%02X: %08lX %08lX %08lX\n", sel, RL(a), RL(a + 4), RL(a + 8)); }
    switch (sel) {
    case 0x37:                                          /* GetCurrentProcess(VAR psn) */
        WL(RL(a), 0); WL(RL(a) + 4, 2); WW(a + 4, 0); return a + 4;
    case 0x38: {                                        /* GetNextProcess(VAR psn) */
        ULONG p = RL(a);
        if (RL(p) == 0 && RL(p + 4) == 0) { WL(p + 4, 2); WW(a + 4, 0); }
        else WW(a + 4, (UWORD)-600);                    /* procNotFound */
        return a + 4;
    }
    case 0x39:                                          /* GetFrontProcess(VAR psn, dummy -1) */
        WL(RL(a + 4), 0); WL(RL(a + 4) + 4, 2); WW(a + 8, 0); return a + 8;
    case 0x3A: {                                        /* GetProcessInformation(psn, info) */
        ULONG info = RL(a), psn = RL(a + 4);
        if (psn && !RL(psn) && RL(psn + 4) == 1) {
            /* the Finder (process 0,1), the launcher of every program here: ClarisDraw opens its untitled
             * document at 'oapp' only when the Finder started it */
            if (RL(info + 4)) memcpy((void *)RL(info + 4), "\006Finder", 7);
            WL(info + 8, 0); WL(info + 12, 1);
            WL(info + 16, 0x464E4452); WL(info + 20, 0x4D414353);       /* 'FNDR'/'MACS' */
            WL(info + 24, 0x5800);
            WL(info + 28, 0); WL(info + 32, 0x80000); WL(info + 36, 0x40000);
            WL(info + 40, 0); WL(info + 44, 0); WL(info + 48, 0); WL(info + 52, 0);
            WW(a + 8, 0);
            return a + 8;
        }
        if (RL(info + 4)) memcpy((void *)RL(info + 4), (void *)LM_CurApName, RB(LM_CurApName) + 1);
        WL(info + 8, 0); WL(info + 12, 2);
        /* processSignature stays 'War1' (Warcraft's): with the program's own, Photoshop 4.0 recognised its own
         * process and warned that its partition was larger than the physical RAM left for applications */
        WL(info + 16, 0x4150504C); WL(info + 20, 0x57617231);
        WL(info + 24, 0x5800);
        WL(info + 28, RL(LM_ApplZone));
        WL(info + 32, HeapHi - HeapLo);
        WL(info + 36, HeapHi - HeapLo);
        WL(info + 40, 0); WL(info + 44, 1);             /* processLauncher: the Finder */
        WL(info + 48, 0); WL(info + 52, RL(LM_Ticks));
        if (RL(info) >= 60 && RL(info + 56)) {
            ULONG spec = RL(info + 56);
            WW(spec, -1); WL(spec + 2, 2);
            memcpy((void *)(spec + 6), (void *)LM_CurApName, RB(LM_CurApName) + 1);
        }
        WW(a + 8, 0);
        return a + 8;
    }
    case 0x3B: case 0x3C:                               /* SetFrontProcess, WakeUpProcess */
        WW(a + 4, 0); return a + 4;
    case 0x3D: {                                        /* SameProcess(psn1, psn2, VAR same) */
        ULONG p1 = RL(a + 8), p2 = RL(a + 4);
        /* a Boolean is one byte: a word here went over the next byte (Photoshop 3.0.4 keeps it at
         * an odd address right below a saved pointer, and crashed after its splash) */
        WB(RL(a), (RL(p1) == RL(p2) && RL(p1 + 4) == RL(p2 + 4)) ? 1 : 0);
        WW(a + 12, 0);
        return a + 12;
    }
    case 0x02: {                                        /* an old MultiFinder call of Microsoft Word 5.1: no
                                                         * arguments, a long result (seen from its call) */
        static int said; if (!said++) Log("OSDispatch $0002 (old MultiFinder call): result 0\n");
        WL(a, 0); return a;
    }
    case 0x46: {                                        /* GetPortNameFromProcessSerialNumber(VAR portName, psn):
                                                         * the program's own port as the Process Manager names
                                                         * it - the program's name, by creator and type 'ep01'.
                                                         * Microsoft Excel 4.0 ignores an error here and copies
                                                         * the name out of the record: left unfilled, a garbage
                                                         * length byte took 254 bytes over its p-code stack frame
                                                         * and Excel hung after its start-up window */
        ULONG pn = RL(a + 4);
        int n = RB(LM_CurApName);
        if (n > 32) n = 32;
        if (pn) {
            memset((void *)pn, 0, 72);
            WW(pn, 0);                                  /* nameScript: smRoman */
            WB(pn + 2, n); memcpy((void *)(pn + 3), (void *)(LM_CurApName + 1), n);
            WW(pn + 36, 1);                             /* portKindSelector: ppcByCreatorAndType */
            WL(pn + 38, 0x3F3F3F3F); WL(pn + 42, 0x65703031);   /* '????', 'ep01' */
        }
        WW(a + 8, 0);
        return a + 8;
    }
    case 0x35:                                          /* GetProcessSerialNumberFromPortName(portName, VAR psn):
                                                         * no other program's ports (Word 5.1) */
        WW(a + 8, (UWORD)-903); return a + 8;           /* noPortErr */
    case 0x45:                                          /* GetSpecificHighLevelEvent(filter, data, VAR err): none */
        if (RL(a)) WW(RL(a), (UWORD)-1); WW(a + 12, 0); return a + 12;
    /* Temporary memory: a little of it, taken from the program's own heap (the handles are ordinary
     * ones, which is what System 7 programs expect of them). Day of the Tentacle will not start with
     * less than 32 KB of it ("the Sound Manager could not be initialized"). Kept small, so a program
     * that takes all the temporary memory it can get does not empty its own heap. */
    case 0x15:                                          /* TempMaxMem(VAR grow): Size */
        if (RL(a)) WL(RL(a), 0);
        WL(a + 4, TempLeft()); return a + 4;
    case 0x18: WL(a, TempLeft()); return a;             /* TempFreeMem */
    case 0x16: WL(a, 0); return a;                      /* TempTopMem */
    case 0x1D: {                                        /* TempNewHandle(size, VAR err) */
        ULONG size = RL(a + 4), h = 0;
        if (size <= TempLeft()) h = MMNewHandle(size, 0);
        if (h) TempUsed += size;
        if (RL(a)) WW(RL(a), h ? noErr : memFullErr);
        WL(a + 8, h); return a + 8;
    }
    case 0x1E: case 0x1F: case 0x20: {                  /* TempHLock/HUnlock/DisposeHandle(h, VAR err) */
        extern void MMSetFlags(MacHandle h, UBYTE set, UBYTE clr);
        ULONG h = RL(a + 4);
        if (h) {
            if (sel == 0x1E) MMSetFlags(h, 0x80, 0);
            else if (sel == 0x1F) MMSetFlags(h, 0, 0x80);
            else { ULONG n = MMGetHandleSize(h); TempUsed = TempUsed > n ? TempUsed - n : 0; MMDisposeHandle(h); }
        }
        if (RL(a)) WW(RL(a), 0);
        return a + 8;
    }
    }
    Fatal("OSDispatch selector $%04X not implemented", sel);
    return sp;
}

/* SANE's string-to-decimal scan (PStr2Dec / CStr2Dec): from s[*idx] (0-based) skip blanks, read
 * [sign] digits [. digits] [e [sign] digits] into the decimal record d (sgn byte, exp word, sig: length
 * and up to 20 digits, leading zeros dropped, "0" for zero, "N0011" when there is no number). *idx
 * goes past the number (unchanged without one); *valid: the scan reached the end of the string. */
static void Str2Dec(const UBYTE *s, int len, int *idx, ULONG d, int *valid)
{
    int i = *idx, neg = 0, seen = 0, nd = 0, exp = 0;
    char dig[20];
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < len && (s[i] == '+' || s[i] == '-')) neg = s[i++] == '-';
    for (; i < len && s[i] >= '0' && s[i] <= '9'; i++) {
        seen = 1;
        if (nd || s[i] != '0') { if (nd < 20) dig[nd++] = s[i]; else exp++; }
    }
    if (i < len && s[i] == '.') {
        for (i++; i < len && s[i] >= '0' && s[i] <= '9'; i++) {
            seen = 1;
            if (nd || s[i] != '0') { if (nd < 20) { dig[nd++] = s[i]; exp--; } }
            else exp--;
        }
    }
    if (seen && i < len && (s[i] == 'e' || s[i] == 'E')) {
        int j = i + 1, en = 0, ex = 0;
        if (j < len && (s[j] == '+' || s[j] == '-')) en = s[j++] == '-';
        if (j < len && s[j] >= '0' && s[j] <= '9') {
            for (; j < len && s[j] >= '0' && s[j] <= '9'; j++) if (ex < 10000) ex = ex * 10 + (s[j] - '0');
            exp += en ? -ex : ex;
            i = j;
        }
    }
    *valid = i >= len;
    if (!seen) { WB(d, 0); WB(d + 1, 0); WW(d + 2, 0); WB(d + 4, 5); memcpy((void *)(d + 5), "N0011", 5); return; }
    *idx = i;
    if (!nd) { dig[nd++] = '0'; exp = 0; }
    WB(d, neg); WB(d + 1, 0); WW(d + 2, (UWORD)exp); WB(d + 4, nd); memcpy((void *)(d + 5), dig, nd);
}
/* SANE's Dec2Str(f: DecForm; d: Decimal; VAR s): the decimal record as text - FIXEDDECIMAL (style 1) with
 * f.digits places after the point, FLOATDECIMAL (0) as "d.ddde+x"; NaN and INF as SANE writes them.
 * The record is already rounded to the form (Num2Dec), so the digits are only placed (MacDraw Pro) */
static void Dec2Str(int style, int digits, ULONG d, UBYTE *out)
{
    char b[96], sig[24];
    int nd = RB(d + 4), exp = SW(d + 2), n = 0, i, p;
    if (nd > 20) nd = 20;
    memcpy(sig, (void *)(d + 5), nd); sig[nd] = 0;
    if (RB(d)) b[n++] = '-';
    if (nd && (sig[0] == 'N' || sig[0] == 'n')) { memcpy(b + n, "NAN", 3); n += 3; }
    else if (nd && (sig[0] == 'I' || sig[0] == 'i')) { memcpy(b + n, "INF", 3); n += 3; }
    else if (!nd) b[n++] = '0';
    else if (style == 1) {
        if (digits < 0) digits = 0;
        if (digits > 40) digits = 40;
        p = nd + exp;                                   /* digits before the point */
        if (p <= 0) b[n++] = '0';
        else for (i = 0; i < p; i++) b[n++] = i < nd ? sig[i] : '0';
        if (digits) {
            b[n++] = '.';
            for (i = 0; i < digits; i++) { int k = p + i; b[n++] = k >= 0 && k < nd ? sig[k] : '0'; }
        }
    } else {
        int e = exp + nd - 1, a;
        char eb[8]; int en = 0;
        b[n++] = sig[0];
        if (nd > 1) { b[n++] = '.'; for (i = 1; i < nd; i++) b[n++] = sig[i]; }
        b[n++] = 'e'; b[n++] = e < 0 ? '-' : '+';
        a = e < 0 ? -e : e;
        do { eb[en++] = '0' + a % 10; a /= 10; } while (a);
        while (en) b[n++] = eb[--en];
    }
    if (n > 80) n = 80;
    out[0] = n; memcpy(out + 1, b, n);
}
/* Pack7: NumToString (0: d0 -> a0), StringToNum (1: a0 -> d0), PStr2Dec (2), Dec2Str (3), CStr2Dec (4);
 * selector word on the stack */
static ULONG T_Pack7(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    UBYTE *s = (UBYTE *)r->a[0];
    if (sel == 2 || sel == 4) {                     /* (s, VAR index, VAR d, VAR validPrefix): ClarisWorks' cells */
        ULONG str = RL(sp + 14), ip = RL(sp + 10);
        int idx, valid, len;
        const UBYTE *p;
        if (sel == 2) { p = (const UBYTE *)str + 1; len = RB(str); idx = SW(ip) - 1; }
        else { p = (const UBYTE *)str; len = strlen((const char *)str); idx = SW(ip); }
        if (idx < 0) idx = 0;
        Str2Dec(p, len, &idx, RL(sp + 6), &valid);
        WW(ip, (UWORD)(sel == 2 ? idx + 1 : idx));
        WB(RL(sp + 2), valid ? 1 : 0);
        return sp + 18;
    }
    if (sel == 3) {                                 /* Dec2Str(f (4 bytes, by value), d, VAR s) */
        Dec2Str(SW(sp + 10), SW(sp + 12), RL(sp + 6), (UBYTE *)RL(sp + 2));
        return sp + 14;
    }
    if (sel == 0) {
        char b[16];
        LONG v = r->d[0];
        int n = 0, i;
        ULONG u = v < 0 ? -v : v;
        do { b[n++] = '0' + u % 10; u /= 10; } while (u);
        if (v < 0) b[n++] = '-';
        s[0] = n;
        for (i = 0; i < n; i++) s[1 + i] = b[n - 1 - i];
    } else if (sel == 1) {
        LONG v = 0;
        int i = 1, neg = 0;
        if (s[0] && (s[1] == '-' || s[1] == '+')) { neg = s[1] == '-'; i = 2; }
        for (; i <= s[0]; i++) v = v * 10 + (s[i] - '0');
        r->d[0] = neg ? -v : v;
    } else Fatal("Pack7 selector %d not implemented", sel);
    return sp + 2;
}
/* UnpackBits(VAR srcPtr, VAR dstPtr: Ptr; dstBytes: INTEGER): both pointers move past what was used
 * (Pirates! keeps its pictures packed this way) */
static ULONG T_UnpackBits(Regs *r, ULONG sp)
{
    LONG n = SW(sp);
    ULONG vd = RL(sp + 2), vs = RL(sp + 6);
    UBYTE *d = (UBYTE *)RL(vd);
    const UBYTE *s = (const UBYTE *)RL(vs);
    while (n > 0) {
        LONG c = (signed char)*s++;
        if (c >= 0) { for (c++; c; c--, n--) { UBYTE v = *s++; if (n > 0) *d++ = v; } }
        else if (c != -128) { UBYTE v = *s++; for (c = 1 - c; c && n > 0; c--, n--) *d++ = v; }
    }
    WL(vs, (ULONG)s); WL(vd, (ULONG)d);
    return sp + 10;
}
/* PackBits(VAR srcPtr, VAR dstPtr: Ptr; srcBytes: INTEGER) */
static ULONG T_PackBits(Regs *r, ULONG sp)
{
    LONG n = SW(sp), i = 0;
    ULONG vd = RL(sp + 2), vs = RL(sp + 6);
    UBYTE *d = (UBYTE *)RL(vd);
    const UBYTE *s = (const UBYTE *)RL(vs);
    while (i < n) {
        LONG k = 1;
        while (i + k < n && k < 128 && s[i + k] == s[i]) k++;
        if (k >= 3) { *d++ = (UBYTE)(1 - k); *d++ = s[i]; i += k; }
        else {
            LONG b = i;
            while (i < n && i - b < 128 && !(i + 2 < n && s[i] == s[i + 1] && s[i] == s[i + 2])) i++;
            *d++ = (UBYTE)(i - b - 1);
            memcpy(d, s + b, i - b); d += i - b;
        }
    }
    WL(vs, (ULONG)(s + (n > 0 ? n : 0))); WL(vd, (ULONG)d);
    return sp + 10;
}
/* Pack2 (Disk Initialization): DILoad and DIUnload have nothing to load; the calls that format or check a
 * floppy answer "no such drive". Oids loads the package at its start */
static ULONG T_Pack2(Regs *r, ULONG sp)
{
    static const UBYTE pops[6] = { 8, 0, 0, 2, 2, 6 };      /* DIBadMount, DILoad, DIUnload, DIFormat, DIVerify, DIZero */
    UWORD sel = RW(sp);
    if (sel > 10 || (sel & 1)) Fatal("Pack2 selector %d not implemented", sel);
    sp += 2 + pops[sel / 2];
    if (sel != 2 && sel != 4) { Log("Pack2 selector %d: there is no floppy drive, nsDrvErr\n", sel); WW(sp, (UWORD)-56); }
    return sp;
}
/* CouldAlert, FreeAlert, CouldDialog, FreeDialog (resource id): they keep a dialog's resources in memory
 * for a program whose floppy may be out of the drive; here the files are always there */
static ULONG T_CouldFree(Regs *r, ULONG sp) { return sp + 2; }
/* InitUtil: reads the parameter memory; the low-memory copies are set at the start */
static void T_InitUtil(Regs *r, UWORD t) { r->d[0] = 0; }
/* GetVideoDefault (DefVideoRec: slot, sResource of the startup screen): no slot is chosen */
static void T_GetVideoDefault(Regs *r, UWORD t) { WW(r->a[0], 0); r->d[0] = 0; }
/* Pack14 (Help Manager): HMGetBalloons etc. - balloons are off */
static ULONG T_Pack14(Regs *r, ULONG sp)
{
    UWORD d0 = r->d[0];
    ULONG pop = (d0 >> 8) * 2;
    if ((d0 & 0xFF) == 0x03 || d0 == 0x0007) { WW(sp + pop, 0); return sp + pop; }  /* HMGetBalloons, HMIsBalloon: false */
    if (d0 == 0x0B01) { WW(sp + pop, (UWORD)-857); return sp + pop; }  /* HMShowBalloon: hmBalloonAborted, none shown
                                                                         * (ClarisImpact asks on a mouse-down in a document) */
    if (d0 == 0x0200) {                                 /* HMGetHelpMenuHandle(VAR menu): an empty menu */
        static ULONG help;
        if (!help && (help = MMNewHandle(16, 1))) { WW(RL(help), -16490); WL(RL(help) + 10, 0xFFFFFFFF); WB(RL(help) + 14, 0); }
        WL(RL(sp), help);
        WW(sp + pop, help ? 0 : memFullErr);
        return sp + pop;
    }
    Log("Pack14 $%04X: not implemented\n", d0);
    WW(sp + pop, 0);
    return sp + pop;
}

/* Communications Toolbox: not available (modem/serial play) */
static void T_CommToolbox(Regs *r, UWORD t)
{
    static int n;
    if (n++ < 4) Log("CommToolboxDispatch (selector word $%04X): not available\n", RW(r->a[0]));
    r->d[0] = (ULONG)-1;
}

/* QuickTime (AAAA): enough for a game that only checks it. EnterMovies succeeds; everything
 * else is logged and returns with its arguments popped (high word of d0 = argument bytes). */
static ULONG T_Movies(Regs *r, ULONG sp)
{
    ULONG d0 = r->d[0], pop = d0 >> 16;
    if ((d0 & 0xFFFF) == 0x0001) { WW(sp, noErr); return sp; }          /* EnterMovies */
    if ((d0 & 0xFFFF) == 0x0002) return sp;                              /* ExitMovies */
    /* OpenMovieFile(fileSpec, &resRefNum, permission): no movies here. Doom plays its MIDI music as
     * QuickTime movies (music.c); when the file will not open it tries another name and then goes without music.
     * It sets d0 with move.w, so the high word is whatever was there: the argument size is known here */
    if ((d0 & 0xFFFF) == 0x0192) {
        static int n;
        extern WORD MusicOpenFile(ULONG spec);
        WORD ref = MusicOpenFile(RL(sp + 6));                           /* (a movie with music: music.c) */
        if (ref) { if (RL(sp + 2)) WW(RL(sp + 2), ref); WW(sp + 10, noErr); return sp + 10; }
        if (n++ < 4) Log("QuickTime OpenMovieFile: only movies with music, fnfErr\n");
        WW(sp + 10, (UWORD)-43);
        return sp + 10;
    }
    { extern int MusicTrap(UWORD sel, ULONG *spp); if (MusicTrap(d0 & 0xFFFF, &sp)) return sp; }
    /* other calls: the high word is taken as the argument size only when it looks like one (a junk
     * high word popped 2347 bytes for Doom and wrecked its stack) */
    if (pop > 64) Fatal("QuickTime call $%04lX (arguments unknown, d0 = $%08lX)", d0 & 0xFFFF, d0);
    Log("QuickTime call $%08lX: not implemented, arguments dropped\n", d0);
    return sp + pop;
}
/* Component Manager (A82A, selector in d0): there are no components but the instruments. Marathon asks for QuickTime
 * Musical Instruments ('inst' 'ss  ') with FindNextComponent once Gestalt 'qtim' says QuickTime 2;
 * none found means it has no music. Any other selector stops with a message (the argument
 * size of a Component Manager call is not in d0, so it cannot be dropped safely). */
static ULONG T_Component(Regs *r, ULONG sp)
{
    int pop;
    switch ((UWORD)r->d[0]) {
    case 3: pop = 4; break;                          /* CountComponents(looking) */
    case 4: pop = 8; break;                          /* FindNextComponent(aComponent, looking) */
    default:
        Fatal("Component Manager (A82A) selector $%04lX not implemented", r->d[0] & 0xFFFF);
        return sp;
    }
    WL(sp + pop, 0);                                 /* 0 components / no component */
    {   /* QuickTime's instruments: Marathon has music only when they are there. music.c plays the notes */
        extern int WantMusic;
        ULONG d = RL(sp);
        if (d && RL(d) == OST('i','n','s','t') && WantMusic && (pop == 4 || !RL(sp + 4))) WL(sp + pop, 0x00010001);
    }
    return sp + pop;
}
/* AAA3 with d0 = $000E004D: called once by Warcraft's full-screen setup after QuickTime was found,
 * with (window, true, NULL, NULL). Its effect is not known; the real Mac leaves the window where
 * it is, so this only drops the arguments. */
ULONG SFPreviewCall(Regs *r, ULONG sp, int sel);
static ULONG T_AAA3(Regs *r, ULONG sp)
{
    /* Image Compression Manager: $41-$44 are the Open dialogs with a preview. ClarisWorks 5.0 opens files
     * with CustomGetFilePreview once Gestalt says QuickTime is there; dropped, File > Open did nothing */
    if ((r->d[0] >> 16) == 0 && (r->d[0] & 0xFFFF) >= 0x41 && (r->d[0] & 0xFFFF) <= 0x44)
        return SFPreviewCall(r, sp, ((r->d[0] & 0xFFFF) - 0x40) * 2);
    Log("trap AAA3 $%08lX (unknown, arguments dropped)\n", r->d[0]);
    return sp + (r->d[0] >> 16);
}

void MiscInstallTraps(void)
{
    SetTB(0xAAAA, T_Movies);
    SetTB(0xA838, T_CalcMask);
    SetTB(0xAAA3, T_AAA3);
    SetTB(0xA82A, T_Component);
    SetOS(0xA08B, T_CommToolbox);
    SetTB(0xA9EE, T_Pack7);
    SetTB(0xA9E9, T_Pack2);
    SetTB(0xA8D0, T_UnpackBits);
    SetTB(0xA8CF, T_PackBits);
    SetTB(0xA979, T_CouldFree);
    SetTB(0xA97A, T_CouldFree);
    SetTB(0xA989, T_CouldFree);
    SetTB(0xA98A, T_CouldFree);
    SetOS(0xA03F, T_InitUtil);
    SetOS(0xA06E, T_SlotManager);
    SetOS(0xA080, T_GetVideoDefault);
    SetTB(0xA830, T_Pack14);
    SetTB(0xA88F, T_OSDispatch);
    SetOS(0xA055, T_StripAddress);
    SetOS(0xA051, T_ReadXPRam);
    SetOS(0xA054, T_UprString);
    SetOS(0xA056, T_LwrText);
    SetOS(0xA03B, T_Delay);
    SetOS(0xA039, T_ReadDateTime);
    SetOS(0xA03A, T_SetDateTime);
    SetOS(0xA077, T_CountADBs);
    SetOS(0xA078, T_GetIndADB);
    SetOS(0xA079, T_ADBErr);            /* GetADBInfo */
    SetOS(0xA07A, T_ADBErr);            /* SetADBInfo */
    SetOS(0xA07B, T_ADBReInit);
    SetOS(0xA07C, T_ADBErr);            /* ADBOp */
    SetOS(0xA03C, T_CmpString);
    SetOS(0xA050, T_RelString);
    SetOS(0xA090, T_SysEnvirons);
    SetOS(0xA0DD, T_PPC);
    SetTB(KEYTRANS, T_KeyTrans);
    { ULONG p = MMNewPtr(4, 0); if (p) { WW(p, KEYTRANS); WW(p + 2, 0x4E75); CacheClearU(); WL(0x29E, p); WL(0x2A2, p); } }
    SetTB(0xA9C6, T_Secs2Date);
    SetTB(0xA9C7, T_Date2Secs);
    SetOS(0xA0AD, T_Gestalt);
    SetOS(0xA05E, T_NMInstall);
    SetOS(0xA05F, T_NMInstall);
    SetOS(0xA05C, T_MemoryDispatch);
    SetOS(0xA032, T_FlushEvents);
    SetOS(0xA02F, T_PostEvent);
    SetTB(0xA9FF, T_Debugger);
    SetTB(0xABFF, T_Debugger);
    SetOS(0xA030, T_GetOSEvent);        /* OSEventAvail */
    SetOS(0xA031, T_GetOSEvent);
    SetTB(0xA9F5, T_GetAppParms);
    SetTB(0xA970, T_GetNextEvent);
    SetTB(0xA971, T_GetNextEvent);      /* EventAvail */
    SetTB(0xA860, T_WaitNextEvent);
    SetTB(0xA974, T_Button);
    SetTB(0xA973, T_Button);            /* StillDown */
    SetTB(0xA977, T_Button);            /* WaitMouseUp */
    SetTB(0xA972, T_GetMouse);
    SetTB(0xA976, T_GetKeys);
    SetTB(0xA9B4, T_Pop0);              /* SystemTask */
    SetTB(0xA850, T_InitCursor);
    SetTB(0xA851, T_SetCursor);
    SetTB(0xAA1C, T_SetCCursor);
    SetTB(0xA852, T_HideCursor);
    SetTB(0xA853, T_ShowCursor);
    SetTB(0xA855, T_ShieldCursor);
    SetTB(0xA856, T_ObscureCursor);
    SetTB(0xA8B5, T_ScriptUtil);
    SetTB(0xA9E0, T_Munger);
    SetTB(0xA9ED, T_Pack6);
    SetTB(0xA82D, T_Pack11);
    SetTB(0xA82E, T_Pack12);
    SetTB(0xA9BA, T_GetString);
    SetTB(0xA906, T_NewString);
    SetTB(0xA907, T_SetString);
    SetTB(0xA9C3, T_KeyTranslate);
    SetTB(0xA858, T_BitAnd);
    SetTB(0xA859, T_BitXor);
    SetTB(0xA85A, T_BitNot);
    SetTB(0xA85B, T_BitOr);
    SetTB(0xA85C, T_BitShift);
    SetTB(0xA85D, T_BitTst);
    SetTB(0xA85E, T_BitSet);
    SetTB(0xA85F, T_BitClr);
    SetTB(0xA83F, T_Long2Fix);
    SetTB(0xA840, T_Fix2Long);
    SetTB(0xA86C, T_FixRound);
    SetTB(0xA868, T_FixMul);
    SetTB(0xA869, T_FixRatio);
    SetTB(0xA84D, T_FixDiv);
    SetTB(0xA847, T_FracCos);
    SetTB(0xA848, T_FracSin);
    SetTB(0xA84A, T_FracMul);
    SetTB(0xA84B, T_FracDiv);
    SetTB(0xA841, T_Fix2Frac);
    SetTB(0xA842, T_Frac2Fix);
    SetTB(0xA880, T_SetPt);
    SetTB(0xA86A, T_HiWord);
    SetTB(0xA86B, T_LoWord);
    SetTB(0xA8AD, T_PtInRect);
    SetTB(0xA881, T_EqualPt);
    SetTB(0xA87E, T_AddPt);
    SetTB(0xA87F, T_SubPt);
    SetTB(0xA814, T_SetFractEnable);
    SetTB(0xA854, T_FontDispatch);
    SetTB(0xA8A9, T_InsetRect);
    SetTB(0xA8A8, T_OffsetRect);
    SetTB(0xA8A7, T_SetRect);
    SetTB(0xA866, T_StuffHex);
    SetTB(0xA8AA, T_SectRect);
    SetTB(0xA8AB, T_UnionRect);
    SetTB(0xA8A6, T_EqualRect);
    SetTB(0xA8AE, T_EmptyRect);
    SetTB(0xA8AC, T_Pt2Rect);
}
