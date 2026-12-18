/* fmsyn.c - Execintosh: music. A software FM synthesizer with two-operator voices as in the OPL2 chip of
 * the Sound Blaster, and a player for QuickTime's music events (the 'musi' media of a movie: DOOM's songs).
 *
 * Instruments come from a GENMIDI table, as DOOM.WAD has one (the definitions id Software's PC version
 * used), else from the small set at the end of this file.
 *
 * An operator is a sine (or a part of one) in logarithm form: its attenuation is the waveform's plus the
 * envelope's, and one table turns the sum into a sample. So a sample of a voice costs four table reads and
 * a few additions, no multiplication - a 68030 can do nine voices at 11 kHz beside a game. Envelopes,
 * tremolo, vibrato and notes are worked out once a block (32 samples). */
#include "fmsyn.h"
#include <string.h>
#include <stdlib.h>
#ifndef FMSYN_HOST
#include <proto/exec.h>
#include <exec/memory.h>
#endif

#define MAXV 18
#define MAXPART 32
#define EMAX 511                /* envelope: 0 = loudest, 511 = silent, steps of 0.1875 dB */
#define EXPN 16384              /* the exponent table: (attenuation in 1/256 octave) * 2 + sign */

enum { E_OFF, E_ATT, E_DEC, E_SUS, E_REL };
typedef struct {
    ULONG ph, inc, inc0;        /* phase (the top 10 bits index the waveform), step, step without vibrato */
    const UWORD *wave;
    LONG env;                   /* attenuation << 16 */
    ULONG att;                  /* attack: the attenuation is multiplied by this / 65536 a block; 0 = at once */
    LONG dec, rel;              /* added a block */
    LONG sl;                    /* sustain level << 16 */
    int st, hold, trem, vib;
    int tl;                     /* total level and key scaling, in envelope steps */
    int out;                    /* this block's attenuation, as an offset in the exponent table */
} Op;
typedef struct {
    Op m, c;                    /* modulator, carrier */
    int on, part, note, second; /* on: the key is down */
    int fb, add;                /* feedback shift (0: none), additive */
    int f1, f2;                 /* the modulator's last two samples */
    ULONG offAt, age;
    int vel, drum;
    const UBYTE *ins; int vi;   /* instrument and which of its two voices */
} Voice;
typedef struct { int prog, drum, vol, expr, pan; LONG bend; } Part;   /* bend in 1/256 semitones */

static Voice V[MAXV];
static Part P[MAXPART];
static int NV, Rate, Blk;
static UWORD *Wave;             /* 4 waveforms of 1024: (log attenuation * 2 + sign) */
static WORD *Exp;
static const UBYTE *Bank;
static ULONG Now, Age;          /* time in blocks */
static int Master = 256;        /* 256 to 512 */
static ULONG Trem, Vib;         /* their phases */
static LONG Dc;

static const ULONG *Head, *Ev;
static LONG NHead, NEv, Pos;
static ULONG Units;
static ULONG Next;              /* when the next event is due, in blocks << 8 */
static ULONG StepI;             /* blocks << 8 per time unit, << 8 */

static const UBYTE Builtin[39][36];
static void PitchTables(void);

/* ---- tables, in integers: log2 and 2^x by small steps ---- */
static LONG Log2_16(ULONG x)            /* log2(x) * 65536, x > 0 */
{
    LONG r = 0, i;
    while (x >= 0x20000) { x >>= 1; r += 65536; }
    while (x < 0x10000) { x <<= 1; r -= 65536; }
    for (i = 32768; i; i >>= 1) {       /* squaring: one bit of the logarithm at a time */
        x = (ULONG)(((unsigned long long)x * x) >> 16);
        if (x >= 0x20000) { x >>= 1; r += i; }
    }
    return r;                           /* of x / 65536 */
}
static ULONG Pow2_16(LONG e)            /* 2^(e / 65536) * 65536, -16 <= e/65536 < 15 */
{
    static const ULONG root[16] = { 92682, 77936, 71468, 68438, 66971, 66250, 65892, 65714, 65625, 65580, 65558, 65547, 65542, 65539, 65537, 65537 };
    LONG n = e >> 16, f = e & 0xFFFF, i;
    ULONG x = 65536;
    for (i = 0; i < 16; i++) if (f & (0x8000 >> i)) x = (ULONG)(((unsigned long long)x * root[i]) >> 16);
    return n >= 0 ? x << n : x >> -n;
}
static LONG Sin16(int i)                /* sin((i + 0.5) * pi / 512) * 65536, i 0 to 255, by its series */
{
    long long x = ((long long)(2 * i + 1) * 205887) / 1024;     /* pi * 65536 = 205887 */
    long long x2 = (x * x) >> 16, t = x, s = x;
    t = -((t * x2) >> 16) / 6; s += t;
    t = -((t * x2) >> 16) / 20; s += t;
    t = -((t * x2) >> 16) / 42; s += t;
    t = -((t * x2) >> 16) / 72; s += t;
    return (LONG)(s > 65535 ? 65535 : s < 1 ? 1 : s);
}

#ifdef FMSYN_HOST
static void *Get(ULONG n) { return calloc(1, n); }
static void Put(void *p, ULONG n) { free(p); }
#else
static void *Get(ULONG n) { return AllocMem(n, MEMF_ANY | MEMF_CLEAR); }
static void Put(void *p, ULONG n) { FreeMem(p, n); }
#endif

int FmInit(int rate, int voices)
{
    int i;
    Rate = rate; NV = voices > MAXV ? MAXV : voices < 1 ? 1 : voices;
    Blk = 32;
    if (!Wave) {
        if (!(Wave = Get(4 * 1024 * 2))) return 0;
        if (!(Exp = Get(EXPN * 2))) { FmFree(); return 0; }
        for (i = 0; i < 1024; i++) {
            int q = i & 511, a = q < 256 ? q : 511 - q;
            int l = (int)(-Log2_16(Sin16(a)) >> 8);     /* attenuation of the sine, 1/256 octave */
            UWORD s = l * 2, off = 4096 * 2;            /* off: silent */
            Wave[i] = s | (i >= 512);
            Wave[1024 + i] = i < 512 ? s : off;
            Wave[2048 + i] = s;
            Wave[3072 + i] = (i & 256) ? off : s;
        }
        for (i = 0; i < EXPN / 2; i++) {
            LONG v = i >= 13 * 256 ? 0 : (LONG)((4084UL * Pow2_16(-(LONG)i * 256)) >> 16);
            Exp[i * 2] = v; Exp[i * 2 + 1] = -v;
        }
    }
    PitchTables();
    FmBank(0);
    memset(V, 0, sizeof V);
    return 1;
}
void FmFree(void)
{
    if (Wave) Put(Wave, 4 * 1024 * 2);
    if (Exp) Put(Exp, EXPN * 2);
    Wave = 0; Exp = 0;
}
void FmBank(const UBYTE *g) { Bank = g ? g + 8 : 0; }
void FmVolume(int v) { Master = v < 0 ? 0 : v > 512 ? 512 : v; }

/* ---- notes ---- */

/* a pitch is in 1/256 semitones (MIDI 69 = A). The song tables of the PC version play an octave up, and most
 * instruments halve it again with their multiplier. From tables for the semitones of one octave, with a
 * straight line between two of them (under a cent off): pitch bends come by the thousand in some songs */
static ULONG StepT[13];         /* 2^32 * Hz / Rate for the keys 108 to 120, >> 2 */
static UWORD FnumT[13];         /* the chip's frequency numbers for keys 108 to 120 in octave 8, as if it had one */
static void PitchTables(void)
{
    int i;
    for (i = 0; i < 13; i++) {
        ULONG h = Pow2_16((108 - 69 + i) * 65536 / 12);                         /* / 440 Hz, << 16 */
        StepT[i] = (ULONG)((((unsigned long long)880 * h) << 14) / Rate);
        FnumT[i] = (UWORD)((((unsigned long long)880 * h) << 12) / 49716 >> 16);
    }
}
static void Split(LONG pitch, int *oct, int *semi, int *frac)      /* pitch = key 108 + semi - 12 * oct */
{
    int n, o = 0;
    if (pitch < 0) pitch = 0;
    if (pitch > 119 * 256) pitch = 119 * 256;
    n = pitch >> 8; *frac = pitch & 255;
    while (n < 108) { n += 12; o++; }
    *semi = n - 108; *oct = o;
}
static void Freq(LONG pitch, int *fnum, int *block)
{
    int o, s, f, b = 8;         /* Hz = fnum * 49716 / 2^(20 - block) */
    ULONG x;
    Split(pitch, &o, &s, &f);
    x = FnumT[s] + (((FnumT[s + 1] - FnumT[s]) * f) >> 8);
    b -= o;
    while (x >= 1024) { x >>= 1; b++; }
    while (b < 0) { x >>= 1; b++; }
    if (b > 7) { x = 1023; b = 7; }
    *fnum = x; *block = b;
}
static ULONG Step(LONG pitch, int mult)
{
    int o, s, f;
    ULONG x;
    Split(pitch, &o, &s, &f);
    x = StepT[s] + (((StepT[s + 1] - StepT[s]) >> 8) * f);      /* a quarter of the step */
    x = o >= 2 ? x >> (o - 2) : x << (2 - o);
    return mult ? x * mult : x >> 1;
}

/* blocks for a rate: decay and release take 39280 ms for the whole range at rate 4, half for each 4 more */
static LONG Slope(int r4, int kc)
{
    int r;
    unsigned long long d;
    if (!r4) return 0;
    r = r4 * 4 + kc;
    if (r > 60) r = 60;
    /* 511 << 16 steps in 39280.64 ms / (2^(r/4 - 1) * (4 + r%4) / 4) */
    d = (unsigned long long)(511UL << 16) * ((1UL << (r / 4 - 1)) * (4 + (r & 3))) * 1000 * Blk / Rate;
    return (LONG)(d / (39281UL * 4));
}
static ULONG Attack(int r4, int kc)
{
    int r;
    ULONG t, e;
    if (!r4) return 65536;              /* never */
    r = r4 * 4 + kc;
    if (r >= 60) return 0;
    t = 2826240UL / ((1UL << (r / 4 - 1)) * (4 + (r & 3)) / 4);  /* microseconds to full loudness */
    if (!t) return 0;
    /* the attenuation shrinks by the same part all the time: from 511 to under 1 in that time, 9 halvings */
    e = (ULONG)((unsigned long long)9 * 65536 * ((ULONG)Blk * 1000000UL / Rate) / t);
    if (e > 12 * 65536UL) return 0;
    return Pow2_16(-(LONG)e);
}
static void SetOp(Op *o, const UBYTE *r, int fnum, int block)
{
    static const UBYTE ksl[16] = { 0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64 };
    static const UBYTE ksh[4] = { 8, 1, 2, 0 };
    int kc = (block << 1) | (fnum >> 9 & 1), k;
    if (!(r[0] & 0x10)) kc >>= 2;
    k = (ksl[fnum >> 6] << 2) - ((8 - block) << 5);
    if (k < 0) k = 0;
    /* (the register holds 1.5 dB an octave as 2 and 3 dB as 1) */
    o->tl = ((r[5] & 63) << 2) + (k >> ksh[r[4] >> 6]);
    o->wave = Wave + (r[3] & 3) * 1024;
    o->att = Attack(r[1] >> 4, kc);
    o->dec = Slope(r[1] & 15, kc);
    o->rel = Slope(r[2] & 15, kc);
    o->sl = (LONG)((r[2] >> 4) == 15 ? 31 * 16 : (r[2] >> 4) * 16) << 16;
    o->hold = r[0] & 0x20; o->trem = r[0] & 0x80; o->vib = r[0] & 0x40;
}
/* the instrument's pitch for a key */
static LONG Pitch(const Voice *v)
{
    const UBYTE *e = v->ins, *q = e + 4 + 16 * v->vi;
    LONG n = v->note, f;
    if (e[0] & 1) n = e[3];
    else {
        if (v->drum) n = 60;
        n += (WORD)(q[14] | q[15] << 8);
    }
    while (n < 0) n += 12;
    while (n > 95) n -= 12;
    f = n * 256 + (v->drum ? 0 : P[v->part].bend);
    if (v->vi) f += ((e[2] / 2) - 64) * 8;      /* the second voice is a little out of tune (1/32 semitones) */
    return f;
}
static void SetFreq(Voice *v)
{
    LONG p = Pitch(v);
    const UBYTE *q = v->ins + 4 + 16 * v->vi;
    static const UBYTE mul[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15 };
    v->m.inc0 = v->m.inc = Step(p, mul[q[0] & 15]);
    v->c.inc0 = v->c.inc = Step(p, mul[q[7] & 15]);
}
/* the part's and the key's loudness as attenuation (envelope steps): 40 dB * log10(127 / v) for each */
static int LevelOf(int v)
{
    static UWORD t[128];
    if (!t[1]) {
        int i;
        for (i = 1; i < 128; i++) t[i] = (UWORD)(((long long)(Log2_16(127UL << 9) - Log2_16((ULONG)i << 9)) * 64) >> 16);   /* 12 dB a halving = 64 */
        t[0] = EMAX;
    }
    return t[v < 0 ? 0 : v > 127 ? 127 : v];
}
static void SetLevel(Voice *v)
{
    /* (the PC version's curve is gentler than 40 log: 3/4 of it for the part's volume, half for the key's) */
    Part *p = &P[v->part];
    int a = LevelOf(p->vol) * 3 / 4 + LevelOf(p->expr) * 3 / 4 + LevelOf(v->vel) / 2;
    const UBYTE *q = v->ins + 4 + 16 * v->vi;
    int base;
    Op o;
    int fn, bl;
    Freq(Pitch(v), &fn, &bl);
    SetOp(&o, q + 7, fn, bl);
    base = o.tl + a;
    v->c.tl = base > EMAX ? EMAX : base;
    if (v->add) {                                       /* both are heard */
        SetOp(&o, q, fn, bl);
        base = o.tl + a;
        v->m.tl = base > EMAX ? EMAX : base;
    }
}
static void Start(int i, int part, int note, int vel, ULONG dur, const UBYTE *ins, int vi, int drum)
{
    Voice *v = &V[i];
    const UBYTE *q = ins + 4 + 16 * vi;
    int fn, bl, fb = q[6] >> 1 & 7;
    v->part = part; v->note = note; v->vel = vel; v->ins = ins; v->vi = vi; v->second = vi; v->drum = drum;
    Freq(Pitch(v), &fn, &bl);
    SetOp(&v->m, q, fn, bl);
    SetOp(&v->c, q + 7, fn, bl);
    v->add = q[6] & 1;
    v->fb = fb ? 9 - fb : 0;
    v->f1 = v->f2 = 0;
    v->m.ph = v->c.ph = 0;
    v->m.env = v->c.env = (LONG)EMAX << 16;
    v->m.st = v->c.st = E_ATT;
    SetFreq(v);
    SetLevel(v);
    v->on = 1;
    v->offAt = dur ? Now + dur : 0xFFFFFFFFUL;
    v->age = ++Age;
}
static void KeyOff(Voice *v)
{
    v->on = 0;
    if (v->m.st) v->m.st = E_REL;
    if (v->c.st) v->c.st = E_REL;
}
/* a voice: a silent one, else (steal) the faintest of those let go, else a second voice, else the oldest */
static int Pick(int steal)
{
    int i, b = -1, r = -1, s = -1;
    for (i = 0; i < NV; i++) {
        Voice *v = &V[i];
        if (v->c.st == E_OFF) return i;
        if (!v->on && (r < 0 || v->c.env + ((LONG)v->c.tl << 16) > V[r].c.env + ((LONG)V[r].c.tl << 16))) r = i;
        if (v->second && (s < 0 || v->age < V[s].age)) s = i;
        if (b < 0 || v->age < V[b].age) b = i;
    }
    if (r >= 0) return r;
    if (!steal) return -1;
    return s >= 0 ? s : b;
}
static const UBYTE *Instr(int k)        /* 0 to 127: GM programs, 128 to 174: drums (keys 35 to 81) */
{
    static const UBYTE fam[128] = {     /* the built-in instrument for each GM program */
        0,0,0,0,1,1,2,2, 3,3,3,4,4,4,3,2, 5,5,5,5,5,6,6,6, 7,7,8,8,8,9,9,8,
        10,10,10,10,10,10,11,11, 12,12,12,12,13,7,2,10, 13,13,13,13,14,14,14,15, 16,16,16,16,17,16,16,16,
        18,18,18,18,19,19,19,19, 20,20,20,20,20,20,20,20, 21,22,20,22,21,14,22,22, 23,13,22,14,13,23,23,23,
        23,13,3,23,13,23,14,23, 2,2,2,7,4,6,12,19, 4,4,4,24,24,24,24,25, 25,25,25,23,25,25,25,24 };
    static const UBYTE dr[47] = {       /* and for each drum, from key 35 */
        26,26,27,28,29,28,30,31,30,31,30,32,30,30,33,30, 34,33,34,35,33,36,33,36,34,37,37,37,37,37,37,37,37,36,36,31,31,
        38,38,38,38,35,35,38,38,35,35 };
    if (Bank) return Bank + 36 * k;
    return Builtin[k < 128 ? fam[k] : dr[k - 128]];
}
static void NoteOn(int part, int note, int vel, ULONG dur)
{
    Part *p = &P[part & (MAXPART - 1)];
    const UBYTE *ins;
    int i;
    part &= MAXPART - 1;
    if (!vel) return;
    if (p->drum) {
        if (note < 35 || note > 81) return;
        ins = Instr(128 + note - 35);
    } else ins = Instr(p->prog & 127);
    if ((i = Pick(1)) >= 0) Start(i, part, note, vel, dur, ins, 0, p->drum);
    if ((ins[0] & 4) && (i = Pick(0)) >= 0) Start(i, part, note, vel, dur, ins, 1, p->drum);
}
static void Ctrl(int part, int c, int val)      /* val: 8.8, signed */
{
    Part *p = &P[part & (MAXPART - 1)];
    int i, v = val >> 8;
    part &= MAXPART - 1;
    switch (c) {
    case 7: p->vol = v; break;
    case 11: p->expr = v; break;
    case 10: p->pan = v; return;                /* (one channel: no panning) */
    case 32: p->bend = val; break;              /* semitones */
    case 120: case 123:                         /* all off */
        for (i = 0; i < NV; i++) if (V[i].on && V[i].part == part) KeyOff(&V[i]);
        return;
    default: return;
    }
    for (i = 0; i < NV; i++) if (V[i].c.st && V[i].part == part) { if (c == 32) { if (!V[i].drum) SetFreq(&V[i]); } else SetLevel(&V[i]); }
}

/* ---- the song ---- */
static void Parts(void)
{
    LONG i = 0;
    int k;
    for (k = 0; k < MAXPART; k++) { P[k].prog = 0; P[k].drum = 0; P[k].vol = 127; P[k].expr = 127; P[k].pan = 64; P[k].bend = 0; }
    while (i < NHead) {
        ULONG w = Head[i];
        LONG n = w & 0xFFFF;
        if (w >> 28 == 15 && n >= 2 && i + n <= NHead) {
            if (n >= 23 && (Head[i + n - 1] >> 16 & 0x3FFF) == 1) {     /* a note request: ..., the GM number last */
                ULONG gm = Head[i + 20];
                Part *p = &P[w >> 16 & (MAXPART - 1)];
                p->drum = gm >= 16385;
                p->prog = gm >= 1 && gm <= 128 ? gm - 1 : 0;
            }
            i += n;
        } else if (w >> 30 == 2) i += 2;
        else i++;
    }
}
void FmSong(const ULONG *head, LONG nhead, const ULONG *ev, LONG nev, ULONG units)
{
    Head = head; NHead = nhead; Ev = ev; NEv = nev; Units = units ? units : 600;
    StepI = (ULONG)(((unsigned long long)Rate << 16) / ((unsigned long long)Units * Blk));
    FmRewind();
}
void FmRewind(void)
{
    memset(V, 0, sizeof V);
    Pos = 0; Now = 0; Next = 0; Age = 0;
    Parts();
}
static ULONG Blocks(ULONG units) { return (ULONG)(((unsigned long long)units * StepI) >> 16); }
static int Events(void)                 /* what is due now; 0 at the end */
{
    while (Pos < NEv && Next >> 8 <= Now) {
        ULONG w = Ev[Pos], x;
        int part = w >> 24 & 31;
        switch (w >> 28) {
        case 0: case 1:                                                 /* rest */
            Next += (ULONG)(((unsigned long long)(w & 0xFFFFFF) * StepI) >> 8); Pos++; break;
        case 2: case 3:                                                 /* note */
            NoteOn(part, (w >> 18 & 63) + 32, w >> 11 & 127, Blocks(w & 0x7FF) + 1); Pos++; break;
        case 4: case 5: Ctrl(part, w >> 16 & 255, (WORD)(w & 0xFFFF)); Pos++; break;
        case 6: case 7: Pos++; break;                                   /* marker */
        case 9:                                                         /* a long or wide note */
            if (Pos + 1 >= NEv) { Pos = NEv; break; }
            x = Ev[Pos + 1]; part = w >> 16 & 0xFFF;
            { int pt = w & 0xFFFF; if (pt > 127) pt >>= 8; NoteOn(part, pt & 127, x >> 22 & 127, Blocks(x & 0x3FFFFF) + 1); }
            Pos += 2; break;
        case 10:                                                        /* a controller, long form */
            if (Pos + 1 >= NEv) { Pos = NEv; break; }
            x = Ev[Pos + 1]; Ctrl(w >> 16 & 0xFFF, x >> 16 & 255, (WORD)(x & 0xFFFF));
            Pos += 2; break;
        case 8: case 11: case 12: case 13: Pos += 2; break;
        default: Pos += (w & 0xFFFF) >= 2 ? (LONG)(w & 0xFFFF) : 1; break;      /* general event */
        }
    }
    return Pos < NEv;
}

/* ---- sound ---- */
static void Env(Op *o, int trem)
{
    LONG a = o->env;
    int t;
    switch (o->st) {
    case E_ATT:
        if (!o->att) a = 0;
        else if (o->att < 65536) a = (LONG)((((ULONG)a >> 10) * (o->att >> 1)) >> 5);
        if (a < 65536) { a = 0; o->st = E_DEC; }
        break;
    case E_DEC:
        a += o->dec;
        if (a >= o->sl) { if (o->dec) a = o->sl; o->st = E_SUS; }
        break;
    case E_SUS: if (!o->hold) a += o->rel; break;
    case E_REL: a += o->rel; break;
    }
    if (a >= (LONG)EMAX << 16) { a = (LONG)EMAX << 16; if (o->st >= E_DEC) o->st = E_OFF; }
    o->env = a;
    t = (a >> 16) + o->tl + (o->trem ? trem : 0);
    o->out = (t > EMAX ? EMAX : t) << 4;
}
#ifdef FMSYN_HOST
static void Run(Voice *v, LONG *mix, int n)
{
    ULONG p1 = v->m.ph, p2 = v->c.ph, i1 = v->m.inc, i2 = v->c.inc;
    const UWORD *w1 = v->m.wave, *w2 = v->c.wave;
    const WORD *e1 = Exp + v->m.out, *e2 = Exp + v->c.out;
    int f1 = v->f1, f2 = v->f2, fb = v->fb, m;
    if (v->add) {
        while (n--) {
            m = e1[w1[((p1 >> 22) + (fb ? (f1 + f2) >> fb : 0)) & 1023]]; p1 += i1;
            f2 = f1; f1 = m;
            *mix++ += m + e2[w2[p2 >> 22]]; p2 += i2;
        }
    } else if (fb) {
        while (n--) {
            m = e1[w1[((p1 >> 22) + ((f1 + f2) >> fb)) & 1023]]; p1 += i1;
            f2 = f1; f1 = m;
            *mix++ += e2[w2[((p2 >> 22) + m) & 1023]]; p2 += i2;
        }
    } else {
        while (n--) {
            m = e1[w1[p1 >> 22]]; p1 += i1;
            *mix++ += e2[w2[((p2 >> 22) + m) & 1023]]; p2 += i2;
        }
        f1 = f2 = 0;
    }
    v->m.ph = p1; v->c.ph = p2; v->f1 = f1; v->f2 = f2;
}
#else
/* fmloop.s: the same in assembly. The block holds what the loops need, in this order */
struct Loop { ULONG p1, p2; LONG f1, f2; ULONG i1, i2; const UWORD *w1, *w2; const WORD *e1, *e2; LONG fb; };
extern void FmLoopFb(struct Loop *l, LONG *mix, LONG n), FmLoopNo(struct Loop *l, LONG *mix, LONG n), FmLoopAdd(struct Loop *l, LONG *mix, LONG n);
static void Run(Voice *v, LONG *mix, int n)
{
    struct Loop l;
    l.p1 = v->m.ph; l.p2 = v->c.ph; l.f1 = v->f1; l.f2 = v->f2; l.i1 = v->m.inc; l.i2 = v->c.inc;
    l.w1 = v->m.wave; l.w2 = v->c.wave; l.e1 = Exp + v->m.out; l.e2 = Exp + v->c.out;
    l.fb = v->fb ? v->fb : 15;                          /* (15: nothing is left of it) */
    (v->add ? FmLoopAdd : v->fb ? FmLoopFb : FmLoopNo)(&l, mix, n);
    v->m.ph = l.p1; v->c.ph = l.p2; v->f1 = l.f1; v->f2 = l.f2;
}
#endif
int FmRender(WORD *out, int n)
{
    int more = 1, i, k, any = 0;
    LONG mix[32];
    while (n >= Blk) {
        int tr, vb;
        more = Events();
        Now++;
        Trem += (ULONG)(37UL * 6554UL * Blk / Rate);            /* 3.7 Hz, 65536 a turn */
        Vib += (ULONG)(61UL * 6554UL * Blk / Rate);             /* 6.1 Hz */
        tr = Trem & 0xFFFF; tr = (tr < 32768 ? tr : 65535 - tr) >> 13;          /* to 1 dB less: 0 to 3, then 5 */
        tr = tr * 5 / 3;
        vb = Vib & 0xFFFF; vb = (vb < 32768 ? vb : 65535 - vb) - 16384;         /* -16384 to 16384: 7/100 semitone */
        memset(mix, 0, sizeof mix);
        any = 0;
        for (i = 0; i < NV; i++) {
            Voice *v = &V[i];
            if (v->c.st == E_OFF) continue;
            if (v->on && Now >= v->offAt) KeyOff(v);
            Env(&v->m, tr); Env(&v->c, tr);
            /* over, or faded 60 dB down and going on fading: the rest of it would cost as much as a loud one */
            if ((v->c.st == E_OFF || (v->c.st >= E_DEC && v->c.out > 320 << 4 && !(v->on && v->c.hold)))
                && (!v->add || v->m.st == E_OFF || (v->m.st >= E_DEC && v->m.out > 320 << 4))) { v->c.st = v->m.st = E_OFF; v->on = 0; continue; }
            if (v->m.vib) v->m.inc = v->m.inc0 + ((LONG)(v->m.inc0 >> 16) * (vb >> 2) >> 4);
            if (v->c.vib) v->c.inc = v->c.inc0 + ((LONG)(v->c.inc0 >> 16) * (vb >> 2) >> 4);
            any++;
            Run(v, mix, Blk);
        }
        for (k = 0; k < Blk; k++) {                             /* (the output capacitor: no constant part; FM has much) */
            LONG s = mix[k] - (Dc >> 9);
            Dc += s;
            s = (s * Master) >> 6;                              /* one full voice is half of full scale; */
            if (s > 20000) { s = 20000 + ((s - 20000) >> 2); if (s > 32767) s = 32767; }            /* loud peaks are pressed */
            else if (s < -20000) { s = -20000 - ((-20000 - s) >> 2); if (s < -32768) s = -32768; }
            out[k] = s;
        }
        out += Blk; n -= Blk;
    }
    return more || any;
}

/* ---- the built-in instruments: own ones, one for each family, in GENMIDI's form ----
 * flags (1: fixed pitch), 0, tuning, key; modulator (flags + multiplier, attack + decay, sustain + release,
 * waveform, key scaling, level), feedback + connection, carrier, 0, pitch offset */
#define I(m0, m1, m2, m3, m4, m5, f, c0, c1, c2, c3, c4, c5) \
    { 0, 0, 128, 0, m0, m1, m2, m3, m4, m5, f, c0, c1, c2, c3, c4, c5, 0, 0xF4, 0xFF }
#define D(key, m0, m1, m2, m3, m4, m5, f, c0, c1, c2, c3, c4, c5) \
    { 1, 0, 128, key, m0, m1, m2, m3, m4, m5, f, c0, c1, c2, c3, c4, c5, 0, 0, 0 }
static const UBYTE Builtin[39][36] = {
    I(0x01,0xF2,0x43,0,0x40,0x18, 8, 0x01,0xF2,0x65,0,0x40,0),      /* 0 piano */
    I(0x01,0xF1,0x53,0,0x40,0x1C, 6, 0x01,0xF2,0x75,0,0,0),         /* electric piano */
    I(0x03,0xF3,0x34,1,0x40,0x14, 10, 0x01,0xF3,0x56,0,0,0),        /* harpsichord, clavinet, plucked */
    I(0x07,0xF5,0x44,0,0,0x1A, 0, 0x01,0xF4,0x64,0,0,0),            /* glockenspiel, vibraphone */
    I(0x04,0xF8,0x66,0,0,0x18, 0, 0x01,0xF6,0x77,0,0,0),            /* marimba, xylophone, wood */
    I(0x62,0xF0,0x0F,0,0,0x08, 1, 0x61,0xF0,0x0F,0,0,0),            /* organ */
    I(0x31,0x71,0x25,0,0,0x18, 8, 0x21,0x81,0x17,0,0,0),            /* accordion, harmonica */
    I(0x01,0xF4,0x45,0,0x40,0x14, 6, 0x01,0xF3,0x66,0,0,0),         /* acoustic guitar */
    I(0x01,0xF3,0x54,0,0x40,0x12, 8, 0x01,0xF2,0x67,0,0,0),         /* electric guitar */
    I(0x21,0xF1,0x1F,0,0,0x0C, 14, 0x21,0xF1,0x18,1,0,0),           /* distorted guitar */
    I(0x01,0xF3,0x56,0,0x40,0x12, 10, 0x21,0xF3,0x37,0,0,0),        /* bass */
    I(0x21,0xF4,0x25,0,0,0x0E, 12, 0x21,0xF5,0x27,0,0,0),           /* synth bass */
    I(0x61,0x61,0x15,0,0,0x18, 10, 0x61,0x71,0x16,0,0,0),           /* violin, cello */
    I(0x21,0x51,0x14,0,0,0x1B, 10, 0x61,0x51,0x15,0,0,0),           /* strings */
    I(0xA1,0x52,0x24,0,0,0x1E, 4, 0x61,0x52,0x25,0,0,0),            /* choir */
    I(0x21,0xF6,0x76,0,0,0x10, 12, 0x21,0xF6,0x77,0,0,0),           /* orchestra hit */
    I(0x21,0x72,0x26,0,0,0x18, 12, 0x21,0x82,0x17,0,0,0),           /* brass */
    I(0x21,0x62,0x26,0,0,0x1C, 8, 0x21,0x62,0x17,0,0,0),            /* French horn */
    I(0x22,0x82,0x16,0,0,0x16, 10, 0x61,0x92,0x17,0,0,0),           /* saxophone */
    I(0x22,0x72,0x17,0,0,0x1A, 6, 0x21,0x82,0x17,0,0,0),            /* oboe, clarinet, bassoon */
    I(0x61,0x62,0x1C,0,0,0x2A, 2, 0x61,0x72,0x18,0,0,0),            /* flute */
    I(0x22,0xF0,0x0F,0,0,0x12, 0, 0x21,0xF1,0x17,0,0,0),            /* square lead */
    I(0x21,0xF0,0x0F,0,0,0x14, 12, 0x21,0xF1,0x17,0,0,0),           /* saw lead */
    I(0x61,0x41,0x14,0,0,0x1C, 8, 0xA1,0x41,0x14,0,0,0),            /* pads */
    I(0x01,0xF6,0x55,0,0,0x10, 12, 0x01,0xF5,0x66,0,0,0),           /* tom, taiko */
    I(0x0E,0x52,0x24,0,0,0x04, 14, 0x0E,0x53,0x24,0,0,6),           /* noises */
    D(36, 0x00,0xF8,0x66,0,0,0x08, 4, 0x00,0xF7,0x87,0,0,0),        /* 26 bass drum */
    D(52, 0x04,0xF9,0x88,0,0,0x0C, 6, 0x02,0xFA,0x99,0,0,4),        /* side stick */
    D(50, 0x0E,0xF7,0x76,0,0,0x02, 14, 0x02,0xF7,0x78,0,0,0),       /* snare */
    D(60, 0x0F,0xF5,0x66,0,0,0x00, 14, 0x05,0xF8,0x88,0,0,2),       /* clap */
    D(45, 0x00,0xF7,0x66,0,0,0x10, 6, 0x00,0xF6,0x76,0,0,0),        /* toms */
    D(88, 0x0C,0xF9,0x88,0,0,0x00, 14, 0x0A,0xFA,0x99,0,0,6),       /* closed hi-hat */
    D(88, 0x0C,0xF5,0x65,0,0,0x00, 14, 0x0A,0xF6,0x66,0,0,6),       /* open hi-hat */
    D(84, 0x0E,0xF3,0x43,0,0,0x00, 14, 0x0A,0xF4,0x54,0,0,6),       /* crash */
    D(88, 0x05,0xF5,0x54,0,0,0x0A, 10, 0x0C,0xF5,0x55,0,0,8),       /* ride */
    D(84, 0x05,0xF6,0x66,0,0,0x10, 4, 0x04,0xF6,0x66,0,0,6),        /* cowbell, triangle */
    D(80, 0x0E,0xF8,0x87,0,0,0x04, 14, 0x0E,0xF8,0x88,0,0,8),       /* tambourine, shaker */
    D(60, 0x01,0xF8,0x77,0,0,0x10, 4, 0x01,0xF7,0x88,0,0,2),        /* congas, bongos */
    D(76, 0x03,0xF9,0x88,0,0,0x12, 2, 0x02,0xF9,0x99,0,0,4),        /* blocks, claves */
};
