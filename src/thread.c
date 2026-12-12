/* thread.c - Execintosh: the Thread Manager (ThreadDispatch $ABF2), cooperative threads only.
 *
 * Mac code and Execintosh's trap handlers run on the Mac stack, so a thread is a stack: YieldToThread
 * and friends switch stacks in the middle of the trap handler (SwapCtx in entry.s). The thread
 * that yields stays inside its trap call; the one switched to resumes inside its own earlier trap
 * call (or, new, starts in ThreadStart) and returns to its Mac code. All of it in Execintosh's one
 * AmigaOS task. Preemptive threads are run as cooperative ones.
 *
 * Selector word in D0: high byte = parameter size in words, low byte = the function. Every
 * function returns an OSErr above its parameters. Warcraft II uses GetCurrentThread,
 * SetThreadSwitcher, NewThread and YieldToAnyThread (= YieldToThread(kNoThreadID)). */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

extern void SwapCtx(ULONG *savesp, ULONG newsp);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
extern WORD InTrap;

#define kNoThreadID          0
#define kCurrentThreadID     1
#define kApplicationThreadID 2
#define IDBASE               0x100       /* thread n (n >= 1) has ID IDBASE + n */
#define MAXT    512              /* Dark Forces starts one for each moving thing of a level: over 100 */
#define MINSTACK             (64 * 1024) /* Execintosh's C code and AmigaOS calls run on it too */

#define kReadyThreadState    0
#define kStoppedThreadState  1
#define kRunningThreadState  2

#define threadTooManyReqsErr (-617)
#define threadNotFoundErr    (-618)
#define threadProtocolErr    (-619)

enum { T_FREE, T_READY, T_STOPPED, T_RUNNING, T_DONE };

static struct {
    int state;
    ULONG sp;                   /* saved while not running */
    UBYTE *stack; ULONG size;   /* 0 for the application thread (its stack is Execintosh's Mac stack) */
    ULONG entry, param, resultp;
    ULONG swin, swinp, swout, swoutp;
    ULONG term, termp;
} T[MAXT];
static int HiT = 1;
static int Cur;                 /* running thread; 0 = the application thread */
static int Said[256];

static ULONG IdOf(int n) { return n ? IDBASE + n : kApplicationThreadID; }
static int Slot(ULONG id)
{
    if (id == kCurrentThreadID) return Cur;
    if (id == kApplicationThreadID) return 0;
    if (id > IDBASE && id < IDBASE + MAXT && T[id - IDBASE].state != T_FREE) return id - IDBASE;
    return -1;
}

static void CallSwitcher(ULONG proc, ULONG param, int n)
{
    ULONG a[2];
    if (!proc) return;
    a[0] = param; a[1] = IdOf(n);           /* Pascal order: lowest address = last parameter */
    Call68kStack(proc, (ULONG)a, 8);
}

/* free the stacks of threads that have ended (never the one we are running on) */
static void Reap(void)
{
    int i;
    for (i = 1; i < MAXT; i++)
        if (T[i].state == T_DONE && i != Cur) {
            if (T[i].stack) FreeVec(T[i].stack);
            memset(&T[i], 0, sizeof T[i]);
        }
}

/* switch from the running thread to thread n; returns when someone switches back */
/* the stack the running thread is on, for the VBlank's asynchronous poll (entry.s): it signals only
 * while a7 is inside it. Between here and SwapCtx a poll is skipped, never wrongly run. */
extern ULONG PollLo, PollHi, MacStackLo, MacStackHi;
static void PollStack(int n)
{
    if (T[n].stack) { PollLo = (ULONG)T[n].stack; PollHi = (ULONG)T[n].stack + T[n].size; }
    else { PollLo = MacStackLo; PollHi = MacStackHi; }
}
static void SwitchTo(int n)
{
    int from = Cur;
    if (n == from || n < 0) return;
    if (T[from].state == T_RUNNING) T[from].state = T_READY;
    CallSwitcher(T[from].swout, T[from].swoutp, from);
    Cur = n;
    T[n].state = T_RUNNING;
    CallSwitcher(T[n].swin, T[n].swinp, n);
    PollStack(n);
    SwapCtx(&T[from].sp, T[n].sp);
    Reap();
}

/* the next ready thread after the running one (round robin), or -1 */
static int NextReady(void)
{
    int i, n;
    for (i = 1; i <= HiT; i++) {            /* (HiT: one past the highest slot ever used) */
        n = (Cur + i) % HiT;
        if (T[n].state == T_READY) return n;
    }
    return -1;
}

/* a new thread starts here, on its own stack, inside the trap call that switched to it */
static void ThreadStart(void)
{
    int me = Cur;
    ULONG a[2], res;
    a[0] = T[me].param; a[1] = 0;           /* threadParam, then room for the result */
    InTrap--;                               /* Mac code from here (as after a trap returns) */
    res = Call68kStack(T[me].entry, (ULONG)a, 8);
    InTrap++;
    if (T[me].resultp) WL(T[me].resultp, res);
    if (T[me].term) CallSwitcher(T[me].term, T[me].termp, me);
    { static int said; if (said++ < 24) Log("thread $%lX ended, result $%08lX\n", IdOf(me), res); }
    T[me].state = T_DONE;
    {
        int n = NextReady();
        SwitchTo(n >= 0 ? n : 0);           /* never comes back */
    }
    Fatal("Thread Manager: an ended thread was resumed");
}

static int NewThr(ULONG entry, ULONG param, ULONG size, ULONG options, ULONG resultp, int *err)
{
    int n;
    ULONG top;
    for (n = 1; n < MAXT && T[n].state != T_FREE; n++) ;
    if (n == MAXT) { Reap(); for (n = 1; n < MAXT && T[n].state != T_FREE; n++) ; }
    if (n == MAXT) { *err = threadTooManyReqsErr; return -1; }
    if (size < MINSTACK) size = MINSTACK;
    if (n >= HiT) HiT = n + 1;
    memset(&T[n], 0, sizeof T[n]);
    T[n].stack = AllocVec(size, MEMF_ANY | MEMF_CLEAR);
    if (!T[n].stack) { *err = -108; return -1; }    /* memFullErr */
    T[n].size = size;
    T[n].entry = entry; T[n].param = param; T[n].resultp = resultp;
    /* what SwapCtx pops: 11 registers (d2-d7/a2-a6), then the return address */
    top = ((ULONG)T[n].stack + size - 16) & ~3UL;
    top -= 4; WL(top, (ULONG)ThreadStart);
    top -= 11 * 4;
    T[n].sp = top;
    T[n].state = (options & 1) ? T_STOPPED : T_READY;   /* kNewSuspend */
    *err = 0;
    return n;
}

static ULONG T_ThreadDispatch(Regs *r, ULONG sp)
{
    UWORD sel = r->d[0];
    int nb = (sel >> 8) * 2, n;
    WORD err = 0;
    switch (sel & 0xFF) {
    case 0x01: break;                                   /* CreateThreadPool: made on demand */
    case 0x02: WW(RL(sp), MAXT - 1); break;             /* GetFreeThreadCount */
    case 0x15: WW(RL(sp), MAXT - 1); break;             /* GetSpecificFreeThreadCount */
    case 0x03: {                                        /* NewThread */
        int e;
        n = NewThr(RL(sp + 20), RL(sp + 16), RL(sp + 12), RL(sp + 8), RL(sp + 4), &e);
        if (RL(sp)) WL(RL(sp), n >= 0 ? IdOf(n) : kNoThreadID);
        err = e;
        { static int said; if (said++ < 24 || err) if (said < 64)
        Log("NewThread style %ld entry $%08lX param $%08lX stack %ld options $%lX -> $%lX (err %d)\n", RL(sp + 24),
            RL(sp + 20), RL(sp + 16), RL(sp + 12), RL(sp + 8), n >= 0 ? IdOf(n) : 0, err); }
        break;
    }
    case 0x04: {                                        /* DisposeThread(thread, result, recycle) */
        n = Slot(RL(sp + 6));
        if (n <= 0) { err = threadNotFoundErr; break; }
        if (n == Cur) {                                 /* disposing of itself: end it */
            WW(sp + nb, 0);
            T[n].state = T_DONE;
            { int m = NextReady(); SwitchTo(m >= 0 ? m : 0); }
            Fatal("Thread Manager: a disposed thread was resumed");
        }
        T[n].state = T_DONE;
        Reap();
        break;
    }
    case 0x05: {                                        /* YieldToThread (0 = YieldToAnyThread) */
        ULONG id = RL(sp);
        n = id == kNoThreadID ? NextReady() : Slot(id);
        if (n >= 0 && T[n].state == T_READY) SwitchTo(n);
        else if (id != kNoThreadID && (n = NextReady()) >= 0) SwitchTo(n);
        break;
    }
    case 0x06: WL(RL(sp), IdOf(Cur)); break;            /* GetCurrentThread */
    case 0x07:                                          /* GetThreadState(thread, *state) */
        n = Slot(RL(sp + 4));
        if (n < 0) { err = threadNotFoundErr; break; }
        WW(RL(sp), n == Cur ? kRunningThreadState : T[n].state == T_READY ? kReadyThreadState : kStoppedThreadState);
        break;
    case 0x08: case 0x12: {                             /* Set(ThreadState[EndCritical])(thread, state, suggested) */
        int st = RW(sp + 4), s;
        n = Slot(RL(sp + 6));
        if (n < 0 || T[n].state == T_DONE) { err = threadNotFoundErr; break; }
        if (st == kStoppedThreadState) {
            if (n == Cur) {                             /* stop myself: run someone else */
                int m = (s = Slot(RL(sp))) > 0 && s != Cur && T[s].state == T_READY ? s : NextReady();
                T[n].state = T_STOPPED;
                if (m >= 0) SwitchTo(m);
                else T[n].state = T_RUNNING;            /* nobody else: keep going */
            } else T[n].state = T_STOPPED;
        } else if (n != Cur) {
            T[n].state = T_READY;
            if (st == kRunningThreadState) SwitchTo(n);
        }
        break;
    }
    case 0x09: break;                                   /* SetThreadScheduler: ignored */
    case 0x0A: {                                        /* SetThreadSwitcher(thread, proc, param, inOrOut) */
        n = Slot(RL(sp + 10));
        if (n < 0) { err = threadNotFoundErr; break; }
        if (RB(sp)) { T[n].swin = RL(sp + 6); T[n].swinp = RL(sp + 2); }
        else { T[n].swout = RL(sp + 6); T[n].swoutp = RL(sp + 2); }
        Log("SetThreadSwitcher $%lX %s $%08lX param $%08lX\n", IdOf(n), RB(sp) ? "in" : "out", RL(sp + 6), RL(sp + 2));
        break;
    }
    case 0x0B: case 0x0C: break;                        /* ThreadBegin/EndCritical: cooperative anyway */
    case 0x11:                                          /* SetThreadTerminator(thread, proc, param) */
        n = Slot(RL(sp + 8));
        if (n < 0) { err = threadNotFoundErr; break; }
        T[n].term = RL(sp + 4); T[n].termp = RL(sp);
        break;
    case 0x13: WL(RL(sp), MINSTACK); break;             /* GetDefaultThreadStackSize(style, *size) */
    case 0x14:                                          /* ThreadCurrentStackSpace(thread, *free) */
        n = Slot(RL(sp + 4));
        if (n < 0) { err = threadNotFoundErr; break; }
        WL(RL(sp), n == Cur && T[n].stack ? (ULONG)&n - (ULONG)T[n].stack : 32768);
        break;
    default:
        if (!Said[sel & 0xFF]++) Log("ThreadDispatch selector $%04X not done (noErr)\n", sel);
        break;
    }
    WW(sp + nb, err);
    return sp + nb;
}

void ThreadInstallTraps(void)
{
    memset(T, 0, sizeof T);
    T[0].state = T_RUNNING;                             /* the application thread */
    Cur = 0;
    SetTB(0xABF2, T_ThreadDispatch);
}

/* at exit, on Execintosh's own stack again (RunMac has returned): every thread stack, also the one the
 * program was on when it ended (Warcraft II quits from its thread: 64 KB stayed behind per run) */
void ThreadCleanup(void)
{
    int i;
    for (i = 1; i < MAXT; i++) if (T[i].stack) { FreeVec(T[i].stack); T[i].stack = 0; }
}
