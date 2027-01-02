/* trap.c - Execintosh: A-line trap dispatcher, trap table, Get/SetTrapAddress, Segment Loader,
 * logging and crash reports. */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "mac.h"

extern struct ExecBase *SysBase;

static TBProc TBTab[1024];
static OSProc OSTab[256];
ULONG TBPatch[1024], OSPatch[256];     /* addresses set with SetTrapAddress (0 = ours) */
#define OSPATCHRET 0xAB82               /* private trap: back from a program's OS trap patch */
#define MAXOSCTX 16
static struct { ULONG d1, d2, a0, a1, a2, pc; int keepa0; } OSCtx[MAXOSCTX];
static int NOSCtx;
static ULONG StubFor(UWORD trap);
static UWORD *Stubs;                    /* 1280 x { trap #15, trapword } */
static ULONG TBCount[1024], OSCount[256];
int TraceOn;
static ULONG TraceLines;
int InCDEF;                     /* set while a control definition runs: its traps are logged */
static int CdefLines;
static BPTR TraceFH;
BPTR LogFH;                     /* LOG=file: the messages (not the per-trap lines) also go here */

#define RING 256                   /* a power of two: the index wraps with a mask */
static struct { UWORD trap; ULONG pc, d0, a0, s0, s1; } Ring[RING];
static int RingPos;

struct TrapNameEnt { unsigned short trap; const char *name; };
struct TrapSig { unsigned short trap; unsigned char args, result; };
extern const struct TrapSig TrapSigs[];
extern const int NumTrapSigs;
int AutoStub = 1;               /* step over unimplemented Pascal Toolbox traps (0 = stop) */
static UBYTE AutoSeen[1024];
ULONG TrapCalls;
void TimeCheck(void);
void TimeRun(void);
extern volatile UBYTE TimePoll;

static const struct TrapSig *SigFor(UWORD w)
{
    UWORD k = 0xA800 | (w & 0x3FF);
    int lo = 0, hi = NumTrapSigs - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (TrapSigs[m].trap == k) return &TrapSigs[m];
        if (TrapSigs[m].trap < k) lo = m + 1; else hi = m - 1;
    }
    return 0;
}
extern const struct TrapNameEnt TrapNames[];
extern const int NumTrapNames;

const char *TrapName(UWORD w)
{
    UWORD k = (w & 0x0800) ? (0xA800 | (w & 0x3FF)) : (0xA000 | (w & 0xFF));
    int lo = 0, hi = NumTrapNames - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (TrapNames[m].trap == k) return TrapNames[m].name;
        if (TrapNames[m].trap < k) lo = m + 1; else hi = m - 1;
    }
    return "?";
}

/* ---- logging ---- */

void Log(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (TraceFH) { FPuts(TraceFH, buf); Flush(TraceFH); }
    else { extern int FromWB; if (!FromWB) PutStr(buf); }    /* Workbench: no Shell window */
    if (LogFH && !TraceOn) { FPuts(LogFH, buf); Flush(LogFH); }
}

static struct { int id; ULONG base, size; } Segs[64];
static int NumSegs;

void SegRegister(int id, ULONG base, ULONG size)
{
    int i;
    for (i = 0; i < NumSegs; i++)
        if (Segs[i].id == id) break;
    if (i == 64) return;
    if (i == NumSegs) NumSegs++;
    Segs[i].id = id; Segs[i].base = base; Segs[i].size = size;
}

const char *WhereIs(ULONG pc);
/* PROF: the screen (and with it the Mac pointer) was not refreshed for ms milliseconds - say what ran:
 * the last trap calls before the poll that ended the gap, and the Mac code's interrupt level */
void GapReport(ULONG ms, int async)
{
    extern volatile UWORD PrivIPL;
    static int n;
    int i;
    if (n++ >= 60) return;
    Log("gap: no refresh for %lu ms (ended by %s, Mac interrupt level %d); last traps:", ms, async ? "an asynchronous poll" : "a trap call", (int)PrivIPL);
    for (i = 3; i >= 1; i--) {
        int k = (RingPos - i) & (RING - 1);
        Log(" %s at %s;", TrapName(Ring[k].trap), WhereIs(Ring[k].pc));
    }
    Log("\n");
}
/* the trap being handled now: name and caller (for debug lines) */
void TraceStart(void);
void CurTrapInfo(UWORD *trap, ULONG *pc)
{
    int j = (RingPos + RING - 1) % RING;
    *trap = Ring[j].trap; *pc = Ring[j].pc;
}
void CurTrapLog(const char *what)
{
    extern const char *TrapName(UWORD);
    int j = (RingPos + RING - 1) % RING;
    Log("%s: in %s at %s\n", what, TrapName(Ring[j].trap), WhereIs(Ring[j].pc));
}
void DbgLog(Regs *r, const char *what, long a, long b)
{
    static int n;
    if (TraceOn && n++ < 300) Log("dbg %s %ld %ld at %s\n", what, a, b, WhereIs(r->pc));
}
const char *WhereIs(ULONG pc)
{
    static char buf[4][40];
    static int n;
    char *b = buf[n++ & 3];
    int i;
    for (i = 0; i < NumSegs; i++)
        if (pc >= Segs[i].base && pc < Segs[i].base + Segs[i].size) {
            sprintf(b, "CODE %d+$%lX", Segs[i].id, pc - Segs[i].base);
            return b;
        }
    sprintf(b, "$%08lX", pc);
    return b;
}

void DumpRing(void)
{
    int i;
    Log("last traps (oldest first):\n");
    for (i = 0; i < RING; i++) {
        int j = (RingPos + i) % RING;
        if (!Ring[j].trap) continue;
        Log("  %04X %-22s at %-18s d0=%08lX a0=%08lX sp: %08lX %08lX\n", Ring[j].trap,
            TrapName(Ring[j].trap), WhereIs(Ring[j].pc), Ring[j].d0, Ring[j].a0, Ring[j].s0, Ring[j].s1);
    }
}

void Fatal(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    DumpRing();
    Log("Execintosh: %s\n", buf);
    { extern int FromWB; extern void Say(const char *); if (FromWB) Say(buf); }
    MacExit(20);
}

/* exceptions other than traps (entry.s) */
extern ULONG CrashTrap, CrashPC, CrashUSP, CrashRegs[16];
extern UWORD CrashSR;

/* privilege violation from Mac code (entry.s, in supervisor mode - no OS calls here): emulate the SR
 * instructions Mac code uses to block interrupts. The interrupt level it sets is only remembered
 * (PrivIPL): the asynchronous poll does not run Mac tasks while it is raised. r = d0-d7/a0-a6,
 * f = trap number, then SR (word) and PC (long) of the frame. 1 = done, 0 = a real crash. */
ULONG PrivUSP;
volatile UWORD PrivIPL;
volatile UBYTE PrivFlush;                       /* a movec to CACR asked for a cache flush */
ULONG PrivN, PrivLog[16][2];                    /* count; the last 16 (pc, opcode<<16 | new SR) */
int PollAllowed(void);                          /* timeman.c */
int PrivEmu(ULONG *r, UBYTE *f)
{
    UWORD *sr = (UWORD *)(f + 4);
    ULONG pc = *(ULONG *)(f + 6);
    UWORD op = *(UWORD *)pc, v;
    UWORD cur = 0x2000 | (PrivIPL << 8) | (*sr & 0xFF);        /* what the Mac code would read */
    if (op == 0x40E7) { PrivUSP -= 2; *(UWORD *)PrivUSP = cur; pc += 2; goto done; }      /* move sr,-(sp) */
    if ((op & 0xFFF8) == 0x40C0) { r[op & 7] = (r[op & 7] & 0xFFFF0000) | cur; pc += 2; goto done; }   /* move sr,dn */
    if ((op == 0x4E7A || op == 0x4E7B) && (*(UWORD *)(pc + 2) & 0x0FFF) == 0x002) {        /* movec cacr,rn / rn,cacr */
        UWORD ext = *(UWORD *)(pc + 2);                 /* (programs flush the caches by hand when they find no
                                                         * FlushCodeCache: reads give "caches on", writes flush) */
        if (op == 0x4E7A) r[(ext >> 12) & 15] = 0x00000101;
        else PrivFlush = 1;                             /* (no OS call here: the next trap call flushes) */
        pc += 4; goto done;
    }
    if (op == 0x46DF) { v = *(UWORD *)PrivUSP; PrivUSP += 2; pc += 2; }                   /* move (sp)+,sr */
    else if ((op & 0xFFF8) == 0x46C0) { v = r[op & 7]; pc += 2; }                        /* move dn,sr */
    else if (op == 0x46FC) { v = *(UWORD *)(pc + 2); pc += 4; }                          /* move #imm,sr */
    else if (op == 0x007C) { v = cur | *(UWORD *)(pc + 2); pc += 4; }                    /* ori #imm,sr */
    else if (op == 0x027C) { v = cur & *(UWORD *)(pc + 2); pc += 4; }                    /* andi #imm,sr */
    else if (op == 0x0A7C) { v = cur ^ *(UWORD *)(pc + 2); pc += 4; }                    /* eori #imm,sr */
    else if (op == 0x4E73) {                            /* rte: a 68000 Mac's own frame, SR then PC. The
                                                         * King of Chicago ends a routine that pushed SR
                                                         * itself this way (jsr; move sr,-(sp); ...; rte) */
        v = *(UWORD *)PrivUSP; pc = *(ULONG *)(PrivUSP + 2); PrivUSP += 6;
    }
    else return 0;
    PrivIPL = (v >> 8) & 7;
    *sr = (*sr & 0xFF00) | (v & 0x1F);                          /* only the condition codes really change */
done:
    PrivLog[PrivN & 15][0] = *(ULONG *)(f + 6);
    PrivLog[PrivN & 15][1] = (ULONG)op << 16 | (0x2000 | (PrivIPL << 8) | (*sr & 0xFF));
    PrivN++;
    *(ULONG *)(f + 6) = pc;
    return 1;
}

void CrashC(void)
{
    static const char *const nm[] = { 0, 0, "bus error", "address error", "illegal instruction",
        "divide by zero", "CHK", "TRAPV", "privilege violation", "trace", "line A", "line F" };
    int i;
    DumpRing();
    Log("Execintosh: %s (exception %ld) at %s, SR=%04X, USP=%08lX\n",
        CrashTrap < 12 && nm[CrashTrap] ? nm[CrashTrap] : "exception", CrashTrap, WhereIs(CrashPC),
        CrashSR, CrashUSP);
    for (i = 0; i < 8; i++)
        Log("  d%d=%08lX  a%d=%08lX\n", i, CrashRegs[i], i, i == 7 ? CrashUSP : CrashRegs[8 + i]);
    if (CrashUSP && !(CrashUSP & 1)) {      /* the top of the Mac stack: return addresses into the code */
        Log("  stack:");
        for (i = 0; i < 64; i++) Log("%s %s", i % 8 ? "" : "\n   ", WhereIs(RL(CrashUSP + i * 4)));
        Log("\n");
        {   /* the code that led here, when the top of the stack is a return address (a jump through nil) */
            ULONG ra = RL(CrashUSP);
            if (ra >= 0x1000 && !(ra & 1) && TypeOfMem((APTR)(ra - 32))) {
                Log("  code before $%08lX:", ra);
                for (i = -32; i < 8; i += 2) Log(" %04X", RW(ra + i));
                Log("\n");
            }
        }
    }
    { extern void MemEventsAt(ULONG a); if (CrashRegs[10] >= 0x1000) MemEventsAt(CrashRegs[10]); }   /* the heap history of a2 */
    for (i = 2; i <= 4; i++) {              /* what a2-a4 point at (objects, records) */
        ULONG a = CrashRegs[8 + i];
        int k;
        if (a < 0x1000 || (a & 1) || !TypeOfMem((APTR)a)) continue;
        Log("  (a%d):", i);
        for (k = 0; k < 12; k++) Log(" %s", WhereIs(RL(a + k * 4)));
        Log("\n");
    }
    if (CrashPC > 0x1000 && !(CrashPC & 1) && TypeOfMem((APTR)CrashPC)) {    /* the code there (PC at the 9th word) */
        Log("  code:");
        for (i = -8; i < 8; i++) Log(i ? " %04X" : " [%04X]", RW(CrashPC + i * 2));
        Log("\n");
    }
    {
        extern int FromWB; extern void Say(const char *);
        char m[160];
        snprintf(m, sizeof m, "The Mac program stopped: %s at %s.", CrashTrap < 12 && nm[CrashTrap] ? nm[CrashTrap] : "exception", WhereIs(CrashPC));
        if (FromWB) Say(m);
    }
    MacExit(20);
}

/* ---- table ---- */

void SetTB(UWORD trap, TBProc p) { TBTab[trap & 0x3FF] = p; }
void SetOS(UWORD trap, OSProc p) { OSTab[trap & 0xFF] = p; }

static ULONG StubFor(UWORD trap)
{
    if (trap & 0x0800) return (ULONG)&Stubs[(256 + (trap & 0x3FF)) * 2];
    return (ULONG)&Stubs[(trap & 0xFF) * 2];
}
ULONG TrapStub(UWORD trap) { return StubFor(trap); }   /* a JSR-able routine that runs that trap */
ULONG TrapPatchTB(UWORD trap) { return TBPatch[trap & 0x3FF]; }   /* the program's patch of a Toolbox trap, 0 if none */

static unsigned long long TBTime[1024], OSTime[256];
static ULONG TrapDispatch2(Regs *r, UWORD *wout);
void TrapProfReport(ULONG efreq)
{
    int i, k, best;
    unsigned long long used[1280];
    for (i = 0; i < 1024; i++) used[i] = TBTime[i];
    for (i = 0; i < 256; i++) used[1024 + i] = OSTime[i];
    Log("  slowest traps (total ms, calls):\n");
    for (k = 0; k < 12; k++) {
        best = 0;
        for (i = 1; i < 1280; i++) if (used[i] > used[best]) best = i;
        if (!used[best]) break;
        Log("    %-22s %7ld ms %8ld\n", TrapName(best < 1024 ? 0xA800 | best : 0xA000 | (best - 1024)),
            (long)(used[best] * 1000 / efreq), best < 1024 ? (long)TBCount[best] : (long)OSCount[best - 1024]);
        used[best] = 0;
    }
}
/* WATCHPIX debugging: ENV:ExecintoshWatch = "x/y" logs every change of that screen pixel with the trap
 * it happened in (or "between traps": the program's own code or a Mac task wrote it) */
int WatchX = -1, WatchY;
static int WatchLast = -1;
UBYTE *ScreenNow(void);
static void WatchPix(const char *when, UWORD w, ULONG pc)
{
    UBYTE *s = ScreenNow();
    int v;
    if (!s) return;
    v = s[WatchY * SCRW + WatchX];
    if (v != WatchLast) {
        Log("WATCHPIX (%d,%d) %d -> %d %s %04X %s at %s\n", WatchX, WatchY, WatchLast, v, when, w, TrapName(w), WhereIs(pc));
        WatchLast = v;
    }
}
ULONG TrapDispatch(Regs *r)
{
    UWORD w = 0;
    unsigned long long t0, tm;
    ULONG res;
    if (WatchX >= 0) {
        ULONG pc = r->pc & ~1UL;
        WatchPix("before", RW(pc), pc);
        res = TrapDispatch2(r, &w);
        WatchPix("in", w, pc);
        return res;
    }
    if (DepthOn) { res = TrapDispatch2(r, &w); DepthOut(); return res; }
    if (!ProfOn) return TrapDispatch2(r, &w);
    t0 = ProfNow(); tm = Prof[PR_TIME];
    res = TrapDispatch2(r, &w);
    t0 = ProfNow() - t0;
    tm = Prof[PR_TIME] - tm;         /* Mac tasks and the screen refresh that came due in this call: not its own time */
    Prof[PR_TRAPS] += t0 - tm;
    if (w & 0x0800) TBTime[w & 0x3FF] += t0 - tm; else OSTime[w & 0xFF] += t0 - tm;
    if (t0 > 709379 / 8) {          /* PROF: a trap call that took over 125 ms (the screen and the pointer wait for it) */
        static int n;
        if (n++ < 80) Log("slow: %s took %lu ms\n", TrapName(w), (ULONG)(t0 * 1000 / 709379));
    }
    return res;
}
static ULONG TrapDispatch2(Regs *r, UWORD *wout)
{
    ULONG pc = r->pc & ~1UL, sp = (ULONG)&r->pc + 4;
    int stub = r->pc & 1;
    UWORD w = RW(pc);
    if (w == 0xAFFE) w = (UWORD)r->d[1];        /* "the trap in D1": put in by LoadRef (res.c) for glue that
                                                 * built the trap word on the stack */
    *wout = w;
    Ring[RingPos].trap = w; Ring[RingPos].pc = pc; Ring[RingPos].d0 = r->d[0];
    Ring[RingPos].a0 = r->a[0]; Ring[RingPos].s0 = RL(sp); Ring[RingPos].s1 = RL(sp + 4);
    RingPos = (RingPos + 1) & (RING - 1);
    r->extra = 0;
    DepthStale = DepthOn;
    if (w == 0xAFFD) { CacheClearU(); r->pc = RL(sp); return sp + 4; }     /* "clear the caches and rts": put in by LoadRef (res.c) at the end of a routine that decrypts code */
    if (PrivFlush) { PrivFlush = 0; CacheClearU(); }
    if (!(++TrapCalls & 1023)) TimeCheck();
    if (TimePoll && PollAllowed()) {    /* not inside the Mac code's "interrupts off" (SimCity 2000's
                                         * synth calls traps there; its VBL task must not run in between) */
        unsigned long long t0 = ProfOn ? ProfNow() : 0;
        TimeRun();
        if (ProfOn) Prof[PR_TIME] += ProfNow() - t0;
    }
    if (stub) {                     /* called like a subroutine: return to its caller */
        r->pc = RL(sp);
        sp += 4;
        if (!(w & 0x0800)) w = (w & 0xF8FF) | (r->d[1] & 0x0700);
    } else
        r->pc = pc + 2;
    if (TraceOn && ++TraceLines > 400000) { TraceOn = 0; Log("(trace stopped after 400000 traps)\n"); }
    if (TraceOn)
        Log("%04X %-22s %s d0=%08lX a0=%08lX\n", w, TrapName(w), WhereIs(pc), r->d[0], r->a[0]);

    if (w & 0x0800) {                                   /* Toolbox */
        UWORD k = w & 0x3FF;
        TBCount[k]++;
        if (w & 0x0400) {                               /* auto-pop: drop the glue's return */
            r->pc = RL(sp);
            sp += 4;
        }
        if (!stub && TBPatch[k]) {                      /* the program patched it: go there */
            r->extra = r->pc;
            r->pc = TBPatch[k];
            return sp - 4;
        }
        if (!TBTab[k]) {
            const struct TrapSig *sg = AutoStub ? SigFor(w) : 0;
            if (!sg) Fatal("unimplemented Toolbox trap %04X %s at %s", w, TrapName(w), WhereIs(pc));
            if (!AutoSeen[k]) Log("auto-stub %04X %s at %s (pops %d, result of %d bytes = 0)\n", w,
                                  TrapName(w), WhereIs(pc), sg->args, sg->result);
            if (AutoSeen[k] < 255) AutoSeen[k]++;
            if (sg->result == 2) WW(sp + sg->args, 0);
            else if (sg->result == 4) WL(sp + sg->args, 0);
            return sp + sg->args;
        }
        return TBTab[k](r, sp);
    } else {                                            /* OS */
        UWORD k = w & 0xFF;
        ULONG a0 = r->a[0];
        OSCount[k]++;
        if (!stub && OSPatch[k]) {
            /* the program patched this OS trap (Microsoft Word 5.1: CompactMem). Its routine is entered
             * as the Mac's dispatcher enters one: the trap word in D1, an rts to come back. The rts lands
             * on a private trap (OSPATCHRET) that puts back what the dispatcher keeps - D1, D2, A1, A2,
             * and A0 unless bit 8 of the trap word is set - and returns to the caller. */
            static int said;
            if (!said++) Log("OS trap %04X %s goes to the program's patch at $%08lX\n", w, TrapName(w), OSPatch[k]);
            if (NOSCtx < MAXOSCTX) {
                OSCtx[NOSCtx].d1 = r->d[1]; OSCtx[NOSCtx].d2 = r->d[2];
                OSCtx[NOSCtx].a0 = r->a[0]; OSCtx[NOSCtx].a1 = r->a[1]; OSCtx[NOSCtx].a2 = r->a[2];
                OSCtx[NOSCtx].keepa0 = !(w & 0x0100);
                OSCtx[NOSCtx].pc = r->pc;
                NOSCtx++;
                r->d[1] = (r->d[1] & 0xFFFF0000) | w;
                {   /* the thunk: the private trap as plain code (not a stub: the caller's address is kept
                     * in the saved context, not on the stack) */
                    static ULONG thunk;
                    if (!thunk && (thunk = MMNewPtr(4, 0))) { WW(thunk, OSPATCHRET); WW(thunk + 2, 0x4E75); CacheClearU(); }
                    r->extra = thunk;
                }
                r->pc = OSPatch[k];
                return sp - 4;
            }
            Log("OS trap patches nested deeper than %d: the patch is skipped\n", MAXOSCTX);
        }
        if (!OSTab[k])
            Fatal("unimplemented OS trap %04X %s at %s", w, TrapName(w), WhereIs(pc));
        OSTab[k](r, w);
        if ((w & 0x0400) && (k <= 0x18 || k == 0x44 || k == 0x45 || k == 0x60) && a0 && RL(a0 + 12)) {
            /* an async file or device call (bit 10) is done when it returns here: call its completion
             * routine (ioCompletion) with the param block in A0 and ioResult in D0, as the Mac does when
             * the I/O ends. X-Wing reads its intro this way and waited forever for the routine */
            extern ULONG Call68k(ULONG addr, ULONG a0, ULONG a1, ULONG d0);
            ULONG d0 = r->d[0];
            Call68k(RL(a0 + 12), a0, 0, (ULONG)(LONG)SW(a0 + 16));
            r->d[0] = d0;
        }
        if (!(w & 0x0100) && k != 0xFC) r->a[0] = a0;   /* A0 is kept unless bit 8 is set
                                                           (_ResourceStub returns a handle in A0) */
        return sp;
    }
}

/* OSPATCHRET: the rts of a program's OS trap patch came here; on to the trap's caller */
static ULONG T_OSPatchRet(Regs *r, ULONG sp)
{
    if (NOSCtx > 0) {
        NOSCtx--;
        r->d[1] = OSCtx[NOSCtx].d1; r->d[2] = OSCtx[NOSCtx].d2;
        r->a[1] = OSCtx[NOSCtx].a1; r->a[2] = OSCtx[NOSCtx].a2;
        if (OSCtx[NOSCtx].keepa0) r->a[0] = OSCtx[NOSCtx].a0;
        r->pc = OSCtx[NOSCtx].pc;
    }
    return sp;
}

/* ---- Get/SetTrapAddress ---- */

/* d0 = trap number; old-style A146/A047 guess the table from the number */
static int IsToolbox(UWORD trap, UWORD d0)
{
    if (trap & 0x0200) return (trap & 0x0400) != 0;    /* new style: bit 10 = Toolbox */
    /* old style with a whole trap word: its bit 11 says which, as System 7's Trap Manager does.
     * Microsoft Excel 5.0 compares GetTrapAddress($A090) with GetTrapAddress($A89F); by the 64K ROM
     * rule $A090 was Toolbox $A890, "unimplemented", and Excel said it needs System 7 and a 68020 */
    if ((d0 & 0xF000) == 0xA000) return (d0 & 0x0800) != 0;
    return (d0 & 0x3FF) > 0x4F;                         /* a bare number: the 64K ROM rule */
}

static void GetTrapAddress(Regs *r, UWORD trap)
{
    UWORD d0 = r->d[0];
    if (IsToolbox(trap, d0)) {
        UWORD k = d0 & 0x3FF;
        r->a[0] = TBPatch[k] ? TBPatch[k] : StubFor(TBTab[k] ? (0xA800 | k) : 0xA89F);
    } else {
        UWORD k = d0 & 0xFF;
        r->a[0] = OSPatch[k] ? OSPatch[k] : (OSTab[k] ? StubFor(0xA000 | k) : StubFor(0xA89F));
    }
    r->d[0] = 0;
}

static void SetTrapAddress(Regs *r, UWORD trap)
{
    UWORD d0 = r->d[0];
    ULONG a = r->a[0];
    if (IsToolbox(trap, d0)) {
        UWORD k = d0 & 0x3FF;
        TBPatch[k] = (a == StubFor(0xA800 | k)) ? 0 : a;
        Log("SetToolTrapAddress %04X %s -> $%08lX (%s)\n", 0xA800 | k, TrapName(0xA800 | k), a, WhereIs(a));
    } else {
        UWORD k = d0 & 0xFF;
        OSPatch[k] = (a == StubFor(0xA000 | k)) ? 0 : a;
        Log("SetOSTrapAddress %04X %s -> $%08lX (%s)\n", 0xA000 | k, TrapName(0xA000 | k), a, WhereIs(a));
    }
    /* the patch is often written after this call, with plain moves (Civilization builds JSR/JMP stubs in a
     * new block): on a 68040/060 they sit in the data cache while the CPU would fetch old bytes, and the
     * first call ran garbage (illegal instruction on the A4000). Flush at the next trap, before any jump */
    PrivFlush = 1;
    r->d[0] = 0;
}

static ULONG Unimplemented(Regs *r, ULONG sp)
{
    Fatal("_Unimplemented called from %s", WhereIs(r->pc));
    return sp;
}

/* _MethodDispatch ($A9F8): Object Pascal / MacApp method calls (Photoshop 2.0). A method's record in
 * %_MethTables is "JSR dispatcher; count-1; cached ClassID, cached offset; (ClassID, A5 offset) pairs
 * from the most specific class down"; the dispatcher jumps here with the record+4 return address on top,
 * the caller's return and the object's handle below it. ClassID = first word of the object; the
 * superclass table (superclass IDs as words indexed by ClassID; TObject = 2 -> 0) is where the jump-table
 * entry that low memory $0BEC points into (its address long) goes. Goes on to A5 + offset. */
static ULONG MethodDispatch(Regs *r, ULONG sp)
{
    ULONG rec, obj, sup = RL(0x0BEC) ? RL(RL(0x0BEC)) : 0;
    UWORD cid, c0, n, i;
    int guard;
    rec = r->pc;                                /* through the stub: pc = the popped record+4 */
    obj = RL(sp + 4);
    if (!obj || !RL(obj)) Fatal("MethodDispatch: no object (handle $%08lX) for the method at %s", obj, WhereIs(rec - 4));
    c0 = cid = RW(RL(obj));
    if (cid && cid == RW(rec + 2)) { r->pc = r->a[5] + (WORD)RW(rec + 4); return sp; }
    n = RW(rec) + 1;
    for (guard = 0; cid && guard < 1000; guard++) {
        for (i = 0; i < n; i++)
            if (RW(rec + 6 + 4 * i) == cid) {
                WORD off = RW(rec + 8 + 4 * i);
                WW(rec + 2, c0); WW(rec + 4, off);
                r->pc = r->a[5] + off;
                return sp;
            }
        if (!sup || cid > 0x7FFE) break;
        cid = RW(sup + cid);
    }
    Fatal("MethodDispatch: class %d has no method for the record at %s", c0, WhereIs(rec - 4));
    return sp;
}

/* FlushCodeCache ($A0BD): programs look for it with GetTrapAddress and flush by hand (movec) without it */
static void FlushCodeCache(Regs *r, UWORD trap) { CacheClearU(); r->d[0] = 0; }
/* HWPriv: d0 selector. 0/1 = caches */
static void HWPriv(Regs *r, UWORD trap)
{
    switch ((WORD)r->d[0]) {
    case 1: case 3: case 9: case 10:
        CacheClearU();
        r->d[0] = 0;
        break;
    case 0:                                             /* SwapInstructionCache: a0 = on/off */
    case 2:                                             /* SwapDataCache */
        r->a[0] = 1;
        r->d[0] = 0;
        break;
    default:
        r->d[0] = (ULONG)paramErr;
    }
}

/* SwapMMUMode: d0.b = the mode wanted, returns the previous one. Always 32-bit here (SimCity 2000's
 * music VBL task switches to 32-bit and back around its work). The whole of d0, as the ROM gives it:
 * Prince of Persia 2's picture decoder loads a width into d0.w right after this call and counts it
 * down as a long; with the old upper half left in d0 one row ran on for megabytes, over the stack
 * and the jump table */
static void SwapMMUMode(Regs *r, UWORD trap)
{
    r->d[0] = 1;
}

/* ---- Segment Loader ---- */

/* LoadSeg(segID): the caller is a jump-table entry "move.w #seg,-(sp); _LoadSeg" at entry+2.
 * Load CODE seg, fill its jump-table entries with "jmp addr.l", then re-run the entry. */
static ULONG T_LoadSeg(Regs *r, ULONG sp)
{
    WORD seg = SW(sp);
    MacHandle h = ResGet(0x434F4445, seg, 0);          /* 'CODE' */
    ULONG code, first, count, i, jt;
    if (!h || !RL(h)) Fatal("LoadSeg(%d): no CODE %d", seg, seg);
    MMSetFlags(h, MPF_LOCK, MPF_PURGE);
    code = RL(h);
    first = RW(code);
    count = RW(code + 2);
    if (first == 0xFFFF) Fatal("LoadSeg(%d): far-model segment, not supported", seg);
    SegRegister(seg, code + 4, MMGetHandleSize(h) - 4);
    jt = MacA5 + RW(LM_CurJTOffset);
    for (i = 0; i < count; i++) {
        ULONG e = jt + first + i * 8;
        UWORD off = RW(e);
        if (RW(e + 2) == 0x4EF9) continue;              /* already loaded: the first word is the segment
                                                         * number now, not the offset (ClarisImpact loads
                                                         * segments 2 and 12 a second time) */
        WW(e, seg);
        WW(e + 2, 0x4EF9);
        WL(e + 4, code + 4 + off);
    }
    CacheClearU();
    Log("LoadSeg %d: %ld bytes at $%08lX, %ld jump-table entries from %ld\n", seg,
        MMGetHandleSize(h), code, count, first / 8);
    r->pc -= 6;                                         /* back to the entry, now a jmp */
    return sp + 2;
}

static ULONG T_UnloadSeg(Regs *r, ULONG sp)
{
    return sp + 4;                                      /* keep everything loaded */
}

/* LaunchApplication (A0 = launch parameter block). The first Macs' call (a name) never came back: the
 * new program took the caller's place. Beyond Dark Castle's icon is such a starter for "BDC Data A".
 * When that program is in the drawer, Execintosh ends here and starts again with it (main.c). Otherwise
 * no second program can be started beside the one
 * running, so it fails with memFullErr and the caller carries on without it. Microsoft Excel 5.0
 * starts "Microsoft OLE Extension" this way when the file is in its folder; with the trap missing the
 * call went through the program's own segment-loader patch into nowhere and the Amiga reset */
char LaunchWanted[64];      /* the program the last LaunchApplication asked for (main.c names it if the caller then quits) */
static ULONG T_LaunchApplication(Regs *r, ULONG sp)
{
    ULONG pb = r->a[0], nm = 0;
    int old;
    if (pb && !(pb & 1) && TypeOfMem((APTR)pb)) {
        if (RW(pb + 6) == 0x4C43) { ULONG fs = RL(pb + 16); if (fs && !(fs & 1) && TypeOfMem((APTR)fs)) nm = fs + 6; }   /* extended block: an FSSpec */
        else nm = RL(pb);                                                                           /* the old one: a name */
    }
    old = nm && RW(pb + 6) != 0x4C43;
    LaunchWanted[0] = 0;
    if (nm && TypeOfMem((APTR)nm) && TypeOfMem((APTR)(nm + 63))) {      /* (only a name that lies in real memory) */
        int n = RB(nm), i, c = 0;
        const UBYTE *s = (const UBYTE *)nm;
        if (n > 62) n = 62;
        for (i = n; i > 0 && s[i] != ':'; i--) ;                 /* the last part of a path */
        for (i++; i <= n; i++) LaunchWanted[c++] = s[i] >= 32 && s[i] < 127 ? s[i] : '?';
        LaunchWanted[c] = 0;
    }
    if (old && LaunchWanted[0]) {
        extern int ChainTo(const char *);
        if (ChainTo(LaunchWanted)) { Log("LaunchApplication \"%s\": it takes this program's place\n", LaunchWanted); LaunchWanted[0] = 0; MacExit(0); }
    }
    Log("LaunchApplication \"%s\": not possible here, memFullErr\n", LaunchWanted);
    r->d[0] = (ULONG)(LONG)-108;
    return sp;
}

static ULONG T_ExitToShell(Regs *r, ULONG sp)
{
    Log("ExitToShell from %s\n", WhereIs(r->pc));
    MacExit(0);
    return sp;
}

void SegInstallTraps(void)
{
    SetTB(0xA9F0, T_LoadSeg);
    SetTB(OSPATCHRET, T_OSPatchRet);
    SetTB(0xA9F1, T_UnloadSeg);
    SetTB(0xA9F4, T_ExitToShell);
    SetTB(0xA9F2, T_LaunchApplication);
    SetTB(0xA89F, Unimplemented);
    SetTB(0xA9F8, MethodDispatch);
    SetOS(0xA046, GetTrapAddress);
    SetOS(0xA047, SetTrapAddress);
    SetOS(0xA098, HWPriv);
    SetOS(0xA0BD, FlushCodeCache);
    SetOS(0xA05D, SwapMMUMode);
}

void TrapInit(void)
{
    int i;
    Stubs = AllocMem(1280 * 4 + 32, MEMF_PUBLIC);
    if (!Stubs) Fatal("no memory for stubs");
    for (i = 0; i < 256; i++) { Stubs[i * 2] = 0x4E4F; Stubs[i * 2 + 1] = 0xA000 | i; }
    for (i = 0; i < 1024; i++) { Stubs[(256 + i) * 2] = 0x4E4F; Stubs[(256 + i) * 2 + 1] = 0xA800 | i; }
    {
        /* the low-level cursor jump vectors ($800 jHideCursor, $804 jShowCursor, $808 jShieldCursor,
         * $81C jCrsrObscure) and the SwapMMUMode vector at $574: Dark Castle's blitters call them
         * directly to hide the cursor around screen writes (they were 0: a jump to address 0) */
        UWORD *x = &Stubs[2560];
        static const UWORD shield[] = { 0x205F, 0x508F, 0x2F08, 0x4E4F, 0xA852 };  /* pop the rect, HideCursor */
        static const UWORD mmu[] = { 0x7001, 0x4E75 };                              /* old mode: 32-bit */
        memcpy(x, shield, sizeof shield);
        memcpy(x + 6, mmu, sizeof mmu);
        WL(0x800, StubFor(0xA852));
        WL(0x804, StubFor(0xA853));
        WL(0x808, (ULONG)x);
        WL(0x81C, StubFor(0xA856));
        WL(0x574, (ULONG)(x + 6));
    }
    CacheClearU();
    {
        char v[8];
        char wv[16];
        if (GetVar("ExecintoshTrace", v, sizeof v, 0) >= 0) TraceStart();
        if (GetVar("ExecintoshWatch", wv, sizeof wv, 0) > 0) {
            int x = 0, y = 0;
            const char *p = wv;
            while (*p >= '0' && *p <= '9') x = x * 10 + *p++ - '0';
            if (*p == '/') p++;
            while (*p >= '0' && *p <= '9') y = y * 10 + *p++ - '0';
            if (x < SCRW && y < SCRH) { WatchX = x; WatchY = y; Log("WATCHPIX on (%d,%d)\n", x, y); }
        }
    }
    SegInstallTraps();
}
/* start the trap trace (TRACE at launch, or TRACEAT=seconds from TimeCheck) */
void TraceStart(void)
{
    char tp[300];
    if (TraceOn) return;
    strcpy(tp, AppDir); AddPart(tp, "Execintosh.trace", sizeof tp);
    TraceFH = Open(tp, MODE_NEWFILE);
    TraceOn = 1;
}

void TrapReport(void)
{
    int i;
    ULONG tot = 0, n = 0;
    for (i = 0; i < 1024; i++) if (TBCount[i]) { tot += TBCount[i]; n++; }
    for (i = 0; i < 256; i++) if (OSCount[i]) { tot += OSCount[i]; n++; }
    Log("%lu trap calls, %lu distinct traps\n", tot, n);
    n = 0;
    for (i = 0; i < 1024; i++)
        if (AutoSeen[i]) {
            if (!n++) Log("auto-stubbed (calls, max 255):");
            Log(" %s(%d)", TrapName(0xA800 | i), AutoSeen[i]);
        }
    if (n) Log("\n");
    {   /* the ten most-called traps */
        int k;
        ULONG done[10];
        Log("most called:");
        for (k = 0; k < 10; k++) {
            ULONG best = 0;
            int bi = -1, j;
            for (i = 0; i < 1280; i++) {
                ULONG c = i < 1024 ? TBCount[i] : OSCount[i - 1024];
                int used = 0;
                for (j = 0; j < k; j++) if (done[j] == (ULONG)i) used = 1;
                if (!used && c > best) { best = c; bi = i; }
            }
            if (bi < 0) break;
            done[k] = bi;
            Log(" %s %lu", TrapName(bi < 1024 ? 0xA800 | bi : 0xA000 | (bi - 1024)), best);
        }
        Log("\n");
    }
    DumpRing();
}

void TrapCleanup(void)
{
    if (TraceFH) { BPTR f = TraceFH; TraceFH = 0; Close(f); }
    if (Stubs) FreeMem(Stubs, 1280 * 4 + 32);     /* (the 32 were left behind at every run, right after the heap: no second 16 MB in one piece) */
    Stubs = 0;
}

/* ---- hang watchdog: a second process notices when the Mac code has made no trap call for 3 s
 * (a tight loop waiting for something only a trap boundary would deliver) and logs where it is:
 * the PC is found in the context exec saved on the stuck task's stack when it was switched out. */
#include <dos/dostags.h>
static struct Task *MainTask;
static volatile int WatchOn, WatchDone;
static void Watchdog(void)
{
    ULONG last = TrapCalls, same = 0;
    while (WatchOn) {
        Delay(50);
        if (TrapCalls != last) { last = TrapCalls; same = 0; continue; }
        if (++same == 3) {
            ULONG save[120], i;
            Disable();
            CopyMem((APTR)MainTask->tc_SPReg, save, sizeof save);
            Enable();
            Log("watchdog: no trap call for 3 s (%lu calls so far); saved context of the Mac task:\n", TrapCalls);
            for (i = 0; i < 120; i++) {
                const char *w = WhereIs(save[i]);
                if (w[0] == 'C') Log("  +%ld: $%08lX = %s\n", i * 4, save[i], w);
            }
            Log("  raw:");
            for (i = 0; i < 120; i++) { if (i >= 20 && !(i & 1) && save[i] == save[i - 2] && save[i + 1] == save[i - 1]) { i++; continue; } Log(" %08lX", save[i]); }   /* (the FPU frame's repeats left out; a PC outside the CODE segments is only seen here) */
            Log("\n");
        }
    }
    WatchDone = 1;
}
void WatchdogStart(void)
{
    MainTask = FindTask(0);
    WatchOn = 1;
    if (!CreateNewProcTags(NP_Entry, (ULONG)Watchdog, NP_Name, (ULONG)"Execintosh watchdog", NP_Priority, 5, NP_StackSize, 8192, TAG_DONE)) WatchOn = 0;
}
void WatchdogStop(void)
{
    if (!WatchOn) return;
    WatchOn = 0;
    while (!WatchDone) Delay(5);
}
