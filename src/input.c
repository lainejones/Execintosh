/* input.c - Execintosh: Amiga mouse and keyboard as the Mac's. A borderless backdrop window on the
 * display screen gets IDCMP mouse and raw-key messages; they update the Mac low-memory state
 * (Mouse/RawMouse/MTemp, MBState, KeyMap, modifiers) and go into a small Mac event queue
 * (mouseDown/mouseUp/keyDown/keyUp/autoKey), which GetOSEvent/WaitNextEvent/... take from.
 * The right mouse button acts as the Mac button with the Command key held. */
#include <exec/exec.h>
#include <intuition/intuition.h>
#include <devices/inputevent.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <string.h>
#include "mac.h"

static struct Window *Win;
static UWORD Mods;              /* Mac modifiers, without the button bit */
static int ButtonDown;
static struct { UWORD what; ULONG msg, when, where; UWORD mods; } Q[32];
static int QHead, QTail;
static int LastKey = -1;

#define cmdKey 0x0100
#define shiftKey 0x0200
#define alphaLock 0x0400
#define optionKey 0x0800
#define controlKey 0x1000

/* Amiga raw key -> Mac key code (0xFF = none) and character (unshifted, shifted) */
static const UBYTE MacCode[0x68] = {
    0x32,0x12,0x13,0x14,0x15,0x17,0x16,0x1A,0x1C,0x19,0x1D,0x1B,0x18,0x2A,0xFF,0x52,   /* 00 ` 1-0 - = \ . kp0 */
    0x0C,0x0D,0x0E,0x0F,0x11,0x10,0x20,0x22,0x1F,0x23,0x21,0x1E,0xFF,0x53,0x54,0x55,   /* 10 q..] kp1-3 */
    0x00,0x01,0x02,0x03,0x05,0x04,0x26,0x28,0x25,0x29,0x27,0xFF,0xFF,0x56,0x57,0x58,   /* 20 a..' kp4-6 */
    0xFF,0x06,0x07,0x08,0x09,0x0B,0x2D,0x2E,0x2B,0x2F,0x2C,0xFF,0x41,0x59,0x5B,0x5C,   /* 30 z../ kp. kp7-9 */
    0x31,0x33,0x30,0x4C,0x24,0x35,0x75,0xFF,0xFF,0xFF,0x4E,0xFF,0x7E,0x7D,0x7C,0x7B,   /* 40 space bs tab enter ret esc del, kp- , cursor */
    0x7A,0x78,0x63,0x76,0x60,0x61,0x62,0x64,0x65,0x6D,0xFF,0xFF,0x4B,0x43,0x45,0x72,   /* 50 F1-F10 kp( ) / * + help */
    0x38,0x38,0x39,0x3B,0x3A,0x3A,0x37,0x37 };                                         /* 60 shift caps ctrl alt amiga */
static const char Plain[0x60] =
    "`1234567890-=\\\0000"   "qwertyuiop[]\000123"   "asdfghjkl;'\000\000456"   "\000zxcvbnm,./\000.789"
    " \010\t\003\r\033\177\000\000\000-\000\036\037\035\034" "\020\020\020\020\020\020\020\020\020\020\000\000/*+\005";
static const char Shifted[0x60] =
    "~!@#$%^&*()_+|\0000"    "QWERTYUIOP{}\000123"   "ASDFGHJKL:\"\000\000456"  "\000ZXCVBNM<>?\000.789"
    " \010\t\003\r\033\177\000\000\000-\000\036\037\035\034" "\020\020\020\020\020\020\020\020\020\020\000\000/*+\005";

/* KeyTranslate: the character of a Mac key code (bits 0-6) with the modifiers in bits 8-15
 * (shift/caps give the shifted character; command and option are ignored, as on a US KCHR) */
ULONG MacKeyChar(UWORD code)
{
    int rk, sh = (code & shiftKey) != 0, mc = code & 0x7F;
    for (rk = 0; rk < 0x60; rk++)
        if (MacCode[rk] == mc && Plain[rk]) {
            UBYTE c = sh ? Shifted[rk] : Plain[rk];
            if ((code & alphaLock) && !(code & shiftKey) && Plain[rk] >= 'a' && Plain[rk] <= 'z') c = Shifted[rk];
            return c;
        }
    return 0;
}

static void Push(UWORD what, ULONG msg)
{
    int n = (QTail + 1) & 31;
    if (n == QHead) return;                     /* full: drop */
    Q[QTail].what = what; Q[QTail].msg = msg; Q[QTail].when = RL(LM_Ticks);
    Q[QTail].where = RL(LM_Mouse);
    Q[QTail].mods = Mods | (ButtonDown ? 0 : 0x80);
    QTail = n;
}

static void SetKey(int code, int down)
{
    ULONG a = LM_KeyMap + (code >> 3);
    if (down) WB(a, RB(a) | (1 << (code & 7))); else WB(a, RB(a) & ~(1 << (code & 7)));
}

static void SetMouse(WORD x, WORD y)
{
    ULONG p = ((ULONG)(UWORD)y << 16) | (UWORD)x;
    WL(LM_Mouse, p); WL(LM_RawMouse, p); WL(LM_MTemp, p);
}

/* SCRIPT="secs:item,..." - scripted input for tests. Items: esc, return, space, tab,
 * key=<Amiga rawkey hex>, cmd=<rawkey hex> (with Command), click=X/Y, rclick=X/Y, down=X/Y, move=X/Y, up=X/Y, drag=X/Y/X2/Y2 (press, move after 2/3 s,
 * release after 1 s; screen coordinates), sweep=X/Y/X2/Y2 (button up, the mouse glides from X/Y to X2/Y2 in 2 s,\n * one step per tick, as a hand would move it). "+secs:item" counts from when a two-player connection opens
 * (ScriptRebase, called by ctb.c). */
#define SCR_REL 0x40000000UL
#define MAXSCR 64
static struct { ULONG at; UBYTE kind, rk; WORD x, y; } Scr[MAXSCR];
static int NScr, PScr;
enum { S_KEYDOWN, S_KEYUP, S_DOWN, S_UP, S_MOVE, S_CMDON, S_CMDOFF, S_TRACE, S_SWEEP };
static struct { WORD x, y, x2, y2; ULONG start; int on; } Sweep;   /* sweep: the mouse glides over 2 s */

static void AddScr(ULONG at, int kind, int rk, int x, int y)
{
    int i;
    if (NScr == MAXSCR) return;
    for (i = NScr; i > PScr && Scr[i - 1].at > at; i--) Scr[i] = Scr[i - 1];   /* keep sorted */
    Scr[i].at = at; Scr[i].kind = kind; Scr[i].rk = rk; Scr[i].x = x; Scr[i].y = y;
    NScr++;
}

void InputScript(const char *s)
{
    while (*s) {
        ULONG secs = 0, at, rel = 0;
        int rk = -1, x = 0, y = 0, rmb = 0;
        if (*s == '+') { rel = SCR_REL; s++; }
        char word[16];
        int n = 0;
        while (*s >= '0' && *s <= '9') secs = secs * 10 + (*s++ - '0');
        if (*s == ':') s++;
        while (*s && *s != ',' && *s != '=' && n < 15) word[n++] = *s++;
        word[n] = 0;
        at = secs * 60 + rel;
        if (!stricmp(word, "esc")) rk = 0x45;
        else if (!stricmp(word, "return")) rk = 0x44;
        else if (!stricmp(word, "space")) rk = 0x40;
        else if (!stricmp(word, "tab")) rk = 0x42;
        else if (!stricmp(word, "trace")) AddScr(at, S_TRACE, 0, 0, 0);
        if (*s == '=') {
            s++;
            if (!stricmp(word, "key") || !stricmp(word, "cmd")) {
                if (word[0] == 'c' || word[0] == 'C') { AddScr(at, S_CMDON, 0, 0, 0); AddScr(at + 7, S_CMDOFF, 0, 0, 0); }
                rk = 0;
                while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))
                    rk = rk * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10), s++;
            } else {
                int x2 = 0, y2 = 0, drag = !stricmp(word, "drag") || !stricmp(word, "sweep");
                int kind = !stricmp(word, "down") ? S_DOWN : !stricmp(word, "up") ? S_UP : !stricmp(word, "move") ? S_MOVE : -1;
                rmb = !stricmp(word, "rclick");
                while (*s >= '0' && *s <= '9') x = x * 10 + (*s++ - '0');
                if (*s == '/') s++;
                while (*s >= '0' && *s <= '9') y = y * 10 + (*s++ - '0');
                if (drag) {
                    if (*s == '/') s++;
                    while (*s >= '0' && *s <= '9') x2 = x2 * 10 + (*s++ - '0');
                    if (*s == '/') s++;
                    while (*s >= '0' && *s <= '9') y2 = y2 * 10 + (*s++ - '0');
                    if (word[0] == 's' || word[0] == 'S') { AddScr(at, S_SWEEP, 0, x, y); AddScr(at, S_SWEEP, 1, x2, y2); }
                    else {
                    AddScr(at, S_DOWN, 0, x, y);
                    AddScr(at + 40, S_MOVE, 0, x2, y2);
                    AddScr(at + 60, S_UP, 0, x2, y2);
                    }
                } else if (kind >= 0) {
                    AddScr(at, kind, 0, x, y);      /* down=X/Y, move=X/Y, up=X/Y: the button held as long as wanted */
                } else {
                    AddScr(at, S_DOWN, rmb, x, y);
                    AddScr(at + 8, S_UP, rmb, x, y);
                }
            }
        }
        if (rk >= 0) { AddScr(at, S_KEYDOWN, rk, 0, 0); AddScr(at + 6, S_KEYUP, rk, 0, 0); }
        while (*s && *s != ',') s++;
        if (*s == ',') s++;
    }
}

/* the two-player connection is open: relative script items count from now */
void ScriptRebase(void)
{
    int i, j;
    ULONG now = RL(LM_Ticks);
    for (i = PScr; i < NScr; i++) if (Scr[i].at >= SCR_REL) Scr[i].at = Scr[i].at - SCR_REL + now;
    for (i = PScr + 1; i < NScr; i++)           /* keep sorted */
        for (j = i; j > PScr && Scr[j - 1].at > Scr[j].at; j--) { typeof(Scr[0]) t = Scr[j]; Scr[j] = Scr[j - 1]; Scr[j - 1] = t; }
}
static void RunScript(void)
{
    if (Sweep.on) {
        LONG k = RL(LM_Ticks) - Sweep.start;
        if (k >= 120) { k = 120; Sweep.on = 0; }
        SetMouse(Sweep.x + (Sweep.x2 - Sweep.x) * k / 120, Sweep.y + (Sweep.y2 - Sweep.y) * k / 120);
    }
    while (PScr < NScr && Scr[PScr].at <= RL(LM_Ticks)) {
        int k = Scr[PScr].kind, rk = Scr[PScr].rk, mc;
        switch (k) {
        case S_KEYDOWN: case S_KEYUP:
            mc = rk < 0x68 ? MacCode[rk] : 0xFF;
            if (mc != 0xFF) {
                SetKey(mc, k == S_KEYDOWN);
                Push(k == S_KEYDOWN ? 3 : 4, ((ULONG)mc << 8) | (rk < 0x60 ? (UBYTE)Plain[rk] : 0));
            }
            Log("script: key $%02X %s\n", rk, k == S_KEYDOWN ? "down" : "up");
            break;
        case S_DOWN:
            SetMouse(Scr[PScr].x, Scr[PScr].y);
            Mods = rk ? cmdKey : 0;
            ButtonDown = 1; WB(LM_MBState, 0);
            Push(1, 0);
            Log("script: click at %d,%d\n", Scr[PScr].x, Scr[PScr].y);
            break;
        case S_CMDON: Mods = cmdKey; break;
        case S_TRACE: { extern void TraceStart(void); TraceStart(); } break;
        case S_CMDOFF: Mods = 0; break;
        case S_SWEEP:
            if (!rk) { Sweep.x = Scr[PScr].x; Sweep.y = Scr[PScr].y; }
            else { Sweep.x2 = Scr[PScr].x; Sweep.y2 = Scr[PScr].y; Sweep.start = RL(LM_Ticks); Sweep.on = 1; Log("script: sweep %d,%d to %d,%d\n", Sweep.x, Sweep.y, Sweep.x2, Sweep.y2); }
            break;
        case S_MOVE:
            SetMouse(Scr[PScr].x, Scr[PScr].y);
            Log("script: mouse to %d,%d\n", Scr[PScr].x, Scr[PScr].y);
            break;
        case S_UP:
            ButtonDown = 0; WB(LM_MBState, 0x80);
            Push(2, 0);
            Mods = 0;
            break;
        }
        PScr++;
    }
}

void InputPoll(void)
{
    struct IntuiMessage *m;
    RunScript();
    if (!Win) return;
    /* nothing waiting (the usual case; games ask thousands of times a second): skip GetMsg's Disable/Enable.
     * A message that arrives this instant is seen at the next call. */
    if (Win->UserPort->mp_MsgList.lh_Head->ln_Succ == 0) return;
    while ((m = (struct IntuiMessage *)GetMsg(Win->UserPort))) {
        ULONG cl = m->Class;
        UWORD code = m->Code, q = m->Qualifier;
        WORD x = m->MouseX, y = m->MouseY;
        ReplyMsg((struct Message *)m);
        Mods = 0;
        if (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) Mods |= shiftKey;
        if (q & IEQUALIFIER_CAPSLOCK) Mods |= alphaLock;
        if (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) Mods |= optionKey;
        if (q & IEQUALIFIER_CONTROL) Mods |= controlKey;
        if (q & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND)) Mods |= cmdKey;
        SetMouse(x, y);
        if (cl == IDCMP_MOUSEBUTTONS) {
            if (code == SELECTDOWN || code == MENUDOWN) {
                if (code == MENUDOWN) Mods |= cmdKey;
                ButtonDown = 1;
                WB(LM_MBState, 0);
                Push(1, 0);                     /* mouseDown */
            } else if (code == SELECTUP || code == MENUUP) {
                ButtonDown = 0;
                WB(LM_MBState, 0x80);
                Push(2, 0);                     /* mouseUp */
            }
        } else if (cl == IDCMP_RAWKEY) {
            int up = code & 0x80, rk = code & 0x7F, mc;
            if (rk >= 0x68) continue;
            if (!up && rk == 0x10 && (q & IEQUALIFIER_CONTROL) && (q & IEQUALIFIER_LCOMMAND)) {
                Log("Ctrl-Amiga-Q: quitting\n");    /* emergency exit, whatever the game does */
                MacExit(0);
            }
            mc = MacCode[rk];
            if (mc == 0xFF) continue;
            SetKey(mc, !up);
            if (rk < 0x60) {
                UBYTE ch = (Mods & shiftKey) ? Shifted[rk] : Plain[rk];
                ULONG msg = ((ULONG)mc << 8) | ch;
                if (!up) { Push(q & IEQUALIFIER_REPEAT ? 5 : 3, msg); LastKey = rk; }
                else Push(4, msg);
            }
        }
    }
}

/* take the first queued event that matches mask; 1 = got one (removed unless peek) */
int InputEvent(ULONG e, UWORD mask, int peek)
{
    int i;
    InputPoll();
    for (i = QHead; i != QTail; i = (i + 1) & 31) {
        if (!(mask & (1 << Q[i].what))) continue;
        WW(e, Q[i].what); WL(e + 2, Q[i].msg); WL(e + 6, Q[i].when);
        WL(e + 10, Q[i].where); WW(e + 14, Q[i].mods);
        if (!peek) {                            /* remove entry i */
            int j;
            for (j = i; j != QHead; j = (j - 1) & 31) Q[j] = Q[(j - 1) & 31];
            QHead = (QHead + 1) & 31;
        }
        return 1;
    }
    return 0;
}

int InputButton(void) { InputPoll(); return ButtonDown; }
UWORD InputMods(void) { return Mods | (ButtonDown ? 0 : 0x80); }
void InputFlush(UWORD mask)
{
    ULONG e[4];
    while (InputEvent((ULONG)e, mask, 0)) ;
}

int InputOpen(struct Screen *scr)
{
    Win = OpenWindowTags(0, WA_CustomScreen, (ULONG)scr, WA_Left, 0, WA_Top, 0,
                         WA_Width, scr->Width, WA_Height, scr->Height, WA_Backdrop, TRUE,
                         WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                         WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_RAWKEY, TAG_DONE);
    WB(LM_MBState, 0x80);
    SetMouse(320, 240);
    { void CursorInit(void); CursorInit(); }       /* the Amiga pointer blank from the start */
    return Win != 0;
}

/* the Mac cursor is the Amiga pointer: HideCursor/ShowCursor keep the Mac's level count, and below
 * 0 the pointer is blanked (games that draw their own cursor hide the Mac's) */
static int CurLevel, CurBlank, CurForced;
static UWORD *BlankPtr;
/* Execintosh draws the Mac cursor itself (display.c); the Amiga pointer stays blank */
int CursorVisible(void) { return CurLevel >= 0 || CurForced; }
static void CursorApply(void)
{
    int blank = 1;
    if (!Win || blank == CurBlank) return;
    if (blank) {
        if (!BlankPtr) BlankPtr = AllocMem(12, MEMF_CHIP | MEMF_CLEAR);
        if (!BlankPtr) return;
        SetPointer(Win, BlankPtr, 1, 16, 0, 0);
    } else ClearPointer(Win);
    CurBlank = blank;
}
void CursorHide(void) { CurLevel--; CursorApply(); }
void CursorShow(void) { if (CurLevel < 0) CurLevel++; CursorApply(); }
void CursorInit(void) { CurLevel = 0; CursorApply(); }
/* Execintosh's own dialogs (AskAddress): the pointer is shown while they are up, even if the game hid
 * the Mac cursor to draw its own (Warcraft II) - the game's cursor does not move while we loop */
void CursorForce(int on) { CurForced = on; CursorApply(); }

void InputClose(void)
{
    if (Win) {
        if (CurBlank) ClearPointer(Win);
        CurBlank = 0;
        struct Message *m;
        while ((m = GetMsg(Win->UserPort))) ReplyMsg(m);
        CloseWindow(Win);
    }
    Win = 0;
    if (BlankPtr) { FreeMem(BlankPtr, 12); BlankPtr = 0; }
}
