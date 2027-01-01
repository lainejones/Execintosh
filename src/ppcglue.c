/* ppcglue.c - Execintosh: what PowerPC programs import and no 68k trap does directly: the glue that a 68k program has linked in
 * (MemError, FSRead, GetIndString ...), Mixed Mode calls and MathLib. See ppcmac.c. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ppc.h"

#define G(name) static void G_##name(struct PpcCtx *c)
#define A(n) PpcArg(c, n)
#define R (c->r[3])
#define OSERR(x) ((ULONG)(LONG)(WORD)(x))

static ULONG OS1(UWORD trap, ULONG a0, ULONG d0, ULONG *a) { ULONG g[16]; memset(g, 0, sizeof g); g[8] = a0; g[0] = d0; PpcTrap(trap, g); if (a) *a = g[8]; return g[0]; }

/* ---- memory ---- */
G(MemError) { R = OSERR(SW(LM_MemErr)); }
G(HLockHi) { ULONG h = R; OS1(0xA064, h, 0, 0); OS1(0xA029, h, 0, 0); }
G(HandToHand) { ULONG a, p = R; R = OSERR(OS1(0xA9E1, RL(p), 0, &a)); WL(p, a); }
G(HandAndHand) { R = OSERR(SW(LM_MemErr)); }
G(ApplicationZone) { R = RL(LM_ApplZone); }
G(SystemZone) { R = RL(LM_SysZone); }
G(GetApplLimit) { R = RL(0x130); }
G(InitZone) { ULONG p[4]; ULONG q = (ULONG)p; WL(q, A(3)); WL(q + 4, A(2)); WW(q + 8, A(1)); WL(q + 10, A(0)); OS1(0xA019, q, 0, 0); }
G(None) { }
G(Zero) { R = 0; }
G(Error) { R = OSERR(-1); }
G(MakeDataExecutable) { PpcNewCode(A(0), A(1)); CacheClearU(); }

/* ---- resources and strings ---- */
static int ResString(ULONG to, int id, int n)
{
    MacHandle h = ResGet(0x53545223, id, 0);                    /* 'STR#' */
    ULONG p, e; int k;
    WB(to, 0);
    if (!h || !RL(h)) return 0;
    p = RL(h); e = p + MMGetHandleSize(h); k = RW(p); p += 2;
    if (n < 1 || n > k) return 0;
    while (--n && p < e) p += 1 + RB(p);
    if (p >= e) return 0;
    memmove((void *)to, (void *)p, 1 + RB(p));
    return 1;
}
G(GetIndString) { ResString(A(0), (WORD)A(1), (WORD)A(2)); }
G(GetIndPattern)
{
    MacHandle h = ResGet(0x50415423, (WORD)A(1), 0); int n = (WORD)A(2);        /* 'PAT#' */
    if (h && RL(h) && n >= 1 && n <= RW(RL(h))) CopyMem((APTR)(RL(h) + 2 + 8 * (n - 1)), (APTR)A(0), 8);
}
G(p2cstr) { UBYTE *s = (UBYTE *)R; int n; if (s) { n = s[0]; memmove(s, s + 1, n); s[n] = 0; } }
G(c2pstr) { UBYTE *s = (UBYTE *)R; int n; if (s) { n = strlen((char *)s); if (n > 255) n = 255; memmove(s + 1, s, n); s[0] = n; } }
static int Up(int ch, int cases, int marks)
{
    static const UBYTE plain[] = "AACENOUAAAAAACEEEEIIIINOOOOOUUUU";                    /* $80-$9F without their marks, large */
    if (!cases) {
        static const UBYTE lo[] = { 0x8A, 0x8C, 0x8D, 0x8E, 0x96, 0x9A, 0x9F, 0xBE, 0xBF, 0xCF, 0x88, 0x8B, 0x9B }, up[] = { 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xAE, 0xAF, 0xCE, 0xCB, 0xCC, 0xCD };
        unsigned i;
        if (ch >= 'a' && ch <= 'z') return ch - 32;
        if (marks) { for (i = 0; i < sizeof lo; i++) if (lo[i] == ch) return up[i]; return ch; }
    }
    if (!marks && ch >= 0x80 && ch < 0xA0) { int p = plain[ch - 0x80]; return cases && ch >= 0x87 ? p + 32 : p; }
    return ch;
}
static int Rel(ULONG a, ULONG b, int cases, int marks)
{
    int n = RB(a), m = RB(b), i;
    for (i = 1; i <= n && i <= m; i++) { int d = Up(RB(a + i), cases, marks) - Up(RB(b + i), cases, marks); if (d) return d < 0 ? -1 : 1; }
    return n < m ? -1 : n > m;
}
G(EqualString) { R = !Rel(A(0), A(1), A(2) & 255, A(3) & 255); }
G(RelString) { R = Rel(A(0), A(1), A(2) & 255, A(3) & 255); }
G(UpperString) { ULONG s = A(0), i; for (i = 1; i <= RB(s); i++) WB(s + i, Up(RB(s + i), 0, A(1) & 255)); }
G(UpperText) { ULONG s = A(0), i, n = A(1) & 0xFFFF; for (i = 0; i < n; i++) WB(s + i, Up(RB(s + i), 0, 1)); }
G(Microseconds) { ULONG hi, lo = OS1(0xA193, 0, 0, &hi); WL(R, hi); WL(R + 4, lo); }                /* (a 68k program gets it in a0 and d0) */
G(PostEvent) { R = OSERR(OS1(0xA02F, A(0) & 0xFFFF, A(1), 0)); }
G(GetDateTime) { WL(R, RL(0x20C)); }
G(TEScrapHandle) { R = RL(0xAB4); }
G(TEGetScrapLength) { R = RW(0xAB0); }
G(GetGrayRgn) { R = RL(LM_GrayRgn); }
G(GetMBarHeight) { R = RW(LM_MBarHeight); }
G(GetCaretTime) { R = RL(LM_CaretTime); }
G(GetDblTime) { R = RL(LM_DoubleTime); }
G(GetDefFontSize) { R = 12; }
G(SetCurrentA5) { ULONG old = RL(LM_CurrentA5); WL(LM_CurrentA5, MacA5); R = old; }
G(SetA5) { ULONG old = RL(LM_CurrentA5); R = old; }
G(SetEventMask) { WW(0x144, R); }

/* ---- traps ---- */
G(NGetTrapAddress) { ULONG a; OS1(A(1) & 255 ? 0xA746 : 0xA346, 0, A(0) & 0xFFFF, &a); R = a; }
G(GetToolTrapAddress) { ULONG a; OS1(0xA746, 0, A(0) & 0xFFFF, &a); R = a; }
G(GetOSTrapAddress) { ULONG a; OS1(0xA346, 0, A(0) & 0xFFFF, &a); R = a; }
G(NSetTrapAddress) { OS1(A(2) & 255 ? 0xA647 : 0xA247, A(0), A(1) & 0xFFFF, 0); }
G(SetToolTrapAddress) { OS1(0xA647, A(0), A(1) & 0xFFFF, 0); }
G(NewRoutineDescriptor)
{
    ULONG p = MMNewPtr(32, 1), proc = A(0), info = A(1);
    if (!proc) { R = 0; return; }
    if (p) { WW(p, 0xAAFE); WB(p + 2, 7); WL(p + 12, info); WB(p + 17, A(2) & 15); WW(p + 18, 4); WL(p + 20, proc); CacheClearU(); }
    R = p;
}
G(NewFatRoutineDescriptor)
{
    ULONG p = MMNewPtr(32, 1);
    if (p) { WW(p, 0xAAFE); WB(p + 2, 7); WL(p + 12, A(2)); WB(p + 17, 1); WW(p + 18, 4); WL(p + 20, A(1)); CacheClearU(); }
    R = p;
}
G(DisposeRoutineDescriptor) { if (R && RW(R) == 0xAAFE) MMDisposePtr(R); }
G(CallUniversalProc) { ULONG a[13]; int i; for (i = 0; i < 13; i++) a[i] = A(2 + i); R = PpcCallProc(A(0), A(1), a); }

/* ---- files: a parameter block each ---- */
static ULONG PBuf[27];
#define PB ((ULONG)PBuf)
static ULONG Pb(UWORD trap) { return OSERR(OS1(trap, PB, 0, 0)); }
static void PbNew(ULONG name, ULONG vref) { memset(PBuf, 0, sizeof PBuf); WL(PB + 18, name); WW(PB + 22, vref); }
static void PbRef(ULONG ref) { memset(PBuf, 0, sizeof PBuf); WW(PB + 24, ref); }
G(FSOpen) { PbNew(A(0), A(1)); R = Pb(0xA000); WW(A(2), RW(PB + 24)); }
G(OpenRF) { PbNew(A(0), A(1)); R = Pb(0xA00A); WW(A(2), RW(PB + 24)); }
G(FSClose) { PbRef(R); R = Pb(0xA001); }
static void ReadWrite(struct PpcCtx *c, UWORD trap) { ULONG n = A(1); PbRef(A(0)); WL(PB + 32, A(2)); WL(PB + 36, RL(n)); R = Pb(trap); WL(n, RL(PB + 40)); }
G(FSRead) { ReadWrite(c, 0xA002); }
G(FSWrite) { ReadWrite(c, 0xA003); }
G(GetEOF) { ULONG p = A(1); PbRef(A(0)); R = Pb(0xA011); WL(p, RL(PB + 28)); }
G(SetEOF) { PbRef(A(0)); WL(PB + 28, A(1)); R = Pb(0xA012); }
G(GetFPos) { ULONG p = A(1); PbRef(A(0)); R = Pb(0xA018); WL(p, RL(PB + 46)); }
G(SetFPos) { PbRef(A(0)); WW(PB + 44, A(1)); WL(PB + 46, A(2)); R = Pb(0xA044); }
G(FlushVol) { PbNew(A(0), A(1)); R = Pb(0xA013); }
G(FSDelete) { PbNew(A(0), A(1)); R = Pb(0xA009); }
G(HDelete) { PbNew(A(2), A(0)); WL(PB + 48, A(1)); R = Pb(0xA209); }
G(GetFInfo) { ULONG p = A(2); PbNew(A(0), A(1)); if (!(R = Pb(0xA00C))) CopyMem((APTR)(PB + 32), (APTR)p, 16); }
G(SetFInfo) { PbNew(A(0), A(1)); if (!(R = Pb(0xA00C))) { CopyMem((APTR)A(2), (APTR)(PB + 32), 16); R = Pb(0xA00D); } }
G(Create)
{
    ULONG name = A(0), v = A(1), creator = A(2), type = A(3), e;
    PbNew(name, v);
    if (!(e = Pb(0xA008))) { PbNew(name, v); if (!(e = Pb(0xA00C))) { WL(PB + 32, type); WL(PB + 36, creator); e = Pb(0xA00D); } }
    R = e;
}
G(GetVol) { ULONG p = A(1); PbNew(A(0), 0); R = Pb(0xA014); WW(p, RW(PB + 22)); }
G(SetVol) { PbNew(A(0), A(1)); R = Pb(0xA015); }
G(HGetVol) { ULONG v = A(1), d = A(2); PbNew(A(0), 0); R = Pb(0xA214); WW(v, RW(PB + 22)); WL(d, RL(PB + 48)); }
G(GetVCBQHdr) { R = 0x356; }

/* ---- MathLib ---- */
extern double DecToD(ULONG rec);
extern void DToDec(double x, ULONG form, ULONG rec);
G(num2dec) { DToDec(c->f[1], c->r[3], c->r[6]); }
G(dec2num) { c->f[1] = DecToD(c->r[3]); }
#define F1(name) G(name) { c->f[1] = name(c->f[1]); }
#define F2(name) G(name) { c->f[1] = name(c->f[1], c->f[2]); }
F1(sin) F1(cos) F1(tan) F1(asin) F1(acos) F1(atan) F1(exp) F1(log) F1(log10) F1(sqrt) F1(floor) F1(ceil) F1(fabs) F1(sinh) F1(cosh) F1(tanh) F2(pow) F2(atan2) F2(fmod)
G(rint) { double d = c->f[1], a = fabs(d), t; if (a < 4503599627370496.0) { t = (a + 4503599627370496.0) - 4503599627370496.0; c->f[1] = d < 0 ? -t : t; } }
G(frexp) { int e; c->f[1] = frexp(c->f[1], &e); WL(c->r[5], e); }
G(ldexp) { c->f[1] = ldexp(c->f[1], (int)c->r[5]); }
G(modf) { double w; c->f[1] = modf(c->f[1], &w); *(double *)c->r[5] = w; }

/* C text -> decimal record; *vp: is what was read a number's beginning */
G(str2dec)
{
    const char *s = (const char *)A(0); ULONG ix = A(1), d = A(2), vp = A(3); int i = (WORD)RW(ix), n = 0, ex = 0, dot = 0, any = 0;
    memset((void *)d, 0, 42);
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (s[i] == '+' || s[i] == '-') WB(d, s[i++] == '-');
    for (;; i++) {
        if (s[i] == '.' && !dot) { dot = 1; continue; }
        if (s[i] < '0' || s[i] > '9') break;
        any = 1;
        if (n || s[i] != '0') { if (n < 36) WB(d + 5 + n++, s[i]); else ex++; }
        if (dot) ex--;
    }
    if (any && (s[i] == 'e' || s[i] == 'E')) {
        int k = i + 1, neg = 0, e = 0;
        if (s[k] == '+' || s[k] == '-') neg = s[k++] == '-';
        if (s[k] >= '0' && s[k] <= '9') { while (s[k] >= '0' && s[k] <= '9') { if (e < 9999) e = e * 10 + s[k] - '0'; k++; } ex += neg ? -e : e; i = k; }
    }
    if (!n) { WB(d + 5, '0'); n = 1; ex = 0; }
    WB(d + 4, n); WW(d + 2, ex);
    if (any) WW(ix, i);
    WW(vp, any);
}
G(dec2str)
{
    ULONG f = A(0), d = A(1); double x = DecToD(d); int digits = (WORD)RW(f + 2);
    if (digits < 0) digits = 0;
    if (digits > 40) digits = 40;
    sprintf((char *)A(2), RB(f) ? "%.*f" : "%.*e", RB(f) ? digits : digits ? digits - 1 : 0, x);
}

/* ---- ThreadsLib: thread.c has them, with a 68k program's arguments. sel: the bytes of them / 2, the function ---- */
static void Thr(struct PpcCtx *c, UWORD sel, const char *args)
{
    UWORD st[16]; UBYTE *p = (UBYTE *)st + (sel >> 8) * 2; Regs r; int n;
    memset(&r, 0, sizeof r); memset(st, 0, sizeof st);
    for (n = 0; args[n]; n++) switch (args[n]) {
    case 'l': p -= 4; WL((ULONG)p, A(n)); break;
    case 'w': p -= 2; WW((ULONG)p, A(n)); break;
    default: p -= 2; WB((ULONG)p, A(n)); }
    r.d[0] = sel;
    n = SW(T_ThreadDispatch(&r, (ULONG)st));                                    /* (other threads may run in there) */
    R = OSERR(n);
}
#define TH(name, sel, args) G(name) { Thr(c, sel, args); }
TH(CreateThreadPool, 0x0501, "lwl") TH(GetFreeThreadCount, 0x0402, "ll") TH(GetSpecificFreeThreadCount, 0x0615, "lll") TH(DisposeThread, 0x0504, "llb")
TH(YieldToThread, 0x0205, "l") TH(GetCurrentThread, 0x0206, "l") TH(GetThreadState, 0x0407, "ll") TH(SetThreadState, 0x0508, "lwl") TH(SetThreadStateEndCritical, 0x0512, "lwl")
TH(SetThreadSwitcher, 0x070A, "lllb") TH(SetThreadTerminator, 0x0611, "lll")
G(NewThread)
{
    if (A(0) & 2) { if (A(6)) WL(A(6), 0); R = OSERR(-50); return; }            /* PowerPC threads cannot be preemptive */
    Thr(c, 0x0E03, "lllllll");
}
G(YieldToAnyThread) { R = 0; Thr(c, 0x0205, "l"); }
G(GetDefaultThreadStackSize) { WL(A(1), PPCSTACK); R = 0; }
G(ThreadCurrentStackSpace) { int n = ThreadSlot(A(0)); if (n >= 0) WL(A(1), PpcThreadSpace(n)); R = n < 0 ? OSERR(-618) : 0; }
#define T(n) { "ThreadsLib", #n, G_##n }
#define I(n) { "InterfaceLib", #n, G_##n }
#define J(n, f) { "InterfaceLib", #n, G_##f }
#define M(n) { "MathLib", #n, G_##n }
const struct PpcGlueEnt PpcGlues[] = {
    I(MemError), I(HLockHi), I(HandToHand), I(ApplicationZone), I(SystemZone), I(GetApplLimit), I(MakeDataExecutable),
    I(InitZone), J(GZSaveHnd, Zero), J(HoldMemory, Zero), J(UnholdMemory, Zero), J(LockMemory, Zero), J(UnlockMemory, Zero),
    I(GetIndString), I(GetIndPattern), I(p2cstr), I(c2pstr), I(EqualString), I(RelString), I(UpperString), I(UpperText), J(UprString, UpperString),
    I(Microseconds), I(PostEvent), I(GetDateTime), I(TEScrapHandle), J(TEGetScrapHandle, TEScrapHandle), I(TEGetScrapLength), I(GetGrayRgn), I(GetMBarHeight), I(GetCaretTime), I(GetDblTime), I(GetDefFontSize),
    I(SetCurrentA5), I(SetA5), I(SetEventMask),
    I(NGetTrapAddress), I(GetToolTrapAddress), J(GetToolboxTrapAddress, GetToolTrapAddress), I(GetOSTrapAddress), I(NSetTrapAddress), I(SetToolTrapAddress), J(SetToolboxTrapAddress, SetToolTrapAddress),
    I(NewRoutineDescriptor), I(NewFatRoutineDescriptor), I(DisposeRoutineDescriptor), I(CallUniversalProc), J(CallOSTrapUniversalProc, CallUniversalProc),
    I(FSOpen), J(OpenDF, FSOpen), I(OpenRF), I(FSClose), I(FSRead), I(FSWrite), I(GetEOF), I(SetEOF), I(GetFPos), I(SetFPos), I(FlushVol), I(FSDelete), I(HDelete),
    I(GetFInfo), I(SetFInfo), I(Create), I(GetVol), I(SetVol), I(HGetVol), I(GetVCBQHdr),
    /* serial ports, modems and networks: not there */
    J(Eject, Zero), J(UnmountVol, Error), J(CMSetConfig, Error), J(CMGetConfig, Zero), J(OpenDriver, Error), J(CloseDriver, Error), J(Control, Error), J(KillIO, Error), J(SerGetBuf, Error), J(SerReset, Error), J(SerSetBuf, Error), J(SerStatus, Error),
    J(InitCM, Error), J(InitCRM, Error), J(InitCTBUtilities, Error), J(CMNew, Zero), J(CMDispose, None), J(CMIdle, None), J(CMStatus, Error), J(CMGetProcID, Error), J(CMChoose, Error), J(CMOpen, Error),
    J(CMRead, Error), J(CMWrite, Error), J(CMListen, Error), J(CMAccept, Error), J(CMClose, Error), J(CMIOKill, Error), J(CRMGetIndToolName, Error), J(IsMPPOpen, Zero), J(PLookupName, Error),
    J(PRegisterName, Error), J(PRemoveName, Error), J(POpenSkt, Error), J(PCloseSkt, Error), J(PWriteDDP, Error), J(PGetAppleTalkInfo, Error), J(GetMyZone, Error), J(GetZoneList, Error), J(NBPExtract, Error),
    M(num2dec), M(dec2num), M(sin), M(cos), M(tan), M(asin), M(acos), M(atan), M(exp), M(log), M(log10), M(sqrt), M(floor), M(ceil), M(fabs), M(sinh), M(cosh), M(tanh), M(pow), M(atan2), M(fmod),
    M(str2dec), M(dec2str), { "MathLib", "fetestexcept", G_Zero }, { "MathLib", "feclearexcept", G_None },
    M(rint), M(frexp), M(ldexp), M(modf),
    T(CreateThreadPool), T(GetFreeThreadCount), T(GetSpecificFreeThreadCount), T(DisposeThread), T(YieldToThread), T(GetCurrentThread), T(GetThreadState), T(SetThreadState),
    T(SetThreadStateEndCritical), T(SetThreadSwitcher), T(SetThreadTerminator), T(NewThread), T(YieldToAnyThread), T(GetDefaultThreadStackSize), T(ThreadCurrentStackSpace),
    { "ThreadsLib", "ThreadBeginCritical", G_Zero }, { "ThreadsLib", "ThreadEndCritical", G_Zero }, { "ThreadsLib", "SetThreadScheduler", G_Zero },
    { "InterfaceLib", "num2dec", G_num2dec }, { "InterfaceLib", "dec2num", G_dec2num },
    { "InterfaceLib", "HandAndHandError", G_HandAndHand },
};
const int PpcNumGlues = sizeof PpcGlues / sizeof *PpcGlues;
