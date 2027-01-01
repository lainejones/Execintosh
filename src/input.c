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
#include <devices/input.h>
#include <devices/timer.h>
#include <proto/timer.h>
#include <string.h>
#include "mac.h"

static struct Window *Win;
static int WinSkipY;                 /* WINDOW: rows of the Mac screen hidden at the top (display.c) */
void InputOrigin(int x, int y);
static int WinOX, WinOY, InWin;      /* WINDOW: the Mac screen's corner inside the Workbench window */
/* Intuition menus (amenu.c) */
void AMenuPoll(void); void AMenuSync(void); int AMenuReady(void); int AMenuOpen(struct Window *w); void AMenuClose(void);
ULONG AMenuPick(UWORD code); int AMenuKeyOf(ULONG pick);
static struct IntuiMessage *Verify;     /* the IDCMP_MENUVERIFY kept until the program calls MenuSelect */
static ULONG VerifyAt, MenuPollAt;
static int HaveMenus;
static UWORD Mods;              /* Mac modifiers, without the button bit */
static int ButtonDown;
static struct { UWORD what; ULONG msg, when, where; UWORD mods; ULONG el; } Q[32];   /* el: the queue element PPostEvent gave the program */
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

int InputSeen;          /* a mouse click or a key has reached the program (main.c: did it quit by itself?) */
static void Push(UWORD what, ULONG msg)
{
    int n = (QTail + 1) & 31;
    if (what == 1 || what == 3) InputSeen = 1;
    if (!(RW(LM_SysEvtMask) & (1 << what))) return;   /* as PostEvent: only the kinds SysEvtMask allows (keyUp is off unless the program turns it on) */
    if (what == 5) {                            /* a key repeat waits for the one before it to be read: a program that
                                                 * takes no repeats (Beyond Dark Castle) got its queue full of them while
                                                 * a key was held, and the key-up was lost - the key stayed down */
        int i;
        for (i = QHead; i != QTail; i = (i + 1) & 31) if (Q[i].what == 5) return;
    }
    if (n == QHead) {                           /* full: the oldest one goes, as on the Mac. Dropping the
                                                 * new one left Defender of the Crown deaf: it only ever
                                                 * asks for mouse-downs and key-downs, and the mouse-ups
                                                 * and other events nobody took had filled the queue */
        static int said;
        if (!said++) Log("event queue full (first is a %d, new one a %d): the oldest is dropped\n", Q[QHead].what, what);
        QHead = (QHead + 1) & 31;
    }
    Q[QTail].what = what; Q[QTail].msg = msg; Q[QTail].when = RL(LM_Ticks);
    Q[QTail].where = RL(LM_Mouse);
    Q[QTail].mods = Mods | (ButtonDown ? 0 : 0x80);
    Q[QTail].el = 0;
    QTail = n;
}

/* PostEvent: the program's own event into the queue; 1 (evtNotEnb) when SysEvtMask leaves it out */
int InputPost(UWORD what, ULONG msg)
{
    if (what > 15 || !(RW(LM_SysEvtMask) & (1 << what))) return 1;
    Push(what, msg);
    return 0;
}

/* PPostEvent: as PostEvent, and the address of the event's queue element (an EvQEl) comes back, for the
 * program to change the event before it is read. Prince of Persia 2 posts an event and then writes all its
 * fields there; with nothing returned it wrote them over the exception vectors at address 7 */
int InputPPost(UWORD what, ULONG msg, ULONG *el)
{
    extern MacPtr MMNewPtr(ULONG size, int clear);
    static ULONG mem;
    static int next;
    int slot = QTail;
    *el = 0;
    if (what > 15 || !(RW(LM_SysEvtMask) & (1 << what))) return 1;
    Push(what, msg);
    if (slot == QTail) return 1;                /* queue full */
    if (!mem && !(mem = MMNewPtr(32 * 22, 1))) return 0;
    *el = mem + 22 * (next++ & 31);
    WL(*el, 0); WW(*el + 4, 5);                 /* qLink, qType evType */
    WW(*el + 6, Q[slot].what); WL(*el + 8, Q[slot].msg); WL(*el + 12, Q[slot].when);
    WL(*el + 16, Q[slot].where); WW(*el + 20, Q[slot].mods);
    Q[slot].el = *el;
    return 0;
}

static void SetKey(int code, int down)
{
    ULONG a = LM_KeyMap + (code >> 3);
    if (down) WB(a, RB(a) | (1 << (code & 7))); else WB(a, RB(a) & ~(1 << (code & 7)));
}

static ULONG MouseSet;          /* the place SetMouse last wrote: any other value was written by the program */
static void SetMouse(WORD x, WORD y)
{
    ULONG p = ((ULONG)(UWORD)y << 16) | (UWORD)x;
    WL(LM_Mouse, p); WL(LM_RawMouse, p); WL(LM_MTemp, p);
    MouseSet = p;
}

/* a program that moves the mouse itself (Settlers II puts it into each box it opens; Pirates! before a duel;
 * Marathon re-centres it every frame to read how far it moved) writes MTemp/RawMouse (or Mouse). The hidden
 * Amiga pointer is moved there too, so the next move of the real mouse carries on from that place, as on a
 * Mac, instead of jumping back. Moves Intuition reported before the jump still count, as steps from the new
 * place (Off); everything after the jump is absolute again. */
static struct MsgPort *InPort;
static struct IOStdReq *InReq;
static int InOpen, InBusy, Warps, WarpOn, NeedJump;
static WORD AmiX, AmiY, OffX, OffY;     /* the last Amiga position seen (Mac coordinates); the step to the jump */
static ULONG JumpS = 0xFFFFFFFF, JumpM; /* system time the jump was sent: earlier messages get Off */
static struct InputEvent JumpIE;        /* (the request is sent and not waited for: never block on */
static struct IEPointerPixel JumpPP;    /*  input.device here - this can run in the VBlank's poll) */
extern struct Device *TimerBase;
static void MouseWarp(void)
{
    ULONG raw = RL(LM_RawMouse), mt = RL(LM_MTemp), ms = RL(LM_Mouse), p;
    WORD x, y;
    if (raw != MouseSet || mt != MouseSet || ms != MouseSet) {
        p = raw != MouseSet ? raw : mt != MouseSet ? mt : ms;
        x = (WORD)p; y = (WORD)(p >> 16);
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > SCRW - 1) x = SCRW - 1;
        if (y > SCRH - 1) y = SCRH - 1;
        SetMouse(x, y);
        if (!Win) return;
        OffX = x - AmiX; OffY = y - AmiY;  /* from now every move is a step from here */
        WarpOn = 1; JumpS = 0xFFFFFFFF;
        NeedJump = 1;
        if (Warps++ < 5) Log("mouse: the program moved it to %d,%d\n", x, y);
    }
    if (!NeedJump || !Win || Verify) return;
    if (!InOpen) {
        InOpen = -1;
        if ((InPort = CreateMsgPort()) && (InReq = (struct IOStdReq *)CreateIORequest(InPort, sizeof(*InReq)))
            && !OpenDevice("input.device", 0, (struct IORequest *)InReq, 0)) InOpen = 1;
    }
    if (InOpen < 0) return;                 /* steps only: the Amiga pointer stays where it is */
    if (InBusy) {
        if (!CheckIO((struct IORequest *)InReq)) return;   /* the last jump is still on its way */
        WaitIO((struct IORequest *)InReq);
        InBusy = 0;
    }
    /* the Amiga pointer goes where the Mac mouse is now; moves stamped after this are absolute again */
    {
        struct timeval tv;
        x = (WORD)MouseSet; y = (WORD)(MouseSet >> 16);
        JumpPP.iepp_Screen = Win->WScreen;
        JumpPP.iepp_Position.X = Win->LeftEdge + WinOX + x;
        JumpPP.iepp_Position.Y = Win->TopEdge + WinOY + y - WinSkipY;
        memset(&JumpIE, 0, sizeof(JumpIE));
        JumpIE.ie_Class = IECLASS_NEWPOINTERPOS;
        JumpIE.ie_SubClass = IESUBCLASS_PIXEL;
        JumpIE.ie_EventAddress = (APTR)&JumpPP;
        InReq->io_Command = IND_WRITEEVENT;
        InReq->io_Data = (APTR)&JumpIE;
        InReq->io_Length = sizeof(JumpIE);
        GetSysTime(&tv);
        JumpS = tv.tv_secs; JumpM = tv.tv_micro;
        JumpIE.ie_TimeStamp = tv;
        SendIO((struct IORequest *)InReq);
        InBusy = 1; NeedJump = 0;
    }
}

/* SCRIPT="secs:item,..." - scripted input for tests (secs may have a fraction: 32.5). Items: esc, return, space, tab,
 * shot (screenshot shotNNN), key=<Amiga rawkey hex>, cmd=<rawkey hex> (with Command), skey=<hex> (with Shift), kdown=<hex> and
 * kup=<hex> (a key held from one to the other), click=X/Y, rclick=X/Y, sclick=X/Y (with Shift), down=X/Y, move=X/Y, up=X/Y, drag=X/Y/X2/Y2 (press, move after 2/3 s,
 * release after 1 s; screen coordinates), sweep=X/Y/X2/Y2 (button up, the mouse glides from X/Y to X2/Y2 in 2 s,\n * one step per tick, as a hand would move it). "+secs:item" counts from when a two-player connection opens
 * (ScriptRebase, called by ctb.c). */
#define SCR_REL 0x40000000UL
#define MAXSCR 200
static struct { ULONG at; UBYTE kind, rk; WORD x, y; } Scr[MAXSCR];
static int NScr, PScr;
enum { S_KEYDOWN, S_KEYUP, S_DOWN, S_UP, S_MOVE, S_CMDON, S_CMDOFF, S_TRACE, S_SWEEP, S_SHOT, S_SHIFTON, S_SHIFTOFF };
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
    static char buf[4000];
    if (*s == '@') {                            /* SCRIPT=@file: a command line holds only some 500 characters */
        BPTR fh = Open((STRPTR)s + 1, MODE_OLDFILE); LONG n = 0;
        if (fh) { n = Read(fh, buf, sizeof buf - 1); Close(fh); }
        else Log("script: cannot open %s\n", s + 1);
        buf[n > 0 ? n : 0] = 0; s = buf;
        while (n > 0) if (buf[--n] == '\n' || buf[n] == '\r') buf[n] = 0;
    }
    while (*s) {
        ULONG secs = 0, at, rel = 0;
        int rk = -1, x = 0, y = 0, rmb = 0;
        if (*s == '+') { rel = SCR_REL; s++; }
        char word[16];
        int n = 0;
        ULONG frac = 0, div = 1;
        while (*s >= '0' && *s <= '9') secs = secs * 10 + (*s++ - '0');
        if (*s == '.') for (s++; *s >= '0' && *s <= '9'; s++) if (div < 1000) { frac = frac * 10 + (*s - '0'); div *= 10; }
        if (*s == ':') s++;
        while (*s && *s != ',' && *s != '=' && n < 15) word[n++] = *s++;
        word[n] = 0;
        at = secs * 60 + frac * 60 / div + rel;
        if (!stricmp(word, "esc")) rk = 0x45;
        else if (!stricmp(word, "return")) rk = 0x44;
        else if (!stricmp(word, "space")) rk = 0x40;
        else if (!stricmp(word, "tab")) rk = 0x42;
        else if (!stricmp(word, "trace")) AddScr(at, S_TRACE, 0, 0, 0);
        else if (!stricmp(word, "shot")) AddScr(at, S_SHOT, 0, 0, 0);
        if (*s == '=') {
            s++;
            if (!stricmp(word, "kdown") || !stricmp(word, "kup")) {
                /* kdown=hex ... kup=hex: a key held as long as wanted (games that read GetKeys) */
                int v = 0;
                while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))
                    v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10), s++;
                AddScr(at, (word[1] | 32) == 'd' ? S_KEYDOWN : S_KEYUP, v, 0, 0);
            } else if (!stricmp(word, "key") || !stricmp(word, "cmd") || !stricmp(word, "skey")) {
                if (word[0] == 'c' || word[0] == 'C') { AddScr(at, S_CMDON, 0, 0, 0); AddScr(at + 7, S_CMDOFF, 0, 0, 0); }
                if (word[0] == 's' || word[0] == 'S') { AddScr(at, S_SHIFTON, 0, 0, 0); AddScr(at + 7, S_SHIFTOFF, 0, 0, 0); }
                rk = 0;
                while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))
                    rk = rk * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10), s++;
            } else {
                int x2 = 0, y2 = 0, drag = !stricmp(word, "drag") || !stricmp(word, "sweep");
                int kind = !stricmp(word, "down") ? S_DOWN : !stricmp(word, "up") ? S_UP : !stricmp(word, "move") ? S_MOVE : -1;
                rmb = !stricmp(word, "rclick") ? 1 : !stricmp(word, "sclick") ? 2 : 0;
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
/* a key held by the script repeats like a held real key: autoKey events after KeyThresh ($18E), then
 * every KeyRepThresh ($190) ticks (Dark Castle walks on autoKey events, one keyDown moved nothing) */
static int HeldRK = -1;
static ULONG HeldNext;
static void RunScript(void)
{
    if (HeldRK >= 0 && (LONG)(RL(LM_Ticks) - HeldNext) >= 0) {
        int mc = HeldRK < 0x68 ? MacCode[HeldRK] : 0xFF;
        UWORD rep = RW(0x190);
        if (mc != 0xFF) Push(5, ((ULONG)mc << 8) | (HeldRK < 0x60 ? (UBYTE)((Mods & shiftKey) ? Shifted[HeldRK] : Plain[HeldRK]) : 0));
        HeldNext = RL(LM_Ticks) + (rep ? rep : 4);
    }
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
                Push(k == S_KEYDOWN ? 3 : 4, ((ULONG)mc << 8) | (rk < 0x60 ? (UBYTE)((Mods & shiftKey) ? Shifted[rk] : Plain[rk]) : 0));
            }
            if (k == S_KEYDOWN) { UWORD th = RW(0x18E); HeldRK = rk; HeldNext = RL(LM_Ticks) + (th ? th : 24); }
            else if (rk == HeldRK) HeldRK = -1;
            Log("script: key $%02X %s\n", rk, k == S_KEYDOWN ? "down" : "up");
            break;
        case S_DOWN:
            SetMouse(Scr[PScr].x, Scr[PScr].y);
            Mods = rk == 1 ? cmdKey : rk == 2 ? shiftKey : 0;
            if (rk == 2) SetKey(0x38, 1);
            ButtonDown = 1; WB(LM_MBState, 0);
            Push(1, 0);
            Log("script: click at %d,%d\n", Scr[PScr].x, Scr[PScr].y);
            break;
        case S_CMDON: Mods = cmdKey; SetKey(0x37, 1); break;
        case S_TRACE: { extern void TraceStart(void); TraceStart(); } break;
        case S_SHOT: { extern void ScriptShot(void); ScriptShot(); } break;
        case S_CMDOFF: Mods = 0; SetKey(0x37, 0); break;
        case S_SHIFTON: Mods = shiftKey; SetKey(0x38, 1); break;
        case S_SHIFTOFF: Mods = 0; SetKey(0x38, 0); break;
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
            if (Mods & shiftKey) SetKey(0x38, 0);
            Mods = 0;
            break;
        }
        PScr++;
    }
}

static void VerifyDone(int cancel)
{
    if (!Verify) return;
    if (cancel) Verify->Code = MENUCANCEL;
    ReplyMsg((struct Message *)Verify);
    Verify = 0;
}
static void SetMouse(WORD x, WORD y);
/* MenuSelect in WINDOW mode. 0: no Intuition menus are waiting (the Mac menus as always). 1: the pick
 * (Mac menu ID << 16 | item, or 0) is in *pick */
int InputMenuSelect(ULONG *pick)
{
    struct IntuiMessage *m;
    int done = 0;
    if (!Verify) return 0;
    *pick = 0;
    AMenuSync();
    VerifyDone(0);                              /* Intuition shows the menus now */
    while (!done) {
        WaitPort(Win->UserPort);
        while ((m = (struct IntuiMessage *)GetMsg(Win->UserPort))) {
            ULONG cl = m->Class;
            UWORD code = m->Code;
            if (cl == IDCMP_MENUVERIFY && code == MENUHOT) m->Code = MENUCANCEL;
            ReplyMsg((struct Message *)m);
            if (cl == IDCMP_MENUPICK) { *pick = AMenuPick(code); done = 1; }
        }
    }
    ButtonDown = 0; WB(LM_MBState, 0x80);
    Push(2, 0);                                 /* the mouse-up that ends the program's click in its menu bar */
    return 1;
}
/* keys that came while the event queue was full wait here, in order, until the program has taken some
 * events. Only keys wait: mouse moves and buttons always go through, so a program that reads the mouse
 * with GetMouse/Button and leaves its events alone (Settlers II while building a road) keeps a live
 * pointer - holding back every message froze the pointer and the button once the queue was full */
static UWORD KeyWait[64][2];
static int KeyWaitN;
static int QueueRoom(void) { return ((QTail + 2) & 31) != QHead && ((QTail + 1) & 31) != QHead; }
/* RMB=OPTION (main.c): the right button is Option and the button, held as long as the right button is
 * (Settlers II scrolls the map with Option-drag); else it is Command-click, as before */
int RmbOption;
static UWORD ModsOf(UWORD q)
{
    UWORD md = 0;
    if (RmbOption && (q & IEQUALIFIER_RBUTTON)) md |= optionKey;
    if (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) md |= shiftKey;
    if (q & IEQUALIFIER_CAPSLOCK) md |= alphaLock;
    if (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) md |= optionKey;
    if (q & IEQUALIFIER_CONTROL) md |= controlKey;
    if (q & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND)) md |= cmdKey;
    return md;
}
static void KeyIn(UWORD code, UWORD q)
{
    int up = code & 0x80, rk = code & 0x7F, mc;
    if (rk >= 0x68) return;
    mc = MacCode[rk];
    if (mc == 0xFF) return;
    Mods = ModsOf(q);
    SetKey(mc, !up);
    if (rk < 0x60) {
        UBYTE ch = (Mods & shiftKey) ? Shifted[rk] : Plain[rk];
        ULONG msg = ((ULONG)mc << 8) | ch;
        if (!up) { Push(q & IEQUALIFIER_REPEAT ? 5 : 3, msg); LastKey = rk; }
        else Push(4, msg);
    }
}

void InputPoll(void)
{
    struct IntuiMessage *m;
    /* CrsrNew ($8CE): a program that moves the pointer itself writes the mouse variables, sets this and waits
     * until the Mac's cursor task has taken the new place (Pirates!, before a duel) */
    if (RB(0x8CE)) WB(0x8CE, 0);
    MouseWarp();
    RunScript();
    if (!Win) return;
    if (HaveMenus) {
        ULONG now = RL(LM_Ticks);
        if (Verify && now - VerifyAt > 60) {    /* the program did not call MenuSelect: no menus this time */
            VerifyDone(1);
            ButtonDown = 0; WB(LM_MBState, 0x80); Push(2, 0);
        }
        if (Verify) return;                     /* the mouse stays in the menu bar until then */
        if (now - MenuPollAt > 30) {
            extern int DisplayHideBar(int rows);
            int bar = SW(LM_MBarHeight);
            MenuPollAt = now; AMenuPoll();
            WinSkipY = DisplayHideBar(AMenuReady() && bar > 0 && bar <= 40 ? bar : 0);
        }
    }
    while (KeyWaitN && QueueRoom()) {
        KeyIn(KeyWait[0][0], KeyWait[0][1]);
        memmove(KeyWait[0], KeyWait[1], --KeyWaitN * sizeof(KeyWait[0]));
    }
    /* nothing waiting (the usual case; games ask thousands of times a second): skip GetMsg's Disable/Enable.
     * A message that arrives this instant is seen at the next call. */
    if (Win->UserPort->mp_MsgList.lh_Head->ln_Succ == 0) return;
    /* every message is taken; keys that do not fit in the queue wait in KeyWait (a burst of typed text
     * faster than the program reads keeps every key - it once lost all but the first 31 characters) */
    while ((m = (struct IntuiMessage *)GetMsg(Win->UserPort))) {
        ULONG cl = m->Class;
        UWORD code = m->Code, q = m->Qualifier;
        WORD x = m->MouseX - WinOX, y = m->MouseY - WinOY + WinSkipY;
        if (WarpOn) {                   /* reported before the pointer jumped: a step from the new place */
            WORD ax = x, ay = y;
            if (m->Seconds < JumpS || (m->Seconds == JumpS && m->Micros < JumpM)) { x += OffX; y += OffY; }
            else WarpOn = 0;                /* (JumpS is all ones until the jump is sent) */
            AmiX = ax; AmiY = ay;
        } else { AmiX = x; AmiY = y; }
        int inside = x >= 0 && y >= WinSkipY && x < SCRW && y < SCRH;
        if (cl == IDCMP_MENUVERIFY) {
            if (code == MENUHOT && HaveMenus && AMenuReady() && !Verify) {
                /* the user pressed the menu button: the message is kept (Intuition waits for it), and
                 * the Mac program gets a mouse-down in its menu bar - it will call MenuSelect */
                Verify = m; VerifyAt = RL(LM_Ticks);
                Mods = 0;
                SetMouse(8, 4);
                ButtonDown = 1; WB(LM_MBState, 0);
                Push(1, 0);
                return;
            }
            ReplyMsg((struct Message *)m);
            continue;
        }
        ReplyMsg((struct Message *)m);
        if (cl == IDCMP_MENUPICK) {
            /* a pick without MenuSelect: a Right-Amiga shortcut. The Mac program gets the Command-key
             * event its MenuKey understands */
            ULONG pk = AMenuPick(code);
            int c = pk ? AMenuKeyOf(pk) : 0;
            if (c) {
                if (c >= 'A' && c <= 'Z') c += 32;
                Mods = cmdKey; SetKey(0x37, 1);
                Push(3, (ULONG)c); Push(4, (ULONG)c);
                SetKey(0x37, 0); Mods = 0;
            }
            continue;
        }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > SCRW - 1) x = SCRW - 1;
        if (y > SCRH - 1) y = SCRH - 1;
        if (cl == IDCMP_CLOSEWINDOW) {
            /* the window's close gadget: Command-Q to the Mac program, which may ask about unsaved work */
            Mods = cmdKey; SetKey(0x37, 1);
            Push(3, (0x0CUL << 8) | 'q'); Push(4, (0x0CUL << 8) | 'q');
            SetKey(0x37, 0); Mods = 0;
            continue;
        }
        if (InWin && cl == IDCMP_MOUSEBUTTONS && (code == SELECTDOWN || code == MENUDOWN) && !inside) continue;
        SetMouse(x, y);
        if (cl == IDCMP_RAWKEY) {
            if (!(code & 0x80) && (code & 0x7F) == 0x10 && (q & IEQUALIFIER_CONTROL) && (q & IEQUALIFIER_LCOMMAND)) {
                Log("Ctrl-Amiga-Q: quitting\n");    /* emergency exit, whatever the game does */
                MacExit(0);
            }
            if (KeyWaitN || !QueueRoom()) {
                if (KeyWaitN < 64) { KeyWait[KeyWaitN][0] = code; KeyWait[KeyWaitN][1] = q; KeyWaitN++; }
            } else KeyIn(code, q);
            continue;
        }
        Mods = ModsOf(q);
        if (cl == IDCMP_MOUSEBUTTONS) {
            if (code == SELECTDOWN || code == MENUDOWN) {
                if (code == MENUDOWN) {
                    if (RmbOption) { Mods |= optionKey; SetKey(0x3A, 1); }   /* GetKeys sees Option held too */
                    else Mods |= cmdKey;
                }
                ButtonDown = 1;
                WB(LM_MBState, 0);
                Push(1, 0);                     /* mouseDown */
            } else if (code == SELECTUP || code == MENUUP) {
                if (code == MENUUP && RmbOption && !(q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT))) {
                    SetKey(0x3A, 0);
                    Mods &= ~optionKey;
                }
                ButtonDown = 0;
                WB(LM_MBState, 0x80);
                Push(2, 0);                     /* mouseUp */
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
        if (Q[i].el) {                          /* posted with PPostEvent: as the program left the element */
            ULONG q = Q[i].el;
            Q[i].what = RW(q + 6) & 15; Q[i].msg = RL(q + 8); Q[i].when = RL(q + 12);
            Q[i].where = RL(q + 16); Q[i].mods = RW(q + 20);
        }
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

/* WINDOW: the Workbench window display.c opened is the input window; ox, oy = where the Mac screen
 * starts inside it. InputClose closes it. */
int InputOpenWin(struct Window *w, int ox, int oy)
{
    Win = w; WinOX = ox; WinOY = oy; InWin = 1;
    HaveMenus = AMenuOpen(w);
    WB(LM_MBState, 0x80);
    SetMouse(320, 240);
    { void CursorInit(void); CursorInit(); }
    return 1;
}
int InputOpen(struct Screen *scr)
{
    Win = OpenWindowTags(0, WA_CustomScreen, (ULONG)scr, WA_Left, 0, WA_Top, 0,
                         WA_Width, scr->Width, WA_Height, scr->Height, WA_Backdrop, TRUE,
                         WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                         WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_RAWKEY, TAG_DONE);
    WB(LM_MBState, 0x80);
    SetMouse(320, 240);
    { void CursorInit(void); CursorInit(); }       /* the Amiga pointer blank from the start */    return Win != 0;
}

/* the Mac cursor is the Amiga pointer: HideCursor/ShowCursor keep the Mac's level count, and below
 * 0 the pointer is blanked (games that draw their own cursor hide the Mac's) */
static int CurLevel, CurBlank, CurForced;
static UWORD *BlankPtr;
/* Execintosh draws the Mac cursor itself (display.c); the Amiga pointer stays blank */
/* ObscureCursor: hidden until the mouse next moves (the level is not changed). Doom calls it every
 * frame; as a no-op, its 3D view showed the arrow (VRAM mode keeps a drawn cursor on the screen) */
static int CurObscured;
static ULONG ObsWhere;
void CursorObscure(void) { CurObscured = 1; ObsWhere = RL(LM_Mouse); }
int CursorVisible(void)
{
    if (CurForced) return 1;
    if (CurObscured) {
        if (RL(LM_Mouse) == ObsWhere) return 0;
        CurObscured = 0;
    }
    return CurLevel >= 0;
}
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
        VerifyDone(1);
        if (HaveMenus) AMenuClose();
        HaveMenus = 0;
        if (CurBlank) ClearPointer(Win);
        CurBlank = 0;
        struct Message *m;
        while ((m = GetMsg(Win->UserPort))) ReplyMsg(m);
        CloseWindow(Win);
    }
    Win = 0;
    if (InBusy) { AbortIO((struct IORequest *)InReq); WaitIO((struct IORequest *)InReq); InBusy = 0; }
    if (InOpen > 0) CloseDevice((struct IORequest *)InReq);
    if (InReq) DeleteIORequest((struct IORequest *)InReq);
    if (InPort) DeleteMsgPort(InPort);
    InOpen = 0; InReq = 0; InPort = 0;
    if (BlankPtr) { FreeMem(BlankPtr, 12); BlankPtr = 0; }
}

/* full screen with a smaller Mac screen (SIZE=): its corner on the Amiga screen */
void InputOrigin(int x, int y) { WinOX = x; WinOY = y; }
