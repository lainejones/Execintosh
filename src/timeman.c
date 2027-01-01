/* timeman.c - Execintosh: Time Manager. Tasks run in our task, at trap boundaries: a VBlank server sets
 * TimePoll, and the dispatcher then runs every task that is due. A task re-primed from inside its
 * own routine is timed from its previous due time (no drift), and missed periods are caught up (at
 * most 20 per poll), so a timer-driven game keeps its speed even with 50 Hz polling. */
#include <exec/exec.h>
#include <exec/interrupts.h>
#include <exec/execbase.h>
#include <hardware/intbits.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/timer.h>
#include <string.h>
#include "mac.h"

extern struct Device *TimerBase;
extern volatile UBYTE TimePoll;
extern UWORD VBFreq;
extern struct ExecBase *SysBase;
extern void VBlankCode(void);
extern ULONG Call68k(ULONG addr, ULONG a0, ULONG a1, ULONG d0);

#define MAXTM 16
static struct { ULONG task; unsigned long long due; int active; } TM[MAXTM];
static ULONG EFreq;
static struct Interrupt VBInt;
static int VBOn, InTask;
static unsigned long long CurDue;     /* due time of the task now running (0 = none) */

static unsigned long long Now(void)
{
    struct EClockVal e;
    ReadEClock(&e);
    return ((unsigned long long)e.ev_hi << 32) | e.ev_lo;
}

static int Find(ULONG t)
{
    int i;
    for (i = 0; i < MAXTM; i++) if (TM[i].task == t) return i;
    return -1;
}

static void T_InsTime(Regs *r, UWORD trap)
{
    ULONG t = r->a[0];
    int i = Find(t);
    if (i < 0) for (i = 0; i < MAXTM && TM[i].task; i++) ;
    if (i == MAXTM) { r->d[0] = (ULONG)-1; return; }
    TM[i].task = t; TM[i].active = 0;
    WW(t + 4, RW(t + 4) & 0x7FFF);
    if (trap & 0x0400) WL(t + 14, 0);                   /* InsXTime: tmWakeUp */
    r->d[0] = 0;
}
static void T_RmvTime(Regs *r, UWORD trap)
{
    ULONG t = r->a[0];
    int i = Find(t);
    if (i >= 0) {
        if (TM[i].active) {
            /* inside a Time Manager task the clock stands at the moment that task was due (as PrimeTime
             * counts there). Prince of Persia 2's sound scheduler times its own callback with a second
             * task (PrimeTime, call, RmvTime) and adds the microseconds it measured to the next delay as
             * milliseconds: a callback of 9 ms put the next music event 9 seconds away, and the title
             * sequence waited for its music cue forever. On a Mac that callback takes next to nothing. */
            unsigned long long n = InTask && CurDue ? CurDue : Now();
            LONG left = TM[i].due > n ? (LONG)((TM[i].due - n) * 1000000ULL / EFreq) : 0;
            WL(t + 10, (ULONG)-left);                   /* remaining time, in microseconds (negative) */
        } else WL(t + 10, 0);
        TM[i].task = 0; TM[i].active = 0;
    }
    WW(t + 4, RW(t + 4) & 0x7FFF);
    r->d[0] = 0;
}
static void T_PrimeTime(Regs *r, UWORD trap)
{
    ULONG t = r->a[0];
    LONG c = r->d[0];
    unsigned long long d = c >= 0 ? (unsigned long long)c * EFreq / 1000 : (unsigned long long)(-c) * EFreq / 1000000;
    int i = Find(t);
    if (i < 0) { r->d[0] = 0; return; }
    TM[i].due = (InTask && CurDue ? CurDue : Now()) + d;
    TM[i].active = 1;
    WW(t + 4, RW(t + 4) | 0x8000);
    r->d[0] = 0;
}

void DisplayRefresh(int force);

/* ---- Vertical Retrace Manager: VInstall/VRemove and the slot versions (Settlers II) ----
 * VBLTask: qLink 0, qType 4, vblAddr 6, vblCount 10, vblPhase 12. Every Mac tick (60 Hz, LM_Ticks) each
 * task's vblCount goes down by one; at zero the task runs (A0 = the task) and must set vblCount again
 * to run again. The slot number of SlotVInstall does not matter: there is one display. */
#define MAXVBL 16
static ULONG VBL[MAXVBL];
static ULONG VBLTicks;
static ULONG VBLLate;
static int VBLLateMost;
/* the tasks also form the Mac's VBL queue (VBLQueue: QHdr at $160, qHead $162, qTail $166), linked by
 * qLink: Lemmings walks it after VInstall to find its task ("Could not locate the vbl just installed in
 * the sys queue!") */
#define LM_VBLQueue 0x160
static void VBLLink(void)
{
    ULONG prev = 0;
    int i;
    WW(LM_VBLQueue, 0); WL(LM_VBLQueue + 2, 0); WL(LM_VBLQueue + 6, 0);
    for (i = 0; i < MAXVBL; i++) {
        if (!VBL[i]) continue;
        WL(VBL[i], 0);
        if (prev) WL(prev, VBL[i]); else WL(LM_VBLQueue + 2, VBL[i]);
        WL(LM_VBLQueue + 6, VBL[i]);
        prev = VBL[i];
    }
}
static void T_VInstall(Regs *r, UWORD trap)
{
    ULONG t = r->a[0];
    int i, fr = -1;
    for (i = 0; i < MAXVBL; i++) { if (VBL[i] == t) fr = i; else if (!VBL[i] && fr < 0) fr = i; }
    if (fr < 0) { r->d[0] = (ULONG)-2; return; }        /* qErr: queue full */
    VBL[fr] = t;
    VBLLink();
    if (!VBLTicks) VBLTicks = RL(LM_Ticks);
    {   /* Gauntlet (1989) assembles its VBL routine at run time, and its "nothing asked for" branch
         * lands two bytes into an instruction: what runs there is ori.b #$BC,(a0)+ on the routine's
         * own pointer block, then rts. A Mac of its day ignores the top byte of an address; here the
         * pointer to the VBL task was gone after two ticks and the routine never ran again (the game
         * waits on it for ever after the title). The branch goes to the rts it was meant for. */
        ULONG a = RL(t + 6);
        if (a && RW(a) == 0x207C && RW(a + 0x28) == 0x6746 && RL(a + 0x6E) == 0x22680018 &&
            RL(a + 0x72) == 0x22BC0000 && RW(a + 0x78) == 0x4E75) {
            WW(a + 0x28, 0x674E);
            CacheClearU();
            Log("VInstall: Gauntlet's VBL routine: branch at +$28 put right (it relied on 24-bit addresses)\n");
        }
    }
    { static int n; if (n++ < 8) Log("%s: task $%08lX, routine $%08lX, count %d\n", (trap & 0xFF) == 0x6F ? "SlotVInstall" : "VInstall", t, RL(t + 6), RW(t + 10)); }
    r->d[0] = 0;
}
static void T_VRemove(Regs *r, UWORD trap)
{
    ULONG t = r->a[0];
    int i;
    for (i = 0; i < MAXVBL; i++) if (VBL[i] == t) { VBL[i] = 0; VBLLink(); r->d[0] = 0; return; }
    r->d[0] = (ULONG)-1;                                /* qErr: not in the queue */
}
static void VBLRun(void)
{
    ULONG now = RL(LM_Ticks);
    int i, k, n = (int)(now - VBLTicks);
    UBYTE once[MAXVBL];
    if (n <= 0) return;
    {   /* far behind: no flood of catch-up runs - but a program that makes its sound a tick at a time
         * (the Mac sound buffer, the Sound Driver) loses every tick left out here as a hole in the
         * sound, so then more are made up */
        extern int SoundHWActive(void);
        int most = SoundHWActive() ? 16 : 4;
        if (n > most) { VBLLate++; if (n > VBLLateMost) VBLLateMost = n; n = most; }
    }
    VBLTicks = now;
    memset(once, 0, sizeof once);
    for (k = 0; k < n; k++) {
        extern void SoundHWTick(void), SoundDrvTick(void);
        SoundDrvTick();                                 /* the Sound Driver's own retrace work comes first */
        for (i = 0; i < MAXVBL; i++) {
            ULONG t = VBL[i];
            WORD c;
            if (!t || !RL(t + 6) || once[i]) continue;
            c = SW(t + 10);
            if (c <= 0) continue;                       /* inactive until the program sets the count */
            if (DepthOn && k >= 2 && c >= 2) continue;  /* (see below: a rest of 5 ticks is at least 3 polls) */
            WW(t + 10, --c);
            if (!c) {
                Call68k(RL(t + 6), t, 0, 0);
                /* it wants to rest some ticks: not again while ticks are made up, and the ticks that pass
                 * while one trap draws do not all count. On a Mac the program's own code runs in between,
                 * and counts on it: Beyond Dark Castle changes its two picture buffers here and has 5 ticks
                 * to show one and take its drawings back. Changed twice before that was done, the list of
                 * drawings grew over its end: a hang or a crash, now and then. (Only with DEPTH=: programs
                 * of the first Macs; others may keep music in such a task) */
                if (DepthOn && VBL[i] == t && SW(t + 10) >= 3) once[i] = 1;
            }
        }
        SoundHWTick();                                  /* what a VBL task put in the Mac sound buffer */
    }
}

void TimeRun(void)
{
    unsigned long long n;
    int i, k, ran = 1;
    if (InTask) return;
    TimePoll = 0;
    { extern void MacClock(void); MacClock(); }
    DisplayRefresh(0);
    { InTask = 1; VBLRun(); InTask = 0; }               /* VBL tasks (Mac code) */
    { extern void SoundPoll(void), NetPoll(void); InTask = 1; SoundPoll(); NetPoll(); InTask = 0; }   /* sound queues (callbacks are Mac code) */
    n = Now();
    for (k = 0; k < 20 && ran; k++) {
        ran = 0;
        for (i = 0; i < MAXTM; i++) {
            if (!TM[i].task || !TM[i].active || TM[i].due > n) continue;
            TM[i].active = 0;
            WW(TM[i].task + 4, RW(TM[i].task + 4) & 0x7FFF);
            if (!RL(TM[i].task + 6)) {
                static int once;
                if (!once++) Log("Time Manager: task $%08lX with tmAddr NIL ran out (nothing to call)\n", TM[i].task);
                ran = 1; continue;
            }   /* tmAddr NIL: a timing-only task (the program
                                                                  * watches its active bit or RmvTime's remainder);
                                                                  * calling it jumped to 0 - the rare crash at $6 */
            InTask = 1;
            CurDue = TM[i].due;
            Call68k(RL(TM[i].task + 6), RL(TM[i].task + 6), TM[i].task, 0);
            CurDue = 0;
            InTask = 0;
            ran = 1;
        }
    }
    if (k == 20) {                                      /* too far behind: forget the backlog */
        for (i = 0; i < MAXTM; i++) if (TM[i].active && TM[i].due < n) TM[i].due = n;
    }
}

/* asynchronous poll (entry.s): the VBlank signals our task when the Mac code has made no trap call
 * for two frames; exec runs this as the task's exception, between two Mac instructions */
extern void ExceptEntry(void);
extern volatile ULONG ExceptMask;
extern struct Task *volatile MainTask;
static BYTE ExceptSig = -1;
ULONG ExceptPolls;
int PollAllowed(void);
extern volatile UBYTE CardBusy;         /* card/card.c: the PowerPC runs a context meanwhile */
void ExceptPoll(void)
{
    if (!TimePoll || InTask || CardBusy || !PollAllowed()) return;
    ExceptPolls++;
    TimeRun();
}

/* may Mac tasks run now? Not while the Mac code has "interrupts off" (an emulated ori #$700,sr) - but a
 * level held for 2 s was never lowered: then it is ignored */
int PollAllowed(void)
{
    extern volatile UWORD PrivIPL;
    extern ULONG PrivN, PrivLog[16][2];
    static ULONG since;
    if (!PrivIPL) { since = 0; return 1; }
    if (!since) since = RL(LM_Ticks) | 1;
    if (RL(LM_Ticks) - since < 120) return 0;
    {
        {
            static int said;
            if (said++ < 3) {
                int i;
                Log("interrupt level %d set by Mac code for 2 s: ignored from now; last SR instructions (%lu in all):\n", PrivIPL, PrivN);
                for (i = 0; i < 16 && i < (int)PrivN; i++) {
                    ULONG k = (PrivN - 1 - i) & 15;
                    Log("  %s op %04lX -> SR %04lX\n", WhereIs(PrivLog[k][0]), PrivLog[k][1] >> 16, PrivLog[k][1] & 0xFFFF);
                }
            }
        }
        PrivIPL = 0;
    }
    since = 0;
    return 1;
}

/* Microseconds ($A193): microseconds since start, 64 bits: high half in A0, low half in D0 */
static void T_Microseconds(Regs *r, UWORD t)
{
    struct EClockVal e;
    unsigned long long us;
    ReadEClock(&e);
    us = ((unsigned long long)e.ev_hi << 32 | e.ev_lo) * 1000000ULL / EFreq;
    r->a[0] = (ULONG)(us >> 32);
    r->d[0] = (ULONG)us;
}

void TimeInstallTraps(void)
{
    struct EClockVal e;
    EFreq = ReadEClock(&e);
    ExceptSig = AllocSignal(-1);
    if (ExceptSig >= 0) {
        struct Task *me = FindTask(0);
        me->tc_ExceptCode = (APTR)ExceptEntry;
        me->tc_ExceptData = 0;
        MainTask = me;
        SetExcept(1UL << ExceptSig, 1UL << ExceptSig);
        ExceptMask = 1UL << ExceptSig;
    }
    SetOS(0xA058, T_InsTime);
    SetOS(0xA059, T_RmvTime);
    SetOS(0xA05A, T_PrimeTime);
    SetOS(0xA093, T_Microseconds);       /* called as $A193: bit 8 = A0 is a result */
    SetOS(0xA033, T_VInstall);
    SetOS(0xA034, T_VRemove);
    SetOS(0xA06F, T_VInstall);           /* SlotVInstall (d0 = slot) */
    SetOS(0xA070, T_VRemove);            /* SlotVRemove */
    VBFreq = SysBase->VBlankFrequency ? SysBase->VBlankFrequency : 50;
    VBInt.is_Node.ln_Type = NT_INTERRUPT;
    VBInt.is_Node.ln_Pri = -60;
    VBInt.is_Node.ln_Name = "Execintosh";
    VBInt.is_Code = (void (*)())VBlankCode;
    AddIntServer(INTB_VERTB, &VBInt);
    VBOn = 1;
}

void TimeCleanup(void)
{
    if (VBOn) RemIntServer(INTB_VERTB, &VBInt);
    VBOn = 0;
    if (ExceptSig >= 0) {
        ExceptMask = 0;
        SetExcept(0, 1UL << ExceptSig);
        FindTask(0)->tc_ExceptCode = 0;
        FreeSignal(ExceptSig);
        ExceptSig = -1;
        if (ExceptPolls) Log("asynchronous polls (Mac code without trap calls): %lu\n", ExceptPolls);
        if (VBLLate) Log("VBL tasks: %lu times too far behind to make up every tick (most: %d ticks)\n", VBLLate, VBLLateMost);
        { extern ULONG PollSkips, PollSkipSP, PollSkipsW, PollAmiga, PollLo, PollHi; if (PollSkips || PollSkipsW || PollAmiga) Log("asynchronous polls: %lu on Execintosh's process stack; skipped %lu with a7 outside every stack (last a7 $%08lX, Mac stack $%08lX-$%08lX), %lu while Execintosh waited\n", PollAmiga, PollSkips, PollSkipSP, PollLo, PollHi, PollSkipsW); }
    }
}
