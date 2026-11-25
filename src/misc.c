/* misc.c - Execintosh: small Toolbox/OS traps - OS utilities, Gestalt, fixed-point math, rectangle and
 * point arithmetic, and placeholder events/cursor until the real input layer exists. */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include "mac.h"

extern struct ExecBase *SysBase;
#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))
#define BOOLRES(a, v) WW(a, (v) ? 0x0100 : 0)

/* ---- OS utilities ---- */

static void T_StripAddress(Regs *r, UWORD t) { }
static void T_Delay(Regs *r, UWORD t)
{
    ULONG n = r->a[0];
    if (n) Delay((n * 50 + 59) / 60);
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
static void T_SysEnvirons(Regs *r, UWORD t)
{
    ULONG p = r->a[0];
    WW(p + 0, 2);                               /* environsVersion */
    WW(p + 2, 36);                              /* machineType: a Quadra-class machine */
    WW(p + 4, 0x0755);                          /* systemVersion */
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
static void T_Gestalt(Regs *r, UWORD t)
{
    ULONG sel = r->d[0], v = 0;
    int ok = 1;
    switch (sel) {
    case OST('v','e','r','s'): v = 2; break;
    case OST('e','v','n','t'): v = 1; break;                 /* AppleEvents present */
    case OST('q','t','i','m'): v = 0x02108000; break;        /* QuickTime 2.1 (EnterMovies only; see T_Movies) */                 /* Gestalt Manager version */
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
    case OST('s','n','d',' '): v = 0x0803; break;            /* Sound Manager: stereo, mixing, several channels
                                                                (no SndPlayDoubleBuffer, no input) */
    default: ok = 0;
    }
    Log("Gestalt '%c%c%c%c' -> %s $%lX\n", (int)(sel >> 24), (int)(sel >> 16 & 255), (int)(sel >> 8 & 255),
        (int)(sel & 255), ok ? "" : "undefined", v);
    r->a[0] = v;
    RES(r, ok ? noErr : -5551);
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
    int peek = !(r->pc && RW(r->pc - 2) == 0xA970);         /* EventAvail only looks */
    /* the Mac's order: activate events, then the queue (mouse, keys), then update events - an update
     * the program does not clear (SimCity 2000's newspaper loop ignores the other windows' updates)
     * must not hide the mouse clicks behind it */
    if (!peek && (AENextEvent(RL(sp)) || WinNextEvent(RL(sp), RW(sp + 4) & (1 << 8)))) { BOOLRES(sp + 6, 1); return sp + 6; }
    if (!InputEvent(RL(sp), RW(sp + 4), 1) && !peek && WinNextEvent(RL(sp), RW(sp + 4) & (1 << 6))) { BOOLRES(sp + 6, 1); return sp + 6; }
    if (InputEvent(RL(sp), RW(sp + 4), peek)) {
        extern int TraceOn;
        if (TraceOn) Log("  %s -> event %d at %d,%d (mask $%04X)\n", peek ? "EventAvail" : "GetNextEvent", RW(RL(sp)), SW(RL(sp) + 12), SW(RL(sp) + 10), RW(sp + 4));
        BOOLRES(sp + 6, 1); return sp + 6;
    }
    NullEvent(RL(sp)); BOOLRES(sp + 6, 0); return sp + 6;
}
static ULONG T_WaitNextEvent(Regs *r, ULONG sp)
{
    if (AENextEvent(RL(sp + 8)) || WinNextEvent(RL(sp + 8), RW(sp + 12) & (1 << 8)) || InputEvent(RL(sp + 8), RW(sp + 12), 0)
        || WinNextEvent(RL(sp + 8), RW(sp + 12) & (1 << 6))) { BOOLRES(sp + 14, 1); return sp + 14; }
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
static void CursorBW(const UWORD *data, const UWORD *mask, int hv, int hh)
{
    int y, x;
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
    CursorRemap();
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
    return sp + 8;
}
static ULONG T_EqualPt(Regs *r, ULONG sp) { BOOLRES(sp + 8, RL(sp) == RL(sp + 4)); return sp + 8; }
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
static ULONG T_OSDispatch(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    ULONG a = sp + 2;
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
        ULONG info = RL(a);
        if (RL(info + 4)) memcpy((void *)RL(info + 4), (void *)LM_CurApName, RB(LM_CurApName) + 1);
        WL(info + 8, 0); WL(info + 12, 2);
        WL(info + 16, 0x4150504C); WL(info + 20, 0x57617231);
        WL(info + 24, 0x5800);
        WL(info + 28, RL(LM_ApplZone));
        WL(info + 32, HeapHi - HeapLo);
        WL(info + 36, HeapHi - HeapLo);
        WL(info + 40, 0); WL(info + 44, 0);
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
        WW(RL(a), (RL(p1) == RL(p2) && RL(p1 + 4) == RL(p2 + 4)) ? 0x0100 : 0);
        WW(a + 12, 0);
        return a + 12;
    }
    case 0x15:                                          /* TempMaxMem(VAR grow): Size */
        WL(RL(a), 0); WL(a + 4, 0); return a + 4;
    case 0x18: WL(a, 0); return a;                      /* TempFreeMem */
    case 0x16: WL(a, 0); return a;                      /* TempTopMem */
    case 0x1D:                                          /* TempNewHandle(size, VAR err): no temporary memory */
        WW(RL(a), memFullErr); WL(a + 8, 0); return a + 8;
    case 0x1E: case 0x1F: case 0x20:                    /* TempHLock/HUnlock/DisposeHandle(h, VAR err) */
        WW(RL(a), 0); return a + 8;
    }
    Fatal("OSDispatch selector $%04X not implemented", sel);
    return sp;
}

/* Pack7: NumToString (0: d0 -> a0), StringToNum (1: a0 -> d0); selector word on the stack */
static ULONG T_Pack7(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    UBYTE *s = (UBYTE *)r->a[0];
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
/* Pack14 (Help Manager): HMGetBalloons etc. - balloons are off */
static ULONG T_Pack14(Regs *r, ULONG sp)
{
    UWORD d0 = r->d[0];
    ULONG pop = (d0 >> 8) * 2;
    if ((d0 & 0xFF) == 0x03) { WW(sp + pop, 0); return sp + pop; }      /* HMGetBalloons: false */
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
    Log("QuickTime call $%08lX: not implemented, arguments dropped\n", d0);
    return sp + pop;
}
/* AAA3 with d0 = $000E004D: called once by Warcraft's full-screen setup after QuickTime was found,
 * with (window, true, NULL, NULL). Its effect is not known; the real Mac leaves the window where
 * it is, so this only drops the arguments. */
static ULONG T_AAA3(Regs *r, ULONG sp)
{
    Log("trap AAA3 $%08lX (unknown, arguments dropped)\n", r->d[0]);
    return sp + (r->d[0] >> 16);
}

void MiscInstallTraps(void)
{
    SetTB(0xAAAA, T_Movies);
    SetTB(0xAAA3, T_AAA3);
    SetOS(0xA08B, T_CommToolbox);
    SetTB(0xA9EE, T_Pack7);
    SetTB(0xA830, T_Pack14);
    SetTB(0xA88F, T_OSDispatch);
    SetOS(0xA055, T_StripAddress);
    SetOS(0xA054, T_UprString);
    SetOS(0xA056, T_LwrText);
    SetOS(0xA03B, T_Delay);
    SetOS(0xA03C, T_CmpString);
    SetOS(0xA090, T_SysEnvirons);
    SetOS(0xA0AD, T_Gestalt);
    SetOS(0xA05C, T_MemoryDispatch);
    SetOS(0xA032, T_FlushEvents);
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
    SetTB(0xA856, T_Pop0);              /* ObscureCursor */
    SetTB(0xA8B5, T_ScriptUtil);
    SetTB(0xA9C3, T_KeyTranslate);
    SetTB(0xA85D, T_BitTst);
    SetTB(0xA85E, T_BitSet);
    SetTB(0xA85F, T_BitClr);
    SetTB(0xA83F, T_Long2Fix);
    SetTB(0xA840, T_Fix2Long);
    SetTB(0xA86C, T_FixRound);
    SetTB(0xA868, T_FixMul);
    SetTB(0xA869, T_FixRatio);
    SetTB(0xA84D, T_FixDiv);
    SetTB(0xA880, T_SetPt);
    SetTB(0xA86A, T_HiWord);
    SetTB(0xA86B, T_LoWord);
    SetTB(0xA8AD, T_PtInRect);
    SetTB(0xA881, T_EqualPt);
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
