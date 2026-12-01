/* sane.c - Execintosh: SANE, the Mac's software floating point (Pack4 = FP68K, trap $A9EB).
 *
 * The caller pushes the source operand's address, the destination's address and an opword
 * (operations with one operand push only the destination), then calls _FP68K, which pops them.
 * Opword: bits 0-4 the operation, bits 11-13 the source format (extended, double, single, 16-bit
 * integer, 32-bit integer, comp). Arithmetic is dst := dst op src with an 80-bit extended dst.
 * Done here with C doubles (53-bit significand instead of 64: enough for a game). Compares give
 * their result in the condition codes (SetCCR, entry.s). Rounding: to nearest only. */
#include <exec/types.h>
#include <math.h>
#include <string.h>
#include "mac.h"

extern UWORD SetCCR, CCRValue;

enum { F_EXT = 0, F_DBL = 1, F_SGL = 2, F_INT = 4, F_LNG = 5, F_COMP = 6 };
static UWORD Env;                       /* the floating-point environment word */
static ULONG Halt;
static int Said[32];

static double ExtToD(ULONG a)
{
    UWORD se = RW(a);
    ULONG hi = RL(a + 2), lo = RL(a + 6);
    int e = se & 0x7FFF;
    double m;
    if (e == 0x7FFF) {
        if (!(hi & 0x7FFFFFFF) && !lo) return (se & 0x8000) ? -HUGE_VAL : HUGE_VAL;
        return NAN;
    }
    if (!hi && !lo) return (se & 0x8000) ? -0.0 : 0.0;
    m = (double)hi * 4294967296.0 + (double)lo;     /* rounds to 53 bits */
    m = ldexp(m, e - 16383 - 63);
    return (se & 0x8000) ? -m : m;
}

static void DToExt(double x, ULONG a)
{
    UWORD s = signbit(x) ? 0x8000 : 0;
    int ex;
    double f;
    unsigned long long m;
    if (isnan(x)) { WW(a, 0x7FFF); WL(a + 2, 0xC0000000); WL(a + 6, 0); return; }
    if (isinf(x)) { WW(a, s | 0x7FFF); WL(a + 2, 0); WL(a + 6, 0); return; }
    if (x == 0) { WW(a, s); WL(a + 2, 0); WL(a + 6, 0); return; }
    f = frexp(fabs(x), &ex);            /* x = f * 2^ex, 0.5 <= f < 1 */
    m = (unsigned long long)ldexp(f, 53) << 11;     /* explicit integer bit in bit 63 */
    WW(a, s | (ex - 1 + 16383));
    WL(a + 2, (ULONG)(m >> 32)); WL(a + 6, (ULONG)m);
}

static double Rint(double x)            /* round to nearest, ties to even */
{
    double f = floor(x), d = x - f;
    if (d > 0.5) return f + 1;
    if (d < 0.5) return f;
    return fmod(f, 2.0) == 0 ? f : f + 1;
}

/* to an integer by the environment's rounding direction (bits 13-14: nearest, upward, downward, toward
 * zero). Always to nearest before: Photoshop 4.0 maps screen points to image pixels this way, and a
 * pencil line drawn at 66.7% landed on rows its reduced view leaves out */
static double RoundEnv(double x)
{    switch ((Env >> 13) & 3) {
    case 1: return ceil(x);
    case 2: return floor(x);
    case 3: return x < 0 ? ceil(x) : floor(x);
    }
    return Rint(x);
}

static double Get(ULONG a, int fmt)
{
    union { ULONG l[2]; double d; float f; } u;
    switch (fmt) {
    case F_EXT: return ExtToD(a);
    case F_DBL: u.l[0] = RL(a); u.l[1] = RL(a + 4); return u.d;
    case F_SGL: u.l[0] = RL(a); return u.f;
    case F_INT: return SW(a);
    case F_LNG: return (LONG)RL(a);
    case F_COMP: {
        long long v = ((long long)RL(a) << 32) | RL(a + 4);
        if (v == (long long)0x8000000000000000ULL) return NAN;
        return (double)v;
    }
    }
    return NAN;
}

static void Put(double x, ULONG a, int fmt)
{
    union { ULONG l[2]; double d; float f; } u;
    switch (fmt) {
    case F_EXT: DToExt(x, a); break;
    case F_DBL: u.d = x; WL(a, u.l[0]); WL(a + 4, u.l[1]); break;
    case F_SGL: u.f = (float)x; WL(a, u.l[0]); break;
    case F_INT: x = RoundEnv(x); WW(a, isnan(x) || x < -32768 || x > 32767 ? 0x8000 : (UWORD)(WORD)x); break;
    case F_LNG: x = RoundEnv(x); WL(a, isnan(x) || x < -2147483648.0 || x > 2147483647.0 ? 0x80000000UL : (ULONG)(LONG)x); break;
    case F_COMP: {
        long long v;
        x = RoundEnv(x);
        v = isnan(x) || fabs(x) >= 9.2e18 ? (long long)0x8000000000000000ULL : (long long)x;
        WL(a, (ULONG)(v >> 32)); WL(a + 4, (ULONG)v);
        break;
    }
    }
}

static int Class(double x)              /* SANE class: 1 sNaN 2 qNaN 3 inf 4 zero 5 normal 6 denormal */
{
    int c = isnan(x) ? 2 : isinf(x) ? 3 : x == 0 ? 4 : fabs(x) < 2.2250738585072014e-308 ? 6 : 5;
    return signbit(x) ? -c : c;
}

/* condition codes of a compare: dst against src */
static void Compare(double d, double s)
{
    UWORD c;
    if (isnan(d) || isnan(s)) c = 0x02;                 /* unordered: V */
    else if (d < s) c = 0x19;                           /* less: X N C */
    else if (d > s) c = 0x00;                           /* greater */
    else c = 0x04;                                      /* equal: Z */
    CCRValue = c; SetCCR = 1;
}

/* decimal record: sgn (word, sign in the high byte), exp (word), sig (Pascal string, <= 20) */
static double DecToD(ULONG rec)
{
    int n = RB(rec + 4), i, neg = RB(rec) != 0;
    double v = 0;
    if (n && (RB(rec + 5) == 'I' || RB(rec + 5) == 'i')) return neg ? -HUGE_VAL : HUGE_VAL;
    if (n && (RB(rec + 5) == 'N' || RB(rec + 5) == 'n')) return NAN;
    for (i = 0; i < n; i++) { int c = RB(rec + 5 + i); if (c >= '0' && c <= '9') v = v * 10 + (c - '0'); }
    v *= pow(10.0, SW(rec + 2));
    return neg ? -v : v;
}

/* decform: style (word: 0 float, 1 fixed, in the high byte), digits (word) */
static void DToDec(double x, ULONG form, ULONG rec)
{
    int fixed = RB(form) != 0, digits = SW(form + 2), ex, n, i;
    char buf[24];
    double a = fabs(x), v;
    WB(rec, signbit(x) ? 1 : 0); WB(rec + 1, 0);
    if (isnan(x) || isinf(x)) { WW(rec + 2, 0); WB(rec + 4, 1); WB(rec + 5, isnan(x) ? 'N' : 'I'); return; }
    if (a == 0) { WW(rec + 2, 0); WB(rec + 4, 1); WB(rec + 5, '0'); return; }
    if (fixed) ex = -digits;
    else {
        if (digits < 1) digits = 1;
        if (digits > 19) digits = 19;
        ex = (int)floor(log10(a)) - (digits - 1);
    }
    v = Rint(a / pow(10.0, ex));
    if (!fixed && v >= pow(10.0, digits)) { ex++; v = Rint(a / pow(10.0, ex)); }
    for (n = 0; v >= 1 && n < 20; n++) { double q = floor(v / 10); buf[n] = '0' + (int)(v - q * 10); v = q; }
    if (!n) buf[n++] = '0';
    WW(rec + 2, ex); WB(rec + 4, n);
    for (i = 0; i < n; i++) WB(rec + 5 + i, buf[n - 1 - i]);
}

static ULONG T_FP68K(Regs *r, ULONG sp)
{
    UWORD op = RW(sp);
    int o = op & 0x1F, fmt = (op >> 11) & 7;
    ULONG dst = RL(sp + 2), src = RL(sp + 6);
    double d, s;
    switch (o) {
    /* one operand (the destination): pop 6 */
    case 0x12: DToExt(sqrt(ExtToD(dst)), dst); return sp + 6;              /* FOSQRT */
    case 0x14: DToExt(RoundEnv(ExtToD(dst)), dst); return sp + 6;          /* FORTI */
    case 0x16: d = ExtToD(dst); DToExt(d < 0 ? ceil(d) : floor(d), dst); return sp + 6;   /* FOTTI */
    case 0x0D: WW(dst, RW(dst) ^ 0x8000); return sp + 6;                   /* FONEG */
    case 0x0F: WW(dst, RW(dst) & 0x7FFF); return sp + 6;                   /* FOABS */
    case 0x1A: d = ExtToD(dst);                                            /* FOLOGB */
        if (d == 0) DToExt(-HUGE_VAL, dst);
        else if (isnan(d) || isinf(d)) DToExt(fabs(d), dst);
        else { int e; frexp(d, &e); DToExt(e - 1, dst); }
        return sp + 6;
    case 0x01: Env = RW(dst);                                              /* FOSETENV */
        { static UWORD seen; if ((Env & 0x6000) && !(seen & (1 << ((Env >> 13) & 3)))) { seen |= 1 << ((Env >> 13) & 3); Log("SANE rounding direction %d set\n", (Env >> 13) & 3); } }
        return sp + 6;
    case 0x03: WW(dst, Env); return sp + 6;                                /* FOGETENV */
    case 0x05: Halt = RL(dst); return sp + 6;                              /* FOSETHV */
    case 0x07: WL(dst, Halt); return sp + 6;                               /* FOGETHV */
    case 0x15: return sp + 6;                                              /* FOSETXCP */
    case 0x17: if (dst) WW(dst, Env); Env = 0; return sp + 6;              /* FOPROCENTRY */
    case 0x19: Env = dst ? RW(dst) : 0; return sp + 6;                     /* FOPROCEXIT */
    case 0x1B: WW(dst, 0); return sp + 6;                                  /* FOTESTXCP: none raised */
    /* two operands: pop 10 */
    case 0x00: DToExt(ExtToD(dst) + Get(src, fmt), dst); break;            /* FOADD */
    case 0x02: DToExt(ExtToD(dst) - Get(src, fmt), dst); break;            /* FOSUB */
    case 0x04: DToExt(ExtToD(dst) * Get(src, fmt), dst); break;            /* FOMUL */
    case 0x06: DToExt(ExtToD(dst) / Get(src, fmt), dst); break;            /* FODIV */
    case 0x08: case 0x0A: Compare(ExtToD(dst), Get(src, fmt)); break;      /* FOCMP, FOCPX */
    case 0x0C: {                                                           /* FOREM: IEEE remainder, quotient in D0 */
        double q;
        d = ExtToD(dst); s = Get(src, fmt);
        q = Rint(d / s);
        DToExt(d - q * s, dst);
        {   /* the low 7 bits of the quotient, with its sign */
            int qi = (int)fmod(fabs(q), 128.0);
            if (q < 0) qi = -qi;
            r->d[0] = (r->d[0] & 0xFFFF0000) | (UWORD)qi;
        }
        break;
    }
    case 0x0E: DToExt(Get(src, fmt), dst); break;                          /* FOZ2X */
    case 0x10: Put(ExtToD(src), dst, fmt); break;                          /* FOX2Z */
    case 0x18: DToExt(ldexp(ExtToD(dst), SW(src)), dst); break;            /* FOSCALB */
    case 0x1C: WW(dst, Class(Get(src, fmt))); break;                       /* FOCLASS */
    case 0x11: WW(dst, (RW(dst) & 0x7FFF) | (RW(src) & 0x8000)); break;    /* FOCPYSGN */
    case 0x13: d = ExtToD(dst); s = ExtToD(src);                           /* FONEXT (to the 53-bit next) */
        DToExt(d == s ? d : nextafter(d, s), dst); break;
    case 0x09: Put(DecToD(src), dst, fmt); break;                          /* FOD2B */
    case 0x0B: DToDec(Get(src, fmt), RL(sp + 10), dst); return sp + 14;    /* FOB2D: dst = decimal, src, decform */
    default:
        if (!Said[o]++) Log("Pack4 (SANE) opword $%04X not done\n", op);
        break;
    }
    return sp + 10;
}

/* Pack5 = Elems68K, the elementary functions (Photoshop 2.0). Operands are extended, by address:
 * opword, dst (one operand), then src for $8000 opwords (dst := f(dst, src); xpwri's src is a 16-bit
 * integer), then a third for $C000 ones (compound/annuity: dst := f(src = rate, third = periods)). */
static ULONG T_Elems68K(Regs *r, ULONG sp)
{
    UWORD op = RW(sp);
    ULONG dst = RL(sp + 2), src = RL(sp + 6), thr = RL(sp + 10);
    double x = ExtToD(dst), y;
    int pop = 6 + ((op & 0x8000) ? 4 : 0) + ((op & 0xC000) == 0xC000 ? 4 : 0);
    switch (op & 0x1F) {
    case 0x00: x = log(x); break;                               /* FOLNX */
    case 0x02: x = log(x) / M_LN2; break;                       /* FOLOG2X */
    case 0x04: x = log1p(x); break;                             /* FOLN1X */
    case 0x06: x = log1p(x) / M_LN2; break;                     /* FOLOG21X */
    case 0x08: x = exp(x); break;                               /* FOEXPX */
    case 0x0A: x = pow(2.0, x); break;                          /* FOEXP2X */
    case 0x0C: x = expm1(x); break;                             /* FOEXP1X */
    case 0x0E: x = pow(2.0, x) - 1.0; break;                    /* FOEXP21X */
    case 0x10: x = pow(x, (double)SW(src)); break;              /* FOXPWRI */
    case 0x12: x = pow(x, ExtToD(src)); break;                  /* FOXPWRY */
    case 0x14: x = pow(1.0 + ExtToD(src), ExtToD(thr)); break;  /* FOCOMPOUNDX */
    case 0x16: y = ExtToD(src);                                 /* FOANNUITYX */
        x = y == 0 ? ExtToD(thr) : (1.0 - pow(1.0 + y, -ExtToD(thr))) / y; break;
    case 0x18: x = sin(x); break;                               /* FOSINX */
    case 0x1A: x = cos(x); break;                               /* FOCOSX */
    case 0x1C: x = tan(x); break;                               /* FOTANX */
    case 0x1E: x = atan(x); break;                              /* FOATANX */
    default:
        if (!Said[op & 0x1F]++) Log("Pack5 (Elems68K) opword $%04X not done\n", op);
        return sp + pop;
    }
    DToExt(x, dst);
    return sp + pop;
}
/* FORANDX ($0020): x := (7^5 * x) mod (2^31 - 1), the SANE random number generator */
static ULONG T_Pack5(Regs *r, ULONG sp)
{
    if (RW(sp) == 0x0020) { ULONG dst = RL(sp + 2); DToExt(fmod(16807.0 * ExtToD(dst), 2147483647.0), dst); return sp + 6; }
    return T_Elems68K(r, sp);
}

/* Fix2X/Frac2X(x): Extended - x on top, then the address of the result, which stays on the stack
 * (a Pascal function result: only x is popped; popping both left Photoshop 4.0's stack 4 bytes off
 * per call). X2Fix/X2Frac(VAR x): the extended's address on top, the Fixed/Fract result above it;
 * out of range gives the largest value of that sign */
static ULONG T_Fix2X(Regs *r, ULONG sp) { DToExt((LONG)RL(sp) / 65536.0, RL(sp + 4)); return sp + 4; }
static ULONG T_Frac2X(Regs *r, ULONG sp) { DToExt((LONG)RL(sp) / 1073741824.0, RL(sp + 4)); return sp + 4; }
static LONG ToFixed(double d)
{
    if (isnan(d)) return 0x7FFFFFFF;
    if (d >= 2147483647.0) return 0x7FFFFFFF;
    if (d <= -2147483648.0) return (LONG)0x80000000;
    return (LONG)(d < 0 ? d - 0.5 : d + 0.5);
}
static ULONG T_X2Fix(Regs *r, ULONG sp) { WL(sp + 4, ToFixed(ExtToD(RL(sp)) * 65536.0)); return sp + 4; }
static ULONG T_X2Frac(Regs *r, ULONG sp) { WL(sp + 4, ToFixed(ExtToD(RL(sp)) * 1073741824.0)); return sp + 4; }

void SaneInstallTraps(void)
{
    SetTB(0xA843, T_Fix2X);
    SetTB(0xA844, T_X2Fix);
    SetTB(0xA845, T_Frac2X);
    SetTB(0xA846, T_X2Frac);
    SetTB(0xA9EB, T_FP68K);
    SetTB(0xA9EC, T_Pack5);
}
