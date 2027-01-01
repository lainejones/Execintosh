/* window.c - Execintosh: Window, Menu, Dialog and Control Manager, plus fonts/cursor/scrap
 * initialisation. Windows are colour ports on the one screen with Mac OS 8 style frames (see "window
 * frames"; a program's own WDEF is called), dialog frames are drawn apart. CalcVis gives windows real
 * visRgns. The system scroll bar (CDEF 1) is ours too.
 * Menus are real MenuInfo handles: the menu bar (when the program's MBarHeight is not 0), pull-downs,
 * MenuSelect, MenuKey and PopUpMenuSelect are drawn and tracked by Execintosh (the Mercutio MDEF is not
 * called). Dialogs come from DLOG/DITL with the standard controls drawn by Execintosh (system CDEF 0),
 * user items calling the program; DialogSelect, ModalDialog (with filter) and Alerts work as on the
 * Mac. The startup-options dialog (DLOG 137) is answered OK at once. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdio.h>
#include "mac.h"
#include "rgn.h"

#define MBAR 20
#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))
#define BOOLRES(a, v) WW(a, (v) ? 0x0100 : 0)

ULONG QDThePort(void);
void QDSetThePort(ULONG p);
void QDInitCPort(ULONG p);
ULONG QDNewRgn(void);
void QDRgnSet(ULONG h, WORD t, WORD l, WORD b, WORD r);

static ULONG WMgrPort;
static int DocShown;            /* the program has shown a window of its own (not a dialog): hidden windows draw nowhere */
static void RecalcVis(void);
static void CalcVisW(ULONG w);
static void VisSync(ULONG w);
static void Shown(ULONG w);
static void NoteShown(ULONG w);
static int InList(ULONG w);
static void DeskFill(void);
static void DeskArea(int L, int T, int R, int B, ULONG skip);
static int DSIdx(ULONG w);
#define MAXDLG 8
static struct { ULONG w; WORD l, t, r, b; UBYTE *save; WORD id, proc; UWORD content[3]; ULONG ctab; ULONG seq; } DS[MAXDLG];
static ULONG DlgSeq;              /* order the dialogs came up in (DlgHide) */
static void Frame1(int l, int t, int rr, int b, int c);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
static void DrawFrame(ULONG w);
static void EraseContentColour(ULONG w, WORD gt, WORD gl, WORD gb, WORD gr);
static void UpdAll(ULONG w);
static int HasContentColour(ULONG w);
static void WinColorRes(ULONG w, WORD id);
static void HiliteFront(void);
static void CalcRgns(ULONG w);
static void SetWProc(ULONG w, WORD proc);
static void DrawGrowBox(ULONG w);
static void ForgetWProc(ULONG w);
static LONG CallWDEF(ULONG w, int msg, LONG param);
static void WinShape(ULONG f, RgnB *out);
static void FramesRecolour(void);
static int WinPart(ULONG w, WORD v, WORD h);
static void Raised(ULONG w);
static ULONG T_MoveWindow(Regs *r, ULONG sp);
static ULONG ActivatePending;
static void PortGlobal(ULONG w, WORD *t, WORD *l, WORD *b, WORD *rr);
void QDSetPort(ULONG p);
void QDEraseRect(WORD t, WORD l, WORD b, WORD r);
static void FrameInsets(ULONG w, int *t, int *l, int *b, int *r);
static int FrameKind(ULONG w);
enum { FR_NONE, FR_DOC, FR_PLAIN, FR_ALT, FR_DBOX, FR_MOVABLE, FR_WDEF };
static int FrameGrow(ULONG w);
static int FrameZoom(ULONG w);
static int Zoomed(ULONG w);
void ScreenDirty(int l, int t, int r, int b);
#define Screen (*ScreenP())             /* (with DEPTH=: what the program drew is fetched first) */
/* a dialog: dialogKind, or made by the Dialog Manager (some programs change windowKind, e.g. to 1001) */
#define DLGWIN(w) (SW((w) + W_KIND) == 2 || DSIdx(w) >= 0)
static void DlgShow(ULONG d);
static void DlgHide(ULONG d, int forget);
static void RecalcVis(void);
static int DlgAnswered;

/* ---- Window Manager ---- */

#define W_KIND 108
#define W_VIS 110
#define W_HILITE 111
#define W_GOAWAY 112
#define W_STRUC 114
#define W_CONT 118
#define W_UPD 122
#define W_TITLE 134
#define W_CTLS 140
#define W_NEXT 144
#define W_REFCON 152

static ULONG T_SetPortQuiet(ULONG p) { ULONG o = QDThePort(); (void)o; return 0; }

static ULONG T_InitWindows(Regs *r, ULONG sp)
{
    ULONG gray;
    WMgrPort = MMNewPtr(108, 1);
    QDInitCPort(WMgrPort);
    gray = QDNewRgn();
    QDRgnSet(gray, MBAR, 0, SCRH, SCRW);
    WL(LM_GrayRgn, gray);
    WL(LM_WindowList, 0);
    return sp + 0;
}
/* GetWMgrPort: an old-style GrafPort, as on the Mac (GetCWMgrPort has the colour one). Microsoft Excel
 * 4.0 takes portBits.bounds from it to place its windows; in the colour port those bytes are the
 * grafVars handle, and its worksheet window got a bounds rectangle made of half a handle */
static ULONG T_GetWMgrPort(Regs *r, ULONG sp)
{
    extern void QDOpenOldPort(ULONG p);
    static ULONG old;
    if (!old && (old = MMNewPtr(108, 1))) QDOpenOldPort(old);
    WL(RL(sp), old ? old : WMgrPort);
    return sp + 4;
}
static ULONG T_GetCWMgrPort(Regs *r, ULONG sp) { WL(RL(sp), WMgrPort); return sp + 4; }

static void PString(ULONG dst, const UBYTE *s) { memcpy((void *)dst, s, s[0] + 1); }

/* Window records Execintosh allocated are not freed the moment the window is disposed: the last few stay
 * as they were left, and new windows get fresh memory. ClarisWorks 5.0 keeps the address of its current
 * document window after closing it (the refCon cleared first) and goes on asking that record for its kind
 * and refCon. With the block given to something else, File > Open after closing the only document read
 * rubbish there and stopped with a bus error; with the block given to the next window, the program took
 * the new document for the one already active and left the menu bar without the document's menus. */
#define OWNW 48
#define DEADW 8
static ULONG OwnW[OWNW], DeadW[DEADW];
static ULONG WinAlloc(ULONG size)
{
    int i;
    ULONG w = MMNewPtr(size, 1);
    if (w) for (i = 0; i < OWNW; i++) if (!OwnW[i]) { OwnW[i] = w; break; }
    return w;
}
static void WinFree(ULONG w)
{
    int i, j;
    for (i = 0; i < OWNW && OwnW[i] != w; i++) ;
    if (i == OWNW) { MMDisposePtr(w); return; }         /* the program's own storage (or the table was full) */
    OwnW[i] = 0;
    if (DeadW[DEADW - 1]) MMDisposePtr(DeadW[DEADW - 1]);
    for (j = DEADW - 1; j > 0; j--) DeadW[j] = DeadW[j - 1];
    DeadW[0] = w;
}
/* the bitmap a window draws into: a colour window's PixMap, or the BitMap (portBits) of a plain GrafPort.
 * Both start with baseAddr, rowBytes and bounds, which is all the Window Manager uses */
ULONG WinMap(ULONG w)
{
    if (!w) return 0;
    if ((RW(w + 6) & 0xC000) == 0xC000) return RL(w + 2) ? RL(RL(w + 2)) : 0;
    return w + 2;
}
/* PlainWindows (main.c): NewWindow and GetNewWindow make old GrafPorts, as on a real Mac, for programs
 * that read portBits from their windows. HyperCard 1.x takes its window's place on the screen from
 * portBits.bounds; in a colour port that is the grafVars handle, so it saw no screen deeper than 1 bit and
 * wrote its 1-bit cards straight into the 8-bit screen */
int PlainWindows;
void QDInitOldPort(ULONG p);
static ULONG MakeWindow(ULONG storage, ULONG bounds, const UBYTE *title, int vis, WORD proc, ULONG behind,
                        int goaway, ULONG refcon, ULONG size)
{
    ULONG w = storage ? storage : WinAlloc(size), pm, th;
    WORD t = SW(bounds), l = SW(bounds + 2), b = SW(bounds + 4), rr = SW(bounds + 6);
    ULONG save = QDThePort();
    if (!w) return 0;
    if (storage) memset((void *)w, 0, size);
    {
        extern void CurTrapInfo(UWORD *trap, ULONG *pc);
        UWORD tr; ULONG pc;
        CurTrapInfo(&tr, &pc);
        if (PlainWindows && (tr & 0xF3FF) != 0xA245 && (tr & 0xF3FF) != 0xA246) QDInitOldPort(w);   /* not NewCWindow/GetNewCWindow */
        else QDInitCPort(w);
    }
    pm = WinMap(w);
    WW(pm + 6, -t); WW(pm + 8, -l); WW(pm + 10, SCRH - t); WW(pm + 12, SCRW - l);
    WW(w + 16, 0); WW(w + 18, 0); WW(w + 20, b - t); WW(w + 22, rr - l);
    QDRgnSet(RL(w + 24), 0, 0, b - t, rr - l);
    WW(w + W_KIND, 8);                         /* userKind */
    WB(w + W_VIS, vis ? 0xFF : 0);
    WB(w + W_GOAWAY, goaway ? 0xFF : 0);
    WL(w + W_STRUC, QDNewRgn()); QDRgnSet(RL(w + W_STRUC), t, l, b, rr);
    WL(w + W_CONT, QDNewRgn()); QDRgnSet(RL(w + W_CONT), t, l, b, rr);
    WL(w + W_UPD, QDNewRgn());
    th = MMNewHandle(title ? title[0] + 1 : 1, 1);
    if (th && title) PString(RL(th), title);
    WL(w + W_TITLE, th);
    WL(w + W_REFCON, refcon);
    if ((proc & 0xFFF0) == 0 && (proc & 8)) {   /* zoomDocProc/zoomNoGrow: dataHandle = WStateData (userState,
                                                 * stdState). SimCity 2000 writes both through it at once -
                                                 * with a NIL handle that wrote through address 0: a reboot */
        ULONG dh = MMNewHandle(16, 1), p;
        if (dh && (p = RL(dh))) {
            WW(p, t); WW(p + 2, l); WW(p + 4, b); WW(p + 6, rr);
            WW(p + 8, MBAR + 20); WW(p + 10, 3); WW(p + 12, SCRH - 3); WW(p + 14, SCRW - 3);
        }
        WL(w + 130, dh);                        /* dataHandle */
    }
    SetWProc(w, proc);
    if (RL(w + 126)) CallWDEF(w, 3, 0);                     /* wNew */
    CalcRgns(w);
    /* front (behind = -1) or after a window */
    if (behind == 0xFFFFFFFF || !RL(LM_WindowList)) {
        WL(w + W_NEXT, RL(LM_WindowList));
        WL(LM_WindowList, w);
    } else if (behind == 0) {
        ULONG p = RL(LM_WindowList);
        while (RL(p + W_NEXT)) p = RL(p + W_NEXT);
        WL(p + W_NEXT, w);
    } else {
        WL(w + W_NEXT, RL(behind + W_NEXT));
        WL(behind + W_NEXT, w);
    }
    if (vis) {
        Shown(w); if (!DLGWIN(w) && w == RL(LM_WindowList)) HiliteFront();
        /* a plain box (dBoxProc) made visible: its content is erased like a window shown later (Word 5.1's
         * Print Preview window kept the document's rulers where it draws nothing itself). Only that kind:
         * erasing every new window changed SimCity 2000's title screen */
        if (FrameKind(w) == FR_DBOX) EraseContentColour(w, -32767, -32767, 32767, 32767);
    }
    else CalcVisW(w);       /* made hidden: once the program has shown a window, it draws nowhere (an empty
                             * visRgn, as the Mac gives it). Colonization copies an empty map buffer into
                             * its area-map window before showing it: the start menu stood on white. */
    (void)save;
    Log("NewWindow (%d,%d)-(%d,%d) proc %d %s -> $%08lX\n", l, t, rr, b, proc, vis ? "visible" : "hidden", w);
    return w;
}

/* NewWindow and GetNewWindow leave the current port as it was, as on the Mac (the real Mac's trace:
 * Dark Castle's GetPort after making its 1x1 placeholder window still gives the game window; with the
 * new window current, its blitters drew the playfield at the top left of the screen) */
static ULONG T_NewWindow(Regs *r, ULONG sp)
{
    ULONG save = QDThePort();
    WL(sp + 26, MakeWindow(RL(sp + 22), RL(sp + 18), (UBYTE *)RL(sp + 14), RB(sp + 12), SW(sp + 10),
                           RL(sp + 6), RB(sp + 4), RL(sp), 156));
    if (save) QDSetThePort(save);
    return sp + 26;
}
static ULONG T_GetNewWindow(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x57494E44, SW(sp + 8), 0), d, w = 0, save = QDThePort();    /* 'WIND' */
    if (h && (d = RL(h)))
        w = MakeWindow(RL(sp + 4), d, (UBYTE *)(d + 18), RB(d + 10), SW(d + 8), RL(sp), RB(d + 12), RL(d + 14), 156);
    else Log("GetNewWindow(%d): no WIND\n", SW(sp + 8));
    if (w) WinColorRes(w, SW(sp + 8));                  /* its 'wctb', if there is one */
    if (w) {                                            /* GetNewCWindow: and its 'pltt' */
        extern void CurTrapInfo(UWORD *trap, ULONG *pc); extern void PalForWindowRes(ULONG, WORD);
        UWORD tr; ULONG pc;
        CurTrapInfo(&tr, &pc);
        if ((tr & 0xF3FF) == 0xA246) PalForWindowRes(w, SW(sp + 8));
    }
    if (save) QDSetThePort(save);
    WL(sp + 10, w);
    return sp + 10;
}
static ULONG T_FrontWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(LM_WindowList);
    while (w && !RB(w + W_VIS)) w = RL(w + W_NEXT);
    WL(sp, w);
    return sp;
}
static ULONG T_FindWindow(Regs *r, ULONG sp)
{
    WORD v = SW(sp + 4), h = SW(sp + 6);
    ULONG w = RL(LM_WindowList);
    WL(RL(sp), 0);
    if (v >= 0 && v < SW(LM_MBarHeight)) { WW(sp + 8, 1); return sp + 8; }  /* inMenuBar (0 when the game hid it) */
    for (; w; w = RL(w + W_NEXT)) {
        int part;
        if (!RB(w + W_VIS)) continue;
        if ((part = WinPart(w, v, h))) {
            WL(RL(sp), w);
            WW(sp + 8, part);
            return sp + 8;
        }
    }
    WW(sp + 8, 0);                                                  /* inDesk */
    return sp + 8;
}
/* TrackGoAway(window, pt): TRUE if the button goes up inside the close box */
int InputButton(void);
void DisplayRefresh(int force);
static ULONG T_TrackGoAway(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 4);
    while (InputButton()) { DisplayRefresh(1); Delay(1); }
    { ULONG m = RL(LM_Mouse); WW(sp + 8, WinPart(w, (WORD)(m >> 16), (WORD)m) == 6 ? 0x0100 : 0); }
    return sp + 8;
}
static void XorBox(int l, int t, int rr, int b);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
/* the drag loop of DragGrayRgn and DragWindow: a grey outline of box (t, l, b, r, global) follows
 * the mouse while the button is down. The mouse is pinned to lim; outside slop the outline goes
 * away. axis 1 = horizontal only, 2 = vertical only. proc (if any) is called each round.
 * Returns the offset moved (v in the high word, h in the low) or $80008000 when let go outside
 * slop. */
static ULONG DragOutline(const WORD *box, WORD v0, WORD h0, const WORD *lim, const WORD *slop, int axis, ULONG proc)
{
    WORD dv = 0, dh = 0, sv = 0, sh = 0;
    int shown = 0, out = 0;
    for (;;) {
        ULONG m = RL(LM_Mouse);
        WORD v = m >> 16, h = m, pv = v, ph = h;
        int down = InputButton();
        out = slop && (v < slop[0] || v >= slop[2] || h < slop[1] || h >= slop[3]);
        if (lim) {
            if (pv < lim[0]) pv = lim[0];
            if (pv >= lim[2]) pv = lim[2] - 1;
            if (ph < lim[1]) ph = lim[1];
            if (ph >= lim[3]) ph = lim[3] - 1;
        }
        dv = axis == 1 ? 0 : pv - v0;
        dh = axis == 2 ? 0 : ph - h0;
        if (shown && (out || !down || dv != sv || dh != sh)) {
            XorBox(box[1] + sh, box[0] + sv, box[3] + sh, box[2] + sv);
            shown = 0;
        }
        if (!down) break;
        if (!shown && !out) {
            XorBox(box[1] + dh, box[0] + dv, box[3] + dh, box[2] + dv);
            sv = dv; sh = dh; shown = 1;
        }
        if (proc) Call68kStack(proc, 0, 0);
        DisplayRefresh(1); Delay(1);
    }
    DisplayRefresh(1);
    if (out) return 0x80008000;
    return ((ULONG)(UWORD)dv << 16) | (UWORD)dh;
}
/* DragGrayRgn(theRgn, startPt, limitRect, slopRect, axis, actionProc): long */
static ULONG T_DragGrayRgn(Regs *r, ULONG sp)
{
    ULONG rg = RL(sp + 18), lr = RL(sp + 10), sr = RL(sp + 6), res;
    WORD box[4], lim[4], slop[4];
    (void)r;
    if (!rg || !RL(rg)) { WL(sp + 22, 0x80008000); return sp + 22; }
    memcpy(box, (const void *)(RL(rg) + 2), 8);
    if (lr) memcpy(lim, (const void *)lr, 8);
    if (sr) memcpy(slop, (const void *)sr, 8);
    res = DragOutline(box, SW(sp + 14), SW(sp + 16), lr ? lim : 0, sr ? slop : 0, SW(sp + 4), RL(sp));
    WL(sp + 22, res);
    Log("DragGrayRgn (%d,%d)-(%d,%d) -> $%08lX\n", box[1], box[0], box[3], box[2], res);
    return sp + 22;
}
/* DragWindow(window, startPt, boundsRect): drags the window's outline; it moves when the button goes up */
static ULONG T_DragWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 8), b = RL(sp), res;
    WORD v0 = SW(sp + 4), h0 = SW(sp + 6), lim[4], box[4];
    WORD a, bb, c, d;
    int ft, fl, fb, fr;
    PortGlobal(w, &a, &bb, &c, &d);
    FrameInsets(w, &ft, &fl, &fb, &fr);
    box[0] = a - ft; box[1] = bb - fl; box[2] = c + fb; box[3] = d + fr;
    if (b) memcpy(lim, (const void *)b, 8);
    res = DragOutline(box, v0, h0, b ? lim : 0, b ? lim : 0, 0, 0);
    Raised(w);
    if (!DLGWIN(w)) { ActivatePending = w; HiliteFront(); }
    if (res == 0x80008000 || !res) return sp + 12;
    {   /* MoveWindow(w, h, v, front) through its trap code */
        UWORD args[5];
        args[0] = 0x0100; args[1] = a + (WORD)(res >> 16); args[2] = bb + (WORD)res; args[3] = w >> 16; args[4] = w;
        T_MoveWindow(r, (ULONG)args);
    }
    Log("DragWindow $%08lX by %d,%d\n", w, (WORD)res, (WORD)(res >> 16));
    return sp + 12;
}
static ULONG T_DrawGrowIcon(Regs *r, ULONG sp) { DrawGrowBox(RL(sp)); return sp + 4; }

/* ---- GrowWindow, TrackBox, ZoomWindow ---- */
static ULONG T_SizeWindow(Regs *r, ULONG sp);
/* the window's content rect in global coordinates: t, l, b, r */
static void ContentG(ULONG w, WORD *g)
{
    WORD a, b, c, d;
    PortGlobal(w, &a, &b, &c, &d);
    g[0] = a; g[1] = b; g[2] = c; g[3] = d;
}
/* WStateData (dataHandle of a zoom window): userState at 0, stdState at 8, global content rects */
static ULONG WState(ULONG w) { ULONG dh = RL(w + 130); return dh && RL(dh) ? RL(dh) : 0; }
static int Zoomed(ULONG w)
{
    ULONG ws = WState(w);
    WORD g[4], s[4];
    if (!ws) return 0;
    ContentG(w, g);
    memcpy(s, (const void *)(ws + 8), 8);
    return g[0] == s[0] && g[1] == s[1] && g[2] == s[2] && g[3] == s[3];
}
/* move and size the window so that its content is the global rect g (MoveWindow + SizeWindow) */
static void SetContentG(Regs *r, ULONG w, const WORD *g)
{
    UWORD args[5];
    args[0] = 0; args[1] = g[0]; args[2] = g[1]; args[3] = w >> 16; args[4] = w;
    T_MoveWindow(r, (ULONG)args);
    args[0] = 0x0100; args[1] = g[2] - g[0]; args[2] = g[3] - g[1]; args[3] = w >> 16; args[4] = w;
    T_SizeWindow(r, (ULONG)args);
}
/* a 1-pixel grey outline XORed onto the screen (drawn twice = gone), as the Mac's drag outlines */
static void XorBox(int l, int t, int rr, int b)
{
    int x, y;
    if (!Screen) return;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (rr > SCRW) rr = SCRW;
    if (b > SCRH) b = SCRH;
    if (rr - l < 2 || b - t < 2) return;
    for (x = l; x < rr; x++) {
        if (!((x + t) & 1)) Screen[t * SCRW + x] ^= 0xFF;
        if (!((x + b - 1) & 1)) Screen[(b - 1) * SCRW + x] ^= 0xFF;
    }
    for (y = t + 1; y < b - 1; y++) {
        if (!((l + y) & 1)) Screen[y * SCRW + l] ^= 0xFF;
        if (!((rr - 1 + y) & 1)) Screen[y * SCRW + rr - 1] ^= 0xFF;
    }
    ScreenDirty(l, t, rr, b);
}
/* the outline GrowWindow drags: the frame, plus the title bar and scroll bar lines of a document window */
static void GrowOutline(ULONG w, const WORD *g)
{
    int t, l, b, rr;
    FrameInsets(w, &t, &l, &b, &rr);
    XorBox(g[1] - l, g[0] - t, g[3] + rr, g[2] + b);
    if (FrameKind(w) == FR_DOC) {
        XorBox(g[1] - l, g[0] - 1, g[3] + rr, g[0]);                 /* below the title bar */
        if (FrameGrow(w)) {
            XorBox(g[3] - 16, g[0], g[3] - 15, g[2]);                /* the scroll bar lines */
            XorBox(g[1], g[2] - 16, g[3], g[2] - 15);
        }
    }
}
/* GrowWindow(window, startPt, sizeRect): long - follows the mouse with an outline; returns the new
 * size (height in the high word, width in the low) or 0 if it did not change. sizeRect holds the
 * minimum height/width (top/left) and the maximum (bottom/right). */
static ULONG T_GrowWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 8), sz = RL(sp), m;
    WORD v0 = SW(sp + 4), h0 = SW(sp + 6), g0[4], g[4], lim[4] = { 64, 64, 32767, 32767 };
    int wd = 0, ht = 0;
    if (sz) memcpy(lim, (const void *)sz, 8);
    ContentG(w, g0);
    memcpy(g, g0, sizeof g);
    GrowOutline(w, g);
    while (InputButton()) {
        WORD v, h;
        m = RL(LM_Mouse); v = m >> 16; h = m;
        ht = g0[2] - g0[0] + v - v0; wd = g0[3] - g0[1] + h - h0;
        if (ht < lim[0]) ht = lim[0];
        if (ht > lim[2]) ht = lim[2];
        if (wd < lim[1]) wd = lim[1];
        if (wd > lim[3]) wd = lim[3];
        if (g[0] + ht != g[2] || g[1] + wd != g[3]) {
            GrowOutline(w, g);
            g[2] = g[0] + ht; g[3] = g[1] + wd;
            GrowOutline(w, g);
        }
        DisplayRefresh(1); Delay(1);
    }
    GrowOutline(w, g);
    DisplayRefresh(1);
    ht = g[2] - g[0]; wd = g[3] - g[1];
    if (ht == g0[2] - g0[0] && wd == g0[3] - g0[1]) WL(sp + 12, 0);
    else WL(sp + 12, ((ULONG)ht << 16) | (UWORD)wd);
    Log("GrowWindow $%08lX -> %dx%d\n", w, wd, ht);
    return sp + 12;
}
/* TrackBox(window, pt, partCode): TRUE if the button goes up still in that box (the zoom box) */
static ULONG T_TrackBox(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 6), m;
    WORD part = SW(sp);
    while (InputButton()) { DisplayRefresh(1); Delay(1); }
    m = RL(LM_Mouse);
    WW(sp + 10, WinPart(w, (WORD)(m >> 16), (WORD)m) == part ? 0x0100 : 0);
    return sp + 10;
}
/* ZoomWindow(window, partCode, front): inZoomOut (8) saves the current place as userState and goes to
 * stdState; inZoomIn (7) goes back to userState. Everything is redrawn by update events. */
static ULONG T_ZoomWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 4), ws = WState(w);
    WORD part = SW(sp + 2), g[4];
    if (ws) {
        if (part == 8) { ContentG(w, g); memcpy((void *)ws, g, 8); memcpy(g, (const void *)(ws + 8), 8); }
        else memcpy(g, (const void *)ws, 8);
        if (g[2] > g[0] && g[3] > g[1]) SetContentG(r, w, g);
        Log("ZoomWindow $%08lX %s to (%d,%d)-(%d,%d)\n", w, part == 8 ? "out" : "in", g[1], g[0], g[3], g[2]);
    }
    if (RB(sp)) { Raised(w); ActivatePending = w; HiliteFront(); }
    return sp + 8;
}
static ULONG ActivatePending;
static void Shown(ULONG w)
{
    int was;
    if (!w) return;
    was = RB(w + W_VIS);                        /* MakeWindow sets it before calling: a window made visible */
    if (!DLGWIN(w)) { DocShown = 1; NoteShown(w); }
    else if (!RL(0x0A68)) {
        /* a dialog coming up in front: the active document gets a deactivate event first (CurDeactive),
         * as on the Mac and as Alert does - the window found the way Alert finds it */
        ULONG f, act = 0, fr = RL(LM_WindowList);
        while (fr && fr != w && !RB(fr + W_VIS)) fr = RL(fr + W_NEXT);
        if (fr == w)
            for (f = RL(LM_WindowList); f; f = RL(f + W_NEXT))
                if (f != w && RB(f + W_VIS) && RB(f + W_HILITE) && !DLGWIN(f) && SW(f + W_KIND) != 64) { act = f; break; }
        if (act) WL(0x0A68, act);
    }
    WB(w + W_VIS, 0xFF);
    CalcRgns(w);                                /* (a dialog is known as one only by now: no frame of ours) */
    { static int desk; if (!desk) { desk = 1; DeskFill(); } }   /* the desktop around the program's first window */
    UpdAll(w);   /* all of it needs drawing */
    if (w == RL(LM_WindowList) || !ActivatePending) ActivatePending = w;
    if (DLGWIN(w)) DlgShow(w);
    else if (DocShown && !was) {
        /* ShowWindow of a hidden window: its content erased to its background (white) before the
         * update event; SimCity 2000's newspaper draws black text on it and stayed black without.
         * (Not a window made visible: SimCity's city window stays black, as seen on a real Mac.) */
        extern void QDSetThePort(ULONG p); extern void QDEraseRect(WORD t, WORD l, WORD b, WORD r);
        ULONG save = QDThePort();
        RecalcVis();
        QDSetThePort(w);
        QDEraseRect(SW(w + 16), SW(w + 18), SW(w + 20), SW(w + 22));
        QDSetThePort(save);
    }
    /* the visRgns also for a window made visible by NewWindow (was set): MakeWindow gave it its whole
     * port rectangle, menu bar included. Lemmings' 640x480 window at (0,0) painted the bar black */
    if (!DLGWIN(w)) { RecalcVis(); DrawFrame(w); DrawGrowBox(w); if (!was) EraseContentColour(w, -32767, -32767, 32767, 32767); }
}
/* a window (not a dialog: those restore what was under them) went away: its area is erased to the
 * desktop and the windows behind it get update events, as PaintBehind does on the Mac. Before this,
 * a closed window stayed on the screen behind the next one (SimCity 2000's registration box). */
static void PaintWin(ULONG start, ULONG rgn, int one);
static void Uncover(ULONG w)
{
    RecalcVis();
    if (!DocShown || DLGWIN(w) || !RL(w + W_STRUC)) return;
    {   /* the frame and the port rectangle both: Shown erases the whole port, which a WDEF's shaped
         * structure region may not hold (Railroad Tycoon's torn message window left a white strip) */
        ULONG s = RL(RL(w + W_STRUC)), u = QDNewRgn();
        WORD t, l, b, rr;
        PortGlobal(w, &t, &l, &b, &rr);
        if (SW(s + 6) > SW(s + 2) && SW(s + 8) > SW(s + 4)) {
            if (SW(s + 2) < t) t = SW(s + 2);
            if (SW(s + 4) < l) l = SW(s + 4);
            if (SW(s + 6) > b) b = SW(s + 6);
            if (SW(s + 8) > rr) rr = SW(s + 8);
        }
        if (!u) { PaintWin(0, RL(w + W_STRUC), 0); return; }
        QDRgnSet(u, t, l, b, rr);
        PaintWin(0, u, 0);
        MMDisposeHandle(u);
    }
}
/* ShowWindow highlights only a window that is the front one now (the Mac's rule; see HideWindow) */
static ULONG T_ShowWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp), f;
    Shown(w);
    for (f = RL(LM_WindowList); f && !RB(f + W_VIS); f = RL(f + W_NEXT)) ;
    if (f == w) HiliteFront();
    return sp + 4;
}

/* events the Window Manager makes: activate for a newly shown front window, update for a window
 * with a non-empty update region. Returns 1 and fills the EventRecord if there is one. */
static ULONG FrontVisW(void);
int WinNextEvent(ULONG e, UWORD mask)
{
    ULONG w;
    UWORD InputMods(void);
    /* (every event says where the mouse is. With 0,0 Lode Runner 1.1.4 took the mouse to be at its hidden
     * menu bar at each update event, showed it, and so made the next update: its window flashed white) */
    /* CurDeactive ($A68) and CurActivate ($A64): the Mac's Event Manager makes deactivate and activate
     * events from them, deactivate first. Programs with their own window layering set them (Photoshop
     * 4.0's SelectWindow: without them its document stayed inactive after a filter's dialog) */
    if (mask & (1 << 8)) {
        int k;
        for (k = 0; k < 2; k++) {
            ULONG lm = k ? 0x0A64 : 0x0A68, v = RL(lm), f;
            if (!v) continue;
            WL(lm, 0);
            if (v & 0x80000000) continue;
            for (f = RL(LM_WindowList); f && f != v; f = RL(f + W_NEXT)) ;   /* (still a window) */
            if (!f) continue;
            if (k && ActivatePending == v) ActivatePending = 0;
            WW(e, 8); WL(e + 2, v); WL(e + 6, RL(LM_Ticks)); WL(e + 10, RL(LM_Mouse)); WW(e + 14, InputMods() | (k ? 1 : 0));   /* activeFlag */
            return 1;
        }
    }
    if (ActivatePending && (mask & (1 << 8))) {
        w = ActivatePending;
        ActivatePending = 0;
        WW(e, 8); WL(e + 2, w); WL(e + 6, RL(LM_Ticks)); WL(e + 10, RL(LM_Mouse)); WW(e + 14, InputMods() | 1);     /* activeFlag */
        return 1;
    }
    FramesRecolour();
    if (mask & (1 << 6))
        for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT)) {
            ULONG u = RL(w + W_UPD);
            VisSync(w);
            if (RB(w + W_VIS) && u && RL(u) && SW(RL(u) + 6) > SW(RL(u) + 2) && SW(RL(u) + 8) > SW(RL(u) + 4)) {
                WW(e, 6); WL(e + 2, w); WL(e + 6, RL(LM_Ticks)); WL(e + 10, RL(LM_Mouse)); WW(e + 14, InputMods());
                return 1;
            }
        }
    return 0;
}
static void Hidden(ULONG w)
{
    int was = RB(w + W_VIS);
    WB(w + W_VIS, 0);
    if (DLGWIN(w)) { DlgHide(w, 0); RecalcVis(); }
    else if (was) Uncover(w);
    else if (DocShown) CalcVisW(w);
}
/* HideWindow changes the highlighting only when the window hidden was the front one, as on the Mac:
 * the next window is highlighted and gets an activate event. Photoshop 4.0 hides its Progress window
 * after a filter; the activate goes to a palette, and its GetNextEvent patch hands it on to the
 * document (see WaitNextEvent). Before, no activate came and the document stayed grey */
static ULONG FrontVisW(void) { ULONG w = RL(LM_WindowList); while (w && !RB(w + W_VIS)) w = RL(w + W_NEXT); return w; }
static ULONG T_HideWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    /* the front window, or a highlighted one: Photoshop 4 keeps its palettes ahead of the documents in
     * the window list, and hides the active document when it closes it (then the other one stayed grey) */
    int front = w && RB(w + W_VIS) && (w == FrontVisW() || RB(w + W_HILITE));
    Hidden(w);
    if (front) { ULONG f = FrontVisW(); if (f) ActivatePending = f; HiliteFront(); }
    return sp + 4;
}
/* ShowHide(w, show): like the Mac, nothing for a window already shown or hidden, and no activate event
 * for one it shows. ClarisImpact calls ShowHide(palette, true) on every activate event; each one made
 * another activate, and mouse clicks never came through */
static ULONG T_ShowHide(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 2);
    if (!w || !RB(sp) == !RB(w + W_VIS)) return sp + 6;
    if (RB(sp)) { ULONG ap = ActivatePending; Shown(w); ActivatePending = ap; }
    else Hidden(w);
    return sp + 6;
}
static void ToFront(ULONG w)
{
    ULONG p = RL(LM_WindowList);
    if (p == w || !w) return;
    while (p && RL(p + W_NEXT) != w) p = RL(p + W_NEXT);
    if (!p) return;
    WL(p + W_NEXT, RL(w + W_NEXT));
    WL(w + W_NEXT, RL(LM_WindowList));
    WL(LM_WindowList, w);
}
/* brought to the front: what windows in front of it hid is drawn (frame now, content by an update event) */
static void Raised(ULONG w)
{
    ULONG f;
    int hid = 0;
    for (f = RL(LM_WindowList); f && f != w; f = RL(f + W_NEXT)) if (RB(f + W_VIS)) hid = 1;
    ToFront(w);
    if (!hid || !RB(w + W_VIS) || !w) return;
    RecalcVis();
    if (DLGWIN(w)) return;
    UpdAll(w);
    DrawFrame(w); DrawGrowBox(w);
}
static ULONG T_SelectWindow(Regs *r, ULONG sp) { Raised(RL(sp)); if (RB(RL(sp) + W_VIS)) ActivatePending = RL(sp); HiliteFront(); return sp + 4; }
static ULONG T_BringToFront(Regs *r, ULONG sp) { Raised(RL(sp)); return sp + 4; }
static void Unlink(ULONG w);
/* SendBehind(window, behindWindow): the window goes right behind behindWindow (NIL: to the back);
 * what it covered is drawn again (SimCity 2000 sends its city window behind its palettes after a resize) */
static ULONG T_SendBehind(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 4), behind = RL(sp), p;
    if (!w || w == behind) return sp + 8;
    Unlink(w);
    if (behind) { WL(w + W_NEXT, RL(behind + W_NEXT)); WL(behind + W_NEXT, w); }
    else {
        WL(w + W_NEXT, 0);
        if (!(p = RL(LM_WindowList))) WL(LM_WindowList, w);
        else { while (RL(p + W_NEXT)) p = RL(p + W_NEXT); WL(p + W_NEXT, w); }
    }
    RecalcVis();
    if (RB(w + W_VIS) && DocShown && !DLGWIN(w) && RL(w + W_STRUC)) PaintWin(0, RL(w + W_STRUC), 0);
    HiliteFront();
    return sp + 8;
}
static ULONG T_HiliteWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 2);
    UBYTE want = RB(sp) ? 0xFF : 0;
    if (w && RB(w + W_HILITE) != want) { WB(w + W_HILITE, want); DrawFrame(w); DrawGrowBox(w); }
    return sp + 6;
}
static void Unlink(ULONG w)
{
    ULONG p = RL(LM_WindowList);
    {   /* closing the current port: the current port becomes the Window Manager port, as on the Mac
         * (Warcraft disposes its "Waiting for connection" dialog and draws on into the current port) */
        extern ULONG QDThePort(void); extern void QDSetThePort(ULONG);
        if (QDThePort() == w) QDSetThePort(WMgrPort);
    }
    if (p == w) { WL(LM_WindowList, RL(w + W_NEXT)); return; }
    while (p && RL(p + W_NEXT) != w) p = RL(p + W_NEXT);
    if (p) WL(p + W_NEXT, RL(w + W_NEXT));
}
static ULONG T_MoveWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 6), pm = WinMap(w);
    WORD v = SW(sp + 2), h = SW(sp + 4), wd = SW(w + 22) - SW(w + 18), ht = SW(w + 20) - SW(w + 16);
    int dlgup = DLGWIN(w) && RB(w + W_VIS);
    { extern int TraceOn; if (TraceOn) Log("MoveWindow $%08lX to %d,%d%s\n", w, h, v, dlgup ? " (dialog on screen)" : ""); }
    ULONG old = 0;
    void *pic = 0;
    extern void *QDVisSave(ULONG port); extern void QDVisRestore(ULONG port, void *v);
    (void)wd; (void)ht;
    if (dlgup) DlgHide(w, 0);
    else if (RB(w + W_VIS) && DocShown && RL(w + W_STRUC) && (old = QDNewRgn())) {   /* where it was */
        ULONG s = RL(RL(w + W_STRUC));
        QDRgnSet(old, SW(s + 2), SW(s + 4), SW(s + 6), SW(s + 8));
        pic = QDVisSave(w);                     /* its picture goes along (QDVisSave) */
    }
    WW(pm + 6, -v + SW(w + 16)); WW(pm + 8, -h + SW(w + 18));
    WW(pm + 10, SW(pm + 6) + SCRH); WW(pm + 12, SW(pm + 8) + SCRW);
    CalcRgns(w);
    if (RB(sp)) ToFront(w);
    if (dlgup) { DlgShow(w); UpdAll(w); }
    RecalcVis();
    if (old) {
        PaintWin(0, old, 0);                    /* the old place: desktop and update events behind */
        MMDisposeHandle(old);
        QDVisRestore(w, pic); pic = 0;          /* at the new place, only where the window shows */
        UpdAll(w);
        DrawFrame(w); DrawGrowBox(w);
    }
    return sp + 10;
}
static ULONG T_SizeWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 6), old = 0;
    WORD wd = SW(sp + 4), ht = SW(sp + 2);
    if (RB(w + W_VIS) && DocShown && !DLGWIN(w) && RL(w + W_STRUC) && (old = QDNewRgn())) {   /* where it was */
        WORD s[4];
        memcpy(s, (const void *)(RL(RL(w + W_STRUC)) + 2), 8);
        QDRgnSet(old, s[0], s[1], s[2], s[3]);
    }
    WW(w + 20, SW(w + 16) + ht); WW(w + 22, SW(w + 18) + wd);
    QDRgnSet(RL(w + 24), SW(w + 16), SW(w + 18), SW(w + 16) + ht, SW(w + 18) + wd);
    if (!RB(w + W_VIS)) CalcVisW(w);            /* a hidden window keeps drawing nowhere (Colonization sizes its
                                                 * map window, then copies an empty buffer into it) */
    CalcRgns(w);
    if (RB(w + W_VIS) && DocShown) {
        RecalcVis();
        if (old) {
            PaintWin(0, old, 0);                /* what a smaller window uncovers: desktop and the windows behind */
            MMDisposeHandle(old);
            if (RB(sp)) UpdAll(w);   /* fUpdate */
        }
        DrawFrame(w); DrawGrowBox(w);
    }
    return sp + 10;
}
static ULONG T_SetWRefCon(Regs *r, ULONG sp) { WL(RL(sp + 4) + W_REFCON, RL(sp)); return sp + 8; }
static ULONG T_GetWRefCon(Regs *r, ULONG sp) { WL(sp + 4, RL(RL(sp) + W_REFCON)); return sp + 4; }
static ULONG T_SetWTitle(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 4), th = RL(w + W_TITLE);
    UBYTE *s = (UBYTE *)RL(sp);
    if (th && MMSetHandleSize(th, s[0] + 1) == 0) PString(RL(th), s);
    if (RB(w + W_VIS)) DrawFrame(w);
    return sp + 8;
}
static ULONG T_GetWTitle(Regs *r, ULONG sp)
{
    ULONG th = RL(RL(sp + 4) + W_TITLE);
    if (th && RL(th)) PString(RL(sp), (UBYTE *)RL(th)); else WB(RL(sp), 0);
    return sp + 8;
}
static ULONG UpdWin;
/* a program that sets WindowRecord.visible itself (SimCity 2000's tool palettes) left the visRgn as
 * it was when the window was hidden - empty - so the window drew nothing: make them agree again */
static void VisSync(ULONG w)
{
    ULONG v;
    int empty;
    if (!DocShown || !w || DLGWIN(w) || !RL(w + 24) || !(v = RL(RL(w + 24)))) return;
    empty = SW(v + 6) <= SW(v + 2) || SW(v + 8) <= SW(v + 4);
    if (RB(w + W_VIS) ? empty : !empty) RecalcVis();
}
/* BeginUpdate: like the Mac, the update region is empty from here on (the update is being done).
 * ClarisWorks 2.1 copies its offscreen picture of the window through visRgn minus the update region:
 * with the update region still full, nothing was copied (no tool panel, no grid) */
static ULONG T_BeginUpdate(Regs *r, ULONG sp)
{
    UpdWin = RL(sp);
    VisSync(UpdWin);
    if (UpdWin && RL(UpdWin + W_UPD) && !DLGWIN(UpdWin)) QDRgnSet(RL(UpdWin + W_UPD), 0, 0, 0, 0);
    return sp + 4;
}
static ULONG T_EndUpdate(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    if (w) QDRgnSet(RL(w + W_UPD), 0, 0, 0, 0);
    UpdWin = 0;
    return sp + 4;
}
static void InvalBox(ULONG w, ULONG a);
static ULONG T_InvalRect(Regs *r, ULONG sp) { InvalBox(QDThePort(), RL(sp)); return sp + 4; }
/* InvalRgn: its box (the update region is kept as a box) */
static ULONG T_InvalRgn(Regs *r, ULONG sp)
{
    ULONG rg = RL(sp);
    if (rg && RL(rg)) InvalBox(QDThePort(), RL(rg) + 2);
    return sp + 4;
}
/* the update region is in global coordinates, as on the Mac: Photoshop 4.0 reads it from the window
 * record and offsets it itself; a local one made it redraw the wrong part of a moved dialog */
static void LocalOrigin(ULONG w, WORD *dv, WORD *dh)    /* global = local + (dv, dh) */
{
    if (WinMap(w)) { ULONG pm = WinMap(w); *dv = -SW(pm + 6); *dh = -SW(pm + 8); }
    else { *dv = -SW(w + 8); *dh = -SW(w + 10); }
}
static void UpdAll(ULONG w)
{
    WORD dv, dh;
    if (!w || !RL(w + W_UPD)) return;
    /* a shown window whose WDEF made no content region has nothing to update (see CalcRgns) */
    if (RB(w + W_VIS) && FrameKind(w) == FR_WDEF && RL(w + W_CONT) && RL(RL(w + W_CONT))) {
        ULONG cr = RL(RL(w + W_CONT));
        if (SW(cr + 6) <= SW(cr + 2) || SW(cr + 8) <= SW(cr + 4)) { QDRgnSet(RL(w + W_UPD), 0, 0, 0, 0); return; }
    }
    LocalOrigin(w, &dv, &dh);
    QDRgnSet(RL(w + W_UPD), SW(w + 16) + dv, SW(w + 18) + dh, SW(w + 20) + dv, SW(w + 22) + dh);
}
static void InvalBox(ULONG w, ULONG a)
{
    if (w && RL(w + W_UPD)) {               /* (the port is a window: grow its update region, box only) */
        ULONG u = RL(RL(w + W_UPD));
        WORD dv, dh, t, l, b, rr;
        LocalOrigin(w, &dv, &dh);
        t = SW(a) + dv; l = SW(a + 2) + dh; b = SW(a + 4) + dv; rr = SW(a + 6) + dh;
        if (SW(u + 6) > SW(u + 2)) {
            if (SW(u + 2) < t) t = SW(u + 2);
            if (SW(u + 4) < l) l = SW(u + 4);
            if (SW(u + 6) > b) b = SW(u + 6);
            if (SW(u + 8) > rr) rr = SW(u + 8);
        }
        QDRgnSet(RL(w + W_UPD), t, l, b, rr);
    }
}
static ULONG T_Pop4(Regs *r, ULONG sp) { return sp + 4; }
static ULONG T_Pop8(Regs *r, ULONG sp) { return sp + 8; }
static ULONG T_Pop6(Regs *r, ULONG sp) { return sp + 6; }
static ULONG T_Pop2(Regs *r, ULONG sp) { return sp + 2; }
static ULONG T_Pop0(Regs *r, ULONG sp) { return sp; }
static ULONG T_Pop16(Regs *r, ULONG sp) { return sp + 16; }
static ULONG T_CheckUpdate(Regs *r, ULONG sp) { BOOLRES(sp + 4, 0); return sp + 4; }

/* ---- Menu Manager ---- */

#define MAXMENUS 192             /* Photoshop 4.0 inserts about 100, most of them submenus and pop-ups */
static ULONG Menus[MAXMENUS];
static UBYTE MenuHier[MAXMENUS];        /* inserted with beforeID -1: a submenu/popup, not in the bar */
static int NumMenus;

/* the menus as the program built them (log at the end of a timed run): items with key, mark, style */
void DumpMenus(void)
{
    int i, n, k;
    for (i = 0; i < NumMenus; i++) {
        ULONG m = Menus[i] && RL(Menus[i]) ? RL(Menus[i]) : 0, p;
        if (!m) continue;
        Log("menu %d%s \"%.*s\" enable %08lX\n", SW(m), MenuHier[i] ? " (sub)" : "", RB(m + 14), (char *)m + 15, RL(m + 10));
        p = m + 15 + RB(m + 14);
        for (n = 1; RB(p) && n < 60; n++) {
            k = RB(p);
            if (!MenuHier[i]) Log("  %2d %-24.*s icon %02X key %02X mark %02X style %02X\n", n, k, (char *)p + 1, RB(p + k + 1), RB(p + k + 2), RB(p + k + 3), RB(p + k + 4));
            p += k + 5;
        }
    }
}
/* LM MenuList as on the Mac: lastMenu, lastRight, mbResID, the bar's menus (handle, left); then
 * lastHMenu, menuTitleSave and the submenus/pop-ups (handle, reserved) - Mercutio menus walk it */
static void BuildMenuList(void)
{
    ULONG h = RL(LM_MenuList), p, q;
    int i, nb = 0, nh = 0;
    for (i = 0; i < NumMenus; i++) if (MenuHier[i]) nh++; else nb++;
    if (!h) { h = MMNewHandle(12 + MAXMENUS * 6, 1); WL(LM_MenuList, h); }
    p = RL(h);
    WW(p, nb * 6); WW(p + 2, nb * 60); WW(p + 4, 0);
    for (i = 0, q = p + 6; i < NumMenus; i++)
        if (!MenuHier[i]) { WL(q, Menus[i]); WW(q + 4, 10 + (q - p - 6) / 6 * 60); q += 6; }
    WW(q, nh * 6); WL(q + 2, 0);
    for (i = 0, q += 6; i < NumMenus; i++)
        if (MenuHier[i]) { WL(q, Menus[i]); WW(q + 4, 0); q += 6; }
}
static int MenuIndex(WORD id)
{
    int i;
    for (i = 0; i < NumMenus; i++)
        if (Menus[i] && RL(Menus[i]) && SW(RL(Menus[i])) == id) return i;
    return -1;
}
/* address of item n (1-based) in a MenuInfo, or 0; *end = offset of the terminating 0, or ~0 when
 * the handle holds no menu (Photoshop 2.0 sets the text of an item of an empty handle: walking it
 * ran off into memory and a menu edit then moved a negative length over everything) */
static ULONG ItemAddr(ULONG mh, int n, ULONG *end)
{
    ULONG m = mh ? RL(mh) : 0, sz = m ? MMGetHandleSize(mh) : 0, p;
    int i = 1;
    if (end) *end = ~0UL;
    if (sz < 16 || 14 + RB(m + 14) + 1 >= sz) return 0;
    p = m + 14 + RB(m + 14) + 1;
    while (p < m + sz && RB(p)) {
        if (i == n) return p + RB(p) + 5 <= m + sz ? p : 0;
        p += RB(p) + 1 + 4;
        i++;
    }
    if (end && p < m + sz) *end = p - m;
    return 0;
}
static int CountItems(ULONG mh)
{
    ULONG m = mh ? RL(mh) : 0, sz = m ? MMGetHandleSize(mh) : 0, p;
    int n = 0;
    if (sz < 16 || 14 + RB(m + 14) + 1 >= sz) return 0;
    p = m + 14 + RB(m + 14) + 1;
    while (p < m + sz && RB(p)) { p += RB(p) + 5; n++; }
    return n;
}
/* for amenu.c (WINDOW mode, Intuition menus): the bar's menus left to right, and a menu by its ID */
int WinBarMenus(ULONG *out, int max)
{
    int i, n = 0;
    for (i = 0; i < NumMenus && n < max; i++)
        if (Menus[i] && RL(Menus[i]) && !MenuHier[i]) out[n++] = Menus[i];
    return n;
}
ULONG WinMenuOfID(int id) { int k = MenuIndex(id); return k >= 0 ? Menus[k] : 0; }
/* MenuCInfo ($0D50): the menu colour table, as the Mac has it without an 'mctb' - the menu bar's entry
 * (title black, menu background white, items black, bar white) and the end marker (ID -99). Microsoft
 * Word 5.1's MDEF takes its text colours from it; with no table it read low memory and drew dimmed
 * items dark blue. An MCEntry: ID, item, four RGBColors, a reserved word. */
static void MenuColours(void)
{
    ULONG h = RL(0x0D50), p;
    if (h) return;
    h = MMNewHandle(60, 1);
    if (!h || !(p = RL(h))) return;
    WW(p + 10, 0xFFFF); WW(p + 12, 0xFFFF); WW(p + 14, 0xFFFF);         /* mctRGB2: the menus' background */
    WW(p + 22, 0xFFFF); WW(p + 24, 0xFFFF); WW(p + 26, 0xFFFF);         /* mctRGB4: the bar */
    WW(p + 30, (UWORD)-99);                                             /* the last entry */
    WL(0x0D50, h);
}
static ULONG T_InitMenus(Regs *r, ULONG sp) { NumMenus = 0; BuildMenuList(); MenuColours(); return sp; }
/* GetMCInfo: a copy of the menu colour table (MacApp's Warlords took NIL as out of memory); SetMCInfo
 * (table): MenuCInfo becomes a copy of it; DisposeMCInfo; GetMCEntry(menuID, item): the entry's
 * address in the table, or NIL. Execintosh's own menus keep their colours either way. */
static ULONG MCCopy(ULONG src)
{
    ULONG n = src && RL(src) ? MMGetHandleSize(src) : 0, h;
    if (!n) return 0;
    h = MMNewHandle(n, 0);
    if (h && RL(h)) memcpy((void *)RL(h), (void *)RL(src), n);
    return h;
}
static ULONG T_GetMCInfo(Regs *r, ULONG sp) { MenuColours(); WL(sp, MCCopy(RL(0x0D50))); return sp; }
static ULONG T_SetMCInfo(Regs *r, ULONG sp)
{
    ULONG h = MCCopy(RL(sp));
    if (h) { if (RL(0x0D50)) MMDisposeHandle(RL(0x0D50)); WL(0x0D50, h); }
    return sp + 4;
}
static ULONG T_DisposeMCInfo(Regs *r, ULONG sp) { if (RL(sp) && RL(sp) != RL(0x0D50)) MMDisposeHandle(RL(sp)); return sp + 4; }
/* SetMCEntries(count, entries): Execintosh's menus keep their own colours (Warlords) */
static ULONG T_SetMCInfoEntries(Regs *r, ULONG sp) { return sp + 6; }
static ULONG T_GetMCEntry(Regs *r, ULONG sp)
{
    WORD item = SW(sp), id = SW(sp + 2);
    ULONG h = RL(0x0D50), p, n, res = 0, i;
    if (h && (p = RL(h))) {
        n = MMGetHandleSize(h) / 30;
        for (i = 0; i < n; i++, p += 30) {
            if (SW(p) == -99) break;
            if (SW(p) == id && SW(p + 2) == item) { res = p; break; }
        }
    }
    WL(sp + 4, res);
    return sp + 4;
}
/* menuProc of every menu: a handle to a 68k MDEF that does nothing. Execintosh draws and tracks menus
 * itself, but Warcraft calls the MDEF directly to ask whether it is Mercutio (message $2A2A, answer
 * 'CUST' in the rect); with no answer it treats the menu as standard and uses MenuKey. */
static ULONG StubMDEF(void)
{
    static ULONG h;
    if (!h && (h = MMNewHandle(8, 0))) {
        ULONG p = RL(h);
        WW(p, 0x205F); WL(p + 2, 0x4FEF0012); WW(p + 6, 0x4ED0);    /* move.l (sp)+,a0; lea 18(sp),sp; jmp (a0) */
        CacheClearU();
    }
    return h;
}
static ULONG T_GetMenu(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x4D454E55, SW(sp), 0);   /* 'MENU' */
    if (!h) Log("GetMenu(%d): no MENU\n", SW(sp));
    else WL(RL(h) + 6, StubMDEF());
    WL(sp + 2, h);
    return sp + 2;
}
static ULONG T_NewMenu(Regs *r, ULONG sp)
{
    UBYTE *t = (UBYTE *)RL(sp);
    ULONG h = MMNewHandle(14 + t[0] + 2, 1), m;
    if (h) {
        m = RL(h);
        WW(m, SW(sp + 4)); WL(m + 6, StubMDEF()); WL(m + 10, 0xFFFFFFFF);
        PString(m + 14, t);
    }
    WL(sp + 6, h);
    return sp + 6;
}
static void AddItem(ULONG mh, const UBYTE *s, int len)
{
    ULONG end, sz = MMGetHandleSize(mh), m;
    ItemAddr(mh, 9999, &end);
    if (end == ~0UL) { Log("AppendMenu: the handle holds no menu (%ld bytes)\n", sz); return; }
    if (MMSetHandleSize(mh, sz + len + 5)) return;
    m = RL(mh);
    WB(m + end, len);
    memcpy((void *)(m + end + 1), s, len);
    WL(m + end + 1 + len, 0);
    WB(m + end + 5 + len, 0);
}
static void InsertItemAt(ULONG mh, int after, const UBYTE *s, int len);
/* AppendMenu/InsertMenuItem item text with the Mac's metacharacters: ^icon !mark <style /key, and '('
 * for a disabled item; the rest is the text. ClarisWorks 2.1's View menu showed its "(-" separator as
 * text. after < 0: at the end. */
static void AddMeta(ULONG mh, int after, const UBYTE *s, int len)
{
    UBYTE txt[256], icon = 0, key = 0, mark = 0, style = 0;
    int i, n = 0, dis = 0, idx;
    for (i = 0; i < len; i++) {
        UBYTE c = s[i];
        if (i + 1 < len && (c == '^' || c == '!' || c == '<' || c == '/')) {
            UBYTE v = s[++i];
            if (c == '^') icon = v - '0';
            else if (c == '!') mark = v;
            else if (c == '/') key = v;
            else style |= v == 'B' ? 1 : v == 'I' ? 2 : v == 'U' ? 4 : v == 'O' ? 8 : v == 'S' ? 16 : 0;
        } else if (c == '(') dis = 1;
        else txt[n++] = c;
    }
    if (!n) { txt[n++] = ' '; }
    if (after < 0) { AddItem(mh, txt, n); idx = CountItems(mh); }
    else { InsertItemAt(mh, after, txt, n); idx = after + 1; }
    {   ULONG end, it = ItemAddr(mh, idx, &end), m = RL(mh);
        if (it && it != ~0UL) {
            UBYTE l = RB(it);
            WB(it + 1 + l, icon); WB(it + 2 + l, key); WB(it + 3 + l, mark); WB(it + 4 + l, style);
        }
        if (dis && idx < 32) WL(m + 10, RL(m + 10) & ~(1UL << idx));
    }
}
static ULONG T_AppendMenu(Regs *r, ULONG sp)
{
    UBYTE *s = (UBYTE *)RL(sp);
    ULONG mh = RL(sp + 4);
    int i = 1, st = 1;
    for (; i <= s[0] + 1; i++)
        if (i > s[0] || s[i] == ';' || s[i] == '\r') {
            if (i > st) AddMeta(mh, -1, s + st, i - st);
            st = i + 1;
        }
    return sp + 8;
}
/* one item after item 'after' (0 = first; past the end = last) */
static void InsertItemAt(ULONG mh, int after, const UBYTE *s, int len)
{
    ULONG end, sz = MMGetHandleSize(mh), m, at, it;
    if (after >= CountItems(mh)) { AddItem(mh, s, len); return; }
    it = ItemAddr(mh, after + 1, &end);
    at = it - RL(mh);
    if (MMSetHandleSize(mh, sz + len + 5)) return;
    m = RL(mh);
    memmove((void *)(m + at + len + 5), (void *)(m + at), sz - at);
    WB(m + at, len);
    memcpy((void *)(m + at + 1), s, len);
    WL(m + at + 1 + len, 0);
}
/* InsertMenuItem(theMenu, itemString, afterItem): like AppendMenu (";" separates items), placed after afterItem */
static ULONG T_InsertMenuItem(Regs *r, ULONG sp)
{
    UBYTE *s = (UBYTE *)RL(sp + 2);
    ULONG mh = RL(sp + 6);
    int after = SW(sp), i = 1, st = 1;
    if (after < 0) after = 0;
    for (; i <= s[0] + 1; i++)
        if (i > s[0] || s[i] == ';' || s[i] == '\r') {
            if (i > st) AddMeta(mh, after++, s + st, i - st);
            st = i + 1;
        }
    return sp + 10;
}
/* the font families Execintosh draws (text.c maps them to Amiga fonts), by name */
static const struct { WORD id; const char *name; } FontNames[] = {
    { 0, "Chicago" }, { 22, "Courier" }, { 3, "Geneva" }, { 21, "Helvetica" }, { 4, "Monaco" },
    { 2, "New York" }, { 20, "Times" }
};
/* InsertResMenu(theMenu, theType, afterItem): the fonts Execintosh draws for 'FONT'/'FOND' (Photoshop's
 * type tool); otherwise the names of the open files' resources of that type (Photoshop's 'PLUT' colour
 * tables), sorted, without the ones starting with '.' or '%' */
const UBYTE *ResIndName(ULONG t, int idx);
static void ResMenuAdd(ULONG mh, ULONG ty, int after)
{
    int i, j, n = 0;
    const UBYTE *nm[64], *s;
    if (after < 0) after = 0;
    if (ty == 0x464F4E54 || ty == 0x464F4E44) {
        for (i = 0; i < (int)(sizeof FontNames / sizeof FontNames[0]); i++)
            InsertItemAt(mh, after++, (const UBYTE *)FontNames[i].name, strlen(FontNames[i].name));
        return;
    }
    for (i = 1; n < 64 && (s = ResIndName(ty, i)); i++) {
        if (!s[0] || s[1] == '.' || s[1] == '%') continue;
        for (j = n; j > 0; j--) {
            const UBYTE *p = nm[j - 1];
            int k = strnicmp((const char *)p + 1, (const char *)s + 1, p[0] < s[0] ? p[0] : s[0]);
            if (k < 0 || (!k && p[0] <= s[0])) break;
            nm[j] = p;
        }
        nm[j] = s; n++;
    }
    for (i = 0; i < n; i++) InsertItemAt(mh, after++, nm[i] + 1, nm[i][0]);
    Log("ResMenu '%c%c%c%c': %d items\n", (char)(ty >> 24), (char)(ty >> 16), (char)(ty >> 8), (char)ty, n);
}
static ULONG T_InsertResMenu(Regs *r, ULONG sp) { ResMenuAdd(RL(sp + 6), RL(sp + 2), SW(sp)); return sp + 10; }
/* AppendResMenu(theMenu, theType): the same at the end (Photoshop 4's Type Tool font list) */
static ULONG T_AppendResMenu(Regs *r, ULONG sp)
{
    ULONG mh = RL(sp + 4);
    if (mh && RL(mh)) ResMenuAdd(mh, RL(sp), CountItems(mh));
    return sp + 8;
}
static ULONG T_InsertMenu(Regs *r, ULONG sp)
{
    ULONG mh = RL(sp + 2);
    WORD before = SW(sp);
    int i, at = NumMenus;
    if (!mh || MenuIndex(SW(RL(mh))) >= 0) return sp + 6;
    if (NumMenus == MAXMENUS) { static int full; if (!full++) Log("InsertMenu %d: more than %d menus, left out\n", SW(RL(mh)), MAXMENUS); return sp + 6; }
    if (before == -1) { Log("InsertMenu %d (hierarchical/popup)\n", SW(RL(mh))); }
    else if (before) { int k = MenuIndex(before); if (k >= 0) at = k; }
    for (i = NumMenus; i > at; i--) { Menus[i] = Menus[i - 1]; MenuHier[i] = MenuHier[i - 1]; }
    Menus[at] = mh;
    MenuHier[at] = before == -1;
    NumMenus++;
    BuildMenuList();
    return sp + 6;
}
static ULONG T_DeleteMenu(Regs *r, ULONG sp)
{
    int k = MenuIndex(SW(sp)), i;
    if (k >= 0) { for (i = k; i < NumMenus - 1; i++) { Menus[i] = Menus[i + 1]; MenuHier[i] = MenuHier[i + 1]; } NumMenus--; BuildMenuList(); }
    return sp + 2;
}
/* DisposeMenu(menu): out of the menu list if it is still there, then gone - a MENU resource through
 * the resource map (ResDisposeHandle), so GetMenu loads it afresh */
static ULONG T_DisposeMenu(Regs *r, ULONG sp)
{
    extern int ResDisposeHandle(ULONG h);
    ULONG mh = RL(sp);
    int k, i;
    if (!mh) return sp + 4;
    for (k = 0; k < NumMenus && Menus[k] != mh; k++) ;
    if (k < NumMenus) { for (i = k; i < NumMenus - 1; i++) { Menus[i] = Menus[i + 1]; MenuHier[i] = MenuHier[i + 1]; } NumMenus--; BuildMenuList(); }
    if (!ResDisposeHandle(mh)) MMDisposeHandle(mh);
    return sp + 4;
}
static ULONG T_ClearMenuBar(Regs *r, ULONG sp) { NumMenus = 0; BuildMenuList(); return sp; }
static ULONG T_GetMenuHandle(Regs *r, ULONG sp) { int k = MenuIndex(SW(sp)); WL(sp + 2, k >= 0 ? Menus[k] : 0); return sp + 2; }
/* GetNewMBar, GetMenuBar and SetMenuBar hand a menu list around in the Mac's own layout, as LM MenuList
 * has it (BuildMenuList): lastMenu (offset of the last bar entry), lastRight, mbResID, 6-byte entries
 * (handle, left edge); then lastHMenu, menuTitleSave and the submenu entries. Microsoft Excel 4.0 walks
 * the list GetNewMBar returns itself: with a list of our own shape it took two half handles for a menu,
 * failed to detach it and said "Not enough memory to run Microsoft Excel". */
static ULONG T_GetNewMBar(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x4D424152, SW(sp), 0), lh = 0;   /* 'MBAR' */
    if (h && RL(h)) {
        int n = RW(RL(h)), i, k = 0;
        lh = MMNewHandle(6 + n * 6 + 6, 1);
        if (lh) {
            ULONG p = RL(lh);
            for (i = 0; i < n; i++) {
                ULONG m = ResGet(0x4D454E55, SW(RL(h) + 2 + i * 2), 0);
                p = RL(lh);
                if (!m) continue;
                WL(RL(m) + 6, StubMDEF());
                WL(p + 6 + k * 6, m); WW(p + 10 + k * 6, 10 + k * 60);
                k++;
            }
            WW(p, k * 6); WW(p + 2, k * 60); WW(p + 4, SW(sp));
            WW(p + 6 + k * 6, 0); WL(p + 8 + k * 6, 0);   /* no submenus */
        }
    }
    WL(sp + 2, lh);
    return sp + 2;
}
static ULONG T_SetMenuBar(Regs *r, ULONG sp)
{
    ULONG lh = RL(sp), p, sz;
    int n, nh = 0, i;
    if (!lh || !(p = RL(lh))) return sp + 4;
    sz = MMGetHandleSize(lh);
    n = RW(p) / 6;
    if (6 + (ULONG)n * 6 > sz) n = (sz - 6) / 6;
    if (6 + (ULONG)n * 6 + 2 <= sz) nh = RW(p + 6 + n * 6) / 6;
    if (12 + (ULONG)(n + nh) * 6 > sz) nh = 0;
    NumMenus = 0;
    for (i = 0; i < n && NumMenus < MAXMENUS; i++)
        if (RL(p + 6 + i * 6)) { MenuHier[NumMenus] = 0; Menus[NumMenus++] = RL(p + 6 + i * 6); }
    for (i = 0; i < nh && NumMenus < MAXMENUS; i++)
        if (RL(p + 12 + (n + i) * 6)) { MenuHier[NumMenus] = 1; Menus[NumMenus++] = RL(p + 12 + (n + i) * 6); }
    BuildMenuList();
    return sp + 4;
}
static ULONG T_GetMenuBar(Regs *r, ULONG sp)
{
    ULONG lh, src;
    BuildMenuList();
    src = RL(LM_MenuList);
    lh = MMNewHandle(12 + NumMenus * 6, 1);
    if (lh && src && RL(src)) memcpy((void *)RL(lh), (void *)RL(src), 12 + NumMenus * 6);
    WL(sp, lh);
    return sp;
}/* ---- CalcVis: a window's visRgn = its port rectangle (global) inside GrayRgn, minus the
 * visible windows in front of it, in local coordinates ---- */

static void PortGlobal(ULONG w, WORD *t, WORD *l, WORD *b, WORD *rr)
{
    ULONG pm = WinMap(w);
    WORD bt = SW(pm + 6), bl = SW(pm + 8);
    *t = SW(w + 16) - bt; *l = SW(w + 18) - bl; *b = SW(w + 20) - bt; *rr = SW(w + 22) - bl;
}
static void CalcVisW(ULONG w)
{
    RgnB v, g, t;
    ULONG f, pm;
    WORD a, b, c, d;
    if (!w || !RL(w + 24) || !WinMap(w)) return;
    if (!RB(w + W_VIS) && (DLGWIN(w) || DocShown)) {
        /* a hidden window draws nowhere, as on the Mac: Warcraft draws its quit dialog's OK ring
         * before moving and showing the dialog, which left a stray ring on the screen; SimCity 2000
         * draws its newspaper into a hidden window. Not for programs that never show a window of
         * their own (DocShown 0): Warcraft's main window is never shown and is drawn into all the time. */
        QDRgnSet(RL(w + 24), 0, 0, 0, 0);
        return;
    }
    PortGlobal(w, &a, &b, &c, &d);
    RgnFromRect(&v, a, b, c, d);
    if (RL(LM_GrayRgn)) {
        RgnDecode(RL(LM_GrayRgn), &g);
        RgnOp(&v, &g, &t, RGN_SECT);
        RgnFree(&v); RgnFree(&g);
        v = t;
    }
    for (f = RL(LM_WindowList); f && f != w; f = RL(f + W_NEXT)) {
        if (!RB(f + W_VIS)) continue;
        WinShape(f, &g);                        /* (frame and all) */
        RgnOp(&v, &g, &t, RGN_DIFF);
        RgnFree(&v); RgnFree(&g);
        v = t;
    }
    pm = WinMap(w);
    RgnOffset(&v, SW(pm + 6), SW(pm + 8));
    RgnEncode(&v, RL(w + 24));
    RgnFree(&v);
}
static ULONG T_CalcVis(Regs *r, ULONG sp) { CalcVisW(RL(sp)); return sp + 4; }
static ULONG T_CalcVisBehind(Regs *r, ULONG sp)
{
    ULONG w;
    for (w = RL(sp + 4); w; w = RL(w + W_NEXT)) CalcVisW(w);
    return sp + 8;
}

/* ---- PaintOne/PaintBehind: the clobbered region (global) is erased to the desktop and the
 * windows it touches get update events (the whole window: the program redraws it) ---- */
static int Black(void);
int Color2Idx(UWORD r, UWORD g, UWORD b);
static void Box(int l, int t, int rr, int b, int c);
static void DlgFrame(ULONG d);
static void PaintWin(ULONG start, ULONG rgn, int one)
{
    ULONG w;
    WORD t, l, b, rr;
    if (!rgn || !RL(rgn)) return;
    t = SW(RL(rgn) + 2); l = SW(RL(rgn) + 4); b = SW(RL(rgn) + 6); rr = SW(RL(rgn) + 8);
    if (b <= t || rr <= l) return;
    /* the desktop, which is not under the menu bar (GrayRgn leaves it out while it is shown): Colonization
     * shows its menu bar again and then closes the full-screen window of a scene; painting the desktop
     * there left the bar black */
    if (!start || (one && !HasContentColour(start))) {   /* (PaintOne of a window with a content colour: only its own content, erased) */
        /* black where windows behind lie (their content is redrawn on the update event; Colonization's
         * scene changes go through it), the plain grey desktop elsewhere (chosen on purpose; the Mac shows the
         * Finder's desktop there) */
        Box(l, t > SW(LM_MBarHeight) ? t : SW(LM_MBarHeight), rr, b, Black());
        DeskArea(l, t, rr, b, 0);
    }
    for (w = start ? start : RL(LM_WindowList); w; w = one ? 0 : RL(w + W_NEXT)) {
        WORD a, bb, c, e;
        if (!RB(w + W_VIS) || !WinMap(w)) continue;
        if (!DLGWIN(w) && RL(w + W_STRUC) && RL(RL(w + W_STRUC))) {
            ULONG s = RL(RL(w + W_STRUC));
            a = SW(s + 2); bb = SW(s + 4); c = SW(s + 6); e = SW(s + 8);
        } else PortGlobal(w, &a, &bb, &c, &e);
        if (a >= b || c <= t || bb >= rr || e <= l) continue;
        if (DLGWIN(w)) DlgFrame(w);
        else { DrawFrame(w); DrawGrowBox(w); EraseContentColour(w, t, l, b, rr); }
        UpdAll(w);
    }
}
/* the desktop at the start: the Mac's screen is all desktop before a program opens windows, ours is
 * black. When the program shows its first window, every part of the screen below the menu bar that no
 * visible window covers is painted the desktop grey once (Civilization left black strips between and
 * beside its palettes; on the Mac the desktop shows there). */
static void DeskArea(int L, int T, int R, int B, ULONG skip)
{
    WORD box[16][4];
    int n = 0, y, x, i, grey = Color2Idx(0x8888, 0x8888, 0x8888), top = SW(LM_MBarHeight);
    ULONG w;
    if (!Screen) return;
    if (L < 0) L = 0;
    if (R > SCRW) R = SCRW;
    if (B > SCRH) B = SCRH;
    if (T < top) T = top;
    if (T < 0) T = 0;
    for (w = RL(LM_WindowList); w && n < 16; w = RL(w + W_NEXT)) {
        WORD a, bb, c, e;
        if (!RB(w + W_VIS) || w == skip) continue;
        PortGlobal(w, &a, &bb, &c, &e);
        if (!DLGWIN(w) && RL(w + W_STRUC) && RL(RL(w + W_STRUC))) {
            ULONG s = RL(RL(w + W_STRUC));     /* the frame too (an empty structure region: the content alone) */
            if (SW(s + 6) > SW(s + 2) && SW(s + 8) > SW(s + 4)) { a = SW(s + 2); bb = SW(s + 4); c = SW(s + 6); e = SW(s + 8); }
        }
        box[n][0] = a; box[n][1] = bb; box[n][2] = c; box[n][3] = e; n++;
    }
    for (y = T; y < B; y++)
        for (x = L; x < R; ) {
            int next = R, covered = 0;
            for (i = 0; i < n; i++) {
                if (y < box[i][0] || y >= box[i][2]) continue;
                if (x >= box[i][1] && x < box[i][3]) { covered = 1; x = box[i][3]; break; }
                if (box[i][1] > x && box[i][1] < next) next = box[i][1];
            }
            if (!covered) { Box(x, y, next, y + 1, grey); x = next; }
        }
}
static void DeskFill(void)
{
    DeskArea(0, 0, SCRW, SCRH, 0);
    Log("desktop painted grey around the first window\n");
}
static ULONG T_PaintBehind(Regs *r, ULONG sp) { PaintWin(RL(sp + 4), RL(sp), 0); return sp + 8; }
static ULONG T_PaintOne(Regs *r, ULONG sp) { PaintWin(RL(sp + 4), RL(sp), 1); return sp + 8; }

/* ---- menu bar and pull-down menus, drawn straight into the screen buffer ---- */

int Color2Idx(UWORD r, UWORD g, UWORD b);
int TextRaw(const UBYTE *s, int n, int x, int y, int col, int size, int face);
int TextRawWidth(const UBYTE *s, int n, int size, int face);
int TextRawHeight(int size);
void DisplayRefresh(int force);
int InputButton(void);

#define MFONT 13                /* the menu font: Chicago 12 from FONTS:Mac, else helvetica 13 bold (text.c) */
#define ITEMH 16
static int HiliteIdx = -1;      /* menu index whose title is highlighted */
static WORD TitleX[MAXMENUS + 1], TitleW[MAXMENUS];

static int Black(void) { return Color2Idx(0, 0, 0); }
static int White(void) { return Color2Idx(0xFFFF, 0xFFFF, 0xFFFF); }
static int Gray(void) { return Color2Idx(0x8000, 0x8000, 0x8000); }
static int MBarH(void) { return SW(LM_MBarHeight); }

extern int TextClipL, TextClipT, TextClipR, TextClipB;     /* drawing clip (text.c), the screen by default */
static void ClipTo(int l, int t, int rr, int b)
{
    TextClipL = l < 0 ? 0 : l; TextClipT = t < 0 ? 0 : t;
    TextClipR = rr > SCRW ? SCRW : rr; TextClipB = b > SCRH ? SCRH : b;
}
static void ClipAll(void) { TextClipL = 0; TextClipT = 0; TextClipR = SCRW; TextClipB = SCRH; }
void ScreenDirty(int l, int t, int r, int b);
static void HLine(int x0, int x1, int y, int c)
{
    if (y < TextClipT || y >= TextClipB) return;
    if (x0 < TextClipL) x0 = TextClipL;
    if (x1 > TextClipR) x1 = TextClipR;
    if (x1 > x0) ScreenDirty(x0, y, x1, y + 1);
    if (x1 > x0) memset(Screen + y * SCRW + x0, c, x1 - x0);   /* (one call: byte writes to a card's memory are slow) */
}
static void Box(int l, int t, int rr, int b, int c) { for (; t < b; t++) HLine(l, rr, t, c); }
/* the TextRaw functions take Mac Roman (text.c converts it for an Amiga font): a bounded copy */
static int MacText(const UBYTE *s, int n, UBYTE *out) { if (n > 253) n = 253; if (n > 0) memcpy(out, s, n); return n > 0 ? n : 0; }
static int MacTextWidth(const UBYTE *s, int n) { UBYTE b[256]; return TextRawWidth(b, MacText(s, n, b), MFONT, 1); }
static int MacTextDraw(const UBYTE *s, int n, int x, int y, int c) { UBYTE b[256]; return TextRaw(b, MacText(s, n, b), x, y, c, MFONT, 1); }

/* 1-bit glyphs: the apple, a check mark and the command key */
static const UWORD AppleBits[14] = { 0x0040, 0x0080, 0x0100, 0x1DC0, 0x3FE0, 0x7FC0, 0x7F80, 0x7F80, 0x7FC0, 0x7FE0, 0x3FE0, 0x3FC0, 0x1DC0, 0 };
static const UWORD CheckBits[9] = { 0x0040, 0x0080, 0x0080, 0x0100, 0x8100, 0xC200, 0x6200, 0x3400, 0x1800 };
static const UWORD CmdBits[9] = { 0x6300, 0x9480, 0x9480, 0x7F00, 0x1400, 0x7F00, 0x9480, 0x9480, 0x6300 };
static void Glyph(const UWORD *g, int rows, int x, int y, int c)
{
    int i, j;
    ScreenDirty(x, y, x + 16, y + rows);
    for (j = 0; j < rows; j++) for (i = 0; i < 16; i++)
        if ((g[j] & (0x8000 >> i)) && x + i >= TextClipL && x + i < TextClipR && y + j >= TextClipT && y + j < TextClipB) Screen[(y + j) * SCRW + x + i] = c;
}

/* ---- window frames ----
 * Each window remembers its procID. The system WDEF (0 and 1) is ours and draws Mac OS 8 "Platinum"
 * frames, as the Basilisk reference shows them: document windows get a title bar (pinstripes and the
 * title when the window is highlighted) 21 pixels above the content and a 7-pixel border; altDBoxProc
 * a frame and a 2-pixel shadow; plainDBox and dBoxProc windows a 1-pixel frame. Any other WDEF is the
 * program's own resource (SimCity 2000's windoid palettes: WDEF 128), called for wNew, wCalcRgns,
 * wDraw, wHit and wDispose. Frames are drawn into a scratch screen and copied through the part of the
 * frame that no window in front covers. Dialogs keep their own frames (DlgFrame). */
#define MAXWP 96
static struct { ULONG w; WORD proc; ULONG def; } WP[MAXWP];
static int WPIdx(ULONG w) { int i; for (i = 0; i < MAXWP; i++) if (WP[i].w == w && w) return i; return -1; }
ULONG StdWDEFHandle(void);
static void SetWProc(ULONG w, WORD proc)
{
    int i = WPIdx(w);
    if (i < 0) for (i = 0; i < MAXWP && WP[i].w; i++) ;
    if (i == MAXWP) return;
    WP[i].w = w; WP[i].proc = proc; WP[i].def = 0;
    if ((proc >> 4) > 1) {
        WP[i].def = ResGet(0x57444546, proc >> 4, 0);      /* 'WDEF' */
        if (!WP[i].def) Log("WDEF %d missing: document frame instead\n", proc >> 4);
        else Log("WDEF %d for window $%08lX: handle $%08lX at $%08lX, +8: $%08lX\n", proc >> 4, w, WP[i].def, RL(WP[i].def), RL(WP[i].def) ? RL(RL(WP[i].def) + 8) : 0);
    }
    /* windowDefProc: the program's WDEF, or a callable stand-in for the system's (StdWDEFHandle) */
    WL(w + 126, WP[i].def ? WP[i].def : StdWDEFHandle());
}
static int FrameKind(ULONG w)
{
    int i = WPIdx(w), v;
    if (i < 0 || DLGWIN(w)) return FR_NONE;
    if (WP[i].def) return FR_WDEF;
    v = WP[i].proc & 15;
    if ((WP[i].proc >> 4) == 0)
        switch (v) { case 1: return FR_DBOX; case 2: return FR_PLAIN; case 3: return FR_ALT; case 5: return FR_MOVABLE; }
    return FR_DOC;
}
static int FrameGrow(ULONG w) { int i = WPIdx(w); return i >= 0 && !WP[i].def && (WP[i].proc >> 4) == 0 && !(WP[i].proc & 4) && FrameKind(w) == FR_DOC; }
static int FrameZoom(ULONG w) { int i = WPIdx(w); return i >= 0 && (WP[i].proc & 8) && FrameKind(w) == FR_DOC; }
#define TBH 21                  /* title bar: from the frame's top line to the content's top */
#define SIDE 7
static void FrameInsets(ULONG w, int *t, int *l, int *b, int *r)
{
    *t = *l = *b = *r = 0;
    switch (FrameKind(w)) {
    case FR_DOC: case FR_MOVABLE: *t = TBH; *l = *b = *r = SIDE; break;
    case FR_PLAIN: case FR_DBOX: *t = *l = *b = *r = 1; break;
    case FR_ALT: *t = *l = 1; *b = *r = 3; break;
    }
}
static LONG CallWDEF(ULONG w, int msg, LONG param)
{
    int i = WPIdx(w);
    ULONG def, save = QDThePort(), pm;
    UWORD args[8];
    UBYTE keep[8];
    LONG res;
    if (i < 0 || !(def = WP[i].def) || !RL(def)) return 0;
    args[0] = param >> 16; args[1] = param;
    args[2] = msg;
    args[3] = w >> 16; args[4] = w;
    args[5] = WP[i].proc & 15;
    args[6] = 0; args[7] = 0;
    MMSetFlags(def, MPF_LOCK, 0);
    QDSetPort(WMgrPort);
    /* While the WDEF runs, bytes 8..15 of the window hold its bounds, as portBits.bounds of a GrafPort.
     * A CGrafPort has grafVars, chExtra and pnLocHFrac there. Civilization's WDEF 200 offsets portRect by
     * -portBits.bounds even for its colour windows (on a real Mac they get the right frames), and with
     * grafVars there its windoid frames went far off the screen. */
    pm = WinMap(w);
    if (pm) { memcpy(keep, (void *)(w + 8), 8); memcpy((void *)(w + 8), (void *)(pm + 6), 8); }
    { extern int TraceOn; if (TraceOn) Log("  WDEF call: window $%08lX message %d param $%08lX\n", w, msg, param); }
    res = Call68kStack(RL(def), (ULONG)args, 16);
    if (pm) memcpy((void *)(w + 8), keep, 8);
    QDSetPort(save);
    return res;
}
static void ForgetWProc(ULONG w)
{
    int i = WPIdx(w);
    if (i < 0) return;
    if (WP[i].def) CallWDEF(w, 4, 0);                      /* wDispose */
    WP[i].w = 0;
}
/* strucRgn and contRgn from the port (global coordinates) */
static void CalcRgns(ULONG w)
{
    WORD a, b, c, d;
    int t, l, bo, r;
    PortGlobal(w, &a, &b, &c, &d);
    if (FrameKind(w) == FR_WDEF) {
        ULONG cr;
        /* a hidden window's regions stay empty until it is shown, as on the Mac. Photoshop 4.0 measures
         * its palette frames (calling the WDEF itself) only when it finds them empty; with ours filled
         * in, the frame came out 0 and the palettes sat 13 pixels too high, title bars under the menu bar */
        if (!RB(w + W_VIS)) { QDRgnSet(RL(w + W_CONT), 0, 0, 0, 0); QDRgnSet(RL(w + W_STRUC), 0, 0, 0, 0); return; }
        CallWDEF(w, 2, 0);                                  /* wCalcRgns */
        cr = RL(RL(w + W_CONT));
        if (SW(cr + 6) > SW(cr + 2) && SW(cr + 8) > SW(cr + 4)) return;
        /* an empty contRgn stays empty, as on the Mac: Dark Castle's 1x1 placeholder window (WDEF 129
         * computes nothing) then gets no update events. With plain regions filled in, its update never
         * cleared and GetNextEvent returned it forever, so the Great Hall's update never came */
        Log("WDEF wCalcRgns left an empty contRgn\n");
        return;
    }
    FrameInsets(w, &t, &l, &bo, &r);
    QDRgnSet(RL(w + W_CONT), a, b, c, d);
    QDRgnSet(RL(w + W_STRUC), a - t, b - l, c + bo, d + r);
}
static int Black(void);
static int RGB8(int r, int g, int b) { return Color2Idx(r * 257, g * 257, b * 257); }
/* what a window covers on the screen: its structure, or a dialog's saved frame */
static void WinShape(ULONG f, RgnB *out)
{
    int x = DLGWIN(f) ? DSIdx(f) : -1;
    if (x >= 0 && DS[x].save) { RgnFromRect(out, DS[x].t, DS[x].l, DS[x].b, DS[x].r); return; }
    if (!DLGWIN(f) && RL(f + W_STRUC) && RL(RL(f + W_STRUC))) { RgnDecode(RL(f + W_STRUC), out); return; }
    { WORD a, b, c, d; PortGlobal(f, &a, &b, &c, &d); RgnFromRect(out, a, b, c, d); }
}
/* the frame's visible part: structure minus content, inside GrayRgn, minus the windows in front */
static void FrameVis(ULONG w, RgnB *v)
{
    RgnB g, t;
    ULONG f;
    RgnDecode(RL(w + W_STRUC), v);
    RgnDecode(RL(w + W_CONT), &g); RgnOp(v, &g, &t, RGN_DIFF); RgnFree(v); RgnFree(&g); *v = t;
    if (RL(LM_GrayRgn)) { RgnDecode(RL(LM_GrayRgn), &g); RgnOp(v, &g, &t, RGN_SECT); RgnFree(v); RgnFree(&g); *v = t; }
    for (f = RL(LM_WindowList); f && f != w; f = RL(f + W_NEXT)) {
        if (!RB(f + W_VIS)) continue;
        WinShape(f, &g); RgnOp(v, &g, &t, RGN_DIFF); RgnFree(v); RgnFree(&g); *v = t;
    }
}
static UBYTE *FrameBuf, *RealScreen;
static int OffClipL, OffClipT, OffClipR, OffClipB;
UBYTE *ScreenNow(void) { return FrameBuf && Screen == FrameBuf ? RealScreen : Screen; }   /* (for WATCHPIX) */
static int OffBegin(void)
{
    if (!Screen) return 0;
    if (!FrameBuf && !(FrameBuf = AllocVec(SCRW * SCRH, MEMF_ANY))) return 0;
    RealScreen = Screen; Screen = FrameBuf;
    /* draw everything into the scratch buffer: OffEnd copies all of v, so a clip left over from other
     * drawing would copy old pictures from the buffer (SimCity's vertical scroll bar came out as stale
     * frame greys with an old second thumb) */
    OffClipL = TextClipL; OffClipT = TextClipT; OffClipR = TextClipR; OffClipB = TextClipB;
    { extern int WatchX; if (WatchX >= 0 && (OffClipL || OffClipT || OffClipR != SCRW || OffClipB != SCRH))
          Log("OffBegin with a clip (%d,%d)-(%d,%d)\n", OffClipL, OffClipT, OffClipR, OffClipB); }
    ClipAll();
    return 1;
}
static void OffEnd(const RgnB *v)
{
    int i, j, y;
    Screen = RealScreen;
    TextClipL = OffClipL; TextClipT = OffClipT; TextClipR = OffClipR; TextClipB = OffClipB;
    for (i = 0; i < v->n; i++) {
        const Band *bd = &v->b[i];
        for (y = bd->t < 0 ? 0 : bd->t; y < bd->b && y < SCRH; y++)
            for (j = 0; j + 1 < bd->n; j += 2) {
                int x0 = bd->x[j] < 0 ? 0 : bd->x[j], x1 = bd->x[j + 1] > SCRW ? SCRW : bd->x[j + 1];
                if (x1 <= x0) continue;
                memcpy(Screen + y * SCRW + x0, FrameBuf + y * SCRW + x0, x1 - x0);
                ScreenDirty(x0, y, x1, y + 1);
            }
    }
}
/* a Platinum title-bar box (12x12): 0 close, 1 zoom, 2 collapse */
static void TBox(int x, int y, int kind)
{
    int lt = RGB8(170, 162, 170), dk = RGB8(81, 77, 81), wh = RGB8(255, 255, 255), fill = RGB8(219, 215, 219);
    HLine(x, x + 12, y, lt); Box(x, y, x + 1, y + 12, lt);
    HLine(x + 1, x + 13, y + 12, wh); Box(x + 12, y + 1, x + 13, y + 13, wh);
    Frame1(x + 1, y + 1, x + 12, y + 12, dk);
    Box(x + 2, y + 2, x + 11, y + 11, fill);
    HLine(x + 2, x + 11, y + 2, wh); Box(x + 2, y + 2, x + 3, y + 11, wh);
    if (kind == 1) Frame1(x + 2, y + 2, x + 8, y + 8, dk);
    else if (kind == 2) { HLine(x + 2, x + 11, y + 5, dk); HLine(x + 2, x + 11, y + 7, dk); }
}
static void DrawDocFrame(ULONG w, int l, int t, int rr, int b, int cl, int ct, int cr, int cb)
{
    int hi = RB(w + W_HILITE) != 0, y;
    int lt = RGB8(219, 215, 219), wh = RGB8(255, 255, 255), gr = RGB8(154, 146, 154), sh = RGB8(195, 186, 195);
    ULONG th = RL(w + W_TITLE);
    Box(l, t, rr, b, lt);
    Frame1(l, t, rr, b, Black());
    HLine(l + 1, rr - 1, t + 1, wh); Box(l + 1, t + 1, l + 2, b - 1, wh);          /* bevel */
    HLine(l + 2, rr - 1, b - 2, gr); Box(rr - 2, t + 2, rr - 1, b - 1, gr);
    HLine(cl - 1, cr + 1, ct - 2, sh);
    Frame1(cl - 1, ct - 1, cr + 1, cb + 1, Black());
    if (hi) {
        int x0 = l + 2, x1 = rr - 2;
        if (RB(w + W_GOAWAY)) x0 = l + 24;
        if (FrameZoom(w)) x1 = rr - 40; else if (DLGWIN(w)) x1 = rr - 2; else x1 = rr - 24;
        for (y = t + 3; y < t + 15; y++) HLine(x0, x1, y, ((y - t) & 1) ? wh : gr);
        if (RB(w + W_GOAWAY)) TBox(l + 8, t + 3, 0);
        if (FrameZoom(w)) TBox(rr - 35, t + 3, 1);
        if (!DLGWIN(w)) TBox(rr - 19, t + 3, 2);       /* (movable dialogs have no collapse box) */
    }
    if (th && RL(th) && RB(RL(th))) {
        UBYTE *s = (UBYTE *)RL(th);
        int tw = MacTextWidth(s + 1, s[0]), tx = (l + rr - tw) / 2, ty = t + 1 + (ct - 2 - t - 1 - TextRawHeight(MFONT)) / 2;
        Box(tx - 4, t + 2, tx + tw + 4, ct - 2, lt);                  /* (4 pixels each side, as Mac OS 8) */
        MacTextDraw(s + 1, s[0], tx, ty, hi ? Black() : RGB8(154, 146, 154));
    }
}
/* the grow box in the content's bottom-right corner (DrawGrowIcon) */
static void DrawGrowBox(ULONG w)
{
    WORD a, b, c, d;
    int x, y, k, lt = RGB8(219, 215, 219), wh = RGB8(255, 255, 255), gr = RGB8(154, 146, 154);
    if (!Screen || !RB(w + W_VIS) || !FrameGrow(w)) return;
    PortGlobal(w, &a, &b, &c, &d);
    x = d - 15; y = c - 15;
    ClipTo(b, a, d, c);
    Box(x, y, d, c, lt);
    HLine(x - 1, d, y - 1, Black()); Box(x - 1, y - 1, x, c, Black());
    if (RB(w + W_HILITE))
        for (k = 0; k < 3; k++) {
            int i, o = 4 + k * 3;
            for (i = 0; i <= o; i++) {
                int px = x + 13 - i, py = y + 13 - o + i;
                if (px >= x && py >= y) { HLine(px, px + 1, py, gr); if (px > x) HLine(px - 1, px, py, wh); }
            }
        }
    ClipAll();
}
static void DrawFrame(ULONG w)
{
    int k = FrameKind(w);
    RgnB v;
    WORD a, b, c, d;
    ULONG s;
    if (k == FR_NONE || !Screen || !RB(w + W_VIS) || !RL(w + W_STRUC) || !(s = RL(RL(w + W_STRUC)))) return;
    FrameVis(w, &v);
    if (!v.n) { RgnFree(&v); return; }
    if (k == FR_WDEF) {
        ULONG clip = RL(WMgrPort + 28);
        RgnEncode(&v, clip);
        CallWDEF(w, 0, 0);                                  /* wDraw */
        QDRgnSet(clip, -32767, -32767, 32767, 32767);
        RgnFree(&v);
        return;
    }
    if (!OffBegin()) { RgnFree(&v); return; }
    PortGlobal(w, &a, &b, &c, &d);
    {
        int l = SW(s + 4), t = SW(s + 2), rr = SW(s + 8), bo = SW(s + 6);
        switch (k) {
        case FR_DOC: case FR_MOVABLE: DrawDocFrame(w, l, t, rr, bo, b, a, d, c); break;
        case FR_ALT: Frame1(l, t, rr - 2, bo - 2, Black()); Box(rr - 2, t + 2, rr, bo, Black()); Box(l + 2, bo - 2, rr, bo, Black()); break;
        default: Frame1(l, t, rr, bo, Black()); break;
        }
    }
    OffEnd(&v);
    RgnFree(&v);
}
/* FindWindow's part code for a global point in window w, 0 if outside */
static int WinPart(ULONG w, WORD v, WORD h)
{
    RgnB s;
    int in;
    ULONG cr = RL(w + W_CONT) ? RL(RL(w + W_CONT)) : 0;
    int incont = cr && v >= SW(cr + 2) && v < SW(cr + 6) && h >= SW(cr + 4) && h < SW(cr + 8);
    if (DLGWIN(w) || !RL(w + W_STRUC) || !RL(RL(w + W_STRUC))) return incont ? 3 : 0;
    RgnDecode(RL(w + W_STRUC), &s); in = RgnContains(&s, v, h); RgnFree(&s);
    if (!in) return 0;
    if (FrameKind(w) == FR_WDEF) {
        static const UBYTE map[7] = { 0, 3, 4, 5, 6, 7, 8 };
        LONG hit = CallWDEF(w, 1, ((ULONG)(UWORD)v << 16) | (UWORD)h);    /* wHit */
        return hit >= 0 && hit <= 6 ? map[hit] : 4;
    }
    if (incont) {
        WORD rc[4];
        memcpy(rc, (const void *)(cr + 2), 8);      /* (one copy: see SBarCtl) */
        if (FrameGrow(w) && RB(w + W_HILITE) && h >= rc[3] - 15 && v >= rc[2] - 15) return 5;   /* inGrow */
        return 3;
    }
    if (FrameZoom(w) && RB(w + W_HILITE) && FrameKind(w) == FR_DOC) {
        WORD sr[4];
        int x, y;
        memcpy(sr, (const void *)(RL(RL(w + W_STRUC)) + 2), 8);
        x = sr[3] - 35; y = sr[0] + 3;
        if (h >= x && h < x + 13 && v >= y && v < y + 13) return Zoomed(w) ? 7 : 8;   /* inZoomIn / inZoomOut */
    }
    if (RB(w + W_GOAWAY) && RB(w + W_HILITE) && (FrameKind(w) == FR_DOC || FrameKind(w) == FR_MOVABLE)) {
        ULONG sr = RL(RL(w + W_STRUC));
        int x = SW(sr + 4) + 8, y = SW(sr + 2) + 3;
        if (h >= x && h < x + 12 && v >= y && v < y + 12) return 6;     /* inGoAway */
    }
    return 4;                                       /* inDrag */
}
/* the screen's colour table changed so that our frame colours now match other entries (SimCity 2000
 * switches palettes between its intro and the start menu): frames and system controls drawn with
 * the old indices are drawn again, as the Mac redraws its windows. Checked from the event calls. */
static WORD CProcID(ULONG h);
static void DrawCtl(ULONG h);
static ULONG FrameSig(void)
{
    static const UBYTE c[][3] = { {0,0,0}, {255,255,255}, {219,215,219}, {154,146,154}, {195,186,195}, {170,162,170},
                                  {81,77,81}, {235,227,235}, {211,207,211}, {203,195,203}, {195,186,255}, {113,0,195}, {136,136,136} };
    ULONG s = 0;
    int i;
    for (i = 0; i < (int)(sizeof c / sizeof c[0]); i++) s = s * 31 + RGB8(c[i][0], c[i][1], c[i][2]);
    return s;
}
static ULONG CtlOwnDef(ULONG c);
static void FramesRecolour(void)
{
    extern ULONG CTSeed;
    static ULONG seed, sig;
    ULONG w, s;
    if (CTSeed == seed || !DocShown) return;
    seed = CTSeed;
    s = FrameSig();
    if (s == sig) return;
    sig = s;
    /* the desktop too: its grey is a colour index, which the program's new colours may have turned into
     * something else (ClarisImpact: a yellow strip beside its window) */
    DeskArea(0, 0, SCRW, SCRH, 0);
    for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT))
        if (RB(w + W_VIS) && !DLGWIN(w)) {
            ULONG h;
            DrawFrame(w); DrawGrowBox(w);
            for (h = RL(w + W_CTLS); h && RL(h); h = RL(RL(h)))            /* (contrlNext at 0) */
                if ((CProcID(h) >> 4) == 1 && !CtlOwnDef(RL(h))) DrawCtl(h);  /* our scroll bars */
        }
}
/* highlighting follows the front window, as ShowWindow/SelectWindow/HideWindow do on the Mac */
static void HiliteFront(void)
{
    ULONG w, f = RL(LM_WindowList);
    while (f && !RB(f + W_VIS)) f = RL(f + W_NEXT);
    for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT)) {
        int want = w == f ? 0xFF : 0;
        if (DLGWIN(w) || RB(w + W_HILITE) == want) continue;
        WB(w + W_HILITE, want);
        if (RB(w + W_VIS)) { DrawFrame(w); DrawGrowBox(w); }
    }
}

static int IsApple(ULONG m) { return RB(m + 14) == 1 && RB(m + 15) == 0x14; }
static int MenuOn(ULONG mh) { return (RL(RL(mh) + 10) & 1) != 0; }
static int ItemOn(ULONG mh, int item) { ULONG f = RL(RL(mh) + 10); return (f & 1) && (item > 31 || (f & (1UL << item))); }

/* lay out the titles: TitleX[i]/TitleW[i] for menus in the bar (submenus get width 0) */
static void LayoutBar(void)
{
    int i, x = 10;
    for (i = 0; i < NumMenus; i++) {
        ULONG m = Menus[i] && RL(Menus[i]) ? RL(Menus[i]) : 0;
        TitleX[i] = x;
        TitleW[i] = 0;
        if (!m || MenuHier[i]) continue;
        /* as Mac OS 8 lays them out in Chicago (Civilization's bar measured in Basilisk): the Apple
         * title 24 wide, the others the text width + 12 with the text 8 in */
        TitleW[i] = IsApple(m) ? 24 : MacTextWidth((UBYTE *)(m + 15), RB(m + 14)) + 12;
        x += TitleW[i];
    }
    TitleX[i] = x;
}
static void DrawTitle(int i, int hi)
{
    ULONG m = RL(Menus[i]);
    int h = MBarH(), bk = hi ? Black() : White(), fg = hi ? White() : Black();
    if (!TitleW[i]) return;
    if (!MenuOn(Menus[i]) && !hi) fg = Gray();
    Box(TitleX[i], 0, TitleX[i] + TitleW[i], h - 1, bk);
    if (IsApple(m)) Glyph(AppleBits, 14, TitleX[i] + 7, (h - 14) / 2, fg);
    else MacTextDraw((UBYTE *)(m + 15), RB(m + 14), TitleX[i] + 8, (h -TextRawHeight(MFONT)) / 2, fg);
}
static void DrawBar(void)
{
    int i, h = MBarH();
    if (h <= 0 || !Screen) return;
    LayoutBar();
    Box(0, 0, SCRW, h - 1, White());
    HLine(0, SCRW, h - 1, Black());
    for (i = 0; i < NumMenus; i++) if (TitleW[i]) DrawTitle(i, i == HiliteIdx);
}
static ULONG T_DrawMenuBar(Regs *r, ULONG sp) { DrawBar(); return sp; }
static void Hilite(int idx)
{
    if (idx == HiliteIdx) return;
    if (HiliteIdx >= 0 && HiliteIdx < NumMenus && MBarH() > 0) DrawTitle(HiliteIdx, 0);
    HiliteIdx = idx;
    /* TheMenu ($A26): the highlighted menu's ID. Photoshop 4 reads it to know whether to call
     * HiliteMenu(0) after a command */
    WW(0xA26, idx >= 0 && idx < NumMenus && Menus[idx] && RL(Menus[idx]) ? SW(RL(Menus[idx])) : 0);
    if (idx >= 0 && MBarH() > 0) DrawTitle(idx, 1);
}
static ULONG T_HiliteMenu(Regs *r, ULONG sp)
{
    WORD id = SW(sp);
    if (MBarH() > 0) LayoutBar();
    Hilite(id ? MenuIndex(id) : -1);
    return sp + 2;
}

/* a pull-down menu on screen, with the pixels it covers saved: [0] the menu, [1] a submenu of it
 * (hierarchical item: command key 0x1B, the mark byte is the submenu's ID). The functions below
 * work on the one P points to. */
typedef struct { int idx, l, t, r, b, n, cur, own; UBYTE *save; ULONG mh; } PDT;
static PDT PDs[2] = { { -1 }, { -1 } };
static PDT *P = &PDs[0];
#define PD (*P)
static const UWORD SubBits[9] = { 0x8000, 0xC000, 0xE000, 0xF000, 0xF800, 0xF000, 0xE000, 0xC000, 0x8000 };
static int ItemTop(int item) { return PD.t + 1 + (item - 1) * ITEMH; }
static int ItemTop0(int item) { return PDs[0].t + 1 + (item - 1) * ITEMH; }
static void DrawItem(int item, int hi)
{
    ULONG mh = PD.mh, p = ItemAddr(mh, item, 0);
    int y = ItemTop(item), len, on, bk, fg;
    if (!p) return;
    len = RB(p);
    on = ItemOn(mh, item) && !(len && RB(p + 1) == '-');
    bk = hi && on ? Black() : White();
    fg = hi && on ? White() : on ? Black() : Gray();
    Box(PD.l + 1, y, PD.r - 1, y + ITEMH, bk);
    if (len && RB(p + 1) == '-') { int x; for (x = PD.l + 1; x < PD.r - 1; x += 2) HLine(x, x + 1, y + ITEMH / 2, Gray()); return; }
    if (RB(p + 3 + len) == 0x12 && RB(p + 2 + len) != 0x1B) Glyph(CheckBits, 9, PD.l + 3, y + 3, fg);
    MacTextDraw((UBYTE *)(p + 1), len, PD.l + 20, y + (ITEMH - TextRawHeight(MFONT)) / 2, fg);
    if (RB(p + 2 + len) == 0x1B) Glyph(SubBits, 9, PD.r - 16, y + 3, fg);      /* submenu arrow */
    else if (RB(p + 2 + len) > 0x20) {
        UBYTE k = RB(p + 2 + len);
        Glyph(CmdBits, 9, PD.r - 34, y + 3, fg);
        TextRaw(&k, 1, PD.r - 21, y + (ITEMH - TextRawHeight(MFONT)) / 2, fg, MFONT, 1);
    }
}
/* A menu whose menuProc is the program's own MDEF (not Execintosh's stand-in): the program draws and
 * tracks it. Microsoft Word 5.1 does this for all its menus - the Command keys, the greyed-out items
 * and the styled ones exist only in its MDEF. Messages: 0 draw, 1 choose, 2 size.
 * MDEF(message, theMenu, VAR menuRect, hitPt, VAR whichItem) */
static ULONG StdMDEFH;                      /* the system's MDEF as a handle (StdMDEFHandle) */
extern ULONG TrapStub(UWORD);
static int OwnMDEF(ULONG mh)
{
    ULONG proc = (mh && RL(mh)) ? RL(RL(mh) + 6) : 0;
    return proc && proc != StubMDEF() && proc != StdMDEFH && !(proc & 1) && RL(proc) && !(RL(proc) & 1);
}
static void CallMDEF(ULONG mh, int msg, int t, int l, int b, int r, int v, int h, WORD *which)
{
    UWORD a[9];
    WORD rc[4];
    ULONG proc = RL(RL(mh) + 6), save = QDThePort();
    rc[0] = t; rc[1] = l; rc[2] = b; rc[3] = r;
    a[0] = (ULONG)which >> 16; a[1] = (ULONG)which;           /* lowest address = last argument */
    a[2] = v; a[3] = h;
    a[4] = (ULONG)rc >> 16; a[5] = (ULONG)rc;
    a[6] = mh >> 16; a[7] = mh;
    a[8] = msg;
    MMSetFlags(proc, MPF_LOCK, 0);
    QDSetPort(WMgrPort);
    if (msg != 2 && RL(WMgrPort + 28)) QDRgnSet(RL(WMgrPort + 28), t, l, b, r);    /* drawing stays inside the menu */
    Call68kStack(RL(proc), (ULONG)a, 18);
    if (RL(WMgrPort + 28)) QDRgnSet(RL(WMgrPort + 28), -32767, -32767, 32767, 32767);
    QDSetPort(save);
}
static WORD OwnWhich[2];                    /* the item the MDEF has highlighted, per pull-down */
/* the item of an own-MDEF pull-down under the mouse: the MDEF says, and moves its highlight */
static int OwnChoose(PDT *p, int mx, int my)
{
    WORD *w = &OwnWhich[p == &PDs[1]];
    if (p->idx < 0) return 0;
    CallMDEF(p->mh, 1, p->t + 1, p->l + 1, p->b - 2, p->r - 2, my, mx, w);
    p->cur = *w;
    return *w;
}
static void ClosePD(void)
{
    int y;
    if (PD.idx < 0) return;
    if (PD.save) {
        for (y = PD.t; y < PD.b; y++) memcpy(Screen + y * SCRW + PD.l, PD.save + (y - PD.t) * (PD.r - PD.l), PD.r - PD.l);
        ScreenDirty(PD.l, PD.t, PD.r, PD.b);
        FreeVec(PD.save);
    }
    PD.save = 0;
    PD.idx = -1;
}
/* menu mh at (l, t) on the screen; idx = its place in the bar (MAXMENUS for a pop-up) */
static void OpenPDAt(ULONG mh, int l, int t, int idx, int minw)
{
    ULONG p;
    int i, w = minw > 60 ? minw : 60, y;
    ClosePD();
    if (!mh || !RL(mh)) return;
    PD.n = CountItems(mh);
    if (!PD.n) return;
    for (i = 1; i <= PD.n; i++) {
        int iw;
        p = ItemAddr(mh, i, 0);
        iw = MacTextWidth((UBYTE *)(p + 1), RB(p)) + 20 + (RB(p + 2 + RB(p)) > 0x20 ? 37 : 12);  /* Mac OS 8's margins */
        if (iw > w) w = iw;
    }
    PD.idx = idx; PD.cur = 0; PD.mh = mh; PD.own = 0;
    PD.l = l; PD.t = t;
    if (OwnMDEF(mh)) {
        /* the program's MDEF sizes and draws it; the frame and the shadow are the Menu Manager's */
        WORD none = 0;
        int mw, mhh;
        CallMDEF(mh, 2, 0, 0, 0, 0, 0, 0, &none);
        mw = SW(RL(mh) + 2); mhh = SW(RL(mh) + 4);
        if (mw > 0 && mhh > 0 && mw < SCRW && mhh < SCRH) {
            if (mw < minw) mw = minw;
            PD.own = 1;
            if (PD.l + mw + 3 > SCRW) PD.l = SCRW - mw - 3;
            if (PD.l < 0) PD.l = 0;
            if (PD.t + mhh + 3 > SCRH) PD.t = SCRH - mhh - 3;
            if (PD.t < 0) PD.t = 0;
            PD.r = PD.l + mw + 3; PD.b = PD.t + mhh + 3;
            PD.save = AllocVec((ULONG)(PD.r - PD.l) * (PD.b - PD.t), MEMF_ANY);
            if (PD.save) for (y = PD.t; y < PD.b; y++) memcpy(PD.save + (y - PD.t) * (PD.r - PD.l), Screen + y * SCRW + PD.l, PD.r - PD.l);
            Box(PD.l, PD.t, PD.r - 1, PD.b - 1, Black());
            Box(PD.l + 1, PD.t + 1, PD.r - 2, PD.b - 2, White());
            HLine(PD.l + 2, PD.r, PD.b - 1, Black());
            for (y = PD.t + 2; y < PD.b; y++) HLine(PD.r - 1, PD.r, y, Black());
            ScreenDirty(PD.l, PD.t, PD.r, PD.b);
            OwnWhich[P == &PDs[1]] = 0;
            CallMDEF(mh, 0, PD.t + 1, PD.l + 1, PD.b - 2, PD.r - 2, 0, 0, &none);
            return;
        }
    }
    if (PD.l + w + 1 > SCRW) PD.l = SCRW - w - 1;
    if (PD.l < 0) PD.l = 0;
    if (PD.t + PD.n * ITEMH + 3 > SCRH) PD.t = SCRH - PD.n * ITEMH - 3;
    if (PD.t < 0) PD.t = 0;
    PD.r = PD.l + w + 1;                            /* +1: shadow */
    PD.b = PD.t + PD.n * ITEMH + 3;
    if (PD.b > SCRH) PD.b = SCRH;
    PD.save = AllocVec((ULONG)(PD.r - PD.l) * (PD.b - PD.t), MEMF_ANY);
    if (PD.save) for (y = PD.t; y < PD.b; y++) memcpy(PD.save + (y - PD.t) * (PD.r - PD.l), Screen + y * SCRW + PD.l, PD.r - PD.l);
    PD.r--; PD.b--;                                 /* the box; the shadow is right/below */
    Box(PD.l, PD.t, PD.r, PD.b, Black());
    for (i = 1; i <= PD.n; i++) DrawItem(i, 0);
    HLine(PD.l + 1, PD.r - 1, PD.b - 1, White());
    HLine(PD.l + 2, PD.r + 1, PD.b, Black());
    for (y = PD.t + 2; y <= PD.b; y++) HLine(PD.r, PD.r + 1, y, Black());
    PD.r++; PD.b++;
}
static void OpenPD(int idx) { OpenPDAt(Menus[idx], TitleX[idx] - 1, MBarH() - 1, idx, 0); }

/* the item of the pull-down p under (mx, my), 0 if none */
static int ItemAt(PDT *p, int mx, int my)
{
    int item;
    if (p->idx < 0 || mx <= p->l || mx >= p->r - 2 || my <= p->t || my >= p->b - 3) return 0;
    item = (my - p->t - 1) / ITEMH + 1;
    return item > p->n ? 0 : item;
}
/* the submenu's ID when item of menu mh is hierarchical (and enabled), else 0 */
static int SubID(ULONG mh, int item)
{
    ULONG p = item ? ItemAddr(mh, item, 0) : 0;
    if (!p || RB(p + 2 + RB(p)) != 0x1B || !ItemOn(mh, item)) return 0;
    return RB(p + 3 + RB(p));
}
static void Hover(PDT *p, int item)
{
    PDT *save = P;
    P = p;
    if (PD.own) { P = save; return; }            /* its MDEF moved the highlight (OwnChoose) */
    if (PD.idx >= 0 && item != PD.cur) {
        if (PD.cur) DrawItem(PD.cur, 0);
        PD.cur = item;
        if (item) DrawItem(item, 1);
    }
    P = save;
}
static void CloseSub(void) { P = &PDs[1]; ClosePD(); P = &PDs[0]; }

/* The system's menu definition, 'MDEF' 0, as a callable procedure (res.c gives its handle to GetResource).
 * Microsoft Excel 4.0 puts its own MDEF into every menu (it shows the item's help in the status bar) and
 * passes each message on to the system's; with no 'MDEF' 0 it called through a nil handle and the
 * first mouse-down in the menu bar crashed.
 * MDEF(message, theMenu, VAR menuRect, hitPt, VAR whichItem): 0 draw, 1 choose, 2 size */
#define STDMDEF 0xAB86
static int StdMenuWidth(ULONG mh, int n)
{
    int i, w = 60;
    for (i = 1; i <= n; i++) {
        ULONG p = ItemAddr(mh, i, 0);
        int iw;
        if (!p) break;
        iw = MacTextWidth((UBYTE *)(p + 1), RB(p)) + 20 + (RB(p + 2 + RB(p)) > 0x20 ? 37 : 12);
        if (iw > w) w = iw;
    }
    return w;
}
static ULONG T_StdMDEF(Regs *r, ULONG sp)
{
    ULONG which = RL(sp), rc = RL(sp + 8), mh = RL(sp + 12);
    WORD v = SW(sp + 4), h = SW(sp + 6), msg = SW(sp + 16);
    PDT pd, *save = P;
    if (!mh || !RL(mh)) return sp + 18;
    memset(&pd, 0, sizeof pd);
    pd.mh = mh; pd.n = CountItems(mh); pd.idx = MAXMENUS;
    if (msg == 2) {
        WW(RL(mh) + 2, StdMenuWidth(mh, pd.n) - 2);
        WW(RL(mh) + 4, pd.n * ITEMH);
        return sp + 18;
    }
    if (!rc || !Screen) return sp + 18;
    /* DrawItem fills from l + 1 to r - 1, the first item at t + 1 */
    pd.t = SW(rc) - 1; pd.l = SW(rc + 2) - 1; pd.b = SW(rc + 4); pd.r = SW(rc + 6) + 1;
    P = &pd;
    if (msg == 0) {
        int i;
        for (i = 1; i <= pd.n; i++) if (ItemTop(i) + ITEMH <= SCRH) DrawItem(i, 0);
    } else if (msg == 1 && which) {
        int item = 0, old = SW(which);
        if (h >= SW(rc + 2) && h < SW(rc + 6) && v >= SW(rc) && v < SW(rc + 4)) {
            item = (v - SW(rc)) / ITEMH + 1;
            if (item > pd.n) item = 0;
        }
        if (item) {
            ULONG p = ItemAddr(mh, item, 0);
            if (!p || !ItemOn(mh, item) || (RB(p) && RB(p + 1) == '-')) item = 0;
        }
        if (item != old) {
            if (old > 0 && old <= pd.n) DrawItem(old, 0);
            if (item) DrawItem(item, 1);
            WW(which, item);
        }
    }
    P = save;
    return sp + 18;
}
ULONG StdMDEFHandle(void)
{
    if (!StdMDEFH) {
        ULONG h = MMNewHandle(6, 0);
        if (!h) return 0;
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDMDEF));   /* jmp (abs).l */
        MMSetFlags(h, MPF_LOCK, 0);
        CacheClearU();
        StdMDEFH = h;
    }
    return StdMDEFH;
}
/* MenuSelect(startPt): track the mouse over the bar and the pull-downs until the button goes up;
 * a hierarchical item opens its submenu at the menu's right edge, level with the item */
static ULONG T_MenuSelect(Regs *r, ULONG sp)
{
    ULONG result = 0;
    int h = MBarH(), idx = -1, subof = 0;
    if (h <= 0 || !Screen) { WL(sp + 4, 0); return sp + 4; }
    {   /* WINDOW mode: the user opened the Intuition menus (right button) and the program got a mouse-down
         * in its menu bar for it; the pick comes from Intuition */
        extern int InputMenuSelect(ULONG *pick);
        if (InputMenuSelect(&result)) {
            Log("MenuSelect (Intuition menus) -> menu %d item %d\n", (int)(result >> 16), (int)(result & 0xFFFF));
            WL(sp + 4, result);
            return sp + 4;
        }
    }
    LayoutBar();
    for (;;) {
        ULONG mp = RL(LM_Mouse);
        WORD my = (WORD)(mp >> 16), mx = (WORD)mp;
        int i, item = 0, sitem = 0, insub = PDs[1].idx >= 0 && mx > PDs[1].l && mx < PDs[1].r - 2 && my > PDs[1].t && my < PDs[1].b - 3;
        if (my < h) {
            int t = -1;
            for (i = 0; i < NumMenus; i++) if (TitleW[i] && mx >= TitleX[i] && mx < TitleX[i] + TitleW[i]) t = i;
            if (t >= 0 && t != idx) { CloseSub(); subof = 0; ClosePD(); idx = t; Hilite(idx); OpenPD(idx); }
        } else if (insub) {
            item = PDs[0].cur;                      /* its parent item stays highlighted */
            sitem = PDs[1].own ? OwnChoose(&PDs[1], mx, my) : ItemAt(&PDs[1], mx, my);
        } else item = PDs[0].own ? OwnChoose(&PDs[0], mx, my) : ItemAt(&PDs[0], mx, my);
        if (!insub && item != subof && subof) { CloseSub(); subof = 0; }
        Hover(&PDs[0], item);
        if (item && !subof) {
            int id = SubID(PDs[0].mh, item), k = id ? MenuIndex(id) : -1;
            if (k >= 0) {
                P = &PDs[1];
                OpenPDAt(Menus[k], PDs[0].r - 3, ItemTop0(item) - 1, MAXMENUS, 0);
                P = &PDs[0];
                if (PDs[1].idx >= 0) subof = item;
            }
        }
        if (subof) Hover(&PDs[1], sitem);
        if (!InputButton()) {
            PDT *c = insub ? &PDs[1] : &PDs[0];
            int cur = insub ? sitem : PDs[0].cur;
            if (c->idx >= 0 && cur && !(c == &PDs[0] && SubID(c->mh, cur))) {
                ULONG p = ItemAddr(c->mh, cur, 0);
                if (p && ItemOn(c->mh, cur) && !(RB(p) && RB(p + 1) == '-'))
                    result = ((ULONG)(UWORD)SW(RL(c->mh)) << 16) | cur;
            }
            break;
        }
        DisplayRefresh(1);
        Delay(1);
    }
    CloseSub();
    ClosePD();
    if (!result) Hilite(-1);                        /* a chosen menu stays highlighted until HiliteMenu(0) */
    DisplayRefresh(1);
    Log("MenuSelect -> menu %d item %d\n", (int)(result >> 16), (int)(result & 0xFFFF));
    WL(sp + 4, result);
    return sp + 4;
}
/* PopUpMenuSelect(menu, top, left, popUpItem): the menu at (left, top) with that item under the
 * mouse, tracked until the button goes up; menuID << 16 | item, or 0 */
static ULONG PopUpSel(ULONG mh, WORD top, WORD left, WORD item, int minw);
static ULONG T_PopUpMenuSelect(Regs *r, ULONG sp)
{
    WL(sp + 10, PopUpSel(RL(sp + 6), SW(sp + 4), SW(sp + 2), SW(sp), 0));
    return sp + 10;
}
static ULONG PopUpSel(ULONG mh, WORD top, WORD left, WORD item, int minw)   /* minw: at least this wide */
{
    ULONG result = 0;
    if (!mh || !RL(mh) || !Screen) return 0;
    OpenPDAt(mh, left, top - 1 - (item > 0 ? (item - 1) * ITEMH : 0), MAXMENUS, minw);
    if (PD.idx < 0) return 0;
    for (;;) {
        ULONG mp = RL(LM_Mouse);
        WORD my = (WORD)(mp >> 16), mx = (WORD)mp;
        int it = 0;
        if (mx > PD.l && mx < PD.r - 2 && my > PD.t && my < PD.b - 3) {
            it = (my - PD.t - 1) / ITEMH + 1;
            if (it > PD.n) it = 0;
        }
        if (it != PD.cur) { if (PD.cur) DrawItem(PD.cur, 0); PD.cur = it; if (it) DrawItem(it, 1); }
        if (!InputButton()) {
            if (PD.cur) {
                ULONG p = ItemAddr(mh, PD.cur, 0);
                if (p && ItemOn(mh, PD.cur) && !(RB(p) && RB(p + 1) == '-')) result = ((ULONG)(UWORD)SW(RL(mh)) << 16) | PD.cur;
            }
            break;
        }
        DisplayRefresh(1);
        Delay(1);
    }
    ClosePD();
    DisplayRefresh(1);
    Log("PopUpMenuSelect menu %d -> item %d\n", SW(RL(mh)), (int)(result & 0xFFFF));
    return result;
}

/* MenuKey(ch): the enabled item with that command key */
static ULONG T_MenuKey(Regs *r, ULONG sp)
{
    UBYTE ch = RB(sp + 1);
    int i, j;
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    /* right to left, as the Menu Manager does: Warcraft has Command-P on both Edit (Preferences)
     * and Game (Pause), and on the Mac Command-P pauses */
    for (i = NumMenus - 1; i >= 0; i--) {
        ULONG mh = Menus[i];
        int n;
        if (!mh || !RL(mh)) continue;
        n = CountItems(mh);
        for (j = 1; j <= n; j++) {
            ULONG p = ItemAddr(mh, j, 0);
            UBYTE k = RB(p + 2 + RB(p));
            if (k >= 'a' && k <= 'z') k -= 32;
            if (k == ch && k > 0x20 && ItemOn(mh, j)) {
                if (MBarH() > 0) { LayoutBar(); Hilite(i); }
                WL(sp + 2, ((ULONG)(UWORD)SW(RL(mh)) << 16) | j);
                Log("MenuKey '%c' -> menu %d item %d\n", ch, SW(RL(mh)), j);
                return sp + 2;
            }
        }
    }
    WL(sp + 2, 0);
    return sp + 2;
}
static void SetEnable(ULONG mh, int item, int on)
{
    ULONG m;
    if (!mh || !(m = RL(mh)) || item < 0 || item > 31) return;
    if (on) WL(m + 10, RL(m + 10) | (1UL << item)); else WL(m + 10, RL(m + 10) & ~(1UL << item));
}
static ULONG T_EnableItem(Regs *r, ULONG sp) { SetEnable(RL(sp + 2), SW(sp), 1); return sp + 6; }
static ULONG T_DisableItem(Regs *r, ULONG sp) { SetEnable(RL(sp + 2), SW(sp), 0); return sp + 6; }
static ULONG T_CheckItem(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 4), SW(sp + 2), 0);
    if (p) WB(p + RB(p) + 3, RB(sp) ? 0x12 : 0);
    return sp + 8;
}
static ULONG T_SetItemMark(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 4), SW(sp + 2), 0);
    if (p) WB(p + RB(p) + 3, RB(sp + 1));
    return sp + 8;
}
static ULONG T_SetItemIcon(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 4), SW(sp + 2), 0);
    if (p) WB(p + RB(p) + 1, RB(sp + 1));
    return sp + 8;
}
/* SetControlAction(ctl, proc): contrlAction (SimLife) */
static ULONG T_SetControlAction(Regs *r, ULONG sp) { ULONG c = RL(sp + 4); if (c && RL(c)) WL(RL(c) + 32, RL(sp)); return sp + 8; }
static ULONG T_GetItemMark(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 6), SW(sp + 4), 0);
    WW(RL(sp), p ? RB(p + RB(p) + 3) : 0);
    return sp + 10;
}
static ULONG T_SetItemCmd(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 4), SW(sp + 2), 0);
    if (p) WB(p + RB(p) + 2, RB(sp + 1));
    return sp + 8;
}
static ULONG T_GetItemCmd(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 6), SW(sp + 4), 0);
    WW(RL(sp), p ? RB(p + RB(p) + 2) : 0);
    return sp + 10;
}
static ULONG T_SetItemStyle(Regs *r, ULONG sp)
{
    /* the style in either byte, as TextFace: Pascal callers put it in the high one, C (StyleParameter,
     * a short) in the low one - Photoshop 4.0's Mercutio menus mark Shift/Option items with it, and
     * without them its Cmd-S matched no item at all */
    extern UBYTE StyleArg(Regs *r, UWORD v);            /* (which byte: from the push before the trap) */
    ULONG p = ItemAddr(RL(sp + 4), SW(sp + 2), 0);
    if (p) WB(p + RB(p) + 4, StyleArg(r, RW(sp)));
    return sp + 8;
}
static ULONG T_GetItemStyle(Regs *r, ULONG sp)   /* (theMenu, item, VAR chStyle) */
{
    ULONG p = ItemAddr(RL(sp + 6), SW(sp + 4), 0);
    UBYTE st = p ? RB(p + RB(p) + 4) : 0;
    /* a C wrapper (Photoshop 4.0's popup CDEF) passes the 2 bytes it reserved right above the arguments
     * and reads them back as a word, the style in the low byte: the whole word then (its junk low byte
     * drew "RGB Color" in italics). Otherwise the byte, as Pascal callers have it. */
    if (RL(sp) == sp + 10) WW(sp + 10, st);
    else WB(RL(sp), st);
    return sp + 10;
}
static ULONG T_SetMenuItemText(Regs *r, ULONG sp)
{
    ULONG mh = RL(sp + 6), m, p, sz;
    WORD item = SW(sp + 4);
    UBYTE *s = (UBYTE *)RL(sp);
    int old, diff;
    if (!(p = ItemAddr(mh, item, 0))) return sp + 10;
    m = RL(mh);
    old = RB(p);
    diff = s[0] - old;
    sz = MMGetHandleSize(mh);
    if (diff > 0 && MMSetHandleSize(mh, sz + diff)) return sp + 10;
    m = RL(mh);
    p = ItemAddr(mh, item, 0);
    if ((LONG)(sz - (p + 1 + old - m)) < 0) {          /* the item list runs past the handle: leave it */
        Log("SetMenuItemText: menu %d item %d lies past the end of its handle (%ld bytes)\n", SW(m), item, sz);
        if (diff > 0) MMSetHandleSize(mh, sz);
        return sp + 10;
    }
    memmove((void *)(p + 1 + s[0]), (void *)(p + 1 + old), sz - (p + 1 + old - m));
    memcpy((void *)p, s, s[0] + 1);
    if (diff < 0) MMSetHandleSize(mh, sz + diff);
    return sp + 10;
}
static ULONG T_GetMenuItemText(Regs *r, ULONG sp)
{
    ULONG p = ItemAddr(RL(sp + 6), SW(sp + 4), 0);
    if (p) PString(RL(sp), (UBYTE *)p); else WB(RL(sp), 0);
    return sp + 10;
}
/* CalcMenuSize(menu): menuWidth and menuHeight as Execintosh draws the menu (OpenPDAt). Photoshop 4.0's
 * popup CDEF sizes its box from them; with zeros its Format popup was an empty stub */
static ULONG T_CalcMenuSize(Regs *r, ULONG sp)
{
    ULONG mh = RL(sp), p;
    int i, n, w = 60;
    if (!mh || !RL(mh)) return sp + 4;
    n = CountItems(mh);
    for (i = 1; i <= n; i++) {
        int iw;
        p = ItemAddr(mh, i, 0);
        iw = MacTextWidth((UBYTE *)(p + 1), RB(p)) + 20 + (RB(p + 2 + RB(p)) > 0x20 ? 37 : 12);
        if (iw > w) w = iw;
    }
    WW(RL(mh) + 2, w); WW(RL(mh) + 4, n * ITEMH);
    return sp + 4;
}
static ULONG T_CountMItems(Regs *r, ULONG sp) { WW(sp + 4, RL(sp) ? CountItems(RL(sp)) : 0); return sp + 4; }
static ULONG T_DeleteMenuItem(Regs *r, ULONG sp)
{
    ULONG mh = RL(sp + 2), p = ItemAddr(mh, SW(sp), 0), m, sz, len;
    if (!p) return sp + 6;
    m = RL(mh); sz = MMGetHandleSize(mh); len = RB(p) + 5;
    memmove((void *)p, (void *)(p + len), sz - (p + len - m));
    MMSetHandleSize(mh, sz - len);
    return sp + 6;
}

/* ---- Dialog Manager ---- */

#define D_ITEMS 156
#define D_TEXTH 160
#define D_EDIT 164
#define D_DEF 168

static ULONG DItem(ULONG dlg, int n, ULONG *type, ULONG *rect)
{
    ULONG ih = RL(dlg + D_ITEMS), p;
    int i, cnt;
    if (!ih || !RL(ih)) return 0;
    p = RL(ih);
    cnt = SW(p) + 1;
    if (n < 1 || n > cnt) return 0;
    p += 2;
    for (i = 1; i < n; i++) p += 14 + ((RB(p + 13) + 1) & ~1);
    if (type) *type = p + 12;
    if (rect) *rect = p + 4;
    return p;
}
/* Dialogs are drawn by Execintosh straight into the screen (frame, standard controls, static and edit
 * text, icons, pictures; user items call the program's procedure). The pixels under a shown dialog
 * are saved and put back when it goes away. DialogSelect, ModalDialog (with the program's filter
 * procedure) and Alerts track the mouse and keys like the Mac. The startup-options dialog (DLOG 137,
 * Mac display settings) is answered OK at once, as before. */

#define C_NEXT 0
#define C_OWNER 4
#define C_RECT 8
#define C_VIS 16
#define C_HILITE 17
#define C_DEFPROC 24
#define drawCntl 0
#define testCntl 1
#define initCntl 3
#define dispCntl 4
static ULONG NewCtl(ULONG win, ULONG rect, const UBYTE *title, int vis, WORD val, WORD min, WORD max, WORD proc, ULONG ref);
static void DrawCtl(ULONG h);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
void QDSetPort(ULONG p);
void QDDrawPicture(ULONG pich, ULONG dst);
int WinNextEvent(ULONG e, UWORD mask);
int InputEvent(ULONG e, UWORD mask, int peek);
UWORD InputMods(void);
void TimeRun(void);
extern volatile UBYTE TimePoll;
static UBYTE ParamStr[4][256];

/* control colours from an 'ictb' (cctb: frame, body, text) */
#define MAXCC 32
static struct { ULONG h; UWORD c[3][3]; } CC[MAXCC];
static int CCIdx(ULONG h) { int i; for (i = 0; i < MAXCC; i++) if (CC[i].h == h) return i; return -1; }
static int RGBIdx(const UWORD *c) { return Color2Idx(c[0], c[1], c[2]); }
static ULONG StartupDlg;        /* DLOG 137: answered OK at once */

static int DSIdx(ULONG w) { int i; for (i = 0; i < MAXDLG; i++) if (DS[i].w == w) return i; return -1; }
static int IsDlg(ULONG w) { return w && SW(w + W_KIND) == 2; }
static ULONG FrontVis(void) { ULONG w = RL(LM_WindowList); while (w && !RB(w + W_VIS)) w = RL(w + W_NEXT); return w; }
/* local coordinates of window w to global (screen) and back */
/* (a port whose pixmap is not the screen - ClarisWorks draws its window into an offscreen pixmap with
 * SetPortPix and calls Draw1Control there - has the offscreen's bounds: Execintosh draws its own controls
 * on the screen, so the window's place on the screen is taken from its content region instead; the
 * scroll bars were drawn a second time in the middle of the window) */
static void L2G(ULONG w, int *x, int *y)
{
    ULONG pm = WinMap(w), cr = RL(w + W_CONT), sb = RL(LM_ScrnBase), b = RL(pm);
    if ((b < sb || b >= sb + (ULONG)RW(0x106) * ScrH) && cr && RL(cr)) {
        *x += SW(RL(cr) + 4) - SW(w + 18); *y += SW(RL(cr) + 2) - SW(w + 16);
        return;
    }
    *x -= SW(pm + 8); *y -= SW(pm + 6);
}
static void G2L(ULONG w, int *x, int *y) { ULONG pm = WinMap(w); *x += SW(pm + 8); *y += SW(pm + 6); }
static void RectG(ULONG w, ULONG rect, int *l, int *t, int *rr, int *b)
{
    *l = SW(rect + 2); *t = SW(rect); *rr = SW(rect + 6); *b = SW(rect + 4);
    L2G(w, l, t); L2G(w, rr, b);
}
static void Frame1(int l, int t, int rr, int b, int c)
{
    HLine(l, rr, t, c); HLine(l, rr, b - 1, c);
    for (; t < b; t++) { HLine(l, l + 1, t, c); HLine(rr - 1, rr, t, c); }
}

/* text in the dialog font, wrapped to the rectangle; ^0-^3 replaced by ParamText; WrapJust 1 centres
 * each line, -1 sets it flush right (TETextBox) */
static int WrapJust;
static void WrapText(const UBYTE *s, int n, int l, int t, int rr, int b, int c, int subst)
{
    UBYTE buf[600];
    int len = 0, i, y = t, lh = 16;
    for (i = 0; i < n && len < 590; i++) {
        if (subst && s[i] == '^' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '3') {
            const UBYTE *p = ParamStr[s[i + 1] - '0'];
            int k;
            for (k = 1; k <= p[0] && len < 590; k++) buf[len++] = p[k];
            i++;
        } else buf[len++] = s[i];
    }
    i = 0;
    while (i < len && y + lh <= b + 4) {
        int st = i, lastsp = -1, j;
        for (j = i; j < len && buf[j] != '\r'; j++) {
            if (buf[j] == ' ') lastsp = j;
            if (MacTextWidth(buf + st, j - st + 1) > rr - l && j > st) break;
        }
        if (j < len && buf[j] != '\r' && lastsp > st) j = lastsp;
        if (WrapJust) {
            int w = MacTextWidth(buf + st, j - st);
            MacTextDraw(buf + st, j - st, WrapJust == 1 ? l + (rr - l - w) / 2 : rr - w, y, c);
        } else MacTextDraw(buf + st, j - st, l, y, c);
        y += lh;
        i = j;
        if (i < len && (buf[i] == ' ' || buf[i] == '\r')) i++;
    }
}

/* the standard controls (system CDEF 0): push button, check box, radio button */
static const UWORD RadioBits[12] = { 0x0F00, 0x30C0, 0x4020, 0x4020, 0x8010, 0x8010, 0x8010, 0x8010, 0x4020, 0x4020, 0x30C0, 0x0F00 };
static const UWORD RadioDot[12] = { 0, 0, 0, 0x0F00, 0x1F80, 0x1F80, 0x1F80, 0x1F80, 0x0F00, 0, 0, 0 };
static LONG StdCtl(ULONG h, int msg, LONG param, int var)
{
    ULONG c = RL(h), w = RL(c + C_OWNER);
    int l, t, rr, b, kind = var & 7, hi = RB(c + C_HILITE), on = SW(c + 18), fg, bk, tw, ty;
    const UBYTE *title = (const UBYTE *)(c + 40);
    /* useWFont (variation 8): the title in the window's font, not the system font (Photoshop 3.0's
     * palettes: Geneva 9) */
    int font = (var & 8) && SW(w + 68) > 0 && SW(w + 74) > 0 && SW(w + 74) < 128 ? SW(w + 68) * 256 + SW(w + 74) : MFONT;
    if (msg == testCntl) {
        WORD v = param >> 16, hh = param;
        if (v >= SW(c + 8) && v < SW(c + 12) && hh >= SW(c + 10) && hh < SW(c + 14)) return kind == 0 ? 10 : 11;
        return 0;
    }
    if (msg != drawCntl || !RB(c + C_VIS) || !Screen || !RB(w + W_VIS)) return 0;     /* hidden window: clipped away */
    RectG(w, c + C_RECT, &l, &t, &rr, &b);
    { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }    /* inside its window */
    {
        int k = CCIdx(h), fr;
        bk = k >= 0 ? RGBIdx(CC[k].c[1]) : White();
        fg = hi == 255 ? Gray() : k >= 0 ? RGBIdx(CC[k].c[2]) : Black();
        fr = k >= 0 ? RGBIdx(CC[k].c[0]) : Black();
        ty = t + (b - t - TextRawHeight(font)) / 2;
    if (kind == 0) {
        int inv = hi && hi != 255;
        Box(l + 1, t + 1, rr - 1, b - 1, inv ? fg : bk);
        HLine(l + 2, rr - 2, t, fr); HLine(l + 2, rr - 2, b - 1, fr);
        Box(l, t + 2, l + 1, b - 2, fr); Box(rr - 1, t + 2, rr, b - 2, fr);
        HLine(l + 1, l + 2, t + 1, fr); HLine(rr - 2, rr - 1, t + 1, fr);
        HLine(l + 1, l + 2, b - 2, fr); HLine(rr - 2, rr - 1, b - 2, fr);
        { UBYTE tb[256]; tw = TextRawWidth(tb, MacText(title + 1, title[0], tb), font, 1); }
        { UBYTE tb[256]; TextRaw(tb, MacText(title + 1, title[0], tb), l + (rr - l - tw) / 2, ty, inv ? bk : fg, font, font == MFONT); }
    } else {
        int bx = l + 2, by = t + (b - t - 12) / 2;
        Box(l, t, rr, b, bk);
        if (kind == 1) {
            Frame1(bx, by, bx + 12, by + 12, fg);
            if (hi && hi != 255) Frame1(bx + 1, by + 1, bx + 11, by + 11, fg);
            if (on) { int k; for (k = 1; k < 11; k++) { HLine(bx + k, bx + k + 1, by + k, fg); HLine(bx + 11 - k, bx + 12 - k, by + k, fg); } }
        } else {
            Glyph(RadioBits, 12, bx, by, fg);
            if (on) Glyph(RadioDot, 12, bx, by, fg);
        }
        { UBYTE tb[256]; TextRaw(tb, MacText(title + 1, title[0], tb), l + 18, ty, fg, font, font == MFONT); }
    }
    }
    ClipAll();
    return 0;
}
/* the system's CDEF 0 for a program that asks for it: Word 5.1 gives its dialogs' check boxes a CDEF
 * of its own that gets 'CDEF' 0 with GetResource and calls it for the standard drawing (nil: they
 * stayed empty, with a beep). A handle with a JMP to a private trap that runs StdCtl. */
#define STDCDEF 0xAB83
static ULONG T_StdCDEF(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 6);                               /* (varCode, theControl, message, param): LONGINT */
    WL(sp + 12, h && RL(h) ? StdCtl(h, SW(sp + 4), RL(sp), SW(sp + 10)) : 0);
    return sp + 12;
}
ULONG StdCDEFHandle(void)
{
    extern ULONG TrapStub(UWORD trap);
    static ULONG h;
    if (!h && (h = MMNewHandle(6, 1)) && RL(h)) {
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDCDEF));   /* jmp (abs).l */
        CacheClearU();
    }
    return h;
}

/* the system's CDEF 1 (scroll bars) the same way: Microsoft Excel 4.0's own CDEF 8 gets 'CDEF' 1 and
 * calls it for its worksheet's scroll bars (nil: a call through address 0) */
#define STDSBAR 0xAB85
static LONG SBarCtl(ULONG h, int msg, LONG param);
static ULONG T_StdSBar(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 6);
    WL(sp + 12, h && RL(h) ? SBarCtl(h, SW(sp + 4), RL(sp)) : 0);
    return sp + 12;
}
ULONG StdSBarHandle(void)
{
    extern ULONG TrapStub(UWORD trap);
    static ULONG h;
    if (!h && (h = MMNewHandle(6, 1)) && RL(h)) {
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDSBAR));
        MMSetFlags(h, MPF_LOCK, 0);
        CacheClearU();
    }
    return h;
}
/* contrlDefProc of a control: the program's own CDEF, or 0 when it is one of the system's. A system
 * control carries the stand-in's handle there, as on the Mac: Microsoft Excel 4.0 puts its own
 * procedure into the controls of its dialogs and passes what it does not draw itself (hit testing,
 * dispose) to the one that was there - nil: a call through address 0 at the first click in a dialog */
static ULONG CtlOwnDef(ULONG c)
{
    ULONG def = RL(c + C_DEFPROC);
    if (!def || !RL(def) || def == StdCDEFHandle() || def == StdSBarHandle()) return 0;
    return def;
}
/* the system's WDEF for a program that calls a window's windowDefProc itself: Microsoft Excel 4.0 and
 * 5.0 do, right after NewCWindow (nil there: a jump to nowhere). As StdCDEFHandle: a handle with a JMP
 * to a private trap; the messages go to the frame code Execintosh uses itself.
 * FUNCTION (varCode: INTEGER; theWindow: WindowPtr; message: INTEGER; param: LONGINT): LONGINT */
#define STDWDEF 0xAB84
static ULONG T_StdWDEF(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 6), param = RL(sp);
    LONG res = 0;
    ULONG f;
    int wi = WPIdx(w);
    ULONG sdef = 0;
    WORD sproc = 0;
    for (f = RL(LM_WindowList); f && f != w; f = RL(f + W_NEXT)) ;
    /* a program's own WDEF calling the system's for the standard work (Excel 4.0's WDEF 8): the window
     * counts as a system window of that variant meanwhile - sent back to the program's WDEF, Excel's
     * was entered a second time and jumped through a nil pointer */
    if (wi >= 0) { sdef = WP[wi].def; sproc = WP[wi].proc; WP[wi].def = 0; WP[wi].proc = SW(sp + 10) & 15; }
    if (f) switch (SW(sp + 4)) {
    case 0: if (RB(w + W_VIS)) DrawFrame(w); break;                     /* wDraw */
    case 1: {                                                           /* wHit: FindWindow's parts as wIn... */
        static const BYTE map[9] = { 0, 0, 0, 1, 2, 3, 4, 5, 6 };
        int p = WinPart(w, (WORD)(param >> 16), (WORD)param);
        res = p >= 0 && p <= 8 ? map[p] : 0;
        break; }
    case 2: CalcRgns(w); break;                                         /* wCalcRgns */
    case 6: if (RB(w + W_VIS)) DrawGrowBox(w); break;                   /* wDrawGIcon */
    }                                                                   /* (wNew, wDispose, wGrow: nothing) */
    if (wi >= 0 && WP[wi].w == w) { WP[wi].def = sdef; WP[wi].proc = sproc; }
    WL(sp + 12, res);
    return sp + 12;
}
ULONG StdWDEFHandle(void)
{
    extern ULONG TrapStub(UWORD trap);
    static ULONG h;
    if (!h && (h = MMNewHandle(6, 1)) && RL(h)) {
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDWDEF));
        MMSetFlags(h, MPF_LOCK, 0);
        CacheClearU();
    }
    return h;
}

/* the system pop-up menu control (CDEF 63, procID 1008 + variation). NewControl: min = the MENU's ID,
 * max = the title's width, value = the title's style. After that min 1, max the item count, value the
 * item shown, and contrlData a handle to { MenuHandle, menu ID } - MacApp's TPopup reads the menu from
 * there (Photoshop 3.0: nil gave "not enough memory to initialize Photoshop"). Own word after it: the
 * title width. */
static WORD Variant(ULONG h);
static LONG PopCtl(ULONG h, int msg, LONG param)
{
    ULONG c = RL(h), w = RL(c + C_OWNER), d = RL(c + 28), mh = (d && RL(d)) ? RL(RL(d)) : 0;
    const UBYTE *title = (const UBYTE *)(c + 40);
    int l, t, rr, b, tw = (d && RL(d)) ? SW(RL(d) + 6) : 0, bl;
    int font = (Variant(h) & 8) && SW(w + 68) > 0 && SW(w + 74) > 0 && SW(w + 74) < 128 ? SW(w + 68) * 256 + SW(w + 74) : MFONT;   /* useWFont */
    UBYTE tb[256];
    if (msg == initCntl) {
        int id = SW(c + 20), k = MenuIndex(id);
        ULONG m = k >= 0 ? Menus[k] : ResGet(0x4D454E55, id, 0);    /* inserted already, or its 'MENU' */
        if (m && k < 0) WL(RL(m) + 6, StubMDEF());
        if (!m) Log("pop-up control: no menu %d\n", id);
        d = MMNewHandle(8, 1);
        c = RL(h);
        if (d) { WL(RL(d), m); WW(RL(d) + 4, id); WW(RL(d) + 6, SW(c + 22)); }
        WL(c + 28, d);
        WW(c + 18, 1); WW(c + 20, 1); WW(c + 22, m ? CountItems(m) : 0);
        return 0;
    }
    if (msg == dispCntl) { if (d) MMDisposeHandle(d); WL(c + 28, 0); return 0; }
    if (msg == testCntl) {
        WORD v = param >> 16, hh = param;
        if (RB(c + C_HILITE) != 255 && v >= SW(c + 8) && v < SW(c + 12) && hh >= SW(c + 10) + tw && hh < SW(c + 14)) return 2;
        return 0;
    }
    if (msg != drawCntl || !RB(c + C_VIS) || !Screen || !RB(w + W_VIS)) return 0;
    RectG(w, c + C_RECT, &l, &t, &rr, &b);
    { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
    {
        int fg = RB(c + C_HILITE) == 255 ? Gray() : Black(), ty = t + (b - t - TextRawHeight(font)) / 2, k, mid;
        ULONG ip = mh ? ItemAddr(mh, SW(c + 18), 0) : 0;
        Box(l, t, rr, b, White());
        if (title[0] && tw > 0) {                           /* the title, in its own width only */
            ClipTo(l, t, l + tw, b);
            TextRaw(tb, MacText(title + 1, title[0], tb), l, ty, fg, font, font == MFONT);
            { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
        }
        bl = l + tw;
        Frame1(bl, t, rr - 1, b - 1, Black());
        HLine(bl + 3, rr, b - 1, Black());                                  /* the 1-pixel shadow */
        for (k = t + 3; k < b; k++) HLine(rr - 1, rr, k, Black());
        ClipTo(bl + 1, t + 1, rr - 20, b - 2);
        if (ip) TextRaw(tb, MacText((UBYTE *)(ip + 1), RB(ip), tb), bl + 14, ty, fg, font, font == MFONT);
        { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
        mid = t + (b - 1 - t) / 2 - 2;
        for (k = 0; k < 6; k++) HLine(rr - 18 + k, rr - 7 - k, mid + k, fg);  /* the down arrow */
    }
    ClipAll();
    return 0;
}

/* the system scroll bar (CDEF 1), Platinum as in Mac OS 8: arrows at both ends, a sunken track and
 * a thumb when max > min. Geometry along the bar: 0 frame, 1-14 arrow, 15 line, track, then the
 * other arrow; the thumb is 17 pixels including its two lines. */
#define inUpButton 20
#define inDownButton 21
#define inPageUp 22
#define inPageDown 23
#define inThumb 129
static int SBVert, SBX, SBY;
static void SBPix(int al, int ac, int c) { if (SBVert) HLine(SBX + ac, SBX + ac + 1, SBY + al, c); else HLine(SBX + al, SBX + al + 1, SBY + ac, c); }
static void SBRun(int al0, int al1, int ac, int c) { for (; al0 < al1; al0++) SBPix(al0, ac, c); }
static void SBCross(int al, int ac0, int ac1, int c) { for (; ac0 < ac1; ac0++) SBPix(al, ac0, c); }
/* the thumb's start along the bar (its first line), or -1 when there is none */
static int SBThumb(ULONG c, int len)
{
    LONG v = SW(c + 18), mn = SW(c + 20), mx = SW(c + 22), lo = 15, hi = len - 16 - 16;
    if (mx <= mn || RB(c + C_HILITE) == 255 || hi <= lo) return -1;
    if (v < mn) v = mn;
    if (v > mx) v = mx;
    return lo + (v - mn) * (hi - lo) / (mx - mn);
}
static void SBArrow(int al0, int wd, int down, int pressed)
{
    int wh = RGB8(255, 255, 255), e = RGB8(235, 227, 235), f = RGB8(211, 207, 211), k, i;
    int fill = pressed ? RGB8(154, 146, 154) : e;
    for (i = 0; i < 14; i++) {
        int al = al0 + i;
        SBCross(al, 1, wd - 1, fill);
        if (pressed) continue;
        if (i == 0) { SBCross(al, 1, wd - 2, wh); SBPix(al, wd - 2, e); }
        else if (i == 13) { SBPix(al, 1, e); SBCross(al, 2, wd - 1, f); }
        else { SBPix(al, 1, wh); SBPix(al, wd - 2, f); }
    }
    for (k = 0; k < 4; k++) {
        int half = down ? 4 - k : k + 1, mid = wd / 2;
        SBCross(al0 + 5 + k, mid - half, mid + half, Black());
    }
}
static LONG SBarCtl(ULONG h, int msg, LONG param)
{
    ULONG c = RL(h), w = RL(c + C_OWNER);
    WORD rc[4];
    int t, l, b, rr, vert, len, wd, hi, tp;
    /* one copy of contrlRect, not four volatile word reads: gcc 6.5.0b got rr wrong here (it read the
     * bottom, 426, so the vertical bar was 198 pixels "wide" and drew nothing; SimCity's right bar
     * stayed a stale picture) */
    memcpy(rc, (const void *)(c + C_RECT), 8);
    t = rc[0]; l = rc[1]; b = rc[2]; rr = rc[3];
    vert = (b - t) > (rr - l);
    len = vert ? b - t : rr - l; wd = vert ? rr - l : b - t; hi = RB(c + C_HILITE); tp = SBThumb(c, len);
    if (msg == testCntl) {
        WORD v = param >> 16, hh = param;
        int al;
        if (v < t || v >= b || hh < l || hh >= rr || tp < 0) return 0;
        al = vert ? v - t : hh - l;
        if (al < 16) return inUpButton;
        if (al >= len - 16) return inDownButton;
        if (al < tp) return inPageUp;
        if (al > tp + 16) return inPageDown;
        return inThumb;
    }
    if (msg != drawCntl || !RB(c + C_VIS) || !Screen || !RB(w + W_VIS) || len < 32) return 0;
    {
        int gl, gt, gr, gb, bk = Black(), al;
        RgnB v, g, x;
        ULONG pm = WinMap(w);
        RectG(w, c + C_RECT, &gl, &gt, &gr, &gb);
        { extern int TraceOn; if (TraceOn) Log("  scroll bar $%08lX drawn at (%d,%d)-(%d,%d), bounds %d,%d, portRect %d,%d\n", h, gl, gt, gr, gb, SW(pm + 8), SW(pm + 6), SW(w + 18), SW(w + 16)); }
        if (!RL(w + 24) || !OffBegin()) return 0;
        SBVert = vert; SBX = gl; SBY = gt;
        SBRun(0, len, 0, bk); SBRun(0, len, wd - 1, bk); SBCross(0, 0, wd, bk); SBCross(len - 1, 0, wd, bk);
        SBArrow(1, wd, 0, hi == inUpButton); SBCross(15, 0, wd, bk);
        SBArrow(len - 15, wd, 1, hi == inDownButton); SBCross(len - 16, 0, wd, bk);
        for (al = 16; al < len - 16; al++) {
            if (al == 16) { SBCross(al, 1, wd - 2, RGB8(154, 146, 154)); SBPix(al, wd - 2, RGB8(219, 215, 219)); continue; }
            SBPix(al, 1, RGB8(154, 146, 154));
            SBCross(al, 2, wd - 3, al == 17 ? RGB8(170, 162, 170) : RGB8(203, 195, 203));
            if (al > 17) SBPix(al, 2, RGB8(170, 162, 170));
            SBPix(al, wd - 3, RGB8(211, 207, 211)); SBPix(al, wd - 2, RGB8(219, 215, 219));
        }
        if (tp >= 0) {
            int q = RGB8(243, 235, 243), r1 = RGB8(211, 211, 255), s = RGB8(195, 186, 255), t2 = RGB8(138, 134, 255), u = RGB8(113, 0, 195);
            SBCross(tp, 0, wd, bk); SBCross(tp + 16, 0, wd, bk);
            for (al = tp + 1; al < tp + 16; al++) {
                if (al == tp + 1) { SBPix(al, 1, q); SBCross(al, 2, wd - 2, r1); SBPix(al, wd - 2, s); }
                else if (al == tp + 15) { SBPix(al, 1, s); SBCross(al, 2, wd - 1, t2); }
                else { SBPix(al, 1, r1); SBCross(al, 2, wd - 2, s); SBPix(al, wd - 2, t2); }
            }
            for (al = tp + 4; al < tp + 12; al++)
                if (!((al - tp) & 1)) { SBPix(al, 4, q); SBCross(al, 5, 11, r1); }
                else SBCross(al, 5, 12, u);
        }
        /* copied through the window's visRgn (global) inside the control */
        RgnDecode(RL(w + 24), &v);
        RgnOffset(&v, -SW(pm + 6), -SW(pm + 8));
        RgnFromRect(&g, gt, gl, gb, gr);
        RgnOp(&v, &g, &x, RGN_SECT);
        OffEnd(&x);
        RgnFree(&v); RgnFree(&g); RgnFree(&x);
    }
    return 0;
}

/* the selection in a dialog's edit field, as TextEdit keeps it: selStart..selEnd (equal: the caret
 * there), and the end a drag or a Shift-click started from. A dialog without a record has the caret at
 * the end of its text. SelectDialogItemText, Tab and a new dialog's first field select all of it; a click
 * places the caret, a drag or Shift-click selects, a double click selects a word. */
#define NSEL 8
static struct { ULONG d; WORD s, e, anchor; } SelT[NSEL];
static int InList(ULONG w);
static int FieldLen(ULONG d)
{
    int e = SW(d + D_EDIT);
    ULONG p = e >= 0 ? DItem(d, e + 1, 0, 0) : 0, th = p ? RL(p) : 0;
    return th && RL(th) ? (int)MMGetHandleSize(th) : 0;
}
static int SelIdx(ULONG d, int make)
{
    int i, fr = -1;
    for (i = 0; i < NSEL; i++) {
        if (SelT[i].d == d) return i;
        if (fr < 0 && (!SelT[i].d || !InList(SelT[i].d))) fr = i;
    }
    if (!make) return -1;
    if (fr < 0) fr = 0;
    SelT[fr].d = d; SelT[fr].s = SelT[fr].e = SelT[fr].anchor = FieldLen(d);
    return fr;
}
static void SelGet(ULONG d, int *s, int *e)
{
    int i = SelIdx(d, 0), n = FieldLen(d);
    if (i < 0) { *s = *e = n; return; }
    *s = SelT[i].s; *e = SelT[i].e;
    if (*s > n) *s = n;
    if (*e > n) *e = n;
    if (*s > *e) { int t = *s; *s = *e; *e = t; }
}
static void SelSet(ULONG d, int s, int e)              /* (s is also where a Shift-click extends from) */
{
    int i = SelIdx(d, 1);
    SelT[i].s = s; SelT[i].e = e; SelT[i].anchor = s;
}
static void SelSetAll(ULONG d) { SelSet(d, 0, FieldLen(d)); }
static int SelAll(ULONG d) { int s, e, n = FieldLen(d); SelGet(d, &s, &e); return n > 0 && s == 0 && e == n; }

/* items: p = item entry (handle, rect, type, data) */
static void DlgDrawItem(ULONG d, int n)
{
    ULONG ty, rc, p = DItem(d, n, &ty, &rc), save = QDThePort();
    int l, t, rr, b, k = RB(ty) & 127;
    if (!p || !Screen || !RB(d + W_VIS)) return;
    RectG(d, rc, &l, &t, &rr, &b);
    if (l >= SCRW || t >= SCRH) return;                 /* hidden item */
    { WORD a, bb, cc, e; PortGlobal(d, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }    /* inside the dialog */
    switch (k) {
    case 4: case 5: case 6: case 7:
        DrawCtl(RL(p));
        { WORD a, bb, cc, e; PortGlobal(d, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
        break;
    case 8: case 16: {
        ULONG th = RL(p);
        Box(l, t, rr, b, White());
        if (k == 16) Frame1(l - 3, t - 3, rr + 3, b + 3, Black());
        {
            int cur = k == 16 && SW(d + D_EDIT) == n - 1;   /* the field typed into */
            int len = th && RL(th) ? (int)MMGetHandleSize(th) : 0;
            int tw = len ? MacTextWidth((UBYTE *)RL(th), len) : 0, h = TextRawHeight(MFONT), s = len, e = len;
            int hb = t + h < b ? t + h : b;
            if (cur) SelGet(d, &s, &e);
            if (cur && tw < rr - l) {
                /* one line: the selection highlighted where it is, or the caret at its place */
                int xs = l + (s ? MacTextWidth((UBYTE *)RL(th), s) : 0), xe = l + (e ? MacTextWidth((UBYTE *)RL(th), e) : 0);
                if (len) WrapText((UBYTE *)RL(th), len, l, t, rr, b, Black(), 0);
                if (e > s) {
                    Box(xs, t, xe + 1 < rr ? xe + 1 : rr, hb, Black());
                    MacTextDraw((UBYTE *)RL(th) + s, e - s, xs, t, White());
                } else if (xs + 1 < rr) Box(xs, t + 1, xs + 1, hb, Black());
            } else {                                    /* more than a line: all selected or the caret at the end */
                int sel = cur && SelAll(d) && tw;
                if (sel) Box(l, t, l + tw + 1 < rr ? l + tw + 1 : rr, hb, Black());
                if (len) WrapText((UBYTE *)RL(th), len, l, t, rr, b, sel ? White() : Black(), k == 8);
                if (cur && !sel && l + tw + 1 < rr) Box(l + tw + 1, t + 1, l + tw + 2, hb, Black());
            }
        }
        break;
    }
    case 32: {
        ULONG ih = RL(p), ic, x, y;
        if (ih && (ic = RL(ih))) {
            for (y = 0; y < 32; y++) for (x = 0; x < 32; x++)
                if (RB(ic + y * 4 + (x >> 3)) & (0x80 >> (x & 7))) HLine(l + x, l + x + 1, t + y, Black());
        } else if (SW(p + 14) >= 0 && SW(p + 14) <= 2) {
            /* the System file's alert icons (stop 0, note 1, caution 2), which Execintosh does not have:
             * simple ones of its own - a sign with "!" (Photoshop 4's "Save changes?" alert, ICON 2) */
            int id = SW(p + 14), fill = id == 2 ? RGB8(255, 221, 0) : id == 0 ? RGB8(221, 0, 0) : White();
            for (y = 1; y < 31; y++) {
                int a, bb;
                if (id == 2) { int hw = (y * 15) / 30; a = 16 - hw - 1; bb = 16 + hw; }                  /* triangle */
                else if (id == 0) { int e = y < 9 ? 9 - y : y > 22 ? y - 22 : 0; a = 1 + e; bb = 31 - e; }   /* octagon */
                else { a = 3; bb = 29; if (y > 24) continue; }                                         /* note: a balloon */
                HLine(l + a, l + bb, t + y, Black());
                if (y > 2 && y < 29 && (id != 1 || y < 23)) HLine(l + a + 2, l + bb - 2, t + y, fill);
            }
            if (id == 1) { HLine(l + 6, l + 12, t + 25, Black()); HLine(l + 6, l + 10, t + 26, Black()); HLine(l + 6, l + 8, t + 27, Black()); }
            {   int c = id == 0 ? White() : Black(), top = id == 2 ? 11 : 6, bot = id == 1 ? 15 : 21;  /* "!" */
                Box(l + 15, t + top, l + 17, t + bot, c);
                Box(l + 15, t + bot + 3, l + 17, t + bot + 5, c);
            }
        }
        break;
    }
    case 64:
        if (RL(p)) { QDSetPort(d); QDDrawPicture(RL(p), rc); QDSetPort(save); }
        else if (b - t <= 2 || rr - l <= 2) {           /* a system separator PICT (Standard File's PICT 11), not in the program: a grey line */
            Box(l, t, rr, b, RGB8(154, 146, 154));
            if (b - t <= 2) HLine(l, rr, b, White()); else Box(rr, t, rr + 1, b, White());
        }
        break;
    case 0:
        if (RL(p)) {                                    /* the program's drawing procedure */
            UWORD a[3];
            a[0] = n; a[1] = d >> 16; a[2] = d;
            QDSetPort(d);
            Call68kStack(RL(p), (ULONG)a, 6);
            QDSetPort(save);
        }
        break;
    }
    ClipAll();
}
static void DlgOutline(ULONG d, int n)        /* the bold ring around an alert's default button */
{
    ULONG rc;
    int l, t, rr, b, k;
    if (!DItem(d, n, 0, &rc)) return;
    RectG(d, rc, &l, &t, &rr, &b);
    for (k = 1; k <= 3; k++) {
        HLine(l - 4 + 2, rr + 4 - 2, t - 5 + k, Black()); HLine(l - 4 + 2, rr + 4 - 2, b + 4 - k, Black());
        Box(l - 5 + k, t - 4 + 2, l - 4 + k, b + 4 - 2, Black()); Box(rr + 4 - k, t - 4 + 2, rr + 5 - k, b + 4 - 2, Black());
    }
}
/* a dialog coming up: its content erased and its frame drawn (the items come with the update) */
static void DlgFrame(ULONG d)
{
    int l, t, rr, b, x = DSIdx(d);
    if (!Screen || !RB(d + W_VIS)) return;
    {
        WORD a, bb, c, e;
        PortGlobal(d, &a, &bb, &c, &e);
        t = a; l = bb; b = c; rr = e;
    }
    Box(l, t, rr, b, x >= 0 ? RGBIdx(DS[x].content) : White());
    if (x >= 0) {                                       /* the frame */
        int p = DS[x].proc;
        if (p == 1) {                                   /* Platinum modal frame: bevelled grey band */
            int L = DS[x].l, T = DS[x].t, R = DS[x].r, B = DS[x].b;
            int lt = RGB8(219, 215, 219), wh = RGB8(255, 255, 255), gr = RGB8(154, 146, 154);
            Box(L, T, R, B, lt);
            Frame1(L, T, R, B, Black());
            HLine(L + 1, R - 1, T + 1, wh); Box(L + 1, T + 1, L + 2, B - 1, wh);
            HLine(L + 2, R - 1, B - 2, gr); Box(R - 2, T + 2, R - 1, B - 1, gr);
            Frame1(l - 1, t - 1, rr + 1, b + 1, gr);
            HLine(l - 1, rr + 1, b, wh); Box(rr, t - 1, rr + 1, b + 1, wh);
            Box(l, t, rr, b, RGBIdx(DS[x].content));
        }
        else if (p == 2) Frame1(DS[x].l, DS[x].t, DS[x].r, DS[x].b, Black());
        else if (p == 3) { Frame1(DS[x].l, DS[x].t, DS[x].r - 2, DS[x].b - 2, Black()); Box(DS[x].r - 2, DS[x].t + 2, DS[x].r, DS[x].b, Black()); Box(DS[x].l + 2, DS[x].b - 2, DS[x].r, DS[x].b, Black()); }
        else {                                          /* movable/document: the Platinum title bar */
            UBYTE h = RB(d + W_HILITE);
            WB(d + W_HILITE, 0xFF);
            DrawDocFrame(d, DS[x].l, DS[x].t, DS[x].r, DS[x].b, l, t, rr, b);
            WB(d + W_HILITE, h);
            Box(l, t, rr, b, RGBIdx(DS[x].content));
        }
    }
}
/* DrawDialog: the other items, then the controls on top (DrawControls); the background is left alone */
static void DlgDrawAll(ULONG d)
{
    ULONG ih = RL(d + D_ITEMS), ty;
    int i, n;
    if (!Screen || !RB(d + W_VIS) || !ih || !RL(ih)) return;
    n = SW(RL(ih)) + 1;
    for (i = 1; i <= n; i++) { DItem(d, i, &ty, 0); if ((RB(ty) & 127) < 4 || (RB(ty) & 127) > 7) DlgDrawItem(d, i); }
    for (i = 1; i <= n; i++) { DItem(d, i, &ty, 0); if ((RB(ty) & 127) >= 4 && (RB(ty) & 127) <= 7) DlgDrawItem(d, i); }
}
/* windows shown while a dialog was up (which saved the screen under itself): when the dialog goes,
 * its saved picture predates them, so they are drawn again there - frame, content colour, update
 * event - as PaintBehind does on the Mac (Photoshop 4.0 shows its palettes under its splash dialog;
 * the restore put black over them) */
static int InList(ULONG w) { ULONG f; for (f = RL(LM_WindowList); f; f = RL(f + W_NEXT)) if (f == w) return 1; return 0; }
#define NWSHOW 64
static struct { ULONG w, seq; } WShow[NWSHOW];
static ULONG PendDlg, PendSeq;
static WORD PendT, PendL, PendB, PendR;
static void NoteShown(ULONG w)
{
    int i, fr = -1;
    for (i = 0; i < NWSHOW; i++) {
        if (WShow[i].w == w) { WShow[i].seq = DlgSeq; return; }
        if (fr < 0 && (!WShow[i].w || !InList(WShow[i].w))) fr = i;
    }
    if (fr >= 0) { WShow[fr].w = w; WShow[fr].seq = DlgSeq; }
}
static void DlgRepaint(void)
{
    ULONG w;
    int i;
    for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT)) {
        ULONG s;
        if (!RB(w + W_VIS) || DLGWIN(w) || !RL(w + W_STRUC) || !(s = RL(RL(w + W_STRUC)))) continue;
        for (i = 0; i < NWSHOW && WShow[i].w != w; i++) ;
        if (i == NWSHOW || WShow[i].seq < PendSeq) continue;    /* shown before the dialog: in its saved picture */
        if (SW(s + 2) >= PendB || SW(s + 6) <= PendT || SW(s + 4) >= PendR || SW(s + 8) <= PendL) continue;
        DrawFrame(w); DrawGrowBox(w); EraseContentColour(w, PendT, PendL, PendB, PendR);
        UpdAll(w);
    }
}
static void RecalcVis(void)
{
    ULONG w;
    for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT)) CalcVisW(w);
    if (PendDlg && !InList(PendDlg)) { PendDlg = 0; DlgRepaint(); }
}
/* the title bar of a dialog that is up, drawn highlighted or not: a dialog coming up over another one
 * leaves it inactive, as the Window Manager does on the Mac (Word 5.1's Document dialog kept its
 * stripes behind File Series); when the front one goes, the one now in front is highlighted again.
 * Only the title strip is drawn - the content stays as it is */
static void DlgTitle(int k, int hi)
{
    ULONG d = DS[k].w;
    WORD a, b, c, e;
    if (!Screen || !d || !DS[k].save || (DS[k].proc >= 1 && DS[k].proc <= 3) || !RB(d + W_VIS)) return;
    WB(d + W_HILITE, hi ? 0xFF : 0);
    PortGlobal(d, &a, &b, &c, &e);
    ClipTo(DS[k].l, DS[k].t, DS[k].r, a);
    DrawDocFrame(d, DS[k].l, DS[k].t, DS[k].r, DS[k].b, b, a, e, c);
    ClipAll();
}
static int DlgTop(int except)                           /* the dialog up most recently, or -1 */
{
    int k, best = -1;
    for (k = 0; k < MAXDLG; k++)
        if (k != except && DS[k].w && DS[k].save && (best < 0 || DS[k].seq > DS[best].seq)) best = k;
    return best;
}
static void DlgShow(ULONG d)
{
    int x = DSIdx(d), i, y;
    WORD a, b, c, e;
    if (x < 0) { for (i = 0; i < MAXDLG && DS[i].w; i++) ; if (i == MAXDLG) return; x = i; DS[x].w = d; DS[x].proc = 1; DS[x].id = 0; DS[x].ctab = 0; }
    if (DS[x].save) return;                             /* already up */
    PortGlobal(d, &a, &b, &c, &e);
    switch (DS[x].proc) {
    case 1: DS[x].t = a - 8; DS[x].l = b - 8; DS[x].b = c + 8; DS[x].r = e + 8; break;
    case 2: DS[x].t = a - 1; DS[x].l = b - 1; DS[x].b = c + 1; DS[x].r = e + 1; break;
    case 3: DS[x].t = a - 1; DS[x].l = b - 1; DS[x].b = c + 3; DS[x].r = e + 3; break;
    default: DS[x].t = a - TBH; DS[x].l = b - SIDE; DS[x].b = c + SIDE; DS[x].r = e + SIDE; break;
    }
    if (DS[x].t < 0) DS[x].t = 0;
    if (DS[x].l < 0) DS[x].l = 0;
    if (DS[x].b > SCRH) DS[x].b = SCRH;
    if (DS[x].r > SCRW) DS[x].r = SCRW;
    if (DS[x].r <= DS[x].l || DS[x].b <= DS[x].t) return;
    { int k = DlgTop(x); if (k >= 0) DlgTitle(k, 0); }  /* before the screen under it is saved */
    DS[x].save = AllocVec((ULONG)(DS[x].r - DS[x].l) * (DS[x].b - DS[x].t), MEMF_ANY);
    DS[x].seq = ++DlgSeq;
    if (DS[x].save && Screen)
        for (y = DS[x].t; y < DS[x].b; y++) memcpy(DS[x].save + (y - DS[x].t) * (DS[x].r - DS[x].l), Screen + y * SCRW + DS[x].l, DS[x].r - DS[x].l);
    RecalcVis();
    DlgFrame(d);
}
static void DlgHide(ULONG d, int forget)
{
    int x = DSIdx(d), y;
    if (x < 0) return;
    if (DS[x].save) {
        /* what was under it goes back to the screen - except where a dialog that came up after it still
         * lies on top: there it belongs in that dialog's saved background, which still holds this
         * dialog's picture (Civilization closes its intro dialog under the new-game dialog; the
         * new-game dialog then put the old intro back when it closed, black strips between the
         * palettes of the map screen) */
        int wx = DS[x].r - DS[x].l, k, px, above = 0;
        for (k = 0; k < MAXDLG; k++)
            if (k != x && DS[k].w && DS[k].save && DS[k].seq > DS[x].seq && DS[k].t < DS[x].b && DS[k].b > DS[x].t
                && DS[k].l < DS[x].r && DS[k].r > DS[x].l) above = 1;
        if (Screen) for (y = DS[x].t; y < DS[x].b; y++) {
            UBYTE *src = DS[x].save + (y - DS[x].t) * wx;
            if (!above) { memcpy(Screen + y * SCRW + DS[x].l, src, wx); continue; }
            for (px = DS[x].l; px < DS[x].r; px++) {
                int best = -1;
                for (k = 0; k < MAXDLG; k++)       /* the lowest dialog above it at this pixel */
                    if (k != x && DS[k].w && DS[k].save && DS[k].seq > DS[x].seq && y >= DS[k].t && y < DS[k].b
                        && px >= DS[k].l && px < DS[k].r && (best < 0 || DS[k].seq < DS[best].seq)) best = k;
                if (best < 0) Screen[y * SCRW + px] = src[px - DS[x].l];
                else DS[best].save[(y - DS[best].t) * (DS[best].r - DS[best].l) + px - DS[best].l] = src[px - DS[x].l];
            }
        }
        /* the saved picture stays only where a window still lies under it; elsewhere the Mac shows the
         * desktop again (Civilization's leader note put the black of its earlier scenes back between
         * the palettes of the map screen) */
        DeskArea(DS[x].l, DS[x].t, DS[x].r, DS[x].b, d);
        ScreenDirty(DS[x].l, DS[x].t, DS[x].r, DS[x].b);
        PendDlg = d; PendSeq = DS[x].seq; PendT = DS[x].t; PendL = DS[x].l; PendB = DS[x].b; PendR = DS[x].r;
        FreeVec(DS[x].save);
        DS[x].save = 0;
        if (!above) { int k = DlgTop(x); if (k >= 0 && !RB(DS[k].w + W_HILITE)) DlgTitle(k, 1); }
    }
    if (forget) DS[x].w = 0;
}

/* make the dialog's items: controls, text handles, icon and picture handles */
static void DlgItemsFrom(ULONG d, int first)
{
    ULONG ih = RL(d + D_ITEMS);
    int i, n;
    if (first <= 1) WW(d + D_EDIT, -1);
    if (!ih || !RL(ih)) return;
    n = SW(RL(ih)) + 1;
    for (i = first < 1 ? 1 : first; i <= n; i++) {
        ULONG ty, rc, p = DItem(d, i, &ty, &rc), h = 0;
        int k = RB(ty) & 127, len = RB(p + 13);
        UBYTE title[256];
        title[0] = len; memcpy(title + 1, (void *)(p + 14), len);
        switch (k) {
        case 4: case 5: case 6:
            h = NewCtl(d, rc, title, 0, 0, 0, 1, k - 4, 0);
            if (h) WB(RL(h) + C_VIS, 0xFF);
            break;
        case 7: {
            ULONG ch = ResGet(0x434E544C, SW(p + 14), 0), cd;  /* 'CNTL' */
            if (ch && (cd = RL(ch))) {
                h = NewCtl(d, rc, (UBYTE *)(cd + 22), 0, SW(cd + 8), SW(cd + 14), SW(cd + 12), SW(cd + 16), RL(cd + 18));   /* CNTL: value, visible, max, min */
                if (h && RB(cd + 10)) WB(RL(h) + C_VIS, 0xFF);
            }
            break;
        }
        case 8: case 16:
            h = MMNewHandle(len, 0);
            if (h && len) memcpy((void *)RL(h), (void *)(p + 14), len);
            if (k == 16 && SW(d + D_EDIT) < 0) { WW(d + D_EDIT, i - 1); SelSetAll(d); }   /* the first field, all selected */
            break;
        case 32: h = ResGet(0x49434F4E, SW(p + 14), 0); break;     /* 'ICON' */
        case 64: h = ResGet(0x50494354, SW(p + 14), 0); break;     /* 'PICT' */
        }
        WL(p, h);
    }
}
static void DlgItems(ULONG d) { DlgItemsFrom(d, 1); }
static ULONG MakeDialog(ULONG storage, ULONG rect, const UBYTE *title, int vis, WORD proc, ULONG behind, ULONG ref, ULONG ditl, WORD id)
{
    ULONG w = MakeWindow(storage, rect, title, 0, proc, behind, 0, ref, 170), nh = 0;
    int i;
    if (!w) return 0;
    if (ditl && RL(ditl)) {
        ULONG n = MMGetHandleSize(ditl);
        nh = MMNewHandle(n, 0);
        if (nh) memcpy((void *)RL(nh), (void *)RL(ditl), n);
    }
    WW(w + W_KIND, 2);                                  /* dialogKind */
    WL(w + D_ITEMS, nh);
    WW(w + D_DEF, 1);
    DlgItems(w);
    for (i = 0; i < MAXDLG && DS[i].w; i++) ;
    if (i < MAXDLG) {
        ULONG dc = id ? ResGet(0x64637462, id, 0) : 0, ic = id ? ResGet(0x69637462, id, 0) : 0, p;   /* 'dctb' 'ictb' */
        int k, n;
        DS[i].w = w; DS[i].proc = proc; DS[i].id = id; DS[i].save = 0; DS[i].ctab = dc;
        DS[i].content[0] = DS[i].content[1] = DS[i].content[2] = 0xFFFF;
        if (dc && (p = RL(dc)))                         /* wContentColor (part 0) */
            for (k = 0; k <= SW(p + 6); k++) if (RW(p + 8 + k * 8) == 0) memcpy(DS[i].content, (void *)(p + 10 + k * 8), 6);
        { extern void QDPortBack(ULONG p, const UWORD *c); QDPortBack(w, DS[i].content); }   /* the port erases in the content colour */
        if (ic && (p = RL(ic)) && RL(w + D_ITEMS)) {    /* control items: cctb frame/body/text */
            n = SW(RL(RL(w + D_ITEMS))) + 1;
            for (k = 1; k <= n; k++) {
                ULONG ty, it = DItem(w, k, &ty, 0), cc;
                int e, j, slot;
                if ((RB(ty) & 127) < 4 || (RB(ty) & 127) > 7 || !RW(p + (k - 1) * 4) || !RL(it)) continue;
                cc = p + RW(p + (k - 1) * 4 + 2);
                for (slot = 0; slot < MAXCC && CC[slot].h; slot++) ;
                if (slot == MAXCC) break;
                CC[slot].h = RL(it);
                for (j = 0; j < 3; j++) CC[slot].c[j][0] = CC[slot].c[j][1] = CC[slot].c[j][2] = j == 1 ? 0xFFFF : 0;
                for (e = 0; e <= SW(cc + 6) && e < 8; e++) {
                    int part = RW(cc + 8 + e * 8);
                    if (part <= 2) memcpy(CC[slot].c[part], (void *)(cc + 10 + e * 8), 6);
                }
            }
        }
    }
    if (id == 137) StartupDlg = w;
    if (vis) Shown(w);
    else CalcVisW(w);                                   /* hidden: an empty visRgn (see CalcVisW) */
    return w;
}
static ULONG T_InitDialogs(Regs *r, ULONG sp) { return sp + 4; }
/* the System 7 positioning word of an ALRT or DLOG (0x280A centre, 0x300A alert position, 0x380A
 * stagger; the parent window variants are placed on the main screen too): rc (8 bytes, a copy) moved.
 * Alert position: centred across, the window's frame a fifth of the way down below the menu bar, as on
 * the Mac (Photoshop 4's "Save changes?" alert sat at the top of the screen) */
static void AutoPos(UBYTE *rc, UWORD pos, int frame)
{
    int kind = (pos >> 11) & 7, t = (WORD)((rc[0] << 8) | rc[1]), l = (WORD)((rc[2] << 8) | rc[3]);
    int h = (WORD)((rc[4] << 8) | rc[5]) - t, w = (WORD)((rc[6] << 8) | rc[7]) - l, mb = MBarH(), nt, nl;
    if ((pos & 0xFF) != 0x0A || kind < 5) return;
    nl = (SCRW - w) / 2;
    if (kind == 5) nt = mb + (SCRH - mb - h) / 2;
    else nt = mb + (SCRH - mb - h - 2 * frame) / 5 + frame;
    if (nt < mb + frame) nt = mb + frame;
    rc[0] = nt >> 8; rc[1] = nt; rc[2] = nl >> 8; rc[3] = nl;
    nt += h; nl += w;
    rc[4] = nt >> 8; rc[5] = nt; rc[6] = nl >> 8; rc[7] = nl;
}
static ULONG T_GetNewDialog(Regs *r, ULONG sp)
{
    WORD id = SW(sp + 8);
    ULONG h = ResGet(0x444C4F47, id, 0), d, w = 0;      /* 'DLOG' */
    if (h && (d = RL(h))) {
        UBYTE rect[8];
        ULONG po = (20 + 1 + RB(d + 20) + 1) & ~1;     /* the positioning word, after the title */
        memcpy(rect, (void *)d, 8);
        if (MMGetHandleSize(h) >= po + 2) AutoPos(rect, RW(d + po), SW(d + 8) == 1 ? 8 : 0);
        w = MakeDialog(RL(sp + 4), (ULONG)rect, (UBYTE *)(d + 20), RB(d + 10), SW(d + 8), RL(sp), RL(d + 14),
                       ResGet(0x4449544C, SW(d + 18), 0), id);
        Log("GetNewDialog %d: %d items\n", id, w && RL(w + D_ITEMS) ? SW(RL(RL(w + D_ITEMS))) + 1 : 0);
    } else Log("GetNewDialog(%d): no DLOG\n", id);
    DlgAnswered = 0;
    WL(sp + 10, w);
    return sp + 10;
}
/* NewDialog(storage, bounds, title, visible, procID, behind, goAway, refCon, items): DialogPtr */
static ULONG T_NewDialog(Regs *r, ULONG sp)
{
    WL(sp + 30, MakeDialog(RL(sp + 26), RL(sp + 22), (UBYTE *)RL(sp + 18), RB(sp + 16), SW(sp + 14), RL(sp + 10), RL(sp + 4), RL(sp), 0));
    return sp + 30;
}
static ULONG T_GetDialogItem(Regs *r, ULONG sp)
{
    ULONG ty, rc, p = DItem(RL(sp + 14), SW(sp + 12), &ty, &rc);
    if (p) {
        WW(RL(sp + 8), RB(ty));
        WL(RL(sp + 4), RL(p));
        memcpy((void *)RL(sp), (void *)rc, 8);
    } else { WW(RL(sp + 8), 0); WL(RL(sp + 4), 0); memset((void *)RL(sp), 0, 8); }
    return sp + 18;
}
static ULONG T_SetDialogItem(Regs *r, ULONG sp)
{
    ULONG ty, rc, p = DItem(RL(sp + 12), SW(sp + 10), &ty, &rc);
    if (p) { WB(ty, RB(sp + 9)); WL(p, RL(sp + 4)); memcpy((void *)rc, (void *)RL(sp), 8); }
    return sp + 16;
}
/* the item (1-based) under a local point: enabled items only if en; 0 = none */
static int DlgHit(ULONG d, int x, int y, int en)
{
    ULONG ih = RL(d + D_ITEMS);
    int i, n;
    if (!ih || !RL(ih)) return 0;
    n = SW(RL(ih)) + 1;
    for (i = 1; i <= n; i++) {
        ULONG ty, rc;
        DItem(d, i, &ty, &rc);
        if (en && (RB(ty) & 128)) continue;
        if (y >= SW(rc) && y < SW(rc + 4) && x >= SW(rc + 2) && x < SW(rc + 6)) return i;
    }
    return 0;
}
static ULONG T_FindDialogItem(Regs *r, ULONG sp)
{
    ULONG pt = RL(sp);
    WW(sp + 8, DlgHit(RL(sp + 4), (WORD)pt, (WORD)(pt >> 16), 0) - 1);
    return sp + 8;
}
static void SetCancelItem(ULONG d, int item);
static void AuxForget(ULONG key);
static void DlgGone(ULONG d)
{
    if (!d) return;
    SetCancelItem(d, 0);                /* its handle address may come back as another dialog */
    {   /* forget its control colours */
        ULONG ih = RL(d + D_ITEMS);
        int i, n = ih && RL(ih) ? SW(RL(ih)) + 1 : 0, k;
        for (i = 1; i <= n; i++) { ULONG p = DItem(d, i, 0, 0); if (p && RL(p)) { AuxForget(RL(p)); if ((k = CCIdx(RL(p))) >= 0) CC[k].h = 0; } }
        AuxForget(d);
    }
    DlgHide(d, 1);
    if (d == StartupDlg) StartupDlg = 0;
    RecalcVis();
}
/* free what a closed window owns: controls, the dialog's item list and text handles, its regions,
 * title and port parts; with storage also the record itself (DisposeWindow/DisposeDialog: a
 * program that gave its own storage calls CloseWindow/CloseDialog instead) */
static void DisposeCtl(ULONG h);
/* ---- auxiliary window and control records (GetAuxWin, GetAuxiliaryControlRecord) ----
 * A record is made on the first call and kept until the window or control goes. Its colour table
 * is the dialog's 'dctb' or the control's colours from the 'ictb' (see MakeDialog); without one,
 * the default table, and the call returns FALSE as on the Mac. */
#define MAXAUX 48
static struct { ULONG key, h; } Aux[MAXAUX];
static ULONG DefWCTab, DefCCTab;
static void AuxForget(ULONG key)
{
    int i;
    for (i = 0; i < MAXAUX; i++)
        if (Aux[i].key == key) {
            ULONG p = RL(Aux[i].h);
            if (p && RL(p + 8) && RL(p + 8) != DefCCTab && RL(p + 8) != DefWCTab && (int)RW(p + 12) == 0x7777) MMDisposeHandle(RL(p + 8));
            MMDisposeHandle(Aux[i].h);
            Aux[i].key = Aux[i].h = 0;
        }
}
/* a colour table handle (seed, flags, ctSize, then value + RGB per entry) */
static ULONG MakeCTab(int n, const UWORD (*rgb)[3])
{
    ULONG h = MMNewHandle(8 + n * 8, 1), p;
    int i;
    if (!h) return 0;
    p = RL(h);
    WW(p + 6, n - 1);
    for (i = 0; i < n; i++) { WW(p + 8 + i * 8, i); memcpy((void *)(p + 10 + i * 8), rgb[i], 6); }
    return h;
}
static ULONG AuxGet(ULONG key, int size)
{
    int i;
    if (!key) {
        /* GetAuxWin(nil)/GetAuxCtl(nil): the default record. Key 0 is also what marks a free slot, so
         * this gave back a free slot's nil handle: Microsoft Excel 4.0 read its button colours through
         * it (address 0) and drew black buttons */
        static ULONG def[2];
        int k = size == 22;
        if (!def[k]) def[k] = MMNewHandle(size, 1);
        return def[k];
    }
    for (i = 0; i < MAXAUX; i++) if (Aux[i].key == key) return Aux[i].h;
    for (i = 0; i < MAXAUX && Aux[i].key; i++) ;
    if (i == MAXAUX) { AuxForget(Aux[0].key); i = 0; }
    Aux[i].h = MMNewHandle(size, 1);
    if (!Aux[i].h) return 0;
    Aux[i].key = key;
    return Aux[i].h;
}
/* SetWinColor: the window's colour table ('wctb'); its content colour (part 0) is what the content
 * is erased to when the window is shown or uncovered, before the update event, as PaintOne does on
 * the Mac. Windows without one keep Execintosh's black (Colonization's scenes). Photoshop 4.0's
 * palettes draw only their items on the update and were left black. */
#define MAXWCOL 32
static struct { ULONG w, ct; } WCol[MAXWCOL];
static int WColIdx(ULONG w) { int i; for (i = 0; i < MAXWCOL; i++) if (w && WCol[i].w == w) return i; return -1; }
static ULONG T_SetWinColor(Regs *r, ULONG sp)  /* SetWinColor(window, newColorTable) */
{
    ULONG w = RL(sp + 4), ct = RL(sp);
    int i = WColIdx(w);
    if (i < 0) for (i = 0; i < MAXWCOL && WCol[i].w; i++) ;
    if (w && i < MAXWCOL) { WCol[i].w = w; WCol[i].ct = ct; }  /* (read when used: the program may fill it in later) */
    return sp + 8;
}
/* a window from a WIND resource gets the 'wctb' of the same ID (SimCity 2000's black city window) */
static void WinColorRes(ULONG w, WORD id)
{
    ULONG ct = ResGet(0x77637462, id, 0);              /* 'wctb' */
    int i = WColIdx(w);
    if (!ct) return;
    if (i < 0) for (i = 0; i < MAXWCOL && WCol[i].w; i++) ;
    if (i < MAXWCOL) { WCol[i].w = w; WCol[i].ct = ct; }
}
/* the content colour: the window's own (SetWinColor, 'wctb'), else white for document and dialog-style
 * windows as on the Mac (Photoshop 4.0 leaves the empty parts of its image window to it); the other
 * kinds keep Execintosh's black (Colonization's scenes) */
static int HasContentColour(ULONG w) { int k = FrameKind(w); return !DLGWIN(w) && (WColIdx(w) >= 0 || k == FR_DBOX || k == FR_MOVABLE || k == FR_DOC || k == FR_WDEF); }
/* only the part inside gt,gl,gb,gr (global): what was clobbered - Photoshop 4.0 does not redraw its
 * scroll bars on an update, so erasing the whole window lost them */
static void EraseContentColour(ULONG w, WORD gt, WORD gl, WORD gb, WORD gr)
{
    extern void QDSetThePort(ULONG p); extern void QDEraseRect(WORD t, WORD l, WORD b, WORD r);
    extern void QDPortBack(ULONG p, const UWORD *c);
    UWORD col[3] = { 0xFFFF, 0xFFFF, 0xFFFF };
    int i = WColIdx(w), e;
    UBYTE rgb[6], idx[4];
    ULONG save, p, pm;
    WORD t, l, b, r;
    if (!HasContentColour(w) || !RB(w + W_VIS) || !(pm = WinMap(w))) return;
    t = SW(w + 16); l = SW(w + 18); b = SW(w + 20); r = SW(w + 22);       /* the port rect, cut to the area */
    if (gt + SW(pm + 6) > t) t = gt + SW(pm + 6);
    if (gl + SW(pm + 8) > l) l = gl + SW(pm + 8);
    if (gb + SW(pm + 6) < b) b = gb + SW(pm + 6);
    if (gr + SW(pm + 8) < r) r = gr + SW(pm + 8);
    if (b <= t || r <= l) return;
    if (i >= 0 && WCol[i].ct && (p = RL(WCol[i].ct)))           /* wContentColor (part 0) */
        for (e = 0; e <= SW(p + 6) && e < 16; e++) if (RW(p + 8 + e * 8) == 0) memcpy(col, (void *)(p + 10 + e * 8), 6);
    save = QDThePort();
    memcpy(rgb, (void *)(w + 42), 6); memcpy(idx, (void *)(w + 84), 4);      /* rgbBkColor, bkColor */
    QDPortBack(w, col);
    QDSetThePort(w);
    {   /* the plain colour, not the port's background pattern (bkPixPat), and not limited by the
         * port's clipRgn (Photoshop 4.0 keeps its windows' clip empty between drawings) */
        static ULONG wide;
        ULONG bpp = RL(w + 32), clip = RL(w + 28);
        if (!wide && (wide = QDNewRgn())) QDRgnSet(wide, -32767, -32767, 32767, 32767);
        WL(w + 32, 0);
        if (wide) WL(w + 28, wide);
        QDEraseRect(t, l, b, r);
        WL(w + 32, bpp); WL(w + 28, clip);
    }
    memcpy((void *)(w + 42), rgb, 6); memcpy((void *)(w + 84), idx, 4);
    QDSetThePort(save);
}
/* GetWVariant(window): INTEGER - the variation code of its procID. Photoshop 4.0 asks it to tell modal
 * dialogs (dBoxProc 1, movableDBoxProc 5: in front of its palettes) from document windows */
static ULONG T_GetWVariant(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    int i = WPIdx(w), x = w ? DSIdx(w) : -1;
    WW(sp + 4, i >= 0 ? WP[i].proc & 15 : x >= 0 ? DS[x].proc & 15 : 0);
    return sp + 4;
}
/* the System file's default window and control colour tables, 'wctb' 0 and 'cctb' 0 (res.c gives them
 * to GetResource): Microsoft Excel 4.0 reads its cell background from 'wctb' 0 - without it the
 * colour came from the stack, dark red */
ULONG WinDefWCTab(void)
{
    /* content, frame, text, hilite, title bar; then System 7's: hilite light/dark, title bar light/dark,
     * dialog light/dark, tinge light/dark (Excel 4.0 reads them all) */
    static const UWORD def[13][3] = { {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0,0,0}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF},
        {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0},
        {0xCCCC,0xCCCC,0xFFFF}, {0x3333,0x3333,0x6666} };
    if (!DefWCTab) DefWCTab = MakeCTab(13, def);
    return DefWCTab;
}
ULONG WinDefCCTab(void)
{
    /* frame, body, text, thumb; then System 7's: fill pattern, arrows light/dark, thumb light/dark,
     * hilite light/dark, title bar light/dark, tinge light/dark */
    static const UWORD def[15][3] = { {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF},
        {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0},
        {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xCCCC,0xCCCC,0xFFFF}, {0x3333,0x3333,0x6666} };
    if (!DefCCTab) DefCCTab = MakeCTab(15, def);
    return DefCCTab;
}
static ULONG T_GetAuxWin(Regs *r, ULONG sp)    /* GetAuxWin(window, VAR awHndl): BOOLEAN */
{
    ULONG w = RL(sp + 4), h, own = 0;
    int x = w ? DSIdx(w) : -1;
    WinDefWCTab();
    if (x >= 0 && DS[x].ctab && RL(DS[x].ctab) && SW(RL(DS[x].ctab) + 6) >= 0) own = DS[x].ctab;   /* (an empty 'dctb', ctSize -1: Photoshop 4.0's Save dialog; its controls came out green) */
    if (!own && (x = WColIdx(w)) >= 0 && WCol[x].ct && RL(WCol[x].ct)) own = WCol[x].ct;
    h = AuxGet(w, 28);                                  /* awNext awOwner awCTable dialogCItem awFlags awReserved awRefCon */
    if (h) { WL(RL(h) + 4, w); WL(RL(h) + 8, own ? own : DefWCTab); }
    WL(RL(sp), h);
    WW(sp + 8, own ? 0x0100 : 0);
    return sp + 8;
}
static ULONG T_GetAuxCtl(Regs *r, ULONG sp)    /* GetAuxiliaryControlRecord(control, VAR acHndl): BOOLEAN */
{
    static const UWORD def[4][3] = { {0,0,0}, {0xFFFF,0xFFFF,0xFFFF}, {0,0,0}, {0xFFFF,0xFFFF,0xFFFF} };
    ULONG c = RL(sp + 4), h;
    int k = c ? CCIdx(c) : -1;
    WinDefCCTab();
    h = AuxGet(c, 22);                                  /* acNext acOwner acCTable acFlags acReserved acRefCon */
    if (h) {
        ULONG p = RL(h);
        WL(p + 4, c);
        if (!RL(p + 8)) {
            if (k >= 0) {                               /* frame, body, text from the dialog's 'ictb' */
                UWORD t[4][3];
                memcpy(t, CC[k].c, sizeof CC[k].c); memcpy(t[3], def[3], 6);
                WL(p + 8, MakeCTab(4, (const UWORD (*)[3])t));
                WW(p + 12, 0x7777);                     /* acFlags: ours to free */
            } else WL(p + 8, DefCCTab);
        }
    }
    WL(RL(sp), h);
    WW(sp + 8, k >= 0 ? 0x0100 : 0);
    return sp + 8;
}

static void FreeWin(ULONG w, int storage)
{    extern void QDFreePortParts(ULONG p, int pixmap);
    ULONG ih;
    if (!w || w == WMgrPort) return;
    /* the controls first, then the window's own WDEF (wDispose), as CloseWindow does on the Mac:
     * Microsoft Excel 4.0's CDEF uses what its WDEF frees (the other way round it called through a
     * nil handle when a dialog closed) */
    while (RL(w + W_CTLS)) {
        ULONG h = RL(w + W_CTLS);
        DisposeCtl(h);
        if (RL(w + W_CTLS) == h) WL(w + W_CTLS, RL(h) ? RL(RL(h) + C_NEXT) : 0);   /* (owner did not match) */
    }
    ForgetWProc(w);
    AuxForget(w);
    { int i = WColIdx(w); if (i >= 0) WCol[i].w = 0; }
    if (SW(w + W_KIND) == 2 && (ih = RL(w + D_ITEMS)) && RL(ih)) {
        int i, n = SW(RL(ih)) + 1;
        for (i = 1; i <= n; i++) {
            ULONG ty, p = DItem(w, i, &ty, 0);
            int k = RB(ty) & 127;
            if (p && (k == 8 || k == 16) && RL(p)) MMDisposeHandle(RL(p));
        }
        MMDisposeHandle(ih);
        WL(w + D_ITEMS, 0);
    }
    if (RL(w + W_STRUC)) MMDisposeHandle(RL(w + W_STRUC));
    if (RL(w + W_CONT)) MMDisposeHandle(RL(w + W_CONT));
    if (RL(w + W_UPD)) MMDisposeHandle(RL(w + W_UPD));
    if (RL(w + W_TITLE)) MMDisposeHandle(RL(w + W_TITLE));
    WL(w + W_STRUC, 0); WL(w + W_CONT, 0); WL(w + W_UPD, 0); WL(w + W_TITLE, 0);
    QDFreePortParts(w, 1);
    if (UpdWin == w) UpdWin = 0;
    if (ActivatePending == w) ActivatePending = 0;
    if (storage) WinFree(w);
}
/* a dialog that was the front window gone: the next window is highlighted and gets an activate event,
 * as CloseWindow does on the Mac (Word 5.1's document title stayed grey after Insert Table) */
static void DlgClosed(ULONG d, int storage)
{
    int front = d && RB(d + W_VIS) && d == FrontVisW();
    DlgGone(d); Unlink(d); RecalcVis(); FreeWin(d, storage);
    if (front) { ULONG f = FrontVisW(); if (f) ActivatePending = f; HiliteFront(); }
}
static ULONG T_DisposeDialog(Regs *r, ULONG sp) { DlgClosed(RL(sp), 1); return sp + 4; }
static ULONG T_CloseDialog(Regs *r, ULONG sp) { DlgClosed(RL(sp), 0); return sp + 4; }
static ULONG T_DisposeWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    int was = RB(w + W_VIS), front = w && was && w == FrontVisW(), hil = w && was && RB(w + W_HILITE);
    Unlink(w);
    WB(w + W_VIS, 0);
    if (was) Uncover(w); else RecalcVis();
    FreeWin(w, 1);
    /* the front window gone: the next one is highlighted and gets an activate event, as on the Mac
     * (Photoshop 4: closing one of two documents left the other grey, its layers not shown) */
    if (front) { ULONG f = FrontVisW(); if (f) ActivatePending = f; HiliteFront(); }
    /* a highlighted window that was not the front one (a program that keeps floating windows in front and
     * highlights its document itself): the front window still gets its activate event. ClarisWorks 5.0
     * forgets the closed document in that event; without it, opening a file after closing the only
     * document made it deactivate the window that was gone, and it stopped with a bus error */
    else if (hil) { ULONG f = FrontVisW(); if (f) ActivatePending = f; }
    return sp + 4;
}
/* CloseWindow as DisposeWindow, the record kept: what a shown window covered is drawn again (Railroad
 * Tycoon closes its black world-generation window; its corners stayed black beside the game's windows) */
static ULONG T_CloseWindow(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    int was = RB(w + W_VIS), front = w && was && w == FrontVisW();
    Unlink(w);
    WB(w + W_VIS, 0);
    if (was) Uncover(w); else RecalcVis();
    FreeWin(w, 0);
    /* the front window gone: the next one is highlighted and gets an activate event, as on the Mac
     * (Photoshop 4: closing one of two documents left the other grey, its layers not shown) */
    if (front) { ULONG f = FrontVisW(); if (f) ActivatePending = f; HiliteFront(); }
    return sp + 4;
}
/* follow the mouse on a control item until the button goes up: 1 = released inside */
static ULONG T_TrackControl(Regs *r, ULONG sp);
static int DlgTrack(ULONG d, int item, int px, int py)
{
    ULONG ty, rc, p = DItem(d, item, &ty, &rc), h;
    int k = RB(ty) & 127, in = 1, was = -1;
    if (k < 4 || k > 7 || !(h = RL(p)) || !RL(h)) return 1;
    if (CtlOwnDef(RL(h))) {
        /* a control with the program's own CDEF: TrackControl(ctl, pt, -1), as the Dialog Manager does -
         * Word 5.1's pop-ups (its CDEF 5) open their menu there; tracked as a button they never opened */
        ULONG a[4], save = QDThePort();
        a[0] = 0xFFFFFFFF; a[1] = ((ULONG)(UWORD)py << 16) | (UWORD)px; a[2] = h; a[3] = 0;
        QDSetPort(d);
        T_TrackControl(0, (ULONG)a);
        QDSetPort(save);
        return SW((ULONG)a + 12) != 0;
    }
    while (InputButton()) {
        ULONG mp = RL(LM_Mouse);
        int x = (WORD)mp, y = (WORD)(mp >> 16);
        G2L(d, &x, &y);
        in = y >= SW(rc) && y < SW(rc + 4) && x >= SW(rc + 2) && x < SW(rc + 6);
        if (in != was) { WB(RL(h) + C_HILITE, in ? (k == 4 ? 10 : 11) : 0); DrawCtl(h); was = in; }
        DisplayRefresh(1);
        Delay(1);
    }
    WB(RL(h) + C_HILITE, 0); DrawCtl(h);
    return in;
}
/* a key for the dialog's edit field */
/* SetDialogCancelItem: the item Escape and Command-period answer, by dialog */
static struct { ULONG d; WORD item; } Cancels[16];
static int CancelItem(ULONG d)
{
    int i;
    for (i = 0; i < 16; i++) if (Cancels[i].d == d) return Cancels[i].item;
    return 0;
}
static void SetCancelItem(ULONG d, int item)
{
    int i, fr = -1;
    for (i = 0; i < 16; i++) {
        if (Cancels[i].d == d) { Cancels[i].item = item; if (!item) Cancels[i].d = 0; return; }
        if (!Cancels[i].d && fr < 0) fr = i;
    }
    if (fr >= 0 && item) { Cancels[fr].d = d; Cancels[fr].item = item; }
}

/* DialogDispatch ($AA68, System 7 Dialog Manager): selector in D0, high byte = parameter words */
#define STDFILTER 0xAB80                /* Execintosh's private trap behind GetStdFilterProc */
static ULONG T_DialogDispatch(Regs *r, ULONG sp)
{
    extern ULONG TrapStub(UWORD trap);
    UWORD sel = r->d[0];
    int nb = (sel >> 8) * 2;
    switch (sel & 0xFF) {
    case 0x03: WL(RL(sp), TrapStub(STDFILTER)); break;                  /* GetStdFilterProc(VAR proc) */
    case 0x04: if (RL(sp + 2)) WW(RL(sp + 2) + D_DEF, SW(sp)); break;   /* SetDialogDefaultItem(dlg, item) */
    case 0x05: SetCancelItem(RL(sp + 2), SW(sp)); break;                /* SetDialogCancelItem(dlg, item) */
    case 0x06: break;                                                   /* SetDialogTracksCursor */
    default: { static int said; if (!said++) Log("DialogDispatch $%04X not done (noErr)\n", sel); }
    }
    WW(sp + nb, 0);
    return sp + nb;
}
/* the standard filter: FUNCTION(dlg, VAR event, VAR itemHit): BOOLEAN. Return/Enter = the default
 * item, Escape/Command-period = the cancel item */
static ULONG T_StdFilter(Regs *r, ULONG sp)
{
    ULONG d = RL(sp + 8), ev = RL(sp + 4), ip = RL(sp);
    int it = 0;
    UWORD what = RW(ev);
    if (what == 3 || what == 5) {
        UBYTE ch = RB(ev + 5);
        if (ch == 13 || ch == 3) it = SW(d + D_DEF);
        else if (ch == 27 || (ch == '.' && (RW(ev + 14) & 0x0100))) it = CancelItem(d);
    }
    if (it > 0) WW(ip, it);
    BOOLRES(sp + 12, it > 0);
    return sp + 12;
}

static int DlgKey(ULONG d, UBYTE ch, UWORD mods)
{
    int e = SW(d + D_EDIT), s0, e0, ix;
    ULONG p, th, n;
    if (e < 0 || !(p = DItem(d, e + 1, 0, 0)) || !(th = RL(p)) || !RL(th)) return 0;
    if (ch == 9) {                                      /* Tab: the next edit field, all selected */
        ULONG ih = RL(d + D_ITEMS), ty;
        int n2 = ih && RL(ih) ? SW(RL(ih)) + 1 : 0, k;
        for (k = 1; k <= n2; k++) {
            int i = (e + k) % n2;
            if (DItem(d, i + 1, &ty, 0) && (RB(ty) & 127) == 16) {
                WW(d + D_EDIT, i); SelSetAll(d);
                DlgDrawItem(d, e + 1); DlgDrawItem(d, i + 1);
                return 0;
            }
        }
        return 0;
    }
    n = MMGetHandleSize(th);
    SelGet(d, &s0, &e0);
    ix = SelIdx(d, 1);
    if (ch >= 28 && ch <= 31) {
        /* arrows, as TextEdit: left/right a character (a selection collapses to its side), up/down to the
         * start/end; with Shift the selection grows from where it started */
        int to, from = SelT[ix].anchor;
        if (mods & 0x0200) {
            int moving = from == s0 ? e0 : s0;
            to = ch == 28 ? moving - 1 : ch == 29 ? moving + 1 : ch == 30 ? 0 : (int)n;
            if (to < 0) to = 0;
            if (to > (int)n) to = n;
            if (from != s0 && from != e0) from = s0;
            SelT[ix].s = from < to ? from : to; SelT[ix].e = from < to ? to : from; SelT[ix].anchor = from;
        } else {
            to = ch == 30 ? 0 : ch == 31 ? (int)n : e0 > s0 ? (ch == 28 ? s0 : e0) : ch == 28 ? s0 - 1 : s0 + 1;
            if (to < 0) to = 0;
            if (to > (int)n) to = n;
            SelSet(d, to, to);
        }
        DlgDrawItem(d, e + 1);
        return 0;
    }
    if (ch != 8 && ch != 127 && ch < 32) return 0;
    {   /* the selection goes; then the key: a character at the caret, Backspace the one before it,
         * Delete the one after it */
        int del0 = s0, del1 = e0, ins = ch != 8 && ch != 127;
        UBYTE *t;
        if (e0 == s0) {
            if (ch == 8) del0 = s0 > 0 ? s0 - 1 : 0;
            else if (ch == 127) del1 = s0 < (int)n ? s0 + 1 : s0;
        }
        if (ins && n - (del1 - del0) >= 255) return 0;
        if (del1 > del0) {
            t = (UBYTE *)RL(th);
            memmove(t + del0, t + del1, n - del1);
            n -= del1 - del0;
            MMSetHandleSize(th, n);
        }
        if (ins) {
            if (MMSetHandleSize(th, n + 1)) return 0;
            t = (UBYTE *)RL(th);
            memmove(t + del0 + 1, t + del0, n - del0);
            t[del0] = ch;
            del0++;
        }
        SelSet(d, del0, del0);
    }
    DlgDrawItem(d, e + 1);
    return e + 1;
}
/* DialogCut, Copy, Paste, Delete (what = 1 to 4) on the field typed into, with TextEdit's clipboard (length $AB0, handle $AB4) */
void DlgEdit(ULONG d, int what)
{
    int e = SW(d + D_EDIT), s0, e0, i, n;
    ULONG p, th, h = RL(0xAB4);
    if (e < 0 || !(p = DItem(d, e + 1, 0, 0)) || !(th = RL(p)) || !RL(th)) return;
    SelGet(d, &s0, &e0);
    if (what <= 2) {
        if (e0 <= s0 || !h || MMSetHandleSize(h, e0 - s0)) return;
        memcpy((void *)RL(h), (void *)(RL(th) + s0), e0 - s0);
        WW(0xAB0, e0 - s0);
    }
    if (what == 3) {
        n = h && RL(h) ? RW(0xAB0) : 0;
        if (n) for (i = 0; i < n; i++) DlgKey(d, RB(RL(h) + i), 0);
    } else if (what != 2 && e0 > s0) DlgKey(d, 8, 0);
}
/* the place in the field typed into nearest to local x: between two characters, where the click falls */
static int FieldPos(ULONG d, ULONG rc, int x)
{
    int e = SW(d + D_EDIT), n = FieldLen(d), i, l = SW(rc + 2), prev = 0;
    ULONG p = e >= 0 ? DItem(d, e + 1, 0, 0) : 0, th = p ? RL(p) : 0;
    if (!th || !RL(th)) return 0;
    x -= l;
    for (i = 1; i <= n; i++) {
        int w = MacTextWidth((UBYTE *)RL(th), i);
        if (x < (prev + w) / 2) return i - 1;
        prev = w;
    }
    return n;
}
/* one event for dialog d (standard handling): the item hit or 0; mods/ret for Return/Enter/Esc */
static int DlgEvent(ULONG d, ULONG e, int modal)
{
    UWORD what = RW(e);
    if (what == 1) {
        ULONG wh = RL(e + 10);
        int x = (WORD)wh, y = (WORD)(wh >> 16), it;
        G2L(d, &x, &y);
        it = DlgHit(d, x, y, 1);
        {   /* a click in an edit field makes it the one typed into, the caret where it was clicked; a drag
             * selects as the mouse goes, Shift-click from the caret, a double click selects the word */
            static ULONG lastd, lastt; static int lasti;
            ULONG ty, rc, when = RL(e + 6);
            int old = SW(d + D_EDIT);
            if (it && DItem(d, it, &ty, &rc) && (RB(ty) & 127) == 16) {
                int dbl = d == lastd && it == lasti && when - lastt <= RL(LM_DoubleTime), pos, ix, from, s0, e0;
                lastd = d; lasti = it; lastt = when;
                WW(d + D_EDIT, it - 1);
                if (old >= 0 && old != it - 1) DlgDrawItem(d, old + 1);
                pos = FieldPos(d, rc, x);
                SelGet(d, &s0, &e0);
                ix = SelIdx(d, 1);
                if (dbl) {
                    ULONG th = RL(DItem(d, it, 0, 0));
                    int n = FieldLen(d), a = pos, z = pos;
                    const UBYTE *t = (const UBYTE *)RL(th);
                    #define WORDCH(c) (((c) >= '0' && (c) <= '9') || ((c) >= 'A' && (c) <= 'Z') || ((c) >= 'a' && (c) <= 'z') || (c) >= 128)
                    while (a > 0 && WORDCH(t[a - 1])) a--;
                    while (z < n && WORDCH(t[z])) z++;
                    #undef WORDCH
                    if (a == z && z < n) z++;
                    SelSet(d, a, z);
                    DlgDrawItem(d, it);
                } else {
                    from = (RW(e + 14) & 0x0200) && old == it - 1 ? SelT[ix].anchor : pos;
                    for (;;) {
                        int a = from < pos ? from : pos, z = from < pos ? pos : from;
                        if (SelT[ix].s != a || SelT[ix].e != z || SelT[ix].anchor != from || old != it - 1) {
                            SelT[ix].s = a; SelT[ix].e = z; SelT[ix].anchor = from; old = it - 1;
                            DlgDrawItem(d, it);
                            DisplayRefresh(1);
                        }
                        if (!InputButton()) break;
                        Delay(1);
                        {
                            ULONG m = RL(LM_Mouse);
                            int mx = (WORD)m, my = (WORD)(m >> 16);
                            G2L(d, &mx, &my);
                            pos = FieldPos(d, rc, mx);
                        }
                    }
                    return it;                          /* (the field was tracked here: its item, as ModalDialog gives) */
                }
            } else lastd = 0;
        }
        if (it && DlgTrack(d, it, x, y)) return it;
    } else if (what == 3 || what == 5) {
        UBYTE ch = RB(e + 5);
        if (modal && (ch == 13 || ch == 3)) return SW(d + D_DEF);
        if (modal && ch == 27) {
            ULONG ty;
            int c = CancelItem(d);
            if (c > 0) return c;                                        /* SetDialogCancelItem */
            if (DItem(d, 2, &ty, 0) && (RB(ty) & 127) == 4) return 2;   /* Esc: the second button (Cancel) */
        }
        return DlgKey(d, ch, RW(e + 14));
    } else if (what == 6 && RL(e + 2) == d) {
        DlgDrawAll(d);
        QDRgnSet(RL(d + W_UPD), 0, 0, 0, 0);
    }
    return 0;
}
static ULONG T_IsDialogEvent(Regs *r, ULONG sp)
{
    ULONG ev = RL(sp), w = FrontVis();
    UWORD what = RW(ev);
    int yes = 0;
    if ((what == 6 || what == 8) && IsDlg(RL(ev + 2))) yes = 1;
    else if (IsDlg(w)) {
        if (w == StartupDlg) yes = !DlgAnswered;
        else if (what == 1) {
            ULONG wh = RL(ev + 10);
            int x = (WORD)wh, y = (WORD)(wh >> 16);
            WORD a, b, c, e;
            PortGlobal(w, &a, &b, &c, &e);
            yes = y >= a && y < c && x >= b && x < e;
        } else yes = what != 0 || SW(w + D_EDIT) >= 0;
    }
    BOOLRES(sp + 4, yes);
    return sp + 4;
}
/* DialogSelect(event, VAR dialog, VAR itemHit): BOOLEAN */
static ULONG T_DialogSelect(Regs *r, ULONG sp)
{
    ULONG ev = RL(sp + 8), w = FrontVis();
    int it = 0;
    if ((RW(ev) == 6 || RW(ev) == 8) && IsDlg(RL(ev + 2))) w = RL(ev + 2);
    if (IsDlg(w) && w == StartupDlg && !DlgAnswered) {
        DlgAnswered = 1;
        it = SW(w + D_DEF);
        Log("DialogSelect: answering item %d (OK) for the startup dialog\n", it);
    } else if (IsDlg(w)) it = DlgEvent(w, ev, 0);
    if (it) { WL(RL(sp + 4), w); WW(RL(sp), it); }
    BOOLRES(sp + 12, it != 0);
    return sp + 12;
}
/* the modal loop for dialog d with an optional filter FUNCTION(dlg, VAR event, VAR itemHit): BOOLEAN */
static ULONG EvBuf;
void TimeCheck(void);
static int ModalLoop(ULONG d, ULONG filter, ULONG itemvar)
{
    int it = 0;
    if (!EvBuf) EvBuf = MMNewPtr(16, 1);
    if (!d || !EvBuf) return 1;
    while (!it) {
        TimeCheck();                    /* TIME= and SHOTS= also while a dialog waits for input */
        if (TimePoll) TimeRun();
        /* the Mac's order, as GetNextEvent: activate, then mouse and keys, then update */
        if (!WinNextEvent(EvBuf, 1 << 8) && !InputEvent(EvBuf, 0x3E, 0) && !WinNextEvent(EvBuf, 1 << 6)) {
            WW(EvBuf, 0); WL(EvBuf + 2, 0); WL(EvBuf + 6, RL(LM_Ticks)); WL(EvBuf + 10, RL(LM_Mouse)); WW(EvBuf + 14, InputMods());
        }
        if (filter) {
            UWORD a[7];
            LONG res;
            a[0] = itemvar >> 16; a[1] = itemvar;
            a[2] = EvBuf >> 16; a[3] = EvBuf;
            a[4] = d >> 16; a[5] = d;
            a[6] = 0;
            QDSetPort(d);
            res = Call68kStack(filter, (ULONG)a, 14);
            if ((res >> 24) & 0xFF) { DisplayRefresh(1); return SW(itemvar); }
        }
        it = DlgEvent(d, EvBuf, 1);
        if (!it) { DisplayRefresh(0); if (!RW(EvBuf)) Delay(1); }
    }
    DisplayRefresh(1);
    return it;
}
static ULONG T_ModalDialog(Regs *r, ULONG sp)
{
    ULONG d = FrontVis();
    int it;
    if (!IsDlg(d)) { WW(RL(sp), 1); Log("ModalDialog: no dialog in front, answering 1\n"); return sp + 8; }
    it = ModalLoop(d, RL(sp + 4), RL(sp));
    WW(RL(sp), it);
    Log("ModalDialog -> item %d\n", it);
    return sp + 8;
}
static ULONG T_DrawDialog(Regs *r, ULONG sp) { DlgDrawAll(RL(sp)); return sp + 4; }
static ULONG T_UpdateDialog(Regs *r, ULONG sp) { DlgDrawAll(RL(sp + 4)); return sp + 8; }
static void DlgShowItem(ULONG d, int n, int show)
{
    ULONG rc, ty, p;
    int ctl, draw = 0;
    if (!(p = DItem(d, n, &ty, &rc))) return;
    ctl = (RB(ty) & 127) >= 4 && (RB(ty) & 127) <= 7 && RL(p) && RL(RL(p));
    if (show && SW(rc + 2) > 8192) { WW(rc + 2, SW(rc + 2) - 16384); WW(rc + 6, SW(rc + 6) - 16384); draw = 1; }
    else if (!show && SW(rc + 2) < 8192) {
        int l, t, rr, b;
        RectG(d, rc, &l, &t, &rr, &b);
        if (RB(d + W_VIS)) Box(l, t, rr, b, White());
        WW(rc + 2, SW(rc + 2) + 16384); WW(rc + 6, SW(rc + 6) + 16384);
    }
    /* a control item moves its control too - before it is drawn: Photoshop 4.0's Format popup was
     * drawn at its hidden place and stayed missing after Show All Files */
    if (ctl) memcpy((void *)(RL(RL(p)) + C_RECT), (void *)rc, 8);
    if (draw) DlgDrawItem(d, n);
}
static ULONG T_HideDialogItem(Regs *r, ULONG sp) { DlgShowItem(RL(sp + 2), SW(sp), 0); return sp + 6; }
static ULONG T_ShowDialogItem(Regs *r, ULONG sp) { DlgShowItem(RL(sp + 2), SW(sp), 1); return sp + 6; }
static ULONG T_ParamText(Regs *r, ULONG sp)
{
    int i;
    for (i = 0; i < 4; i++) {
        UBYTE *s = (UBYTE *)RL(sp + 12 - i * 4);
        ParamStr[i][0] = 0;
        if (s) memcpy(ParamStr[i], s, s[0] + 1);
    }
    return sp + 16;
}
/* Alert(id, filter) and Stop/Note/CautionAlert: a dBoxProc dialog from ALRT/DITL, run modally */
static ULONG T_Alert(Regs *r, ULONG sp, int icon)
{
    WORD id = SW(sp + 4);
    ULONG h = ResGet(0x414C5254, id, 0), a, d = 0, save = QDThePort();   /* 'ALRT' */
    int i, it = 1, def = 1;
    Log("Alert %d. ^0-^3:", id);
    for (i = 0; i < 4; i++) Log(" \"%.*s\"", ParamStr[i][0], ParamStr[i] + 1);
    Log("\n");
    {   /* what led to it: a program's own check that failed shows in the traps before its alert */
        extern void DumpRing(void);
        static int n;
        if (n++ < 4) DumpRing();
    }
    if (h && (a = RL(h))) {
        UBYTE rect[8];
        memcpy(rect, (void *)a, 8);
        if (MMGetHandleSize(h) >= 14) AutoPos(rect, RW(a + 12), 8);
        if ((RW(a + 10) >> 3) & 1) def = 2;             /* stage 1: bold item */
        d = MakeDialog(0, (ULONG)rect, (const UBYTE *)"\0", 0, 1, 0xFFFFFFFF, 0, ResGet(0x4449544C, SW(a + 8), 0), id);
    }
    if (d) {
        ULONG act = 0, f;
        (void)icon;
        /* the active window gets a deactivate event while the alert is up and an activate after it, as
         * on the Mac (Photoshop 4 draws its document through a port of its own: without the deactivate
         * it went on drawing the image over its "Save changes?" alert) */
        for (f = RL(LM_WindowList); f; f = RL(f + W_NEXT))
            if (RB(f + W_VIS) && RB(f + W_HILITE) && !DLGWIN(f) && SW(f + W_KIND) != 64) { act = f; break; }
        if (act) WL(0x0A68, act);
        WW(d + D_DEF, def);
        ToFront(d);
        Shown(d);
        DlgShow(d);
        DlgOutline(d, def);
        it = ModalLoop(d, RL(sp), 0);
        DlgGone(d);
        Unlink(d);
        RecalcVis();
        if (act && InList(act) && RB(act + W_VIS)) WL(0x0A64, act);
    }
    QDSetPort(save);
    Log("Alert %d -> item %d\n", id, it);
    WW(sp + 6, it);
    return sp + 6;
}
static ULONG T_AlertN(Regs *r, ULONG sp) { return T_Alert(r, sp, 0); }
/* SelectDialogItemText(dlg, item, strtSel, endSel): the edit field typed into; all of its text
 * selected or the cursor at the end (Word 5.1 moves between its dialogs' fields with it on Tab) */
static ULONG T_SelectDialogItemText(Regs *r, ULONG sp)
{
    ULONG d = RL(sp + 6), ty, p;
    int it = SW(sp + 4), st = SW(sp + 2), en = SW(sp), old;
    if (d && (p = DItem(d, it, &ty, 0)) && (RB(ty) & 127) == 16) {
        ULONG th = RL(p);
        int n = th && RL(th) ? MMGetHandleSize(th) : 0;
        old = SW(d + D_EDIT);
        WW(d + D_EDIT, it - 1);
        if (st < 0) st = 0;
        if (en > n) en = n;
        if (st > en) st = en;
        SelSet(d, st, en);
        if (old >= 0 && old != it - 1) DlgDrawItem(d, old + 1);
        DlgDrawItem(d, it);
    }
    return sp + 10;
}
static ULONG T_GetDialogItemText(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 4);
    WB(RL(sp), 0);
    if (h && RL(h)) { ULONG n = MMGetHandleSize(h); if (n > 255) n = 255; WB(RL(sp), n); memcpy((void *)(RL(sp) + 1), (void *)RL(h), n); }
    return sp + 8;
}
static ULONG T_SetDialogItemText(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 4);
    UBYTE *s = (UBYTE *)RL(sp);
    if (h && RL(h) && MMSetHandleSize(h, s[0]) == 0) memcpy((void *)RL(h), s + 1, s[0]);
    {   /* redraw it where it is shown */
        int x;
        for (x = 0; x < MAXDLG; x++) if (DS[x].w && DS[x].save) {
            ULONG ih = RL(DS[x].w + D_ITEMS);
            int i, n = ih && RL(ih) ? SW(RL(ih)) + 1 : 0;
            for (i = 1; i <= n; i++) if (RL(DItem(DS[x].w, i, 0, 0)) == h) DlgDrawItem(DS[x].w, i);
        }
    }
    return sp + 8;
}

/* ---- Standard File (Pack3): Execintosh's own Save and Open boxes over the program directory ---- */

int FileDirList(UBYTE (*names)[64], ULONG *types, int max);
#define SFMAX 128
#define SFROWS 9
static UBYTE SFNames[SFMAX][64];
static ULONG SFTypes[SFMAX];

static void SFButton(int l, int t, int rr, int b, const char *title, int def, int inv)
{
    int tw = TextRawWidth((const UBYTE *)title, strlen(title), MFONT, 1);
    Box(l + 1, t + 1, rr - 1, b - 1, inv ? Black() : White());
    HLine(l + 2, rr - 2, t, Black()); HLine(l + 2, rr - 2, b - 1, Black());
    Box(l, t + 2, l + 1, b - 2, Black()); Box(rr - 1, t + 2, rr, b - 2, Black());
    TextRaw((const UBYTE *)title, strlen(title), l + (rr - l - tw) / 2, t + (b - t - TextRawHeight(MFONT)) / 2, inv ? White() : Black(), MFONT, 1);
    if (def) { Frame1(l - 4, t - 4, rr + 4, b + 4, Black()); Frame1(l - 3, t - 3, rr + 3, b + 3, Black()); Frame1(l - 2, t - 2, rr + 2, b + 2, Black()); }
}

/* put: 1 = Save box (name typed in name[]), 0 = Open box (a listed file chosen into name[]).
 * Returns 1 for Save/Open, 0 for Cancel. */
/* the program's file filter: TRUE = leave the file out. yd: 1 = it takes yourDataPtr too */
static ULONG SFFilter, SFYourData;
static int SFYD;
/* the folder the file dialogs show (a dirID of fileman's volume); kept between calls, as the Mac does */
#define FOLDTYPE 0x666F6C64UL
static LONG SFDir = 2;
static int SFHookReply;                 /* the hook ended the dialog with a reply of its own (Select "folder") */
int FileDirListIn(LONG dir, UBYTE (*names)[64], ULONG *types, int max, int dirs);
LONG FileSubDir(LONG dir, const UBYTE *pname);
LONG FileParentDir(LONG dir);
void FileDirName(LONG dir, UBYTE *pname);
ULONG FileCreator(LONG dir, const UBYTE *pname);
static int SFFiltered(const UBYTE *nm, ULONG type)
{
    static ULONG pb, nameb;
    UWORD a[5];
    LONG res;
    if (!SFFilter) return 0;
    if (!pb) { pb = MMNewPtr(128, 1); nameb = MMNewPtr(64, 1); }
    if (!pb || !nameb) return 0;
    memset((void *)pb, 0, 128);
    memcpy((void *)nameb, nm, nm[0] + 1);
    WL(pb + 18, nameb); WW(pb + 22, -1);            /* ioNamePtr, ioVRefNum */
    WL(pb + 32, type); WL(pb + 36, FileCreator(SFDir, nm));   /* ioFlFndrInfo: type, creator (was a fixed 'War1') */
    WL(pb + 48, SFDir);                             /* ioDirID */
    if (SFYD) { a[0] = SFYourData >> 16; a[1] = SFYourData; a[2] = pb >> 16; a[3] = pb; a[4] = 0; res = Call68kStack(SFFilter, (ULONG)a, 10); }
    else { a[0] = pb >> 16; a[1] = pb; a[2] = 0; res = Call68kStack(SFFilter, (ULONG)a, 6); }
    return ((res >> 24) & 0xFF) != 0;
}
/* a custom SFPGetFile/SFPPutFile dialog (dlgID): its extra buttons (items past the standard ones) and
 * its first extra static text (the prompt) are added to the box; a click on an extra button goes to the
 * program's dlgHook(item, theDialog) with a hidden dialog made from the same DLOG, and the item it
 * returns decides: Open/Save, Cancel, or stay (Photoshop 2.0: "Where is the preferences file?" + New) */
#define SFXMAX 4
static ULONG SFHook, SFDlg;
static int SFXN, SFXItem[SFXMAX], SFHookYD;
static UBYTE SFXTitle[SFXMAX][32], SFXText[80], SFTitle[2][32];   /* SFTitle: items 1 and 2 (Open/Save, Cancel) */
/* newer: CustomGetFile/CustomPutFile (System 7), whose standard get dialog has 9 items, not 10 */
static void SFCustom(WORD id, int put, int newer)
{
    ULONG h = ResGet(0x444C4F47, id, 0), d, items, p;   /* 'DLOG' */
    int n, i, first = put ? 13 : newer ? 10 : 11, cancel = !put && !newer ? 3 : 2;   /* (old Get dialogs: Cancel is item 3) */
    SFXN = 0; SFXText[0] = 0; SFDlg = 0; SFTitle[0][0] = SFTitle[1][0] = 0;
    if (!h || !(d = RL(h))) return;
    /* refCon 'stdf' (sfMainDialogRefCon): hooks look for it - Photoshop 4.0's did nothing without it,
     * its Format popups stayed empty */
    SFDlg = MakeDialog(0, d, (UBYTE *)(d + 20), 0, SW(d + 8), (ULONG)-1, 0x73746466, ResGet(0x4449544C, SW(d + 18), 0), id);
    if (!SFDlg || !(items = RL(SFDlg + D_ITEMS)) || !RL(items)) return;
    p = RL(items);
    n = SW(p) + 1;
    p += 2;
    for (i = 1; i <= n; i++) {
        UBYTE ty = RB(p + 12) & 0x7F, len = RB(p + 13);
        if ((i == 1 || i == cancel) && ty == 4 && len) {   /* the dialog's own names for Open/Save and Cancel ("None") */
            int k = i == 1 ? 0 : 1;
            SFTitle[k][0] = len > 30 ? 30 : len;
            memcpy(SFTitle[k] + 1, (void *)(p + 14), SFTitle[k][0]);
        }
        if (i >= first && ty == 4 && len && SFXN < SFXMAX) {   /* button (an untitled one is named by the hook: left out) */
            SFXItem[SFXN] = i;
            SFXTitle[SFXN][0] = len > 30 ? 30 : len;
            memcpy(SFXTitle[SFXN] + 1, (void *)(p + 14), SFXTitle[SFXN][0]);
            SFXN++;
        } else if (i >= first && ty == 8 && !SFXText[0] && len) {
            SFXText[0] = len > 78 ? 78 : len;
            memcpy(SFXText + 1, (void *)(p + 14), SFXText[0]);
        }
        p += 14 + len + (len & 1);
    }
}
/* extra buttons the hook hid at its first call (HideDItem: left + 16384) are left out of the box */
static void SFDropHidden(void)
{
    int i, j = 0;
    for (i = 0; i < SFXN; i++) {
        ULONG rc;
        if (DItem(SFDlg, SFXItem[i], 0, &rc) && SW(rc + 2) >= 8192) continue;
        SFXItem[j] = SFXItem[i]; memcpy(SFXTitle[j], SFXTitle[i], 32); j++;
    }
    SFXN = j;
}
/* typing in a file list selects the first name that starts with what was typed, as Standard File does
 * (the letters typed within a second count together) */
static int SFTypeSel(int n, UBYTE ch, int cur)
{
    static UBYTE buf[32];
    static int len;
    static ULONG at;
    int k;
    if (RL(LM_Ticks) - at > 60) len = 0;
    at = RL(LM_Ticks);
    if (len < 31) buf[len++] = ch;
    for (k = 0; k < n; k++) if (SFNames[k][0] >= len && !strnicmp((char *)SFNames[k] + 1, (char *)buf, len)) return k;
    return cur;
}
static int SFCallHook(int item)
{
    UWORD a[6];
    LONG res;
    if (!SFHook || !SFDlg) return item;
    if (SFHookYD) {     /* DlgHookYDProcPtr(item, theDialog, yourDataPtr): short */
        a[0] = SFYourData >> 16; a[1] = SFYourData; a[2] = SFDlg >> 16; a[3] = SFDlg; a[4] = item; a[5] = 0;
        res = Call68kStack(SFHook, (ULONG)a, 12);
    } else {            /* DlgHookProcPtr(item, theDialog): short */
        a[0] = SFDlg >> 16; a[1] = SFDlg; a[2] = item; a[3] = 0;
        res = Call68kStack(SFHook, (ULONG)a, 8);
    }
    if (item != 100 || (WORD)(res >> 16) != 100) Log("StandardFile dlgHook(%d) -> %d\n", item, (WORD)(res >> 16));   /* (null events: only when they do something) */
    return (WORD)(res >> 16);
}
/* Save over a file that is there: "Replace existing "name"?" with Cancel (the default) and Replace,
 * as Standard File asks on the Mac. 1 = replace. Made from an item list built here (no resources) */
static int SFExists(const UBYTE *name);
static int SFAskReplace(const UBYTE *name)
{
    static const UBYTE pre[] = "Replace existing \xD2", post[] = "\xD3?";
    UBYTE txt[96], rect[8] = { 0, 0, 0, 0, 0, 92, 1, 74 };    /* 92 x 330 */
    ULONG ih, p, d, save = QDThePort();
    int n = 0, it = 2, i;
    memcpy(txt, pre, sizeof pre - 1); n = sizeof pre - 1;
    for (i = 1; i <= name[0] && n < 90; i++) txt[n++] = name[i];
    memcpy(txt + n, post, sizeof post - 1); n += sizeof post - 1;
    if (!(ih = MMNewHandle(2 + 4 * 14 + 8 + 8 + ((n + 1) & ~1) + 2, 1))) return 1;
    p = RL(ih);
    WW(p, 3); p += 2;                                   /* 4 items */
    #define SFITEM(T, L, B, R, K, S, N) do { WW(p + 4, T); WW(p + 6, L); WW(p + 8, B); WW(p + 10, R); WB(p + 12, K); WB(p + 13, N); \
        memcpy((void *)(p + 14), S, N); p += 14 + (((N) + 1) & ~1); } while (0)
    SFITEM(60, 162, 80, 230, 4, "Replace", 7);
    SFITEM(60, 248, 80, 316, 4, "Cancel", 6);
    SFITEM(10, 66, 50, 318, 0x88, txt, n);
    SFITEM(10, 20, 42, 52, 0xA0, "\0\2", 2);           /* the caution icon */
    #undef SFITEM
    AutoPos(rect, 0x300A, 8);
    d = MakeDialog(0, (ULONG)rect, (const UBYTE *)"\0", 0, 1, 0xFFFFFFFF, 0, ih, 0);
    if (d) {
        WW(d + D_DEF, 2);
        ToFront(d); Shown(d); DlgShow(d); DlgOutline(d, 2);
        it = ModalLoop(d, 0, 0);
        DlgGone(d); Unlink(d); RecalcVis();
    }
    QDSetPort(save);
    Log("StandardFile: replace \"%.*s\"? -> %s\n", name[0], name + 1, it == 1 ? "Replace" : "Cancel");
    return it == 1;
}
static int SFBox(int put, const UBYTE *prompt, UBYTE *name, ULONG typelist, int ntypes, ULONG *type)
{
    enum { L = 130, T = 100, R = 510, B = 370 };
    int n = 0, i, sel = -1, top = 0, done = -1, lastclick = -1, y, namesel = put && name[0];   /* the default name starts selected: typing replaces it */
    ULONG lastt = 0;
    UBYTE *save;
    int listT = put ? T + 70 : T + 36, listB = listT + SFROWS * 16 + 4;
    int okL = R - 100, okT = B - 34, okR = R - 20, okB = B - 14, caL = R - 200, caR = R - 120;
    int xT = !put && SFXN >= 2 ? okT - 30 : okT;        /* two or more extra buttons: a row of their own above */
    {   /* the files to show */
        UBYTE (*all)[64] = SFNames;
        int k, m = FileDirList(all, SFTypes, SFMAX);
        for (k = 0; k < m; k++) {
            int ok = ntypes <= 0 || put;
            for (i = 0; i < ntypes && !ok; i++) if (RL(typelist + i * 4) == SFTypes[k]) ok = 1;
            if (ok && !put && SFFiltered(SFNames[k], SFTypes[k])) ok = 0;
            if (ok) { memmove(SFNames[n], SFNames[k], 64); SFTypes[n] = SFTypes[k]; n++; }
        }
    }
    if (!put && n) sel = 0;
    save = AllocVec((R - L + 2) * (B - T + 2), MEMF_ANY);
    if (save) for (y = T; y < B + 2; y++) memcpy(save + (y - T) * (R - L + 2), Screen + y * SCRW + L, R - L + 2);
    if (!EvBuf) EvBuf = MMNewPtr(16, 1);
    while (done < 0) {
        /* draw */
        Box(L, T, R, B, White());
        Frame1(L, T, R, B, Black()); Frame1(L + 3, T + 3, R - 3, B - 3, Black()); Frame1(L + 4, T + 4, R - 4, B - 4, Black());
        HLine(L + 1, R + 2, B, Black()); HLine(L + 1, R + 2, B + 1, Black()); Box(R, T + 2, R + 2, B, Black());
        if (put) {
            MacTextDraw(prompt + 1, prompt[0], L + 16, T + 14, Black());
            Frame1(L + 16, T + 38, R - 16, T + 58, Black());
            if (namesel) {
                Box(L + 18, T + 40, L + 22 + MacTextWidth(name + 1, name[0]), T + 56, Black());
                MacTextDraw(name + 1, name[0], L + 20, T + 40, White());
            } else {
                MacTextDraw(name + 1, name[0], L + 20, T + 40, Black());
                HLine(L + 20 + MacTextWidth(name + 1, name[0]) + 1, L + 22 + MacTextWidth(name + 1, name[0]), T + 54, Black());   /* caret */
            }
        } else if (SFXText[0]) MacTextDraw(SFXText + 1, SFXText[0], L + 16, T + 12, Black());
        else MacTextDraw((const UBYTE *)"Open which file?", 16, L + 16, T + 12, Black());
        Frame1(L + 16, listT, R - 16, listB, Black());
        for (i = 0; i < SFROWS && top + i < n; i++) {
            int ry = listT + 2 + i * 16, hi = !put && top + i == sel;
            if (hi) Box(L + 17, ry, R - 17, ry + 16, Black());
            MacTextDraw(SFNames[top + i] + 1, SFNames[top + i][0], L + 22, ry + 1, put ? Gray() : hi ? White() : Black());
        }
        if (!n) MacTextDraw((const UBYTE *)"no files", 8, L + 22, listT + 3, Gray());
        {
            char t1[32], t2[32];
            if (SFTitle[0][0]) { memcpy(t1, SFTitle[0] + 1, SFTitle[0][0]); t1[SFTitle[0][0]] = 0; } else strcpy(t1, put ? "Save" : "Open");
            if (SFTitle[1][0]) { memcpy(t2, SFTitle[1] + 1, SFTitle[1][0]); t2[SFTitle[1][0]] = 0; } else strcpy(t2, "Cancel");
            SFButton(okL, okT, okR, okB, t1, 1, 0);
            SFButton(caL, okT, caR, okB, t2, 0, 0);
        }
        for (i = 0; i < SFXN; i++) {
            char t[32];
            memcpy(t, SFXTitle[i] + 1, SFXTitle[i][0]); t[SFXTitle[i][0]] = 0;
            SFButton(L + 20 + i * 90, xT, L + 100 + i * 90, xT + okB - okT, t, 0, 0);
        }
        DisplayRefresh(1);
        /* wait for an event */
        for (;;) {
            TimeCheck();
            if (TimePoll) TimeRun();
            if (InputEvent(EvBuf, 0x3E, 0)) break;
            DisplayRefresh(0);
            Delay(1);
        }
        if (RW(EvBuf) == 1) {
            ULONG wh = RL(EvBuf + 10);
            int mx = (WORD)wh, my = (WORD)(wh >> 16);
            if (my >= okT && my < okB && mx >= okL && mx < okR) done = 1;
            else if (my >= okT && my < okB && mx >= caL && mx < caR) done = 0;
            else if (my >= xT && my < xT + okB - okT && mx >= L + 20 && mx < L + 100 + (SFXN - 1) * 90 && (mx - L - 20) % 90 < 80) {
                int it = SFCallHook(SFXItem[(mx - L - 20) / 90]);
                if (it == 1) done = 2;                  /* the hook said Open/Save: as it set up */
                else if (it == (put ? 2 : 3)) done = 0;
            }
            else if (!put && mx > L + 16 && mx < R - 16 && my > listT && my < listB - 2) {
                int row = top + (my - listT - 2) / 16;
                if (row < n) {
                    if (row == lastclick && RL(LM_Ticks) - lastt < 30) done = 1;
                    sel = row; lastclick = row; lastt = RL(LM_Ticks);
                }
            }
        } else if (RW(EvBuf) == 3 || RW(EvBuf) == 5) {
            UBYTE ch = RB(EvBuf + 5), key = RB(EvBuf + 4);
            if (ch == 13 || ch == 3) done = 1;
            else if (ch == 27) done = 0;
            else if (!put && (key == 0x7E || ch == 30) && sel > 0) sel--;
            else if (!put && (key == 0x7D || ch == 31) && sel < n - 1) sel++;
            else if (!put && ch >= 32 && ch < 127) sel = SFTypeSel(n, ch, sel);
            else if (put && ch == 8 && name[0]) { if (namesel) name[0] = 0; else name[0]--; namesel = 0; }
            else if (put && ch >= 32 && ch != ':' && ch != '/' && (namesel || name[0] < 31)) { if (namesel) name[0] = 0; namesel = 0; name[++name[0]] = ch; }
            else if (put && (key == 0x7B || key == 0x7C)) namesel = 0;   /* left/right arrow: caret at the end */
            if (sel >= 0 && sel < top) top = sel;
            if (sel >= top + SFROWS) top = sel - SFROWS + 1;
        }
        if (done == 1 && put && !name[0]) done = -1;            /* no name: nothing to save */
        if (done == 1 && put && SFExists(name) && !SFAskReplace(name)) done = -1;
        if (done == 1 && !put && sel < 0) done = 0;
    }
    if (done == 2) done = 1;
    if (done && !put && sel >= 0) { memcpy(name, SFNames[sel], SFNames[sel][0] + 1); *type = SFTypes[sel]; }
    if (save) { for (y = T; y < B + 2; y++) memcpy(Screen + y * SCRW + L, save + (y - T) * (R - L + 2), R - L + 2); FreeVec(save); }
    ScreenDirty(L, T, R + 2, B + 2);
    DisplayRefresh(1);
    return done;
}

/* CustomPutFile/CustomGetFile with the program's own dialog: that dialog itself on the screen, as the Mac
 * shows it - its layout, its controls drawn by the program's own CDEFs (Photoshop 4.0: the Format popup,
 * the preview checkboxes), each item hit going to the hook. Execintosh draws the standard parts into
 * their items: the file list (7), the folder (8), the volume (4) and the name field (10). */
#define SFI_VOL 4
#define SFI_LIST 7
#define SFI_FOLDER 8
#define SFI_NAME 10
static ULONG T_TrackControl(Regs *r, ULONG sp);
static void SFReplyNew(ULONG rp, int good, int replacing, ULONG type, const UBYTE *name);
static int SFExists(const UBYTE *name);
static int SFItemG(ULONG d, int it, int *l, int *t, int *rr, int *b)     /* a shown item's global box */
{
    ULONG rc;
    *l = *t = *rr = *b = 0;
    if (!DItem(d, it, 0, &rc) || SW(rc + 2) >= 8192 || SW(rc + 4) <= SW(rc)) return 0;
    RectG(d, rc, l, t, rr, b);
    return 1;
}
static void SFDlgParts(ULONG d, int put, const UBYTE *name, int namesel, int n, int top, int sel, int rows)
{
    int l, t, rr, b, i;
    if (SFItemG(d, SFI_LIST, &l, &t, &rr, &b)) {
        int sb = rr - 15;                               /* the list's scroll bar, 15 wide inside the frame */
        Box(l, t, rr, b, White()); Frame1(l, t, rr, b, Black());
        for (i = 0; i < rows && top + i < n; i++) {
            int ry = t + 1 + i * 16, hi = top + i == sel, fold = SFTypes[top + i] == FOLDTYPE, c;
            c = hi ? White() : put && !fold ? Gray() : Black();   /* Save box: files grey, folders black */
            if (hi) Box(l + 1, ry, sb, ry + 16, Black());
            if (fold) {                                 /* a small folder */
                Frame1(l + 4, ry + 4, l + 18, ry + 14, c); HLine(l + 5, l + 10, ry + 3, c); HLine(l + 5, l + 17, ry + 6, c);
            }
            MacTextDraw(SFNames[top + i] + 1, SFNames[top + i][0], l + 22, ry + 1, c);
        }
        Box(sb, t + 1, rr - 1, b - 1, n > rows ? RGB8(219, 215, 219) : White());
        Box(sb, t + 1, sb + 1, b - 1, Black());
        HLine(sb, rr - 1, t + 15, Black()); HLine(sb, rr - 1, b - 16, Black());
        for (i = 0; i < 4; i++) {                       /* the arrows: black when it can scroll, grey when not */
            int c = n > rows ? Black() : Gray(), mx = sb + 7;
            HLine(mx - i, mx + i + 1, t + 5 + i, c);
            HLine(mx - i, mx + i + 1, b - 6 - i, c);
        }
        if (n > rows) {                                 /* the thumb */
            int span = (b - 16) - (t + 15) - 16, ty2 = t + 15 + (int)((LONG)span * top / (n - rows));
            Box(sb + 1, ty2 + 1, rr - 1, ty2 + 16, RGB8(154, 146, 154)); Frame1(sb, ty2, rr, ty2 + 17, Black());
        }
    }
    if (SFItemG(d, SFI_FOLDER, &l, &t, &rr, &b)) {     /* the folder popup: the folder shown */
        UBYTE fn[34];
        FileDirName(SFDir, fn);
        Box(l, t, rr, b, White()); Frame1(l, t, rr - 1, b - 1, Black()); HLine(l + 1, rr, b - 1, Black()); Box(rr - 1, t + 1, rr, b, Black());
        MacTextDraw(fn + 1, fn[0], l + 8, t + 1, Black());
        for (i = 0; i < 4; i++) HLine(rr - 18 + i, rr - 11 - i, t + 7 + i, Black());
    }
    if (SFItemG(d, SFI_VOL, &l, &t, &rr, &b)) { Box(l, t, rr, b, White()); MacTextDraw((const UBYTE *)"Execintosh", 10, l + 20, t, Black()); }   /* the volume (fileman's VOLNAME) */
    if (put && SFItemG(d, SFI_NAME, &l, &t, &rr, &b)) {
        int w = MacTextWidth(name + 1, name[0]);
        Box(l, t, rr, b, White()); Frame1(l - 3, t - 3, rr + 3, b + 3, Black());
        if (namesel && name[0]) { Box(l, t, l + w + 2, b, Black()); MacTextDraw(name + 1, name[0], l + 1, t, White()); }
        else { MacTextDraw(name + 1, name[0], l + 1, t, Black()); if (l + w + 2 < rr) Box(l + w + 2, t + 1, l + w + 3, b - 1, Black()); }
    }
}
/* the name field's text handle and name[] kept the same: the hook may read or set it */
static void SFNameItem(ULONG d, UBYTE *name, int toitem)
{
    ULONG p = DItem(d, SFI_NAME, 0, 0), th, k;
    if (!p || !(th = RL(p)) || !RL(th)) return;
    if (toitem) { if (!MMSetHandleSize(th, name[0])) memcpy((void *)RL(th), name + 1, name[0]); }
    else { k = MMGetHandleSize(th); if (k > 31) k = 31; name[0] = k; memcpy(name + 1, (void *)RL(th), k); }
}
static int SFFill(int put, ULONG typelist, int ntypes)     /* the files to show (again: sfHookRebuildList) */
{
    int k, i, n = 0, m = FileDirListIn(SFDir, SFNames, SFTypes, SFMAX, 1);
    for (k = 0; k < m; k++) {
        int ok = ntypes <= 0 || put || SFTypes[k] == FOLDTYPE;
        if (SFTypes[k] == FOLDTYPE) { memmove(SFNames[n], SFNames[k], 64); SFTypes[n] = SFTypes[k]; n++; continue; }   /* folders: always */
        for (i = 0; i < ntypes && !ok; i++) if (RL(typelist + i * 4) == SFTypes[k]) ok = 1;
        if (ok && !put && SFFiltered(SFNames[k], SFTypes[k])) ok = 0;
        if (ok) { memmove(SFNames[n], SFNames[k], 64); SFTypes[n] = SFTypes[k]; n++; }
    }
    return n;
}
static int SFDlgBox(int put, const UBYTE *prompt, UBYTE *name, ULONG typelist, int ntypes, ULONG *type, ULONG reply)
{
    ULONG d = SFDlg, lastt = 0, lastnull = 0;
    int n = 0, sel = -1, top = 0, done = -1, lastclick = -1, namesel = put && name[0], rows = SFROWS, l, t, rr, b, dirty = 1;
    WORD wd = SW(d + 22) - SW(d + 18), ht = SW(d + 20) - SW(d + 16);
    (void)prompt;
    n = SFFill(put, typelist, ntypes);
    if (!put && n) sel = 0;
    {   /* centred, a third of the way down, as Standard File places it */
        ULONG pm = RL(RL(d + 2));
        WORD v = (SCRH - ht) / 3, h = (SCRW - wd) / 2;
        if (v < 28) v = 28;
        WW(pm + 6, -v + SW(d + 16)); WW(pm + 8, -h + SW(d + 18));
        WW(pm + 10, SW(pm + 6) + SCRH); WW(pm + 12, SW(pm + 8) + SCRW);
        CalcRgns(d);
    }
    if (put) { SFNameItem(d, name, 1); WW(d + D_EDIT, SFI_NAME - 1); }
    else WW(d + D_EDIT, -1);
    WW(d + D_DEF, 1);
    ToFront(d); Shown(d); DlgShow(d);
    DlgDrawAll(d); DlgOutline(d, 1);
    QDRgnSet(RL(d + W_UPD), 0, 0, 0, 0);
    if (SFItemG(d, SFI_LIST, &l, &t, &rr, &b)) rows = (b - t - 2) / 16;
    if (!EvBuf) EvBuf = MMNewPtr(16, 1);
    while (done < 0) {
        int it = 0, hit = 0;
        LONG newdir = -1;
        if (dirty) {
            ULONG p1 = DItem(d, 1, 0, 0);
            SFDlgParts(d, put, name, namesel, n, top, sel, rows);
            if (!put && p1 && RL(p1) && RL(RL(p1))) {   /* Open is dimmed while nothing is selected, as on the Mac */
                UBYTE want = sel < 0 ? 255 : 0;
                if (RB(RL(RL(p1)) + C_HILITE) != want) { WB(RL(RL(p1)) + C_HILITE, want); DrawCtl(RL(p1)); }
            }
            DisplayRefresh(1); dirty = 0;
        }
        for (;;) {
            TimeCheck();
            if (TimePoll) TimeRun();
            if (InputEvent(EvBuf, 0x3E, 0)) break;
            if (SFHook && RL(LM_Ticks) - lastnull >= 6) { WW(EvBuf, 0); break; }    /* sfHookNullEvent */
            DisplayRefresh(0);
            Delay(1);
        }
        if (!RW(EvBuf)) { hit = 100; lastnull = RL(LM_Ticks); }
        else dirty = 1;
        if (RW(EvBuf) == 1) {
            ULONG wh = RL(EvBuf + 10), ty, p;
            int x = (WORD)wh, y = (WORD)(wh >> 16), k;
            G2L(d, &x, &y);
            it = DlgHit(d, x, y, 1);
            p = it ? DItem(d, it, &ty, 0) : 0;
            k = p ? RB(ty) & 127 : -1;
            if (it == SFI_LIST && SFItemG(d, SFI_LIST, &l, &t, &rr, &b) && (WORD)wh >= rr - 15) {
                int gy = (WORD)(wh >> 16), mx = n > rows ? n - rows : 0;     /* the scroll bar: arrows a line, track a page */
                if (gy < t + 16) top--;
                else if (gy >= b - 16) top++;
                else if (mx) top += gy < t + 15 + (int)((LONG)((b - 16) - (t + 15) - 16) * top / mx) ? -rows : rows;
                if (top > mx) top = mx;
                if (top < 0) top = 0;
            } else if (it == SFI_LIST) {
                if (SFItemG(d, SFI_LIST, &l, &t, &rr, &b)) {
                    int row = top + ((WORD)(wh >> 16) - t - 1) / 16;
                    if (row < n && (!put || SFTypes[row] == FOLDTYPE)) {   /* (Save box: only folders are chosen) */
                        if (row == lastclick && RL(LM_Ticks) - lastt < 30) hit = SFTypes[row] == FOLDTYPE ? 103 : 1;   /* double click: into it / Open */
                        sel = row; lastclick = row; lastt = RL(LM_Ticks);
                    } else if (put) sel = -1;
                }
            } else if (it == SFI_FOLDER && SFItemG(d, SFI_FOLDER, &l, &t, &rr, &b)) {
                /* the folder popup: the folders up to the volume; the one chosen is shown */
                ULONG mh = MMNewHandle(16, 1), res;
                LONG dirs[16], dd = SFDir;
                int nd = 0;
                if (mh) {
                    ULONG m = RL(mh);
                    WW(m, 0x7FF0); WL(m + 6, StubMDEF()); WL(m + 10, 0xFFFFFFFF); WB(m + 14, 0); WB(m + 15, 0);
                    for (;;) {
                        UBYTE fn[34];
                        FileDirName(dd, fn);
                        AddItem(mh, fn + 1, fn[0]);
                        dirs[nd++] = dd;
                        if (dd == 2 || nd == 16) break;
                        dd = FileParentDir(dd);
                    }
                    res = PopUpSel(mh, t, l, 1, rr - l);    /* as wide as the popup */
                    MMDisposeHandle(mh);
                    if ((res & 0xFFFF) > 1 && (int)(res & 0xFFFF) <= nd) newdir = dirs[(res & 0xFFFF) - 1];
                }
            } else if (put && it == SFI_NAME) namesel = 0;
            else if (k >= 4 && k <= 7 && RL(p) && RL(RL(p))) {
                ULONG a[4];                             /* TrackControl(control, startPt, actionProc): -1 = its own */
                WL((ULONG)a, 0xFFFFFFFF); WL((ULONG)a + 4, ((ULONG)(UWORD)y << 16) | (UWORD)x); WL((ULONG)a + 8, RL(p));
                QDSetPort(d);
                T_TrackControl(0, (ULONG)a);
                if (SW((ULONG)a + 12)) hit = it;
            }
        } else if (RW(EvBuf) == 3 || RW(EvBuf) == 5) {
            UBYTE ch = RB(EvBuf + 5), key = RB(EvBuf + 4);
            if (ch == 13 || ch == 3) hit = sel >= 0 && SFTypes[sel] == FOLDTYPE ? 103 : 1;   /* a folder chosen: into it */
            else if (ch == 27 || (ch == '.' && (RW(EvBuf + 14) & 0x0100))) hit = 2;
            else if ((key == 0x7E || ch == 30) && (RW(EvBuf + 14) & 0x0100)) { if (SFDir != 2) newdir = FileParentDir(SFDir); }   /* Cmd-Up: the folder above */
            else if (!put && (key == 0x7E || ch == 30) && sel > 0) sel--;
            else if (!put && (key == 0x7D || ch == 31) && sel < n - 1) sel++;
            else if (!put && ch >= 32 && ch < 127) sel = SFTypeSel(n, ch, sel);
            else if (put && ch == 8 && name[0]) { if (namesel) name[0] = 0; else name[0]--; namesel = 0; SFNameItem(d, name, 1); }
            else if (put && ch >= 32 && ch != ':' && (namesel || name[0] < 31)) { if (namesel) name[0] = 0; namesel = 0; name[++name[0]] = ch; SFNameItem(d, name, 1); }
            else if (put && (key == 0x7B || key == 0x7C)) namesel = 0;
            if (sel >= 0 && sel < top) top = sel;
            if (sel >= top + rows) top = sel - rows + 1;
        }
        if (hit == 1 && sel >= 0 && SFTypes[sel] == FOLDTYPE) hit = 103;   /* Open/Save on a folder: into it (sfHookOpenFolder) */
        if (hit) {                                      /* the item goes to the hook; what it gives back counts */
            int r2;
            if (hit == 1 && put && !name[0]) continue;  /* no name: nothing to save */
            /* the reply holds the current choice while the dialog is up: Photoshop 4.0 shows the
             * selected file's format from it */
            if (sel >= 0 && (!put || SFTypes[sel] == FOLDTYPE)) SFReplyNew(reply, 1, 0, SFTypes[sel], SFNames[sel]);
            else if (put) SFReplyNew(reply, 1, hit == 1 && SFExists(name), 0, name);
            else SFReplyNew(reply, 1, 0, 0, (const UBYTE *)"");   /* nothing chosen: the folder shown (parID) */
            if (hit != 1) WB(reply, 0);                 /* sfGood only when it is chosen */
            QDSetPort(d);
            r2 = SFCallHook(hit);
            if (put) { UBYTE was[32]; memcpy(was, name, name[0] + 1); SFNameItem(d, name, 0); if (memcmp(was, name, name[0] + 1)) dirty = 1; }
            if (r2 == 1 && hit != 1 && hit != 100) { done = 1; SFHookReply = 1; WB(reply, 1); }   /* the hook's own button (Select "folder"): its reply */
            else if (r2 == 1 && !(put && !name[0]) && (put || (sel >= 0 && SFTypes[sel] != FOLDTYPE))) {
                if (!put || !SFExists(name) || SFAskReplace(name)) done = 1;
                dirty = 1;
            }
            else if (r2 == 2) done = 0;
            else if (r2 == 103 && sel >= 0 && SFTypes[sel] == FOLDTYPE) newdir = FileSubDir(SFDir, SFNames[sel]);   /* sfHookOpenFolder */
            else if (r2 == 6 || r2 == 105) newdir = 2;  /* Desktop / sfHookGoToDesktop: the volume's top */
            else if (r2 == 107) newdir = FileParentDir(SFDir);   /* sfHookGoToParent */
            else if (r2 == 101) {                       /* sfHookRebuildList: Show All Files */
                n = SFFill(put, typelist, ntypes);
                sel = !put && n ? 0 : -1; top = 0; lastclick = -1; dirty = 1;
            } else if (r2 == 110 && !put) {             /* sfHookChangeSelection: the file in reply.sfFile */
                const UBYTE *want = (const UBYTE *)(reply + 12);
                int k;
                for (k = 0; k < n; k++)
                    if (SFNames[k][0] == want[0] && !strnicmp((char *)SFNames[k] + 1, (const char *)want + 1, want[0])) { sel = k; dirty = 1; break; }
                if (sel >= 0 && sel < top) top = sel;
                if (sel >= top + rows) top = sel - rows + 1;
            }
        }
        if (newdir >= 2 && newdir != SFDir) {           /* another folder: its files */
            SFDir = newdir;
            n = SFFill(put, typelist, ntypes);
            sel = !put && n ? 0 : -1; top = 0; lastclick = -1; dirty = 1;
        }
    }
    if (SFHook && !SFHookReply) {                       /* sfHookLastCall, the reply as chosen */
        if (put) SFReplyNew(reply, done == 1, done == 1 && SFExists(name), 0, name);   /* sfReplacing */
        else if (sel >= 0) SFReplyNew(reply, done == 1, 0, SFTypes[sel], SFNames[sel]);
        QDSetPort(d);
        SFCallHook(-2);
    }
    if (SFHookReply) { memcpy(name, (void *)(reply + 12), RB(reply + 12) > 63 ? 64 : RB(reply + 12) + 1); *type = RL(reply + 2); }
    else if (done && !put && sel >= 0) { memcpy(name, SFNames[sel], SFNames[sel][0] + 1); *type = SFTypes[sel]; }
    return done;
}

static int SFExists(const UBYTE *name)          /* (its own list: SFNames is the one on the screen) */
{
    static UBYTE nm[SFMAX][64];
    static ULONG ty[SFMAX];
    int i, m = FileDirListIn(SFDir, nm, ty, SFMAX, 0);
    char an[64];
    for (i = 0; i < name[0] && i < 63; i++) an[i] = name[1 + i] == '/' ? '_' : name[1 + i];   /* as fileman stores it */
    for (i = 0; i < m; i++) if (nm[i][0] == name[0] && !strnicmp((char *)nm[i] + 1, an, name[0])) return 1;
    return 0;
}
/* StandardFileReply (new calls) or SFReply (old calls); a folder: sfIsFolder, no type */
static void SFReplyNew(ULONG rp, int good, int replacing, ULONG type, const UBYTE *name)
{
    memset((void *)rp, 0, 88);
    WB(rp, good ? 1 : 0); WB(rp + 1, replacing ? 1 : 0); WL(rp + 2, type == FOLDTYPE ? 0 : type);
    WW(rp + 6, -1); WL(rp + 8, SFDir);
    if (good) memcpy((void *)(rp + 12), name, name[0] + 1);
    if (type == FOLDTYPE) WB(rp + 80, 1);               /* sfIsFolder */
}
static void SFReplyOld(ULONG rp, int good, int replacing, ULONG type, const UBYTE *name)
{
    memset((void *)rp, 0, 74);
    WB(rp, good ? 1 : 0); WB(rp + 1, replacing ? 1 : 0); WL(rp + 2, type);
    WW(rp + 6, -1);
    if (good) memcpy((void *)(rp + 10), name, name[0] + 1);
}
static ULONG Pack3Sel(Regs *r, ULONG sp, UWORD sel);
static ULONG T_Pack3(Regs *r, ULONG sp) { return Pack3Sel(r, sp, RW(sp)); }
/* sp: where the selector word is - or would be: nothing is read or written there */
static ULONG Pack3Sel(Regs *r, ULONG sp, UWORD sel)
{
    UBYTE name[64];
    ULONG type = 0, save = QDThePort();
    int good, put = sel == 1 || sel == 3 || sel == 5 || sel == 7, pop;
    ULONG prompt = 0, defname = 0, typelist = 0, reply = 0;
    int ntypes = -1;
    switch (sel) {
    case 1: reply = RL(sp + 2); defname = RL(sp + 10); prompt = RL(sp + 14); pop = 22; break;          /* SFPutFile */
    case 2: reply = RL(sp + 2); typelist = RL(sp + 10); ntypes = SW(sp + 14); pop = 28; break;          /* SFGetFile */
    case 3: reply = RL(sp + 8); defname = RL(sp + 16); prompt = RL(sp + 20); pop = 28; break;           /* SFPPutFile */
    case 4: reply = RL(sp + 8); typelist = RL(sp + 16); ntypes = SW(sp + 20); pop = 34; break;          /* SFPGetFile */
    case 5: reply = RL(sp + 2); defname = RL(sp + 6); prompt = RL(sp + 10); pop = 14; break;            /* StandardPutFile */
    case 6: reply = RL(sp + 2); typelist = RL(sp + 6); ntypes = SW(sp + 10); pop = 16; break;          /* StandardGetFile */
    case 7: reply = RL(sp + 28); defname = RL(sp + 32); prompt = RL(sp + 36); pop = 40; break;         /* CustomPutFile */
    case 8: reply = RL(sp + 28); typelist = RL(sp + 32); ntypes = SW(sp + 36); pop = 42; break;         /* CustomGetFile */
    default:
        Log("Pack3 selector %d: not implemented\n", sel);
        return sp + 2;
    }
    SFFilter = 0; SFYD = 0; SFYourData = 0;
    if (sel == 2) SFFilter = RL(sp + 16);
    else if (sel == 4) SFFilter = RL(sp + 22);
    else if (sel == 6) SFFilter = RL(sp + 12);
    else if (sel == 8) { SFFilter = RL(sp + 38); SFYD = 1; SFYourData = RL(sp + 2); }
    SFHook = 0; SFXN = 0; SFXText[0] = 0; SFDlg = 0; SFHookYD = 0; SFTitle[0][0] = SFTitle[1][0] = 0;
    if ((sel == 3 || sel == 4) && SW(sp + 6) != -4000 && SW(sp + 6) != -3999) {   /* SFPPutFile/SFPGetFile with their own dialog */
        SFHook = RL(sp + 12);
        SFCustom(SW(sp + 6), put, 0);
        /* System 7 gives old-style hooks sfHookFirstCall too; Word 5.1 hides its New and None there */
        if (sel == 4 && SFHook && SFDlg) { SFCallHook(-1); SFDropHidden(); }
        Log("StandardFile: dialog %d, %d extra buttons, hook $%08lX\n", SW(sp + 6), SFXN, SFHook);
    } else if ((sel == 7 || sel == 8) && SW(sp + 26) != -6042 && SW(sp + 26) != -6043) {   /* CustomGetFile/CustomPutFile: own dialog */
        SFYourData = RL(sp + 2); SFHookYD = 1;
        SFHook = RL(sp + 18);
        SFCustom(SW(sp + 26), put, 1);
        Log("StandardFile: dialog %d, %d extra buttons, hook $%08lX\n", SW(sp + 26), SFXN, SFHook);
        if (SFHook && SFDlg) SFCallHook(-1);            /* sfHookFirstCall */
    }
    name[0] = 0;
    if (defname && RB(defname)) memcpy(name, (void *)defname, RB(defname) > 31 ? 32 : RB(defname) + 1);
    if (name[0] > 31) name[0] = 31;
    if (!typelist) ntypes = -1;
    SFHookReply = 0;
    if (!(SFHookYD && SFDlg)) SFDir = 2;                /* Execintosh's own box: the program folder only */
    if (!Screen) good = 0;
    else if (SFHookYD && SFDlg) good = SFDlgBox(put, prompt ? (UBYTE *)prompt : (const UBYTE *)"\013Save as:", name, typelist, ntypes, &type, reply);
    else good = SFBox(put, prompt ? (UBYTE *)prompt : (const UBYTE *)"\013Save as:", name, typelist, ntypes, &type);
    if (SFHookReply) ;                                  /* the hook's reply stands */
    else if (sel >= 5) SFReplyNew(reply, good, put && good && SFExists(name), type, name);
    else SFReplyOld(reply, good, put && good && SFExists(name), type, name);
    if (SFDlg) {
        DlgGone(SFDlg); Unlink(SFDlg); RecalcVis(); FreeWin(SFDlg, 1); SFDlg = 0;
        /* the dialog gone: the front window is highlighted and gets an activate event, as after any closed
         * front window on the Mac. ClarisWorks 5.0 greys its windows from the dialog hook and waits for that
         * event; without it the document stayed grey with the short menu bar after Save and Open */
        { ULONG f = FrontVisW(); if (f) ActivatePending = f; HiliteFront(); }
    }
    QDSetPort(save);
    Log("StandardFile %s -> %s \"%.*s\"\n", put ? "save" : "open", good ? "ok" : "cancel", name[0], (char *)name + 1);
    return sp + pop;
}

/* ---- Control Manager ----
 * Controls are real ControlRecords; drawing, hit testing and tracking go through the control's
 * definition procedure: the program's own CDEF resource (procID / 16 = resource ID, procID & 15 =
 * variation), called as FUNCTION CDEF(varCode, theControl, message, param): LONGINT.
 * For the system CDEF 0 (push button and friends, not in the program) a plain frame is drawn and
 * the whole rectangle is the hit area. */

extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
extern int CopyBitsDebug;
void InputPoll(void);
int InputButton(void);
void DisplayRefresh(int force);
void QDGlobalToLocal(ULONG a);
void QDSetPort(ULONG p);
void QDFrameRectAt(ULONG r);

/* each control's variation (procID & 15), by handle. A disposed control's entry is cleared, and a
 * new control at a reused handle address replaces it: the stale entry used to win, so a small
 * button made at an old wide button's address was drawn as a wide one. */
#define MAXCVAR 256
static struct { ULONG h; WORD var; } CVar[MAXCVAR];
static int NCVar;
static WORD CProcID(ULONG h)        /* (the whole procID is kept: CDEF 1 = scroll bar) */
{
    int i;
    for (i = 0; i < NCVar; i++) if (CVar[i].h == h) return CVar[i].var;
    return 0;
}
static WORD Variant(ULONG h) { return CProcID(h) & 15; }
static ULONG T_GetControlVariant(Regs *r, ULONG sp) { WW(sp + 4, RL(sp) ? Variant(RL(sp)) : 0); return sp + 4; }   /* GetControlVariant(control): INTEGER (Photoshop 4.0) */
static void SetVariant(ULONG h, WORD var)
{
    int i, fr = -1;
    for (i = 0; i < NCVar; i++) {
        if (CVar[i].h == h) { CVar[i].var = var; return; }
        if (!CVar[i].h && fr < 0) fr = i;
    }
    if (fr < 0 && NCVar < MAXCVAR) fr = NCVar++;
    if (fr >= 0) { CVar[fr].h = h; CVar[fr].var = var; }
    else { static int said; if (!said++) Log("more than %d controls at once: variation lost\n", MAXCVAR); }
}
static void ClearVariant(ULONG h)
{
    int i;
    for (i = 0; i < NCVar; i++) if (CVar[i].h == h) CVar[i].h = 0;
    while (NCVar && !CVar[NCVar - 1].h) NCVar--;
}

static LONG CallCDEF(ULONG h, int msg, LONG param)
{
    ULONG c = RL(h), def = CtlOwnDef(c), port = QDThePort();
    UWORD args[8];
    if (!def || !RL(def))                                           /* system CDEF 0, 1 and 63: ours */
        return (CProcID(h) >> 4) == 1 ? SBarCtl(h, msg, param) : (CProcID(h) >> 4) == 63 ? PopCtl(h, msg, param) : StdCtl(h, msg, param, Variant(h));
    /* lowest address = last argument: param.l, message.w, theControl.l, varCode.w, result.l */
    args[0] = param >> 16; args[1] = param;
    args[2] = msg;
    args[3] = h >> 16; args[4] = h;
    args[5] = Variant(h);
    args[6] = 0; args[7] = 0;
    MMSetFlags(def, MPF_LOCK, 0);
    QDSetPort(RL(c + C_OWNER));
    {
        extern int InCDEF;
        LONG res;
        InCDEF = (msg == drawCntl);
        { extern int TraceOn; if (TraceOn) Log("  CDEF call: control $%08lX message %d param $%08lX\n", h, msg, param); }
        res = Call68kStack(RL(def), (ULONG)args, 16);   /* result: the long left on the stack */
        InCDEF = 0;
        QDSetPort(port);
        return res;
    }
}
/* a control of a hidden window draws nothing (its visRgn is empty on the Mac): Civilization moves the
 * OK of its hidden unit dialog, and the program's CDEF left a dead OK button where the dialog was made */
static void DrawCtl(ULONG h)
{
    ULONG w;
    if (!h || !RL(h) || !RB(RL(h) + C_VIS)) return;
    w = RL(RL(h) + C_OWNER);
    if (w && !RB(w + W_VIS)) return;
    CallCDEF(h, drawCntl, 0);
}

static ULONG NewCtl(ULONG win, ULONG rect, const UBYTE *title, int vis, WORD val, WORD min, WORD max, WORD proc, ULONG ref)
{
    ULONG h = MMNewHandle(296, 1), c, def;
    if (!h) return 0;
    c = RL(h);
    WL(c, RL(win + W_CTLS)); WL(win + W_CTLS, h);
    WL(c + C_OWNER, win);
    memcpy((void *)(c + C_RECT), (void *)rect, 8);
    WB(c + C_VIS, vis ? 0xFF : 0);
    WW(c + 18, val); WW(c + 20, min); WW(c + 22, max);
    def = ResGet(0x43444546, proc >> 4, 0);         /* 'CDEF' */
    if (!def) def = (proc >> 4) == 0 ? StdCDEFHandle() : (proc >> 4) == 1 ? StdSBarHandle() : 0;
    WL(c + C_DEFPROC, def);
    WL(c + 36, ref);
    if (title) memcpy((void *)(c + 40), title, title[0] + 1);
    SetVariant(h, proc);
    Log("NewControl procID %d (CDEF %d%s) at (%d,%d)-(%d,%d) \"%.*s\"\n", proc, proc >> 4, def ? "" : ", built-in",
        SW(rect + 2), SW(rect), SW(rect + 6), SW(rect + 4), title ? title[0] : 0, title ? (char *)title + 1 : "");
    CallCDEF(h, initCntl, 0);

    if (vis) DrawCtl(h);
    return h;
}
static ULONG T_NewControl(Regs *r, ULONG sp)
{
    WL(sp + 26, NewCtl(RL(sp + 22), RL(sp + 18), (UBYTE *)RL(sp + 14), RB(sp + 12), SW(sp + 10), SW(sp + 8),
                       SW(sp + 6), SW(sp + 4), RL(sp)));
    return sp + 26;
}
static ULONG T_GetNewControl(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x434E544C, SW(sp + 4), 0), d, c = 0;   /* 'CNTL' */
    if (h && (d = RL(h))) c = NewCtl(RL(sp), d, (UBYTE *)(d + 22), RB(d + 10), SW(d + 8), SW(d + 14), SW(d + 12), SW(d + 16), RL(d + 18));   /* max before min */
    WL(sp + 6, c);
    return sp + 6;
}
static ULONG CtlField(ULONG h, int off) { return (h && RL(h)) ? RL(h) + off : 0; }
static ULONG T_SetCtlW(Regs *r, ULONG sp, int off)
{
    ULONG a = CtlField(RL(sp + 2), off);
    if (a && SW(a) != SW(sp)) { WW(a, SW(sp)); DrawCtl(RL(sp + 2)); }
    return sp + 6;
}
static ULONG T_SetControlValue(Regs *r, ULONG sp) { return T_SetCtlW(r, sp, 18); }
static ULONG T_SetControlMinimum(Regs *r, ULONG sp) { return T_SetCtlW(r, sp, 20); }
static ULONG T_SetControlMaximum(Regs *r, ULONG sp) { return T_SetCtlW(r, sp, 22); }
static ULONG T_GetCtlW(Regs *r, ULONG sp, int off) { ULONG a = CtlField(RL(sp), off); WW(sp + 4, a ? RW(a) : 0); return sp + 4; }
static ULONG T_GetControlValue(Regs *r, ULONG sp) { return T_GetCtlW(r, sp, 18); }
static ULONG T_GetControlMinimum(Regs *r, ULONG sp) { return T_GetCtlW(r, sp, 20); }
static ULONG T_GetControlMaximum(Regs *r, ULONG sp) { return T_GetCtlW(r, sp, 22); }
static ULONG T_HiliteControl(Regs *r, ULONG sp)
{
    ULONG a = CtlField(RL(sp + 2), C_HILITE);
    if (a && RB(a) != RB(sp + 1)) {
        WB(a, RB(sp + 1)); DrawCtl(RL(sp + 2));
        if ((CProcID(RL(sp + 2)) >> 4) == 1 && (RB(sp + 1) == 255 || RB(sp + 1) == 0)) Log("HiliteControl scroll bar %d\n", RB(sp + 1));
    }
    return sp + 6;
}
static ULONG T_ShowControl(Regs *r, ULONG sp)
{
    ULONG a = CtlField(RL(sp), C_VIS);
    if (a && !RB(a)) { WB(a, 0xFF); DrawCtl(RL(sp)); Log("ShowControl procID %d\n", CProcID(RL(sp))); }
    return sp + 4;
}
/* HideControl erases the control with the window's background and adds its rect to the update
 * region, as on the Mac: a hidden scroll bar must not stay on screen as a dead picture */
static void HideCtl(ULONG h)
{
    ULONG a = CtlField(h, C_VIS);
    if (a && RB(a)) {
        ULONG c = RL(h), w = RL(c + C_OWNER), save = QDThePort();
        WB(a, 0);
        Log("HideControl procID %d (%d,%d)-(%d,%d)\n", CProcID(h), SW(c + 10), SW(c + 8), SW(c + 14), SW(c + 12));
        if (w && RB(w + W_VIS) && Screen) {
            QDSetPort(w);
            QDEraseRect(SW(c + 8), SW(c + 10), SW(c + 12), SW(c + 14));
            InvalBox(w, c + C_RECT);
            QDSetPort(save);
        }
    }
}
static ULONG T_HideControl(Regs *r, ULONG sp) { HideCtl(RL(sp)); return sp + 4; }
/* CopyBits onto a window (dstBits = &window->portBits): its own scroll bars (drawn by Execintosh on the
 * screen, never into a program's offscreen pixmap) under the destination rectangle are drawn again.
 * ClarisImpact draws its whole window offscreen, scroll bars included, and copies it over them. */
void WinSBarsAfterCopy(ULONG dst, ULONG rect)
{
    ULONG w, h;
    for (w = RL(LM_WindowList); w; w = RL(w + W_NEXT))
        if (w + 2 == dst || ((RW(w + 6) & 0xC000) == 0xC000 && RL(w + 2) && WinMap(w) == dst)) break;   /* (or its PixMap) */
    if (!w || !RB(w + W_VIS) || DLGWIN(w)) return;
    for (h = RL(w + W_CTLS); h && RL(h); h = RL(RL(h) + C_NEXT)) {
        ULONG c = RL(h);
        if ((CProcID(h) >> 4) != 1 || CtlOwnDef(c) || !RB(c + C_VIS)) continue;
        if (SW(c + 8) >= SW(rect + 4) || SW(c + 12) <= SW(rect) || SW(c + 10) >= SW(rect + 6) || SW(c + 14) <= SW(rect + 2)) continue;
        DrawCtl(h);
    }
}
static ULONG T_Draw1Control(Regs *r, ULONG sp) { DrawCtl(RL(sp)); return sp + 4; }
static void DrawAll(ULONG win)
{
    ULONG h;
    for (h = RL(win + W_CTLS); h && RL(h); h = RL(RL(h) + C_NEXT)) DrawCtl(h);
}
static ULONG T_DrawControls(Regs *r, ULONG sp) { DrawAll(RL(sp)); return sp + 4; }
static ULONG T_UpdateControls(Regs *r, ULONG sp) { DrawAll(RL(sp + 4)); return sp + 8; }
static ULONG T_MoveControl(Regs *r, ULONG sp)
{
    ULONG c = CtlField(RL(sp + 4), 0);
    WORD h = SW(sp + 2), v = SW(sp);
    if (c) {
        WORD dv = v - SW(c + 8), dh = h - SW(c + 10);
        ULONG va = CtlField(RL(sp + 4), C_VIS);
        int vis = va && RB(va);
        if (vis) HideCtl(RL(sp + 4));                   /* the Mac hides it first: the old place is erased */
        c = CtlField(RL(sp + 4), 0);
        WW(c + 8, v); WW(c + 10, h); WW(c + 12, SW(c + 12) + dv); WW(c + 14, SW(c + 14) + dh);
        if (vis) WB(CtlField(RL(sp + 4), C_VIS), 0xFF);
        DrawCtl(RL(sp + 4));
        Log("MoveControl to %d,%d\n", h, v);
    }
    return sp + 8;
}
static ULONG T_SizeControl(Regs *r, ULONG sp)
{
    ULONG c = CtlField(RL(sp + 4), 0);
    if (c) { ULONG va = CtlField(RL(sp + 4), C_VIS); int vis = va && RB(va);
             if (vis) HideCtl(RL(sp + 4));              /* (as MoveControl: the old size erased first) */
             c = CtlField(RL(sp + 4), 0);
             WW(c + 12, SW(c + 8) + SW(sp)); WW(c + 14, SW(c + 10) + SW(sp + 2));
             if (vis) WB(CtlField(RL(sp + 4), C_VIS), 0xFF);
             DrawCtl(RL(sp + 4));
             Log("SizeControl to %dx%d\n", SW(sp + 2), SW(sp)); }
    return sp + 8;
}
static void DisposeCtl(ULONG h)
{
    ULONG c, w, prev = 0, x;
    int k;
    if (!h || !(c = RL(h))) return;
    AuxForget(h);
    CallCDEF(h, dispCntl, 0);
    c = RL(h);
    w = RL(c + C_OWNER);
    for (x = RL(w + W_CTLS); x && x != h; x = RL(RL(x) + C_NEXT)) prev = x;
    if (x == h) { if (prev) WL(RL(prev) + C_NEXT, RL(c + C_NEXT)); else WL(w + W_CTLS, RL(c + C_NEXT)); }
    if ((k = CCIdx(h)) >= 0) CC[k].h = 0;
    ClearVariant(h);
    MMDisposeHandle(h);
}
/* DisposeControl takes a visible control off the screen first, like HideControl: erase plus
 * update region. Dark Castle's Great Hall starts from the update event this causes. */
static ULONG T_DisposeControl(Regs *r, ULONG sp) { HideCtl(RL(sp)); DisposeCtl(RL(sp)); return sp + 4; }
/* CountDITL, AppendDITL, ShortenDITL (the Communications Toolbox utilities, part of System 7): a dialog
 * whose items change while it is open. ClarisWorks 5.0's Assistants put each page's items after the
 * Cancel/Begin/Back/Next row this way */
int DlgCountDITL(ULONG d) { ULONG ih = d ? RL(d + D_ITEMS) : 0; return ih && RL(ih) ? SW(RL(ih)) + 1 : 0; }
static ULONG DITLEnd(ULONG list, int n) { ULONG p = list + 2; while (n-- > 0) p += 14 + ((RB(p + 13) + 1) & ~1); return p; }
void DlgAppendDITL(ULONG d, ULONG ditl, int method)
{
    ULONG ih, osz, asz;
    int old = DlgCountDITL(d), add, i, dh = 0, dv = 0;
    if (!d || !ditl || !RL(ditl)) return;
    add = SW(RL(ditl)) + 1;
    if (add <= 0) return;
    if (!(ih = RL(d + D_ITEMS))) { if (!(ih = MMNewHandle(2, 1))) return; WL(d + D_ITEMS, ih); WW(RL(ih), -1); }
    if (method == 1) dh = SW(d + 22);                   /* appendDITLRight: beside the port */
    else if (method == 2) dv = SW(d + 20);              /* appendDITLBottom: below it */
    else if (method < 0) {                              /* relative to item -method */
        ULONG rc;
        if (DItem(d, -method, 0, &rc)) { dv = SW(rc); dh = SW(rc + 2); if (dh > 8192) dh -= 16384; }
    }
    osz = DITLEnd(RL(ih), old) - RL(ih);
    asz = DITLEnd(RL(ditl), add) - (RL(ditl) + 2);
    if (MMSetHandleSize(ih, osz + asz)) { Log("AppendDITL: no memory for %ld bytes\n", (long)asz); return; }
    memcpy((void *)(RL(ih) + osz), (void *)(RL(ditl) + 2), asz);
    WW(RL(ih), old + add - 1);
    for (i = old + 1; i <= old + add; i++) {
        ULONG rc;
        if (!DItem(d, i, 0, &rc)) break;
        WW(rc, SW(rc) + dv); WW(rc + 2, SW(rc + 2) + dh); WW(rc + 4, SW(rc + 4) + dv); WW(rc + 6, SW(rc + 6) + dh);
    }
    DlgItemsFrom(d, old + 1);
    if (RB(d + W_VIS)) for (i = old + 1; i <= old + add; i++) DlgDrawItem(d, i);
    Log("AppendDITL: %d items after %d (method %d)\n", add, old, method);
}
void DlgShortenDITL(ULONG d, int n)
{
    int cnt = DlgCountDITL(d), i;
    if (!d || n <= 0 || !cnt) return;
    if (n > cnt) n = cnt;
    for (i = cnt - n + 1; i <= cnt; i++) {
        ULONG ty, rc, p = DItem(d, i, &ty, &rc);
        int k, l, t, rr, b;
        if (!p) continue;
        k = RB(ty) & 127;
        if (RB(d + W_VIS) && SW(rc + 2) < 8192) { RectG(d, rc, &l, &t, &rr, &b); Box(l, t, rr, b, White()); }
        if (k >= 4 && k <= 7 && RL(p) && RL(RL(p))) { HideCtl(RL(p)); DisposeCtl(RL(p)); }
        else if ((k == 8 || k == 16) && RL(p)) MMDisposeHandle(RL(p));
        WL(p, 0);
    }
    WW(RL(RL(d + D_ITEMS)), cnt - n - 1);
    if (SW(d + D_EDIT) >= cnt - n) WW(d + D_EDIT, -1);
    Log("ShortenDITL: %d items off, %d left\n", n, cnt - n);
}
static ULONG T_GetControlReference(Regs *r, ULONG sp) { ULONG a = CtlField(RL(sp), 36); WL(sp + 4, a ? RL(a) : 0); return sp + 4; }
static ULONG T_SetControlReference(Regs *r, ULONG sp) { ULONG a = CtlField(RL(sp + 4), 36); if (a) WL(a, RL(sp)); return sp + 8; }
static ULONG T_SetControlTitle(Regs *r, ULONG sp)
{
    ULONG a = CtlField(RL(sp + 4), 40);
    if (a) { memcpy((void *)a, (void *)RL(sp), RB(RL(sp)) + 1); DrawCtl(RL(sp + 4)); }
    return sp + 8;
}
static ULONG T_GetControlTitle(Regs *r, ULONG sp)   /* (theControl, VAR title) */
{
    ULONG a = CtlField(RL(sp + 4), 40);
    if (a) memcpy((void *)RL(sp), (void *)a, RB(a) + 1); else WB(RL(sp), 0);
    return sp + 8;
}
static int TestCtl(ULONG h, ULONG pt)
{
    ULONG c = RL(h);
    if (!RB(c + C_VIS) || RB(c + C_HILITE) == 255) return 0;
    return (WORD)CallCDEF(h, testCntl, pt);
}
/* TestControl(control, pt (local)): the part under pt, 0 if none, the control hidden or inactive.
 * Photoshop 4.0's own dialogs (New...) hit-test their buttons with it; the stub's 0 lost every click */
static ULONG T_TestControl(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 4);
    WW(sp + 8, h && RL(h) ? TestCtl(h, RL(sp)) : 0);
    return sp + 8;
}
/* FindControl(pt (local), window, VAR control): part code */
static ULONG T_FindControl(Regs *r, ULONG sp)
{
    ULONG pt = RL(sp + 8), w = RL(sp + 4), h;
    WL(RL(sp), 0);
    WW(sp + 12, 0);
    if (w)
        for (h = RL(w + W_CTLS); h && RL(h); h = RL(RL(h) + C_NEXT)) {
            int part = TestCtl(h, pt);
            if (part) { WL(RL(sp), h); WW(sp + 12, part); break; }
        }
    return sp + 12;
}
/* TrackControl(control, startPt (local), actionProc): part code if released inside */
static ULONG T_TrackControl(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 8), action = RL(sp);
    int part = TestCtl(h, RL(sp + 4)), in = 1, sbar = !CtlOwnDef(RL(h)) && (CProcID(h) >> 4) == 1;
    UBYTE save;
    if (!part) { WW(sp + 12, 0); return sp + 12; }
    if (action == 0xFFFFFFFF) action = RL(RL(h) + 32);  /* contrlAction */
    if (sbar && part == inThumb) {
        /* the thumb follows the mouse; the value is set when the button goes up */
        ULONG c = RL(h);
        int t = SW(c + 8), l = SW(c + 10), b = SW(c + 12), rr = SW(c + 14), vert = (b - t) > (rr - l);
        int len = vert ? b - t : rr - l, tp0 = SBThumb(c, len), lo = 15, hi = len - 32, tp;
        WORD sv = SW(sp + 4), sh = SW(sp + 6), mn = SW(c + 20), mx = SW(c + 22);
        ULONG p[1];
        while (InputButton()) { DisplayRefresh(1); Delay(1); }
        p[0] = RL(LM_Mouse);
        QDGlobalToLocal((ULONG)p);
        tp = tp0 + (vert ? (WORD)(p[0] >> 16) - sv : (WORD)p[0] - sh);
        if (tp < lo) tp = lo;
        if (tp > hi) tp = hi;
        if (tp != tp0 && hi > lo) {
            WW(RL(h) + 18, mn + (LONG)(tp - lo) * (mx - mn) / (hi - lo));
            DrawCtl(h);
        }
        Log("TrackControl: thumb to %d\n", SW(RL(h) + 18));
        WW(sp + 12, tp != tp0 ? inThumb : 0);
        return sp + 12;
    }
    if (!CtlOwnDef(RL(h)) && (CProcID(h) >> 4) == 63) {
        /* the system pop-up control: its menu opens over the box, the item chosen becomes the value */
        ULONG c = RL(h), d = RL(c + 28), mh = (d && RL(d)) ? RL(RL(d)) : 0, res = 0;
        int l, t, rr, b;
        RectG(RL(c + C_OWNER), c + C_RECT, &l, &t, &rr, &b);
        l += (d && RL(d)) ? SW(RL(d) + 6) : 0;
        if (mh) res = PopUpSel(mh, t, l, SW(c + 18), rr - l);
        if ((res & 0xFFFF) && RL(h)) WW(RL(h) + 18, res & 0xFFFF);
        DrawCtl(h);
        Log("TrackControl: pop-up menu -> item %d\n", RL(h) ? SW(RL(h) + 18) : 0);
        WW(sp + 12, (res & 0xFFFF) ? part : 0);
        return sp + 12;
    }
    if (action == 0xFFFFFFFF && CtlOwnDef(RL(h))) {
        /* contrlAction -1: the CDEF tracks itself (autoTrack, message 8) - Photoshop 4.0's popup CDEF 63
         * runs its menu there and sets the value. (Calling -1 as a procedure crashed.) */
        WORD was = SW(RL(h) + 18);
        CallCDEF(h, 8, part);
        if (RL(h) && SW(RL(h) + 18) != was) DrawCtl(h);   /* the new item shown (the CDEF only sets the value) */
        Log("TrackControl: part %d, the CDEF's own tracking -> value %d\n", part, SW(RL(h) + 18));
        WW(sp + 12, part);
        return sp + 12;
    }
    save = RB(RL(h) + C_HILITE);
    WB(RL(h) + C_HILITE, part); DrawCtl(h);
    {
    int first = action != 0;                            /* (a short click still calls the action once) */
    while (first || InputButton()) {
        ULONG p[1];
        first = 0;
        p[0] = RL(LM_Mouse);
        QDGlobalToLocal((ULONG)p);
        WB(RL(h) + C_HILITE, 0);
        in = TestCtl(h, p[0]) == part;
        WB(RL(h) + C_HILITE, part);
        if (in && action && part != inThumb) {         /* the action procedure, while the mouse is in the part */
            UWORD a[3];
            a[0] = part; a[1] = h >> 16; a[2] = h;
            Call68kStack(action, (ULONG)a, 6);
        }
        DisplayRefresh(1);
        Delay(1);
    }
    }
    WB(RL(h) + C_HILITE, save); DrawCtl(h);
    Log("TrackControl: part %d %s\n", part, in ? "chosen" : "cancelled");
    WW(sp + 12, in ? part : 0);
    return sp + 12;
}

/* ---- fonts, cursors, TextEdit, scrap ---- */

static ULONG T_GetFNum(Regs *r, ULONG sp)
{
    UBYTE *n = (UBYTE *)RL(sp + 4);
    WORD id = 0;
    if (n && n[0]) {
        /* the Mac's standard family numbers; text.c draws 2/20 with times.font (serif), 4/22 with
         * courier.font, the rest with helvetica.font. SimCity 2000's newspaper asks for New York. */
        if (n[0] == 6 && !strnicmp((char *)n + 1, "Geneva", 6)) id = 3;
        else if (n[0] == 6 && !strnicmp((char *)n + 1, "Monaco", 6)) id = 4;
        else if (n[0] == 7 && !strnicmp((char *)n + 1, "Chicago", 7)) id = 0;
        else if (n[0] == 8 && !strnicmp((char *)n + 1, "New York", 8)) id = 2;
        else if (n[0] == 5 && !strnicmp((char *)n + 1, "Times", 5)) id = 20;
        else if (n[0] == 9 && !strnicmp((char *)n + 1, "Helvetica", 9)) id = 21;
        else if (n[0] == 7 && !strnicmp((char *)n + 1, "Courier", 7)) id = 22;
        else {
            /* a font of the program's own: its 'FOND' by name, or the family record of its 'FONT's (ID =
             * family * 128). Microsoft Word 5.1 draws its menus and ruler in ".Word Chicago" and
             * ".Word Geneva" from its resources; as Geneva its menus had boxes for the Command symbol */
            extern int ResNamedID(ULONG type, const UBYTE *name, WORD *id);
            WORD rid;
            if (ResNamedID(0x464F4E44, n, &rid)) id = rid;
            else if (ResNamedID(0x464F4E54, n, &rid)) id = (UWORD)rid >> 7;
            else id = 3;
        }
        Log("GetFNum \"%.*s\" -> %d\n", n[0], (char *)n + 1, id);
    }
    WW(RL(sp), id);
    return sp + 8;
}
static ULONG T_GetFontName(Regs *r, ULONG sp)  /* (familyID, VAR name) */
{
    int i, id = SW(sp + 4);
    if (id == 1) id = SW(0x984);                    /* applFont: the application font's name */
    WB(RL(sp), 0);
    for (i = 0; i < (int)(sizeof FontNames / sizeof FontNames[0]); i++)
        if (FontNames[i].id == id) {
            int n = strlen(FontNames[i].name);
            WB(RL(sp), n);
            memcpy((void *)(RL(sp) + 1), FontNames[i].name, n);
        }
    return sp + 6;
}
static ULONG T_RealFont(Regs *r, ULONG sp) { BOOLRES(sp + 4, 1); return sp + 4; }
/* the System file's cursors 1-4 (iBeamCursor, crossCursor, plusCursor, watchCursor): Photoshop 4.0
 * says "the required resources were not found" without the watch. Own drawings: 16 data rows,
 * 16 mask rows, hot spot (v,h). */
static const UWORD SysCursData[4][34] = {
    { 0x0C60,0x0280,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0280,0x0C60,0,
      0x0C60,0x0280,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0280,0x0C60,0, 7,7 },
    { 0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0xFFFE,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0,
      0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0xFFFE,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0, 7,7 },
    { 0,0x0380,0x0380,0x0380,0x0380,0x0380,0x7FFC,0x7FFC,0x7FFC,0x0380,0x0380,0x0380,0x0380,0x0380,0,0,
      0,0x0380,0x0380,0x0380,0x0380,0x0380,0x7FFC,0x7FFC,0x7FFC,0x0380,0x0380,0x0380,0x0380,0x0380,0,0, 7,7 },
    { 0x07E0,0x07E0,0x0FF0,0x1818,0x3184,0x3184,0x3184,0x31FC,0x3004,0x3004,0x1818,0x0FF0,0x07E0,0x07E0,0,0,
      0x07E0,0x07E0,0x0FF0,0x1FF8,0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x1FF8,0x0FF0,0x07E0,0x07E0,0,0, 7,7 },
};
static ULONG T_GetCursor(Regs *r, ULONG sp)    /* 'CURS' */
{
    static MacHandle sys[4];
    WORD id = SW(sp);
    ULONG h = ResGet(0x43555253, id, 0);
    int i;
    if (!h && id >= 1 && id <= 4) {
        if (!sys[id - 1] && (sys[id - 1] = MMNewHandle(68, 0)))
            for (i = 0; i < 34; i++) WW(RL(sys[id - 1]) + 2 * i, SysCursData[id - 1][i]);
        h = sys[id - 1];
        if (h) WW(LM_ResErr, noErr);    /* it is there, as on the Mac: The Incredible Machine asks ResError
                                         * after GetCursor(watchCursor) and calls -192 a damaged program */
    }
    if (!h) Log("GetCursor %d: no such CURS\n", id);
    WL(sp + 2, h);
    return sp + 2;
}
static ULONG T_GetCCursor(Regs *r, ULONG sp) { WL(sp + 2, ResGet(0x63727372, SW(sp), 0)); return sp + 2; } /* 'crsr' */
static ULONG ScrapRec;
static ULONG T_InfoScrap(Regs *r, ULONG sp)
{
    if (!ScrapRec) { ScrapRec = MMNewPtr(20, 1); WL(ScrapRec + 4, MMNewHandle(0, 0)); WW(ScrapRec + 8, 1); }
    WL(sp, ScrapRec);
    return sp;
}
static ULONG T_GetScrap(Regs *r, ULONG sp) { WL(sp + 12, (ULONG)-102); return sp + 12; }   /* noTypeErr */
static ULONG T_ZeroScrap(Regs *r, ULONG sp) { WL(sp, 0); return sp; }
static ULONG T_PutScrap(Regs *r, ULONG sp) { WL(sp + 12, 0); return sp + 12; }
/* TETextBox(text, length, box, just): the text wrapped in the box of the current port (a window on
 * the screen), the box erased first; just 0 left, 1 centre, -1 right */
static ULONG T_TETextBox(Regs *r, ULONG sp)
{
    ULONG port = QDThePort(), box = RL(sp + 2), pm;
    WORD just = SW(sp);
    LONG len = RL(sp + 6);
    int l, t, rr, b;
    if (len <= 0 || !port) return sp + 14;
    if (!Screen || !(pm = WinMap(port)) || RL(pm) != SCRBASE) {   /* offscreen: QuickDraw text */
        extern void QDTextBox(const UBYTE *s, LONG len, ULONG box, int just);
        QDTextBox((UBYTE *)RL(sp + 10), len, box, just);
        return sp + 14;
    }
    if (SW(port + 6) >= 0) return sp + 14;              /* not a colour window port */
    RectG(port, box, &l, &t, &rr, &b);
    { WORD a, bb, cc, e; PortGlobal(port, &a, &bb, &cc, &e); ClipTo(bb > l ? bb : l, a > t ? a : t, e < rr ? e : rr, cc < b ? cc : b); }
    Box(l, t, rr, b, White());
    /* centred and flush right wrap and break at a return like left (-2, teFlushLeft, is left as 0):
     * Microsoft Word 5.1's About box is three centred lines, and came out as one clipped line */
    WrapJust = just == 1 || just == -1 ? just : 0;
    WrapText((UBYTE *)RL(sp + 10), len, l, t, rr, b, Black(), 0);
    WrapJust = 0;
    ClipAll();
    return sp + 14;
}

/* ---- List Manager (Pack0): one-column text lists with a vertical scroll bar, the standard LDEF
 * drawn by Execintosh. The ListRec is real (the program may read rView, visible, dataBounds, cellSize),
 * the cell texts and selection are kept here. Scroll bar: arrows and a thumb, drawn by Execintosh. ---- */
#define LR_RVIEW 0
#define LR_PORT 8
#define LR_CELLSIZE 16
#define LR_VISIBLE 20
#define LR_VSCROLL 28
#define LR_SELFLAGS 36
#define LR_ACTIVE 37
#define LR_CLIKTIME 40
#define LR_LASTCLICK 56
#define LR_REFCON 60
#define LR_DEFPROC 64
#define LR_DATABOUNDS 72
#define LR_CELLS 80
#define LR_MAXINDEX 84
#define LR_CELLARRAY 86
#define LR_SIZE 88
#define MAXLISTS 8
#define MAXROWS 256
#define SBW 16                          /* scroll bar width */
typedef struct {
    ULONG h;                            /* ListHandle, 0 = free */
    int rows, top, draw, vscroll;
    UBYTE *text[MAXROWS];
    UBYTE len[MAXROWS], sel[MAXROWS];
    ULONG ldef;                         /* the program's own LDEF (handle), 0 = drawn here */
} List;
static List Lists[MAXLISTS];
/* the system's MBDF for a program that asks for it: nothing to do, Execintosh draws and tracks the
 * menu bar itself. FUNCTION (selector, message, parameter1: INTEGER; parameter2: LONGINT): LONGINT */
#define STDMBDF 0xAB88
static ULONG T_StdMBDF(Regs *r, ULONG sp) { WL(sp + 10, 0); return sp + 10; }
ULONG StdMBDFHandle(void)
{
    extern ULONG TrapStub(UWORD trap);
    static ULONG h;
    if (!h && (h = MMNewHandle(6, 1)) && RL(h)) {
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDMBDF));
        MMSetFlags(h, MPF_LOCK, 0);
        CacheClearU();
    }
    return h;
}
/* listDefProc of a system list: a stand-in for LDEF 0, as the CDEF and WDEF ones. Microsoft Excel 4.0
 * makes its lists with LDEF 0, puts a procedure of its own into listDefProc and never sets a cell: it
 * draws the rows from its own tables (Paste Function showed two empty lists) */
#define STDLDEF 0xAB87
static ULONG StdLDEFHandle(void)
{
    extern ULONG TrapStub(UWORD trap);
    static ULONG h;
    if (!h && (h = MMNewHandle(6, 1)) && RL(h)) {
        WW(RL(h), 0x4EF9); WL(RL(h) + 2, TrapStub(STDLDEF));
        MMSetFlags(h, MPF_LOCK, 0);
        CacheClearU();
    }
    return h;
}
static List *ListOf(ULONG h)
{
    int i;
    for (i = 0; i < MAXLISTS; i++) if (h && Lists[i].h == h) {
        ULONG def = RL(h) ? RL(RL(h) + LR_DEFPROC) : 0;     /* the program's own, also one it put there later */
        Lists[i].ldef = def && def != StdLDEFHandle() && RL(def) ? def : 0;
        return &Lists[i];
    }
    return 0;
}
static int LCellH(List *L) { int ch = SW(RL(L->h) + LR_CELLSIZE); return ch > 0 ? ch : 16; }
static int LVisRows(List *L)
{
    ULONG lr = RL(L->h);
    int ch = LCellH(L), n = (SW(lr + LR_RVIEW + 4) - SW(lr + LR_RVIEW)) / ch;
    return n < 1 ? 1 : n;
}
static void LSetVisible(List *L)
{
    ULONG lr = RL(L->h);
    WW(lr + LR_VISIBLE, L->top); WW(lr + LR_VISIBLE + 2, 0);
    WW(lr + LR_VISIBLE + 4, L->top + LVisRows(L)); WW(lr + LR_VISIBLE + 6, 1);
    WW(lr + LR_DATABOUNDS, 0); WW(lr + LR_DATABOUNDS + 2, 0);
    WW(lr + LR_DATABOUNDS + 4, L->rows); WW(lr + LR_DATABOUNDS + 6, 1);
}
/* the program's LDEF: the ListRec's cells handle and cellArray are filled from the rows first (the LDEF
 * reads its cell at (**cells)+lDataOffset), then LDEF(lMessage, lSelect, lRect, lCell, lDataOffset,
 * lDataLen, lHandle) is called with the list's port as thePort. ClarisImpact's New Document list. */
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
static void LCallDef(List *L, int msg, int row, int sel, int l, int t, int rr, int b)
{
    static ULONG rect;
    ULONG lr = RL(L->h), cells = RL(lr + LR_CELLS), total = 0, off = 0, save;
    UBYTE a[20];
    int i;
    if (!L->ldef || !RL(L->ldef)) return;
    for (i = 0; i < L->rows; i++) total += L->len[i];
    if (cells && MMGetHandleSize(cells) != total + 1) MMSetHandleSize(cells, total + 1);
    if (cells && (lr = RL(L->h)) && RL(cells)) {         /* (the ListRec may have moved: re-read it) */
        for (i = 0; i < L->rows; i++) {
            WW(lr + LR_CELLARRAY + 2 * i, off);
            if (L->len[i]) memcpy((void *)(RL(cells) + off), L->text[i], L->len[i]);
            off += L->len[i];
        }
        WW(lr + LR_CELLARRAY + 2 * L->rows, off);
        WW(lr + LR_MAXINDEX, 2 * L->rows);
    }
    if (!rect) rect = MMNewPtr(8, 1);
    if (rect) { WW(rect, t); WW(rect + 2, l); WW(rect + 4, b); WW(rect + 6, rr); }
    off = 0;
    for (i = 0; i < row && i < L->rows; i++) off += L->len[i];
#define PUT32(p, v) ((p)[0] = (v) >> 24, (p)[1] = (v) >> 16, (p)[2] = (v) >> 8, (p)[3] = (v))
#define PUT16(p, v) ((p)[0] = (v) >> 8, (p)[1] = (v))
    PUT32(a, L->h);                                     /* Pascal order: lowest address = last parameter */
    PUT16(a + 4, row >= 0 && row < L->rows ? L->len[row] : 0);
    PUT16(a + 6, off);
    PUT32(a + 8, (ULONG)(row < 0 ? 0 : row) << 16);     /* lCell: v = row, h = 0 */
    PUT32(a + 12, rect);
    PUT16(a + 16, sel ? 0x0100 : 0);
    PUT16(a + 18, msg);
#undef PUT32
#undef PUT16
    save = QDThePort();
    QDSetThePort(RL(RL(L->h) + LR_PORT));
    Call68kStack(RL(L->ldef), (ULONG)a, 20);
    if (save) QDSetThePort(save);
}
/* a row count the program wrote into dataBounds itself (ClarisWorks 5.0's New Document list: LNew,
 * LDelRow of all rows, then its own rows for its own LDEF): taken over, new rows without data */
static void LSyncRows(List *L)
{
    ULONG lr = RL(L->h);
    int n = SW(lr + LR_DATABOUNDS + 4) - SW(lr + LR_DATABOUNDS), i;
    if (n == L->rows || n < 0 || n > MAXROWS) return;
    for (i = L->rows; i < n; i++) { L->text[i] = 0; L->len[i] = 0; L->sel[i] = 0; }
    for (i = n; i < L->rows; i++) { if (L->text[i]) FreeVec(L->text[i]); L->text[i] = 0; L->len[i] = 0; L->sel[i] = 0; }
    Log("List $%08lX: %d rows from its dataBounds\n", L->h, n);
    L->rows = n;
}
static void LDrawAll(List *L)
{
    ULONG lr = RL(L->h), w = RL(lr + LR_PORT);
    int l, t, rr, b, i, ch, vis, fg = Black(), bk = White();
    LSyncRows(L);
    ch = LCellH(L); vis = LVisRows(L);
    if (!L->draw || !Screen || !w || !RB(w + W_VIS)) return;
    RectG(w, lr + LR_RVIEW, &l, &t, &rr, &b);
    { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
    Frame1(l - 1, t - 1, rr + 1 + (L->vscroll ? SBW - 1 : 0), b + 1, fg);
    Box(l, t, rr, b, bk);
    for (i = 0; i < vis && L->top + i < L->rows; i++) {
        int row = L->top + i, y = t + i * ch;
        if (L->sel[row] && !L->ldef) Box(l, y, rr, y + ch, fg);
        if (L->ldef) {                                 /* the program draws its cells (local coordinates) */
            int lt = SW(lr + LR_RVIEW), ll = SW(lr + LR_RVIEW + 2), lrr = SW(lr + LR_RVIEW + 6);
            ClipAll();
            LCallDef(L, 1, row, L->sel[row], ll, lt + i * ch, lrr, lt + i * ch + ch);
            lr = RL(L->h);
            { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
        } else if (L->text[row]) MacTextDraw(L->text[row], L->len[row], l + 4, y + (ch - TextRawHeight(MFONT)) / 2, L->sel[row] ? bk : fg);
    }
    if (L->vscroll) {
        int sl = rr, sr = rr + SBW - 1, ah = SBW - 1, span = b - t - 2 * ah, th, ty;
        Box(sl, t, sr, b, bk);
        HLine(sl, sl + 1, t, fg); Box(sl, t, sl + 1, b, fg);
        HLine(sl, sr, t + ah, fg); HLine(sl, sr, b - ah - 1, fg);
        for (i = 0; i < 5; i++) {               /* arrows */
            HLine(sl + 7 - i, sl + 8 + i, t + 4 + i, fg);
            HLine(sl + 7 - i, sl + 8 + i, b - 5 - i, fg);
        }
        if (L->rows > vis && span > 8) {
            th = span * vis / L->rows; if (th < 8) th = 8;
            ty = t + ah + (span - th) * L->top / (L->rows - vis);
            Box(sl + 2, ty + 1, sr - 1, ty + th - 1, Gray());
        }
    }
    ClipAll();
}
/* LDEF 0 called by the program: lDrawMsg draws the cell's text, lHiliteMsg inverts it
 * PROCEDURE (lMessage: INTEGER; lSelect: BOOLEAN; lRect: Rect; lCell: Cell; lDataOffset, lDataLen: INTEGER; lHandle) */
static ULONG T_StdLDEF(Regs *r, ULONG sp)
{
    ULONG lh = RL(sp), rp = RL(sp + 12), w = lh && RL(lh) ? RL(RL(lh) + LR_PORT) : 0, cells = lh && RL(lh) ? RL(RL(lh) + LR_CELLS) : 0;
    int msg = SW(sp + 18), sel = RB(sp + 16) != 0, len = SW(sp + 4), off = SW(sp + 6);
    if ((msg == 1 || msg == 2) && w && rp && Screen && RB(w + W_VIS)) {
        int l, t, rr, b, fg = Black(), bk = White();
        RectG(w, rp, &l, &t, &rr, &b);
        { WORD a, bb, cc, e; PortGlobal(w, &a, &bb, &cc, &e); ClipTo(bb, a, e, cc); }
        if (msg == 2) sel = 1;
        Box(l, t, rr, b, sel ? fg : bk);
        if (cells && RL(cells) && len > 0 && off >= 0 && (ULONG)(off + len) <= MMGetHandleSize(cells)) {
            /* (Microsoft Excel 4.0's cells end in a control character, which has no picture on the Mac) */
            while (len > 0 && RB(RL(cells) + off + len - 1) < 32) len--;
            MacTextDraw((UBYTE *)(RL(cells) + off), len, l + 4, t + (b - t - TextRawHeight(MFONT)) / 2, sel ? bk : fg);
        }
        ClipAll();
    }
    return sp + 20;
}
static void LScrollTo(List *L, int top)
{
    int max = L->rows - LVisRows(L);
    if (top > max) top = max;
    if (top < 0) top = 0;
    L->top = top;
    LSetVisible(L);
}
static void LMakeVisible(List *L, int row)
{
    int vis = LVisRows(L);
    if (row < L->top) LScrollTo(L, row);
    else if (row >= L->top + vis) LScrollTo(L, row - vis + 1);
}
static void LSelOnly(List *L, int row)
{
    int i;
    for (i = 0; i < L->rows; i++) L->sel[i] = (i == row);
}
/* LClick: click in the list (local point); returns 1 for a double click on a cell */
static int LClickAt(List *L, int x, int y, UWORD mods)
{
    ULONG lr = RL(L->h), w = RL(lr + LR_PORT);
    int l = SW(lr + LR_RVIEW + 2), t = SW(lr + LR_RVIEW), rr = SW(lr + LR_RVIEW + 6), b = SW(lr + LR_RVIEW + 4);
    int ch = LCellH(L), row, dbl = 0;
    static ULONG lastT; static int lastRow = -1;
    LSyncRows(L);
    if (L->vscroll && x >= rr && x < rr + SBW) {        /* scroll bar */
        int ah = SBW - 1, vis = LVisRows(L);
        do {
            ULONG mp = RL(LM_Mouse);
            int mx = (WORD)mp, my = (WORD)(mp >> 16);
            G2L(w, &mx, &my);
            if (my < t + ah) LScrollTo(L, L->top - 1);
            else if (my >= b - ah) LScrollTo(L, L->top + 1);
            else if (L->rows > vis) {
                int span = b - t - 2 * ah;
                LScrollTo(L, (my - t - ah) * (L->rows - vis + 1) / (span > 0 ? span : 1));
            }
            LDrawAll(L);
            DisplayRefresh(1);
            Delay(3);
        } while (InputButton());
        return 0;
    }
    if (x < l || x >= rr || y < t || y >= b) return 0;
    do {                                                 /* follow the mouse while the button is down */
        ULONG mp = RL(LM_Mouse);
        int mx = (WORD)mp, my = (WORD)(mp >> 16);
        G2L(w, &mx, &my);
        if (my < t && L->top > 0) LScrollTo(L, L->top - 1), my = t;
        if (my >= b) { if (L->top + LVisRows(L) < L->rows) LScrollTo(L, L->top + 1); my = b - 1; }
        row = L->top + (my - t) / ch;
        if (row >= 0 && row < L->rows) {
            LSelOnly(L, row);
            WW(lr + LR_LASTCLICK, row); WW(lr + LR_LASTCLICK + 2, 0);
        }
        LDrawAll(L);
        DisplayRefresh(1);
        if (!InputButton()) break;
        Delay(1);
    } while (1);
    row = SW(lr + LR_LASTCLICK);
    if (row == lastRow && RL(LM_Ticks) - lastT <= RL(LM_DoubleTime)) dbl = 1;
    lastRow = dbl ? -1 : row; lastT = RL(LM_Ticks);
    WL(lr + LR_CLIKTIME, lastT);
    return dbl;
}
static ULONG T_Pack0(Regs *r, ULONG sp)
{
    UWORD sel = RW(sp);
    ULONG a = sp + 2;
    List *L;
    { extern int TraceOn; if (TraceOn) Log("  Pack0 selector %d: %04X %04X %04X %04X %04X %04X\n", sel, RW(a), RW(a + 2), RW(a + 4), RW(a + 6), RW(a + 8), RW(a + 10)); }
    switch (sel) {
    case 68: {          /* LNew(rView, dataBounds, cSize, theProc, theWindow, drawIt, hasGrow, scrollHoriz, scrollVert) */
        int i;
        ULONG h, lr, rv = RL(a + 22), db = RL(a + 18);
        for (i = 0; i < MAXLISTS && Lists[i].h; i++) ;
        h = i < MAXLISTS ? MMNewHandle(LR_SIZE + 2 * (MAXROWS + 1), 1) : 0;
        if (h) {
            L = &Lists[i];
            memset(L, 0, sizeof *L);
            L->h = h;
            lr = RL(h);
            memcpy((void *)(lr + LR_RVIEW), (void *)rv, 8);
            WL(lr + LR_PORT, RL(a + 8));
            WL(lr + LR_CELLSIZE, RL(a + 14));
            if (!SW(lr + LR_CELLSIZE)) WW(lr + LR_CELLSIZE, 16);
            if (!SW(lr + LR_CELLSIZE + 2)) WW(lr + LR_CELLSIZE + 2, SW(rv + 6) - SW(rv + 2));
            L->vscroll = RB(a) != 0;
            WL(lr + LR_VSCROLL, L->vscroll ? 1 : 0);   /* non-zero: the program only tests it */
            WB(lr + LR_ACTIVE, 1);
            L->draw = RB(a + 6) != 0;
            L->rows = db ? SW(db + 4) - SW(db) : 0;
            if (L->rows > MAXROWS) L->rows = MAXROWS;
            if (L->rows < 0) L->rows = 0;
            LSetVisible(L);
            if (SW(a + 12) && (L->ldef = ResGet(0x4C444546, SW(a + 12), 0)) && RL(L->ldef)) {   /* 'LDEF' of its own */
                MMSetFlags(L->ldef, MPF_LOCK, MPF_PURGE);
                CacheClearU();
                WL(lr + LR_DEFPROC, L->ldef);
                WL(lr + LR_CELLS, MMNewHandle(1, 1));
                LCallDef(L, 0, 0, 0, 0, 0, 0, 0);          /* lInitMsg */
            } else { L->ldef = 0; WL(lr + LR_DEFPROC, StdLDEFHandle()); WL(lr + LR_CELLS, MMNewHandle(1, 1)); }
            Log("LNew: list $%08lX, %d rows, view (%d,%d)-(%d,%d)%s, LDEF %d%s\n", h, L->rows, SW(rv + 2), SW(rv), SW(rv + 6), SW(rv + 4), L->vscroll ? ", scroll bar" : "", SW(a + 12), L->ldef ? " (the program's)" : "");
        }
        WL(a + 26, h);
        return a + 26; }
    case 8: {           /* LAddRow(count, rowNum, lHandle): short */
        int n = SW(a + 6), at = SW(a + 4), i;
        if (!(L = ListOf(RL(a)))) { WW(a + 8, 0); return a + 8; }
        if (n < 0) n = 0;
        if (L->rows + n > MAXROWS) n = MAXROWS - L->rows;
        if (at < 0 || at > L->rows) at = L->rows;
        for (i = L->rows - 1; i >= at; i--) { L->text[i + n] = L->text[i]; L->len[i + n] = L->len[i]; L->sel[i + n] = L->sel[i]; }
        for (i = at; i < at + n; i++) { L->text[i] = 0; L->len[i] = 0; L->sel[i] = 0; }
        L->rows += n;
        LSetVisible(L);
        LDrawAll(L);
        WW(a + 8, at);
        return a + 8; }
    case 36: {          /* LDelRow(count, rowNum, lHandle) */
        int n = SW(a + 6), at = SW(a + 4), i;
        if (!(L = ListOf(RL(a)))) return a + 8;
        if (n == 0) { at = 0; n = L->rows; }
        if (at < 0 || at >= L->rows) return a + 8;
        if (at + n > L->rows) n = L->rows - at;
        for (i = at; i < at + n; i++) if (L->text[i]) FreeVec(L->text[i]);
        for (i = at; i + n < L->rows; i++) { L->text[i] = L->text[i + n]; L->len[i] = L->len[i + n]; L->sel[i] = L->sel[i + n]; }
        L->rows -= n;
        LScrollTo(L, L->top);
        LDrawAll(L);
        return a + 8; }
    case 88: {          /* LSetCell(dataPtr, dataLen, theCell, lHandle) */
        int row = SW(a + 4), n = SW(a + 8);
        ULONG p = RL(a + 10);
        if ((L = ListOf(RL(a))) && row >= 0 && row < L->rows) {
            if (L->text[row]) FreeVec(L->text[row]);
            if (n > 255) n = 255;
            if (n < 0) n = 0;
            L->text[row] = n ? AllocVec(n, MEMF_PUBLIC) : 0;
            if (L->text[row]) memcpy(L->text[row], (void *)p, n);
            L->len[row] = L->text[row] ? n : 0;
            LDrawAll(L);
        }
        return a + 14; }
    case 60: {          /* LGetSelect(next, VAR theCell, lHandle): Boolean */
        ULONG cp = RL(a + 4);
        int row = SW(cp), found = 0, i;
        if ((L = ListOf(RL(a)))) {
            if (!RB(a + 8)) found = row >= 0 && row < L->rows && L->sel[row];
            else for (i = row < 0 ? 0 : row; i < L->rows; i++) if (L->sel[i]) { WW(cp, i); WW(cp + 2, 0); found = 1; break; }
        }
        WW(a + 10, found ? 0x0100 : 0);
        return a + 10; }
    case 92: {          /* LSetSelect(setIt, theCell, lHandle) */
        int row = SW(a + 4);
        if ((L = ListOf(RL(a))) && row >= 0 && row < L->rows) {
            L->sel[row] = RB(a + 8) != 0;
            LDrawAll(L);
        }
        return a + 10; }
    case 16:            /* LAutoScroll(lHandle): first selected cell into view */
        if ((L = ListOf(RL(a)))) {
            int i;
            for (i = 0; i < L->rows; i++) if (L->sel[i]) { LMakeVisible(L, i); break; }
            LDrawAll(L);
        }
        return a + 4;
    case 100:           /* LUpdate(theRgn, lHandle) */
        if ((L = ListOf(RL(a)))) LDrawAll(L);
        return a + 8;
    case 44:            /* LDoDraw(drawIt, lHandle) */
        if ((L = ListOf(RL(a)))) { L->draw = RB(a + 4) != 0; if (L->draw) LDrawAll(L); }
        return a + 6;
    case 24: {          /* LClick(pt, modifiers, lHandle): Boolean */
        int x = SW(a + 8), y = SW(a + 6), dbl = 0;
        if ((L = ListOf(RL(a)))) dbl = LClickAt(L, x, y, RW(a + 4));
        WW(a + 10, dbl ? 0x0100 : 0);
        return a + 10; }
    case 40:            /* LDispose(lHandle) */
        if ((L = ListOf(RL(a)))) {
            int i;
            if (L->ldef) LCallDef(L, 3, 0, 0, 0, 0, 0, 0);
            if (RL(RL(L->h) + LR_CELLS)) MMDisposeHandle(RL(RL(L->h) + LR_CELLS));   /* lCloseMsg */
            for (i = 0; i < L->rows; i++) if (L->text[i]) FreeVec(L->text[i]);
            MMDisposeHandle(L->h);
            L->h = 0;
        }
        return a + 4;
    /* the rest of what Microsoft Excel 4.0's dialogs use (Paste Function, Define Name) */
    case 96:            /* LSize(listWidth, listHeight, lHandle) */
        if ((L = ListOf(RL(a)))) {
            ULONG lr = RL(L->h);
            WW(lr + LR_RVIEW + 4, SW(lr + LR_RVIEW) + SW(a + 4)); WW(lr + LR_RVIEW + 6, SW(lr + LR_RVIEW + 2) + SW(a + 6));
            LScrollTo(L, L->top);
            LDrawAll(L);
        }
        return a + 8;
    case 20:            /* LCellSize(cSize, lHandle) */
        if ((L = ListOf(RL(a)))) {
            ULONG lr = RL(L->h);
            if (SW(a + 4) > 0) WW(lr + LR_CELLSIZE, SW(a + 4));
            if (SW(a + 6) > 0) WW(lr + LR_CELLSIZE + 2, SW(a + 6));
            LScrollTo(L, L->top);
            LDrawAll(L);
        }
        return a + 8;
    case 80:            /* LScroll(dCols, dRows, lHandle) */
        if ((L = ListOf(RL(a)))) { LScrollTo(L, L->top + SW(a + 4)); LDrawAll(L); }
        return a + 8;
    case 48:            /* LDraw(theCell, lHandle) */
        if ((L = ListOf(RL(a)))) LDrawAll(L);
        return a + 8;
    case 28: {          /* LClrCell(theCell, lHandle) */
        int row = SW(a + 4);
        if ((L = ListOf(RL(a))) && row >= 0 && row < L->rows) {
            if (L->text[row]) FreeVec(L->text[row]);
            L->text[row] = 0; L->len[row] = 0;
            LDrawAll(L);
        }
        return a + 8; }
    case 56: {          /* LGetCell(dataPtr, VAR dataLen, theCell, lHandle) */
        int row = SW(a + 4), n = 0;
        ULONG lp = RL(a + 8), dp = RL(a + 12);
        if ((L = ListOf(RL(a))) && row >= 0 && row < L->rows && lp) {
            n = L->len[row];
            if (n > SW(lp)) n = SW(lp) < 0 ? 0 : SW(lp);
            if (n && dp && L->text[row]) memcpy((void *)dp, L->text[row], n);
        }
        if (lp) WW(lp, n);
        return a + 16; }
    case 76: {          /* LRect(VAR cellRect, theCell, lHandle) */
        ULONG rp = RL(a + 8);
        int row = SW(a + 4);
        if (rp) { WL(rp, 0); WL(rp + 4, 0); }
        if ((L = ListOf(RL(a))) && rp && row >= L->top && row < L->top + LVisRows(L) && !SW(a + 6)) {
            ULONG lr = RL(L->h);
            int ch = LCellH(L);
            WW(rp, SW(lr + LR_RVIEW) + (row - L->top) * ch); WW(rp + 2, SW(lr + LR_RVIEW + 2));
            WW(rp + 4, SW(rp) + ch); WW(rp + 6, SW(lr + LR_RVIEW + 6));
        }
        return a + 12; }
    case 72: {          /* LNextCell(hNext, vNext, VAR theCell, lHandle): Boolean - one column: the next row */
        ULONG cp = RL(a + 4);
        int ok = 0;
        /* past the last row the cell is still moved on, as the Mac's does, and the answer is FALSE: ClarisWorks 5.0
         * counts a list's selection with "while LGetSelect(TRUE, cell) { n++; LNextCell(cell) }" and never left
         * that loop while the cell stayed on the selected last row (Define Database Fields, after Create) */
        if ((L = ListOf(RL(a))) && cp && RB(a + 8) && SW(cp) < L->rows) { WW(cp, SW(cp) + 1); ok = SW(cp) < L->rows; }
        WW(a + 12, ok ? 0x0100 : 0);
        return a + 12; }
    case 64:            /* LLastClick(lHandle): Cell */
        WL(a + 4, (L = ListOf(RL(a))) ? RL(RL(L->h) + LR_LASTCLICK) : 0xFFFFFFFF);
        return a + 4;
    case 0:             /* LActivate(act, lHandle) */
        if ((L = ListOf(RL(a)))) WB(RL(L->h) + LR_ACTIVE, RB(a + 4) != 0);
        return a + 6;
    }
    Fatal("List Manager selector %d (Pack0) not implemented", sel);
    return sp;
}

/* QuickTime's file dialogs with a preview (SFGetFilePreview ... CustomGetFilePreview) take the arguments of
 * the Standard File calls they extend: shown as those, without the preview. sel: the Pack3 selector */
ULONG SFPreviewCall(Regs *r, ULONG sp, int sel) { return Pack3Sel(r, sp - 2, sel); }

/* ---- the Printing Manager's boxes (print.c): Execintosh's own Page Setup and Print. A TPrDlg is a
 * DialogRecord and after it pFltrProc, pItemProc, hPrintUsr, fDoIt, fDone and four longs for the program.
 * PrStlInit/PrJobInit make the box (hidden); a program may add items of its own with AppendDITL and put
 * its own pItemProc in front of ours, as on the Mac (Word 5.1 adds its Section Range and options);
 * PrDlgMain runs it. Our pItemProc is the private trap PRITEM. ---- */
#define PRITEM 0xAB89
#define PD_FILTER 170
#define PD_ITEMPROC 174
#define PD_HPRINT 178
#define PD_DOIT 182
#define PD_DONE 183
void PrSetPage(ULONG hp, int paper, int land);
int PrPaper(ULONG hp);
int PrLand(ULONG hp);
static ULONG PrDlgW;
static int PrDlgJob;
static ULONG DitlItem(ULONG p, int t, int l, int b, int r, int type, const char *s)
{
    int n = strlen(s);
    WL(p, 0); WW(p + 4, t); WW(p + 6, l); WW(p + 8, b); WW(p + 10, r); WB(p + 12, type); WB(p + 13, n);
    memcpy((void *)(p + 14), s, n);
    return p + 14 + ((n + 1) & ~1);
}
static void PrRadio(ULONG d, int n, int on)
{
    ULONG it = DItem(d, n, 0, 0), a = it ? CtlField(RL(it), 18) : 0;
    if (a && SW(a) != on) { WW(a, on); if (RB(d + W_VIS)) DrawCtl(RL(it)); }
}
static int PrNum(ULONG d, int n)                /* the number typed in edit item n; -1 if none */
{
    ULONG it = DItem(d, n, 0, 0), h = it ? RL(it) : 0;
    int i, len = h && RL(h) ? MMGetHandleSize(h) : 0, v = -1;
    for (i = 0; i < len; i++) {
        UBYTE c = RB(RL(h) + i);
        if (c >= '0' && c <= '9') v = (v < 0 ? 0 : v * 10) + c - '0';
        else if (c != ' ') break;
        if (v > 9999) v = 9999;
    }
    return v;
}
ULONG WinPrDialog(int job, ULONG hp)
{
    ULONG ditl = MMNewHandle(400, 1), q, d = 0, st;
    UBYTE rect[8];
    int h = job ? 132 : 128, w = 320, first = 1, last = 9999, copies = 1, all;
    char cs[8], fs[8], ls[8];
    if (!ditl || !(st = MMNewPtr(204, 1))) { if (ditl) MMDisposeHandle(ditl); return 0; }
    if (hp && RL(hp)) { first = SW(RL(hp) + 62); last = SW(RL(hp) + 64); copies = SW(RL(hp) + 66); }
    all = first <= 1 && last >= 9999;
    copies = 1;                                         /* as the Mac's drivers: each Print box starts at one copy */
    sprintf(cs, "%d", copies);
    if (all) fs[0] = ls[0] = 0; else { sprintf(fs, "%d", first); sprintf(ls, "%d", last); }
    q = RL(ditl) + 2;
    if (job) {
        WW(RL(ditl), 10);
        q = DitlItem(q, 100, 240, 120, 310, 4, "Print");
        q = DitlItem(q, 100, 150, 120, 220, 4, "Cancel");
        q = DitlItem(q, 10, 12, 26, 310, 8 | 128, "Print on the Amiga printer");
        q = DitlItem(q, 38, 12, 54, 70, 8 | 128, "Copies:");
        q = DitlItem(q, 38, 78, 54, 112, 16, cs);
        q = DitlItem(q, 66, 12, 82, 70, 8 | 128, "Pages:");
        q = DitlItem(q, 65, 74, 83, 124, 6, "All");
        q = DitlItem(q, 65, 128, 83, 186, 6, "From:");
        q = DitlItem(q, 66, 190, 82, 224, 16, fs);
        q = DitlItem(q, 66, 234, 82, 258, 8 | 128, "To:");
        q = DitlItem(q, 66, 264, 82, 298, 16, ls);
    } else {
        WW(RL(ditl), 7);
        q = DitlItem(q, 96, 240, 116, 310, 4, "OK");
        q = DitlItem(q, 96, 150, 116, 220, 4, "Cancel");
        q = DitlItem(q, 14, 12, 30, 96, 8 | 128, "Paper:");
        q = DitlItem(q, 13, 100, 31, 194, 6, "US Letter");
        q = DitlItem(q, 13, 200, 31, 260, 6, "A4");
        q = DitlItem(q, 46, 12, 62, 96, 8 | 128, "Orientation:");
        q = DitlItem(q, 45, 100, 63, 194, 6, "Portrait");
        q = DitlItem(q, 45, 200, 63, 300, 6, "Landscape");
    }
    MMSetHandleSize(ditl, q - RL(ditl));
    rect[0] = 0; rect[1] = 40; rect[2] = 0; rect[3] = 0; rect[4] = (40 + h) >> 8; rect[5] = 40 + h; rect[6] = w >> 8; rect[7] = w;
    AutoPos(rect, 0x280A, 8);
    d = MakeDialog(st, (ULONG)rect, (const UBYTE *)"\0", 0, 1, 0xFFFFFFFF, 0, ditl, 0);
    MMDisposeHandle(ditl);
    if (!d) { MMDisposePtr(st); return 0; }
    WL(d + PD_FILTER, 0);
    WL(d + PD_ITEMPROC, TrapStub(PRITEM));
    WL(d + PD_HPRINT, hp);
    WB(d + PD_DOIT, 0); WB(d + PD_DONE, 0);
    SetCancelItem(d, 2);
    if (job) { PrRadio(d, 6, all); PrRadio(d, 7, !all); WW(d + D_EDIT, 4); }
    else { int pa = PrPaper(hp), la = PrLand(hp); PrRadio(d, 4, !pa); PrRadio(d, 5, pa); PrRadio(d, 7, !la); PrRadio(d, 8, la); }
    PrDlgW = d; PrDlgJob = job;
    Log("Print: %s box made\n", job ? "Print" : "Page Setup");
    return d;
}
/* our pItemProc(dlg, item) */
static ULONG T_PrItem(Regs *r, ULONG sp)
{
    ULONG d = RL(sp + 2), hp = RL(d + PD_HPRINT), p = hp ? RL(hp) : 0;
    int it = SW(sp);
    if (d != PrDlgW) return sp + 6;
    if (PrDlgJob) {
        if (it == 1) {
            int c = PrNum(d, 5), f = PrNum(d, 9), l = PrNum(d, 11);
            ULONG a = CtlField(RL(DItem(d, 7, 0, 0)), 18);
            if (c < 1) c = 1;
            if (c > 99) c = 99;
            if (a && SW(a)) {                   /* From: an empty field is the first or the last page */
                if (f < 1) f = 1;
                if (l < 1) l = 9999;
                if (l < f) l = f;
            } else { f = 1; l = 9999; }
            if (p) { WW(p + 62, f); WW(p + 64, l); WW(p + 66, c); WB(p + 68, 0); }
            WB(d + PD_DOIT, 1); WB(d + PD_DONE, 1);
        } else if (it == 2) WB(d + PD_DONE, 1);
        else if (it == 6) { PrRadio(d, 6, 1); PrRadio(d, 7, 0); }
        else if (it == 7 || it == 8 || it == 10) { PrRadio(d, 6, 0); PrRadio(d, 7, 1); }
    } else {
        if (it == 1) {
            ULONG a = CtlField(RL(DItem(d, 5, 0, 0)), 18), b = CtlField(RL(DItem(d, 8, 0, 0)), 18);
            PrSetPage(hp, a && SW(a), b && SW(b));
            WB(d + PD_DOIT, 1); WB(d + PD_DONE, 1);
        } else if (it == 2) WB(d + PD_DONE, 1);
        else if (it == 4 || it == 5) { PrRadio(d, 4, it == 4); PrRadio(d, 5, it == 5); }
        else if (it == 7 || it == 8) { PrRadio(d, 7, it == 7); PrRadio(d, 8, it == 8); }
    }
    return sp + 6;
}
/* PrDlgMain's loop: show the box, ModalDialog with its filter, its pItemProc on each item until fDone */
int WinPrRun(ULONG d)
{
    ULONG save = QDThePort(), iv = MMNewPtr(2, 1);
    int doit;
    if (!d) return 0;
    WB(d + PD_DONE, 0);
    ToFront(d);
    Shown(d);
    DlgShow(d);
    DlgOutline(d, SW(d + D_DEF));
    while (!RB(d + PD_DONE)) {
        int it = ModalLoop(d, RL(d + PD_FILTER), iv);
        UWORD a[3];
        a[0] = it; a[1] = d >> 16; a[2] = d;
        QDSetPort(d);
        Call68kStack(RL(d + PD_ITEMPROC), (ULONG)a, 6);
    }
    doit = RB(d + PD_DOIT) != 0;
    Log("Print: %s box -> %s\n", d == PrDlgW && PrDlgJob ? "Print" : "Page Setup", doit ? "OK" : "Cancel");
    if (d == PrDlgW) PrDlgW = 0;
    DlgClosed(d, 0);
    MMDisposePtr(d);
    if (iv) MMDisposePtr(iv);
    QDSetPort(save);
    return doit;
}

void WinInstallTraps(void)
{
    SetTB(0xA912, T_InitWindows);
    SetTB(0xA910, T_GetWMgrPort);
    SetTB(0xAA48, T_GetCWMgrPort);
    SetTB(0xA913, T_NewWindow);
    SetTB(0xAA45, T_NewWindow);         /* NewCWindow */
    SetTB(0xA9BD, T_GetNewWindow);
    SetTB(0xA80A, T_GetWVariant);
    SetTB(0xA809, T_GetControlVariant);
    SetTB(0xAA46, T_GetNewWindow);      /* GetNewCWindow */
    SetTB(0xA924, T_FrontWindow);
    SetTB(0xA92C, T_FindWindow);
    SetTB(0xA915, T_ShowWindow);
    SetTB(0xA916, T_HideWindow);
    SetTB(0xA908, T_ShowHide);
    SetTB(0xA91F, T_SelectWindow);
    SetTB(0xA920, T_BringToFront);
    SetTB(0xA91C, T_HiliteWindow);
    SetTB(0xA92D, T_CloseWindow);
    SetTB(0xA914, T_DisposeWindow);
    SetTB(0xA91B, T_MoveWindow);
    SetTB(0xA91D, T_SizeWindow);
    SetTB(0xA918, T_SetWRefCon);
    SetTB(0xA917, T_GetWRefCon);
    SetTB(0xA91A, T_SetWTitle);
    SetTB(0xA919, T_GetWTitle);
    SetTB(0xA922, T_BeginUpdate);
    SetTB(0xA923, T_EndUpdate);
    SetTB(0xA928, T_InvalRect);
    SetTB(0xA927, T_InvalRgn);
    SetTB(0xA92A, T_Pop4);              /* ValidRect */
    SetTB(0xA929, T_Pop4);              /* ValidRgn */
    SetTB(0xA911, T_CheckUpdate);
    SetTB(0xA904, T_DrawGrowIcon);
    SetTB(0xA92B, T_GrowWindow);
    SetTB(0xA83B, T_TrackBox);
    SetTB(0xA83A, T_ZoomWindow);
    SetTB(0xA921, T_SendBehind);
    SetTB(0xA91E, T_TrackGoAway);
    SetTB(0xA925, T_DragWindow);
    SetTB(0xA905, T_DragGrayRgn);
    SetTB(0xA926, T_DragGrayRgn);       /* DragTheRgn: same, in DragPattern (drawn grey here too) */
    SetTB(0xA909, T_CalcVis);
    SetTB(0xA90A, T_CalcVisBehind);
    SetTB(0xA90D, T_PaintBehind);
    SetTB(0xA90C, T_PaintOne);
    SetTB(0xA90B, T_Pop4);              /* ClipAbove */
    SetTB(0xA930, T_InitMenus);
    SetTB(0xAA61, T_GetMCInfo);
    SetTB(0xAA62, T_SetMCInfo);
    SetTB(0xAA63, T_DisposeMCInfo);
    SetTB(0xAA64, T_GetMCEntry);
    SetTB(0xAA65, T_SetMCInfoEntries);
    SetTB(0xA9BF, T_GetMenu);
    SetTB(0xA931, T_NewMenu);
    SetTB(0xA933, T_AppendMenu);
    SetTB(0xA826, T_InsertMenuItem);
    SetTB(0xA951, T_InsertResMenu);
    SetTB(0xA94D, T_AppendResMenu);
    SetTB(0xA935, T_InsertMenu);
    SetTB(0xA936, T_DeleteMenu);
    SetTB(0xA932, T_DisposeMenu);
    SetTB(0xA934, T_ClearMenuBar);
    SetTB(0xA949, T_GetMenuHandle);
    SetTB(0xA9C0, T_GetNewMBar);
    SetTB(0xA93C, T_SetMenuBar);
    SetTB(0xA93B, T_GetMenuBar);
    SetTB(0xA937, T_DrawMenuBar);
    SetTB(0xA81D, T_DrawMenuBar);       /* InvalMenuBar: drawn now, not at the next event */
    SetTB(0xA938, T_HiliteMenu);
    SetTB(0xA939, T_EnableItem);
    SetTB(0xA93A, T_DisableItem);
    SetTB(0xA945, T_CheckItem);
    SetTB(0xA944, T_SetItemMark);
    SetTB(0xA943, T_GetItemMark);
    SetTB(0xA84F, T_SetItemCmd);
    SetTB(0xA84E, T_GetItemCmd);
    SetTB(0xA942, T_SetItemStyle);
    SetTB(0xA941, T_GetItemStyle);
    SetTB(0xA947, T_SetMenuItemText);
    SetTB(0xA946, T_GetMenuItemText);
    SetTB(0xA950, T_CountMItems);
    SetTB(0xA952, T_DeleteMenuItem);
    SetTB(0xA93D, T_MenuSelect);
    SetTB(0xA9EA, T_Pack3);
    SetTB(0xA9E7, T_Pack0);             /* List Manager */
    SetTB(0xA80B, T_PopUpMenuSelect);
    SetTB(0xA93E, T_MenuKey);
    SetTB(0xA94C, T_Pop2);              /* FlashMenuBar */
    SetTB(0xA948, T_CalcMenuSize);
    SetTB(0xA97B, T_InitDialogs);
    SetTB(0xA97C, T_GetNewDialog);
    SetTB(0xAA68, T_DialogDispatch);
    SetTB(STDFILTER, T_StdFilter);
    SetTB(PRITEM, T_PrItem);
    SetTB(STDCDEF, T_StdCDEF);
    SetTB(STDWDEF, T_StdWDEF);
    SetTB(STDMDEF, T_StdMDEF);
    SetTB(STDLDEF, T_StdLDEF);
    SetTB(STDMBDF, T_StdMBDF);
    SetTB(STDSBAR, T_StdSBar);
    SetTB(0xA98D, T_GetDialogItem);
    SetTB(0xA98E, T_SetDialogItem);
    SetTB(0xA984, T_FindDialogItem);
    SetTB(0xA983, T_DisposeDialog);
    SetTB(0xA982, T_CloseDialog);
    SetTB(0xA97F, T_IsDialogEvent);
    SetTB(0xA980, T_DialogSelect);
    SetTB(0xA991, T_ModalDialog);
    SetTB(0xA985, T_AlertN);
    SetTB(0xA986, T_AlertN);            /* StopAlert */
    SetTB(0xA987, T_AlertN);            /* NoteAlert */
    SetTB(0xA988, T_AlertN);            /* CautionAlert */
    SetTB(0xA97D, T_NewDialog);
    SetTB(0xAA4B, T_NewDialog);         /* NewColorDialog: the same arguments (Word 5.1) */
    SetTB(0xA978, T_UpdateDialog);
    SetTB(0xA98B, T_ParamText);
    SetTB(0xA990, T_GetDialogItemText);
    SetTB(0xA97E, T_SelectDialogItemText);
    SetTB(0xA98F, T_SetDialogItemText);
    SetTB(0xA981, T_DrawDialog);
    SetTB(0xA827, T_HideDialogItem);
    SetTB(0xA828, T_ShowDialogItem);
    SetTB(0xA954, T_NewControl);
    SetTB(0xA9BE, T_GetNewControl);
    SetTB(0xA955, T_DisposeControl);
    SetTB(0xA957, T_ShowControl);
    SetTB(0xA958, T_HideControl);
    SetTB(0xA969, T_DrawControls);
    SetTB(0xA96D, T_Draw1Control);
    SetTB(0xA953, T_UpdateControls);
    SetTB(0xA959, T_MoveControl);
    SetTB(0xA95C, T_SizeControl);
    SetTB(0xA95D, T_HiliteControl);
    SetTB(0xA963, T_SetControlValue);
    SetTB(0xA964, T_SetControlMinimum);
    SetTB(0xA965, T_SetControlMaximum);
    SetTB(0xA960, T_GetControlValue);
    SetTB(0xA961, T_GetControlMinimum);
    SetTB(0xA962, T_GetControlMaximum);
    SetTB(0xA95A, T_GetControlReference);
    SetTB(0xA95B, T_SetControlReference);
    SetTB(0xA95F, T_SetControlTitle);
    SetTB(0xA95E, T_GetControlTitle);
    SetTB(0xA968, T_TrackControl);
    SetTB(0xA96C, T_FindControl);
    SetTB(0xA966, T_TestControl);
    SetTB(0xA8FE, T_Pop0);              /* InitFonts */
    SetTB(0xA900, T_GetFNum);
    SetTB(0xA8FF, T_GetFontName);
    SetTB(0xA902, T_RealFont);
    SetTB(0xA903, T_Pop2);              /* SetFontLock */
    SetTB(0xA9B9, T_GetCursor);
    SetTB(0xA940, T_SetItemIcon);
    SetTB(0xA96B, T_SetControlAction);
    SetTB(0xAA42, T_GetAuxWin);
    SetTB(0xAA41, T_SetWinColor);
    SetTB(0xAA44, T_GetAuxCtl);
    SetTB(0xAA1B, T_GetCCursor);
    SetTB(0xAA26, T_Pop4);              /* DisposeCCursor */
    SetTB(0xA9CC, T_Pop0);              /* TEInit */
    SetTB(0xA9CE, T_TETextBox);
    SetTB(0xA9F9, T_InfoScrap);
    SetTB(0xA9FD, T_GetScrap);
    SetTB(0xA9FC, T_ZeroScrap);
    SetTB(0xA9FE, T_PutScrap);
    (void)T_SetPortQuiet;
}

/* debug (with every screenshot): the window list with visible flag, port rect, origin and the
 * bounding boxes of visRgn and clipRgn */
void WinDump(void)
{
    ULONG w;
    int n = 0;
    {
        ULONG g = RL(LM_GrayRgn);
        if (g && RL(g)) Log("  GrayRgn (%d,%d)-(%d,%d) size %d, MBarHeight %d\n", SW(RL(g) + 4), SW(RL(g) + 2),
                            SW(RL(g) + 8), SW(RL(g) + 6), RW(RL(g)), SW(LM_MBarHeight));
    }
    for (w = RL(LM_WindowList); w && n < 12; w = RL(w + W_NEXT), n++) {
        ULONG vr = RL(w + 24), cr = RL(w + 28), pm = WinMap(w);
        Log("  win $%08lX kind %d vis %d rect (%d,%d)-(%d,%d) origin %d,%d visRgn $%08lX (%d,%d)-(%d,%d) clip (%d,%d)-(%d,%d)\n",
            w, SW(w + W_KIND), RB(w + W_VIS) != 0,
            SW(w + 18), SW(w + 16), SW(w + 22), SW(w + 20),
            pm ? -SW(pm + 8) : 0, pm ? -SW(pm + 6) : 0, vr,
            vr && RL(vr) ? SW(RL(vr) + 4) : -1, vr && RL(vr) ? SW(RL(vr) + 2) : -1, vr && RL(vr) ? SW(RL(vr) + 8) : -1, vr && RL(vr) ? SW(RL(vr) + 6) : -1,
            cr && RL(cr) ? SW(RL(cr) + 4) : -1, cr && RL(cr) ? SW(RL(cr) + 2) : -1, cr && RL(cr) ? SW(RL(cr) + 8) : -1, cr && RL(cr) ? SW(RL(cr) + 6) : -1);
    }
}

/* ---- the connection tool's settings dialog: address and port of the other player ----
 * Shown by ctb.c when the program connects (a Mac connection tool asks here, e.g. for a phone
 * number). Built as a real dialog (DITL in memory, MakeDialog, ModalLoop): 1 Connect, 2 Cancel,
 * 3/5/7 static text, 4 address, 6 port. Returns 1 for Connect, with host/port filled in. */
static ULONG DitlAdd(ULONG h, int top, int left, int bottom, int right, int type, const char *text)
{
    ULONG n = MMGetHandleSize(h), len = strlen(text), add = 14 + len + (len & 1), p;
    if (MMSetHandleSize(h, n + add)) return h;
    p = RL(h) + n;
    WL(p, 0);
    WW(p + 4, top); WW(p + 6, left); WW(p + 8, bottom); WW(p + 10, right);
    WB(p + 12, type); WB(p + 13, len);
    memcpy((void *)(p + 14), text, len);
    WW(RL(h), RW(RL(h)) + 1);
    return h;
}
int AskAddress(char *host, int hostsz, LONG *port)
{
    ULONG ditl = MMNewHandle(2, 1), rect = MMNewPtr(8, 1), d, save = QDThePort(), p;
    UBYTE title[2] = { 0, 0 };
    char portstr[12];
    int it, W = 400, H = 170, n;
    if (!ditl || !rect) return 0;
    WW(RL(ditl), 0xFFFF);                               /* item count - 1, raised by DitlAdd */
    sprintf(portstr, "%ld", *port);
    DitlAdd(ditl, H - 32, W - 92, H - 12, W - 16, 4, "Connect");
    DitlAdd(ditl, H - 32, W - 180, H - 12, W - 104, 4, "Cancel");
    DitlAdd(ditl, 14, 16, 32, W - 16, 8 | 128, "Connect to the other player (name or IP address):");
    DitlAdd(ditl, 42, 22, 58, W - 22, 16, host);
    DitlAdd(ditl, 74, 16, 92, 64, 8 | 128, "Port:");
    DitlAdd(ditl, 74, 72, 90, 140, 16, portstr);
    DitlAdd(ditl, 102, 16, 134, W - 16, 8 | 128, "The other player chooses Wait first. Port 6112 unless you both agree on another.");
    WW(rect, (SCRH - H) / 2); WW(rect + 2, (SCRW - W) / 2); WW(rect + 4, (SCRH + H) / 2); WW(rect + 6, (SCRW + W) / 2);
    d = MakeDialog(0, rect, title, 1, 1, 0xFFFFFFFF, 0, ditl, 0);
    MMDisposeHandle(ditl);
    if (!d) { MMDisposePtr(rect); return 0; }
    WW(d + D_EDIT, 3);                                  /* typing goes to the address */
    DlgDrawAll(d);
    DisplayRefresh(1);
    { extern void CursorForce(int); CursorForce(1); }
    do it = ModalLoop(d, 0, 0); while (it != 1 && it != 2);    /* typing in a field returns its item */
    { extern void CursorForce(int); CursorForce(0); }
    if (it == 1) {
        ULONG th;
        if ((p = DItem(d, 4, 0, 0)) && (th = RL(p)) && RL(th)) {
            n = MMGetHandleSize(th); if (n > hostsz - 1) n = hostsz - 1;
            memcpy(host, (void *)RL(th), n); host[n] = 0;
            while (n && host[n - 1] == ' ') host[--n] = 0;
        }
        if ((p = DItem(d, 6, 0, 0)) && (th = RL(p)) && RL(th)) {
            LONG v = 0; ULONG i, m = MMGetHandleSize(th);
            for (i = 0; i < m; i++) { UBYTE c = RB(RL(th) + i); if (c >= '0' && c <= '9') v = v * 10 + c - '0'; }
            if (v > 0 && v < 65536) *port = v;
        }
    }
    DlgGone(d); Unlink(d); RecalcVis();
    QDSetPort(save);
    MMDisposePtr(rect);
    DisplayRefresh(1);
    return it == 1;
}
/* a plain box with one line of text (no buttons), e.g. while connecting; NoteGone removes it */
ULONG NoteShow(const char *text)
{
    ULONG ditl = MMNewHandle(2, 1), rect = MMNewPtr(8, 1), d;
    UBYTE title[2] = { 0, 0 };
    int W = 420, H = 60;
    if (!ditl || !rect) return 0;
    WW(RL(ditl), 0xFFFF);
    DitlAdd(ditl, 14, 16, H - 10, W - 16, 8 | 128, text);
    WW(rect, (SCRH - H) / 2); WW(rect + 2, (SCRW - W) / 2); WW(rect + 4, (SCRH + H) / 2); WW(rect + 6, (SCRW + W) / 2);
    d = MakeDialog(0, rect, title, 1, 1, 0xFFFFFFFF, 0, ditl, 0);
    MMDisposeHandle(ditl);
    MMDisposePtr(rect);
    if (d) { DlgDrawAll(d); DisplayRefresh(1); }
    return d;
}
void NoteGone(ULONG d)
{
    ULONG save = QDThePort();
    if (!d) return;
    DlgGone(d); Unlink(d); RecalcVis();
    if (save != d) QDSetPort(save);
    DisplayRefresh(1);
}

/* at exit, before QDCleanup frees Screen: the frame buffer (300 KB stayed allocated after every run), and
 * what lay under the dialogs and menus still open, and the texts of lists not disposed */
void WindowCleanup(void)
{
    int i, k;
    for (i = 0; i < MAXLISTS; i++) if (Lists[i].h)
        for (k = 0; k < Lists[i].rows && k < MAXROWS; k++) if (Lists[i].text[k]) { FreeVec(Lists[i].text[k]); Lists[i].text[k] = 0; }
    for (i = 0; i < MAXDLG; i++) if (DS[i].save) { FreeVec(DS[i].save); DS[i].save = 0; }
    for (i = 0; i < (int)(sizeof PDs / sizeof PDs[0]); i++) if (PDs[i].save) { FreeVec(PDs[i].save); PDs[i].save = 0; }
    if (!FrameBuf) return;
    if (Screen == FrameBuf) Screen = RealScreen;        /* (ended in the middle of drawing a frame) */
    FreeVec(FrameBuf);
    FrameBuf = 0;
}
