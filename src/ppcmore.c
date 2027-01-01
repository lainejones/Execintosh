/* ppcmore.c - Execintosh: small groups of Mac OS functions that PowerPC programs import and no 68k trap here does (StarCraft's Storm):
 * the list of screen modes (DisplayLib), the mouse driver, queues, cut and paste in dialogs; and slots and components, of which there are none.
 * See ppcglue.c, ppcmac.c. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "ppc.h"

#define G(name) static void G_##name(struct PpcCtx *c)
#define A(n) PpcArg(c, n)
#define R (c->r[3])
#define OSERR(x) ((ULONG)(LONG)(WORD)(x))
extern ULONG QDMainDevice(void);
extern void DlgEdit(ULONG d, int what);                         /* window.c */

static ULONG OS(UWORD trap, ULONG a0, ULONG d0) { ULONG g[16]; memset(g, 0, sizeof g); g[8] = a0; g[0] = d0; return PpcTrap(trap, g); }

/* ---- screens: one, that has one mode, the size it has now in 8 bits ---- */
enum { MODE = 1, DEPTH8 = 128, LIST = 0x444D4C31 };             /* the mode's and the depth's numbers; 'DML1', the list of modes */
static UWORD Switch[8], Res[15], Timing[10], Port[21], Entry[16], Block[10], Depth[10];

static void Mode(ULONG p) { memset((void *)p, 0, 16); WW(p, DEPTH8); WL(p + 2, MODE); WL(p + 8, RL(RL(RL(RL(QDMainDevice()) + 22)))); }     /* VDSwitchInfoRec */
G(DMFirst) { R = QDMainDevice(); }
G(DMNext) { R = 0; }
G(DMMode) { Mode(A(1)); R = 0; }
G(DMCheck) { ULONG ok = A(1) == MODE && (!A(2) || A(2) == DEPTH8); if (A(3)) WL(A(3), ok ? 7 : 0); if (A(5)) WB(A(5), ok); R = 0; }
G(DMNewList) { WL(A(3), 1); WL(A(4), LIST); R = 0; }
G(DMItem)
{
    ULONG a[3], e = (ULONG)Entry, p = (ULONG)Port, q;
    if (A(0) != LIST || A(1)) { R = OSERR(-50); return; }
    Mode((ULONG)Switch);
    q = (ULONG)Res; memset(Res, 0, sizeof Res); WL(q + 4, MODE); WL(q + 8, SCRW); WL(q + 12, SCRH); WL(q + 16, 60 << 16); WW(q + 20, DEPTH8);
    q = (ULONG)Timing; memset(Timing, 0, sizeof Timing); WL(q, MODE); WL(q + 8, 0x6465636C); WL(q + 16, 7);                          /* 'decl'; valid, safe, the default */
    memset(Port, 0, sizeof Port); WW(p + 4, SCRW); WW(p + 10, SCRH); WW(p + 12, SCRW); WL(p + 22, 72UL << 16); WL(p + 26, 72UL << 16); WW(p + 32, 8); WW(p + 34, 1); WW(p + 36, 8);
    q = (ULONG)Depth; memset(Depth, 0, sizeof Depth); WL(q, (ULONG)Switch); WL(q + 4, p);
    q = (ULONG)Block; memset(Block, 0, sizeof Block); WL(q, 1); WL(q + 4, (ULONG)Depth);
    memset(Entry, 0, sizeof Entry); WL(e + 4, (ULONG)Switch); WL(e + 8, (ULONG)Res); WL(e + 12, (ULONG)Timing); WL(e + 16, (ULONG)Block); WL(e + 24, (ULONG)"\007Amiga  ");
    a[0] = A(4); a[1] = 0; a[2] = e;
    PpcCallNative(A(3), a, 3);
    R = 0;
}

/* ---- the mouse driver: one mouse with one button ---- */
static ULONG MouseDev[40], MouseAt[16];
static void Move(LONG h, LONG v)
{
    if (h < 0) h = 0;
    if (v < 0) v = 0;
    if (h >= SCRW) h = SCRW - 1;
    if (v >= SCRH) v = SCRH - 1;
    WL(LM_RawMouse, v << 16 | h); WL(LM_MTemp, v << 16 | h); WB(0x8CE, 1);        /* as a program does that writes the mouse variables itself */
}
G(CrsrNext)
{
    ULONG p = A(0), d = (ULONG)MouseDev, m = RL(LM_Mouse);
    if (RL(p)) { WL(p, 0); R = 0; return; }
    WL(d + 4, (ULONG)MouseAt); WL(d + 20, 100UL << 16); WB(d + 25, 1); WL((ULONG)MouseAt + 8, m << 16); WL((ULONG)MouseAt + 12, m & 0xFFFF0000); WL((ULONG)MouseAt + 16, m);
    WL(p, d); R = 0;
}
G(CrsrTo) { Move(A(1), A(2)); R = 0; }
G(CrsrBy) { ULONG m = RL(LM_Mouse); Move((WORD)m + (LONG)A(1), (WORD)(m >> 16) + (LONG)A(2)); R = 0; }
G(Nothing) { R = 0; }
G(Error) { R = OSERR(-1); }
/* the same calls by trap, CursorDeviceDispatch (AADB), selector in d0: StarCraft calls them so */
ULONG T_CrsrDispatch(Regs *r, ULONG sp)
{
    static const struct { UBYTE n; UBYTE size[4]; PpcGlue fn; } call[14] = {
        { 3, { 4, 4, 4 }, G_CrsrBy }, { 3, { 4, 4, 4 }, G_CrsrTo }, { 1, { 4 }, G_Nothing }, { 2, { 4, 2 }, G_Nothing }, { 1, { 4 }, G_Nothing }, { 1, { 4 }, G_Nothing },     /* Move, MoveTo, Flush, Buttons, ButtonDown, ButtonUp */
        { 4, { 4, 2, 2, 4 }, G_Nothing }, { 2, { 4, 2 }, G_Nothing }, { 2, { 4, 4 }, G_Nothing }, { 2, { 4, 4 }, G_Nothing }, { 2, { 4, 4 }, G_Nothing },     /* ButtonOp, SetButtons, SetAcceleration, DoubleTime, UnitsPerInch */
        { 1, { 4 }, G_CrsrNext }, { 1, { 4 }, G_Error }, { 1, { 4 }, G_Nothing } };                                                                             /* NextDevice, NewDevice, DisposeDevice */
    static struct PpcCtx c;
    UWORD sel = r->d[0];
    int i, size = 0; ULONG end;
    if (sel > 13) { Log("CursorDeviceDispatch selector %d: not known\n", sel); return sp; }
    for (i = 0; i < call[sel].n; i++) size += call[sel].size[i];
    end = sp += size;                                           /* the first argument is the highest */
    for (i = 0; i < call[sel].n; i++) { sp -= call[sel].size[i]; c.r[3 + i] = call[sel].size[i] == 4 ? RL(sp) : RW(sp); }
    call[sel].fn(&c);
    WW(end, c.r[3]);
    return end;
}
G(Param) { R = OSERR(-50); }

G(GetDCtlEntry) { ULONG i = (UWORD)~A(0), t = RL(0x11C); R = t && i < RW(0x1D2) ? RL(t + 4 * i) : 0; if (R) WW(RL(R) + 4, RW(RL(R) + 4) | 4); }    /* dCtlFlags: it answers driver gestalt (T_Status) */

/* ---- queues ---- */
G(Enqueue) { ULONG e = A(0), q = A(1), t = RL(q + 6); WL(e, 0); if (t) WL(t, e); else WL(q + 2, e); WL(q + 6, e); }
G(Dequeue)
{
    ULONG e = A(0), q = A(1), b = 0, k = RL(q + 2);
    while (k && k != e) { b = k; k = RL(k); }
    if (!k) { R = OSERR(-1); return; }
    if (b) WL(b, RL(e)); else WL(q + 2, RL(e));
    if (RL(q + 6) == e) WL(q + 6, b);
    R = 0;
}

/* ---- dialogs and text: one clipboard, TextEdit's, that no other program shares ---- */
G(DlgCut) { DlgEdit(A(0), 1); }
G(DlgCopy) { DlgEdit(A(0), 2); }
G(DlgPaste) { DlgEdit(A(0), 3); }
G(DlgDelete) { DlgEdit(A(0), 4); }
G(StdFilter)
{
    ULONG dlg = A(0), ev = A(1), ip = A(2), f = 0, a[3];
    if (PpcMac("GetStdFilterProc", 1, (ULONG)&f) || !f) { R = 0; return; }
    a[0] = dlg; a[1] = ev; a[2] = ip;
    R = PpcCallProc(f, 0xFD0, a) & 255 ? 1 : 0;                 /* Pascal: a Boolean from three pointers */
}
G(Measure) { ULONG n = (WORD)A(0), t = A(1), to = A(2), i; for (i = 0; i <= n; i++) WW(to + 2 * i, PpcMac("TextWidth", 3, t, 0, i)); }
G(KillControls) { ULONG w = A(0), h; while (w && (h = RL(w + 140))) PpcMac("DisposeControl", 1, h); }

/* ---- files ---- */
static ULONG Pb[27];
#define PB ((ULONG)Pb)
G(DirCreate)
{
    ULONG to = A(3);
    memset(Pb, 0, sizeof Pb); WL(PB + 18, A(2)); WW(PB + 22, A(0)); WL(PB + 48, A(1));
    R = OSERR(OS(0xA260, PB, 6));
    if (to) WL(to, RL(PB + 48));
}
G(HRstFLock) { memset(Pb, 0, sizeof Pb); WL(PB + 18, A(2)); WW(PB + 22, A(0)); WL(PB + 48, A(1)); R = OSERR(OS(0xA242, PB, 0)); }
G(OpenRFDeny) { ULONG p = A(0), deny = RW(p + 26); WW(p + 26, deny & 3); R = OSERR(OS(0xA20A, p, 0)); WW(p + 26, deny); }           /* what others may do with it is nobody's concern here */
G(NotFound) { R = OSERR(-43); }

/* ---- arithmetic and the rest ---- */
G(HandleSize) { R = OS(0xA025, A(0), 0); }
G(WideMul) { long long x = (long long)(LONG)A(0) * (LONG)A(1); ULONG t = A(2); WL(t, (ULONG)(x >> 32)); WL(t + 4, (ULONG)x); R = t; }
G(WideDiv)
{
    long long x = (long long)((unsigned long long)RL(A(0)) << 32 | RL(A(0) + 4)), q; LONG d = A(1); ULONG rem = A(2);
    if (!d) { q = x < 0 ? -0x80000000LL : 0x7FFFFFFFLL; if (rem && rem != 0xFFFFFFFF) WL(rem, 0x80000000); R = (ULONG)q; return; }
    q = x / d;
    if (rem == 0xFFFFFFFF) { long long m = x % d; if (m < 0) m = -m; if (2 * m >= (d < 0 ? -(long long)d : d)) q += (x < 0) == (d < 0) ? 1 : -1; }      /* -1: rounded */
    else if (rem) WL(rem, (ULONG)(x % d));
    if (q > 0x7FFFFFFFLL || q < -0x80000000LL) { q = q < 0 ? -0x80000000LL : 0x7FFFFFFFLL; if (rem && rem != 0xFFFFFFFF) WL(rem, 0x80000000); }
    R = (ULONG)q;
}
G(ldtox80) { long double x = (long double)*(double *)A(0) + *(double *)(A(0) + 8); ULONG t = A(1), i; UBYTE *s = (UBYTE *)&x; WW(t, *(UWORD *)s); for (i = 0; i < 8; i++) WB(t + 2 + i, s[4 + i]); }
G(ReadLocation) { memset((void *)A(0), 0, 12); }

#define I(n, f) { "InterfaceLib", n, G_##f }
#define V(n, f) { "DisplayLib", n, G_##f }, { "InterfaceLib", n, G_##f }
const struct PpcGlueEnt PpcMore[] = {
    V("DMGetFirstScreenDevice", DMFirst), V("DMGetNextScreenDevice", DMNext), V("DMGetDisplayMode", DMMode), V("DMCheckDisplayMode", DMCheck), V("DMNewDisplayModeList", DMNewList),
    V("DMGetIndexedDisplayModeFromList", DMItem), V("DMDisposeList", Nothing),
    I("CrsrDevNextDevice", CrsrNext), I("CrsrDevMoveTo", CrsrTo), I("CrsrDevMove", CrsrBy), I("CrsrDevNewDevice", Error), I("CrsrDevDisposeDevice", Nothing), I("CrsrDevFlush", Nothing),
    I("CrsrDevButtons", Nothing), I("CrsrDevSetButtons", Nothing), I("CrsrDevUnitsPerInch", Nothing),
    I("Enqueue", Enqueue), I("Dequeue", Dequeue),
    I("DialogCut", DlgCut), I("DialogCopy", DlgCopy), I("DialogPaste", DlgPaste), I("DialogDelete", DlgDelete), I("TEFromScrap", Nothing), I("TEToScrap", Nothing), I("StdFilterProc", StdFilter),
    I("MeasureText", Measure), I("KillControls", KillControls), I("SystemClick", Nothing), I("OpenDeskAcc", Nothing), I("GetDCtlEntry", GetDCtlEntry),
    I("DirCreate", DirCreate), I("HRstFLock", HRstFLock), I("PBHOpenRFDenySync", OpenRFDeny), I("FollowFinderAlias", NotFound),
    I("InlineGetHandleSize", HandleSize), I("WideMultiply", WideMul), I("WideDivide", WideDiv), I("ReadLocation", ReadLocation), { "MathLib", "ldtox80", G_ldtox80 },
    I("OpenDefaultComponent", Nothing), I("GetComponentVersion", Nothing), I("CloseComponent", Param), I("CallComponentUPP", Param),
    I("SVersion", Error), I("SFindStruct", Error), I("SGetBlock", Error), I("SGetSRsrc", Error), I("SGetTypeSRsrc", Error),
};
const int PpcNumMore = sizeof PpcMore / sizeof *PpcMore;
