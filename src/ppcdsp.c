/* ppcdsp.c - Execintosh: DrawSprocketLib for PowerPC programs (Command & Conquer). One context: the screen in 8 bits. Its front buffer is a
 * window over the whole screen, its back buffer an off-screen world that DSpContext_SwapBuffers copies there. The gamma fades are done with
 * the screen's colours. See ppcmac.c. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "ppc.h"

#define G(name) static void G_##name(struct PpcCtx *c)
#define A(n) PpcArg(c, n)
#define R (c->r[3])
#define CTX 0x44537043UL                /* 'DSpC': the one context's reference */
#define NOTFOUND ((ULONG)-30446)
enum { ACTIVE = 0, PAUSED = 1, INACTIVE = 2 };
extern ULONG QDMainDevice(void);
static ULONG Attr[18], State = INACTIVE, Win, MBar;
ULONG PpcDspBack;                       /* the back buffer; DisposeGWorld (qd.c) leaves it alone */
static UWORD Col[256][3];               /* the colours as the program wants them */
static int Bright = 100;                /* and how much of that shows now, in per cent */
static UWORD Rect0[4];

ULONG PpcVBL;                           /* DSpContext_SetVBLProc's routine: called once every tick (StarCraft: its mouse pointer) */
static ULONG VBLRef;
static ULONG VBLTick;
void PpcVBLRun(void)                    /* from PpcRun's loop, between two slices of the program */
{
    static int in; ULONG a[2] = { CTX, VBLRef };
    if (in || State != ACTIVE || RL(LM_Ticks) == VBLTick) return;
    in = 1; VBLTick = RL(LM_Ticks);
    PpcCallNative(PpcVBL, a, 2);
    in = 0;
}

static ULONG BackPix(void) { return PpcDspBack ? RL(PpcDspBack + 2) : 0; }
static void Seeds(void)                 /* the back buffer's colours are the screen's: nothing to translate */
{
    ULONG pm = BackPix(), gd = QDMainDevice(), b, s; int i;
    if (!pm || !gd) return;
    b = RL(RL(pm) + 42); s = RL(RL(RL(gd) + 22)); s = RL(s + 42);
    if (!b || !s || RL(b) == RL(s)) return;
    b = RL(b); s = RL(s);
    for (i = 0; i < 256; i++) { WW(b + 8 + 8 * i, i); CopyMem((APTR)(s + 10 + 8 * i), (APTR)(b + 10 + 8 * i), 6); }
    WL(b, RL(s));
}
static void Show(int from, int to)      /* the colours to the screen */
{
    static UWORD cs[256][4]; int i, k; ULONG gd = PpcMac("GetGDevice", 0);
    for (i = from; i <= to; i++) { cs[i][0] = i; for (k = 0; k < 3; k++) cs[i][k + 1] = (ULONG)Col[i][k] * Bright / 100; }
    PpcMac("SetGDevice", 1, QDMainDevice());
    PpcMac("SetEntries", 3, (ULONG)from, (ULONG)(to - from), (ULONG)cs[from]);
    PpcMac("SetGDevice", 1, gd);
    Seeds();
}
static void Fade(int to)
{
    int from = Bright, i; ULONG t;
    if (from == to) return;
    for (i = 1; i <= 8; i++) {
        t = RL(LM_Ticks);
        Bright = from + (to - from) * i / 8;
        Show(0, 255);
        while (RL(LM_Ticks) - t < 3) PpcPoll();
    }
}
static void Fill(ULONG a)
{
    memset((void *)a, 0, 72);
    WL(a, 60 << 16); WL(a + 4, SCRW); WL(a + 8, SCRH); WL(a + 20, 2);          /* needs colours: yes */
    WL(a + 32, 8); WL(a + 36, 8); WL(a + 40, 8); WL(a + 44, 8); WL(a + 48, 1);
}
static int Fits(ULONG a) { return RL(a + 4) <= SCRW && RL(a + 8) <= SCRH && (!RL(a + 36) || RL(a + 36) & 8); }

G(Startup) { Rect0[2] = SCRH; Rect0[3] = SCRW; Log("DrawSprocket: %dx%d, 8 bits\n", SCRW, SCRH); R = 0; }
G(First) { WL(A(1), CTX); R = 0; }
G(Next) { WL(A(1), 0); R = NOTFOUND; }
G(Best) { int ok = Fits(A(0)); Log("DrawSprocket: the program wants %ldx%ld, depths $%lX: %s\n", RL(A(0) + 4), RL(A(0) + 8), RL(A(0) + 36), ok ? "yes" : "not here"); WL(A(1), ok ? CTX : 0); R = ok ? 0 : NOTFOUND; }
G(CanSelect) { WB(A(1), 0); R = 0; }
G(Select) { WL(A(3), CTX); R = 0; }
G(GetAttributes) { Fill(A(1)); R = 0; }
G(DisplayID) { WL(A(1), 1); R = 0; }
G(Reserve)
{
    ULONG t; int i;
    CopyMem((APTR)A(1), Attr, 72);
    if (!PpcDspBack && (PpcMac("NewGWorld", 6, (ULONG)&PpcDspBack, 8, (ULONG)Rect0, 0, 0, 0) & 0xFFFF)) { PpcDspBack = 0; R = (ULONG)memFullErr; return; }
    PpcMac("LockPixels", 1, BackPix());
    t = QDMainDevice(); t = RL(RL(RL(RL(RL(t) + 22)) + 42));                    /* begin with the screen's colours */
    for (i = 0; i < 256; i++) CopyMem((APTR)(t + 10 + 8 * i), Col[i], 6);
    if (Attr[6] && RL(Attr[6])) for (t = RL(Attr[6]), i = 0; i <= RW(t + 6) && i < 256; i++) CopyMem((APTR)(t + 10 + 8 * i), Col[i], 6);
    R = 0;
}
static void Off(void)
{
    if (Win) { PpcMac("DisposeWindow", 1, Win); Win = 0; WW(LM_MBarHeight, MBar); PpcMac("DrawMenuBar", 0); }
    PpcShared[SH_STATE] = State = INACTIVE;
}
G(SetVBL) { PpcVBL = A(1); VBLRef = A(2); R = 0; }
G(Release) { PpcVBL = 0; Off(); if (PpcDspBack) { ULONG b = PpcDspBack; PpcDspBack = 0; PpcMac("DisposeGWorld", 1, b); } R = 0; }
G(Shutdown) { G_Release(c); }
ULONG PpcDspState(void) { return State; }
G(SetState)
{
    ULONG s = A(1);
    if (s == ACTIVE && !Win) {
        MBar = RW(LM_MBarHeight); WW(LM_MBarHeight, 0);
        Win = PpcMac("NewCWindow", 8, 0, (ULONG)Rect0, (ULONG)"\0", 1, 2, 0xFFFFFFFF, 0, 0);
        PpcMac("SetPort", 1, Win); PpcMac("PaintRect", 1, (ULONG)Rect0);
        Show(0, 255);
    } else if (s == INACTIVE) Off();
    PpcShared[SH_STATE] = State = s; R = 0;
}
G(GetState) { WL(A(1), State); R = 0; }
#define ONEPAGE (Attr[12] == 1)         /* pageCount 1: no back buffer, the program draws on the screen (StarCraft) */
G(GetBack) { ULONG b = ONEPAGE && Win ? Win : PpcDspBack; WL(A(2), b); R = b ? 0 : NOTFOUND; }
G(GetFront) { WL(A(1), Win); R = Win ? 0 : NOTFOUND; }
G(Swap)
{
    ULONG port, gd;
    R = 0;
    if (!Win || !PpcDspBack || ONEPAGE) return;
    PpcMac("GetGWorld", 2, (ULONG)&port, (ULONG)&gd);
    PpcMac("SetGWorld", 2, Win, QDMainDevice());
    Seeds();
    PpcMac("CopyBits", 6, RL(BackPix()), Win + 2, (ULONG)Rect0, (ULONG)Rect0, 0, 0);
    PpcMac("SetGWorld", 2, port, gd);
}
G(SetCLUT)
{
    ULONG e = A(1), from = A(2) & 0xFFFF, to = A(3) & 0xFFFF, i;
    if (to < from) to += from;
    if (to > 255) to = 255;
    for (i = from; i <= to; i++) CopyMem((APTR)(e + 8 * (i - from) + 2), Col[i], 6);
    if (from <= to) Show(from, to);
    R = 0;
}
G(GetCLUT)
{
    ULONG e = A(1), from = A(2) & 0xFFFF, to = A(3) & 0xFFFF, i;
    for (i = from; i <= to && i < 256; i++) { WW(e + 8 * (i - from), i); CopyMem(Col[i], (APTR)(e + 8 * (i - from) + 2), 6); }
    R = 0;
}
G(FadeTo) { LONG p = A(1); Bright = p < 0 ? 0 : p > 100 ? 100 : p; Show(0, 255); R = 0; }
G(FadeIn) { Fade(100); R = 0; }
G(FadeOut) { Fade(0); R = 0; }
G(Nothing) { R = 0; }
G(GetMouse) { WL(R, RL(LM_Mouse)); R = 0; }
G(Event) { WB(A(1), 0); R = 0; }
G(DeviceOf) { WL(A(1), QDMainDevice()); R = 0; }
G(IDOf) { WL(A(1), 1); R = 0; }

#define D(n, f) { "DrawSprocketLib", n, G_##f }
const struct PpcGlueEnt PpcDsp[] = {
    D("DSpStartup", Startup), D("DSpShutdown", Shutdown), D("DSpGetFirstContext", First), D("DSpGetNextContext", Next), D("DSpFindBestContext", Best), D("DSpCanUserSelectContext", CanSelect),
    D("DSpUserSelectContext", Select), D("DSpContext_GetAttributes", GetAttributes), D("DSpContext_GetDisplayID", DisplayID), D("DSpContext_Reserve", Reserve), D("DSpContext_Release", Release), D("DSpContext_SetVBLProc", SetVBL),
    D("DSpContext_SetState", SetState), D("DSpContext_GetState", GetState), D("DSpContext_GetBackBuffer", GetBack), D("DSpContext_GetFrontBuffer", GetFront), D("DSpContext_SwapBuffers", Swap),
    D("DSpContext_InvalBackBufferRect", Nothing), D("DSpContext_SetCLUTEntries", SetCLUT), D("DSpContext_GetCLUTEntries", GetCLUT), D("DSpContext_FadeGamma", FadeTo), D("DSpContext_FadeGammaIn", FadeIn),
    D("DSpContext_FadeGammaOut", FadeOut), D("DSpContext_GlobalToLocal", Nothing), D("DSpContext_LocalToGlobal", Nothing), D("DSpGetMouse", GetMouse), D("DSpProcessEvent", Event), D("DSpHideScreenItems", Nothing),
    D("DSpShowScreenItems", Nothing), D("DSpSetBlankingColor", Nothing), D("DSpSetDebugMode", Nothing),
    { "InterfaceLib", "DMGetGDeviceByDisplayID", G_DeviceOf }, { "InterfaceLib", "DMGetDisplayIDByGDevice", G_IDOf },
};
const int PpcNumDsp = sizeof PpcDsp / sizeof *PpcDsp;
