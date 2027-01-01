/* speech.c - Execintosh: MacinTalk, the Mac's first speech synthesizer (the file MacinTalk, 1984-87).
 *
 * A program opens that file and then the driver in it, 'DRVR' ".SPEECH", and writes phonemes to it. It is the one
 * Mac driver that runs here: Open, Prime, Control and Close are called as the Device Manager would.
 *
 * The driver computes its samples into the sound buffer of a Mac Plus just behind the place the hardware plays:
 * after each tick it fills samples 120 to 369, then 0 to 119 of the next round, and waits for the next tick. That
 * wait is taken out of its code here and calls SpeechFrame instead, which puts the round in a longer buffer of its
 * own. So the driver works as fast as it can, and the whole phrase is played at once when it is done (or when the
 * buffer is full): no gaps, whatever the processor. PBWrite comes back when it has been said, as on the Mac. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

#define SPUNIT 31                               /* the driver's resource number: unit 31, refnum -32 */
#define SPREF (~SPUNIT)
#define ROUND 370                               /* samples in the Mac's sound buffer: one tick */
#define EARLY 120                               /* of which the first ones are computed a round ahead */
#define SPLEN (ROUND * 60 * 10)                 /* about 10 s */

extern ULONG Call68k(ULONG addr, ULONG a0, ULONG a1, ULONG d0);
extern void SoundSpeech(UBYTE *data, ULONG len);
extern void SpeechHook(void);                   /* entry.s: keeps the registers, calls SpeechFrame */
extern MacHandle ResGetNamed(ResType type, UBYTE *name);
int SpeechOn;                                   /* the driver is at work: SoundBase is ours, not the program's */
static UBYTE *Say1;                             /* the phrase so far, offset binary */
static ULONG SayN;
static UBYTE Beam[0x400];                       /* what the driver takes for the sound hardware */
static ULONG Drvr, DrvrH;                       /* the driver's code, our copy and its handle; 0 = not open */

static int Mine(ULONG h) { return h && RL(0x11C) && RL(RL(0x11C) + 4 * SPUNIT) == h; }
static ULONG Dce(void) { ULONG h = Drvr ? RL(RL(0x11C) + 4 * SPUNIT) : 0; return h ? RL(h) : 0; }

static void Shut(void) { if (DrvrH) MMDisposeHandle(DrvrH); Drvr = DrvrH = 0; }
static void Flush(void)
{
    ULONG n = SayN;
    while (n && Say1[n - 1] == 0x80) n--;       /* (the silence behind it) */
    if (n) SoundSpeech(Say1, n);
    SayN = 0;
}
static void Take(int from, int to)
{
    int i;
    for (i = from; i < to; i++) { Say1[SayN++] = Beam[2 * i]; Beam[2 * i] = 0x80; }
}
void SpeechFrame(void)
{
    if (SayN + 2 * ROUND > SPLEN) Flush();
    Take(EARLY, ROUND); Take(0, EARLY);
}

/* the driver's waits for the next tick (cmp.b Ticks+3.w,d7; beq back; move.b Ticks+3.w,70(a5)) become calls */
static int Patch(ULONG p, ULONG n)
{
    static const UWORD wait[6] = { 0xBE38, 0x016D, 0x67FA, 0x1B78, 0x016D, 0x0046 };
    ULONG i; int k = 0;
    for (i = 0; i + 12 <= n; i += 2)
        if (!memcmp((void *)(p + i), wait, 12)) {
            WW(p + i, 0x4EB9); WL(p + i + 2, (ULONG)SpeechHook);
            WW(p + i + 6, 0x4E71); WW(p + i + 8, 0x4E71); WW(p + i + 10, 0x4E71);
            k++;
        } else if (RW(p + i) == 0x3038 && RW(p + i + 2) == 0x0D00 && RL(p + i + 4) == 0x51C8FFFE)
            { WL(p + i, 0x4E714E71); WL(p + i + 4, 0x4E714E71); }       /* move.w TimeDBRA.w,d0; dbra d0: 1 ms, for the beam */
    CacheClearU();
    return k;
}

/* PBOpen of ".SPEECH": 1 = it was that, and *err is the answer */
int SpeechOpen(ULONG pb, WORD *err)
{
    UBYTE *n = (UBYTE *)RL(pb + 18);
    ULONG h, c, d, dce, len; int k;
    if (n[0] != 7 || strnicmp((char *)n + 1, ".SPEECH", 7)) return 0;
    if (Drvr && Dce()) { WW(pb + 24, SPREF); *err = noErr; return 1; }
    if (!(h = ResGetNamed(0x44525652, n)) || !RL(h) || !RL(0x11C)) return 0;       /* 'DRVR' */
    if (!Say1 && !(Say1 = AllocVec(SPLEN, MEMF_PUBLIC))) { *err = memFullErr; return 1; }
    /* a copy of the driver, kept once made: programs mark the resource as changed, and it is saved to the file then */
    len = MMGetHandleSize(h);
    if (!(c = MMNewHandle(len, 0))) { *err = memFullErr; return 1; }
    MMSetFlags(c, 0x80, 0);                     /* (locked) */
    d = RL(c);
    memcpy((void *)d, (void *)RL(h), len);
    if (!(dce = MMNewHandle(52, 1))) { MMDisposeHandle(c); *err = memFullErr; return 1; }
    MMSetFlags(dce, 0x80, 0);
    k = Patch(d, len);
    WL(RL(dce), c); WW(RL(dce) + 4, RW(d) | 0x0060);            /* dCtlDriver, dCtlFlags: open, in RAM (a handle) */
    WW(RL(dce) + 24, SPREF);
    WL(RL(0x11C) + 4 * SPUNIT, dce);
    WW(pb + 24, SPREF);
    Drvr = d; DrvrH = c;
    *err = Call68k(d + RW(d + 8), pb, RL(dce), 0);
    Log("speech: MacinTalk's driver opened (%d waits for the sound hardware found), error %d\n", k, *err);
    if (*err && Mine(dce)) { WL(RL(0x11C) + 4 * SPUNIT, 0); Shut(); }
    return 1;
}
/* what: 0 write, 1 control, 2 status, 3 close. 1 = the call was for the driver */
int SpeechCall(ULONG pb, int what, WORD *err)
{
    ULONG dce, sb; UBYTE copy[52]; static const UBYTE at[4] = { 10, 12, 14, 16 };
    if (SW(pb + 24) != SPREF || !(dce = Dce())) return 0;
    if (what == 3) { memcpy(copy, (void *)dce, 52); dce = (ULONG)copy; }     /* (it gives its DCE back first and reads it after that) */
    if (!what) {
        int i;
        sb = RL(0x266);
        for (i = 0; i < ROUND; i++) Beam[2 * i] = 0x80;
        SayN = 0; SpeechOn = 1;
        WL(0x266, (ULONG)Beam);
    }
    *err = Call68k(Drvr + RW(Drvr + at[what]), pb, dce, 0);
    if (!what) {
        static int n;
        WL(0x266, sb);
        Take(EARLY, ROUND);                                     /* what it computed after its last wait */
        if (n++ < 8) Log(   /* (ioBuffer is a handle here) */
            "speech: \"%.*s\", %ld samples, error %d\n", (int)(RL(pb + 36) > 100 ? 100 : RL(pb + 36)), (char *)RL(RL(pb + 32)), SayN, *err);
        Flush();
        SpeechOn = 0;
    }
    if (what == 3) { Shut(); Log("speech: driver closed, error %d\n", *err); }
    return 1;
}
void SpeechCleanup(void) { if (Say1) FreeVec(Say1); Say1 = 0; }
