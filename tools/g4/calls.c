/* calls.c - Execintosh: the simplest Mac OS calls as native code, for PowerPC programs (ppcmac.c): what they do is what the 68k side does
 * for the same trap, without the way there. Each function stands alone: no tables, no calls. Low memory is at its place (address 0).
 * Build: tools/g4/mkcalls.sh makes src/ppcfast.h */
typedef unsigned char u8; typedef unsigned long u32; typedef unsigned short u16; typedef short s16;
#define FAST(type, name) __attribute__((section(".fast." #name), used, noinline)) type name
#define V(p) ((s16)((p) >> 16))
#define H(p) ((s16)(p))
#define EMPTY(r) ((r)[2] <= (r)[0] || (r)[3] <= (r)[1])

FAST(u32, TickCount)(void) { return *(volatile u32 *)0x16A; }
FAST(long, MemError)(void) { return *(volatile s16 *)0x220; }
FAST(u32, GetGrayRgn)(void) { return *(volatile u32 *)0x9EE; }
FAST(long, GetMBarHeight)(void) { return *(volatile u16 *)0xBAA; }
FAST(u32, GetCaretTime)(void) { return *(volatile u32 *)0x2F4; }
FAST(u32, GetDblTime)(void) { return *(volatile u32 *)0x2F0; }
#define THEPORT (*(u32 **)*(volatile u32 *)0x904)              /* what A5 points at points at it */
FAST(void, GetPort)(u32 *p) { u32 *q = THEPORT; *p = q ? *q : 0; }
FAST(void, SetPort)(u32 p) { u32 *q = THEPORT; if (q) *q = p; }
/* a port's bounds: in its BitMap or in its colour port's PixMap */
#define BOUNDS const s16 *b; u32 *q = THEPORT, p; if (!q || !(p = *q)) return; b = (*(u16 *)(p + 6) & 0xC000) == 0xC000 ? (const s16 *)(**(u32 **)(p + 2) + 6) : (const s16 *)(p + 8);
FAST(void, LocalToGlobal)(s16 *a) { BOUNDS a[0] -= b[0]; a[1] -= b[1]; }
FAST(void, GlobalToLocal)(s16 *a) { BOUNDS a[0] += b[0]; a[1] += b[1]; }
FAST(u32, GetWRefCon)(u32 w) { return *(u32 *)(w + 152); }
FAST(void, SetWRefCon)(u32 w, u32 v) { *(u32 *)(w + 152) = v; }
FAST(u32, FrontWindow)(void) { u32 w = *(volatile u32 *)0x9D6; while (w && !*(u8 *)(w + 110)) w = *(u32 *)(w + 144); return w; }
FAST(void, GetKeys)(u32 *d) { const volatile u32 *k = (const volatile u32 *)0x174; d[0] = k[0]; d[1] = k[1]; d[2] = k[2]; d[3] = k[3]; }
FAST(long, HiWord)(long a) { return a >> 16; }
FAST(long, LoWord)(long a) { return (s16)a; }
FAST(u32, BitAnd)(u32 a, u32 b) { return a & b; }
FAST(u32, BitOr)(u32 a, u32 b) { return a | b; }
FAST(u32, BitXor)(u32 a, u32 b) { return a ^ b; }
FAST(u32, BitNot)(u32 a) { return ~a; }
FAST(long, BitTst)(const u8 *p, long n) { return p[n >> 3] >> (~n & 7) & 1; }
FAST(void, BitSet)(u8 *p, long n) { p[n >> 3] |= 0x80 >> (n & 7); }
FAST(void, BitClr)(u8 *p, long n) { p[n >> 3] &= ~(0x80 >> (n & 7)); }
FAST(long, FixMul)(long a, long b) { return (long long)a * b >> 16; }
FAST(void, SetPt)(s16 *p, long h, long v) { p[0] = v; p[1] = h; }
FAST(long, EqualPt)(u32 a, u32 b) { return a == b; }
FAST(void, AddPt)(u32 a, s16 *d) { d[0] += V(a); d[1] += H(a); }
FAST(void, SubPt)(u32 a, s16 *d) { d[0] -= V(a); d[1] -= H(a); }
FAST(long, PtInRect)(u32 p, const s16 *r) { return V(p) >= r[0] && V(p) < r[2] && H(p) >= r[1] && H(p) < r[3]; }
FAST(void, SetRect)(s16 *r, long l, long t, long ri, long b) { r[0] = t; r[1] = l; r[2] = b; r[3] = ri; }
FAST(void, OffsetRect)(s16 *r, long h, long v) { r[0] += v; r[1] += h; r[2] += v; r[3] += h; }
FAST(void, InsetRect)(s16 *r, long h, long v) { r[0] += v; r[1] += h; r[2] -= v; r[3] -= h; if (EMPTY(r)) r[0] = r[1] = r[2] = r[3] = 0; }
FAST(long, EmptyRect)(const s16 *r) { return EMPTY(r); }
FAST(long, EqualRect)(const s16 *a, const s16 *b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]; }
FAST(long, SectRect)(const s16 *a, const s16 *b, s16 *d)
{
    long t = a[0] > b[0] ? a[0] : b[0], l = a[1] > b[1] ? a[1] : b[1], o = a[2] < b[2] ? a[2] : b[2], r = a[3] < b[3] ? a[3] : b[3];
    if (o <= t || r <= l) { d[0] = d[1] = d[2] = d[3] = 0; return 0; }
    d[0] = t; d[1] = l; d[2] = o; d[3] = r;
    return 1;
}
FAST(u32, WideMultiply)(long a, long b, long *t) { t[0] = (long)(((long long)a * b) >> 32); t[1] = (long)((u32)a * (u32)b); return (u32)t; }
/* rem: 0, where the remainder goes, or -1: the quotient is rounded */
FAST(long, WideDivide)(const u32 *x, long d, u32 *rem)
{
    u32 hi = x[0], lo = x[1], q = 0, ad = d < 0 ? -(u32)d : (u32)d; int minus = (long)hi < 0, neg = d ? minus != (d < 0) : minus, i, round = rem == (u32 *)-1;
    if (minus) { lo = -lo; hi = ~hi + !lo; }
    if (hi >= ad) goto much;                    /* (also when d is 0) */
    for (i = 0; i < 32; i++) {
        u32 top = hi >> 31;
        hi = hi << 1 | lo >> 31; lo <<= 1; q <<= 1;
        if (top || hi >= ad) { hi -= ad; q |= 1; }
    }
    if (round) { if (hi >= ad - hi && !++q) goto much; }
    else if (rem) *rem = minus ? -hi : hi;
    if (q > 0x7FFFFFFFu + neg) goto much;
    return neg ? -q : q;
much:
    if (rem && !round) *rem = 0x80000000;
    return neg ? 0x80000000 : 0x7FFFFFFF;
}
#define ITEM u32 *m; if (!h || !(m = *h) || n < 0 || n > 31) return; m = (u32 *)((u8 *)m + 10);
FAST(void, EnableItem)(u32 **h, s16 n) { ITEM *m |= 1u << n; }
FAST(void, DisableItem)(u32 **h, s16 n) { ITEM *m &= ~(1u << n); }

/* These have the page they share with the 68k where a library's own data would be: PpcShared in ppcmac.c */
enum { CUR, STATE, IMPORT, SCALE, LIMIT, POLL, TBU, TB, USHI, USLO, LASTHI, LASTLO };
#define SHARED volatile u32 *s; __asm__("mr %0, 2" : "=r"(s))
FAST(long, GetCurrentThread)(u32 *id) { SHARED; *id = s[CUR]; return 0; }
FAST(long, DSpContext_GetState)(u32 c, u32 *state) { SHARED; *state = s[STATE]; return 0; }
FAST(long, DSpContext_GlobalToLocal)(void) { return 0; }
FAST(long, DSpContext_LocalToGlobal)(void) { return 0; }
FAST(long, DSpGetMouse)(u32 *p) { *p = *(volatile u32 *)0x830; return 0; }
/* The 68k's answer, and from there on by this processor's clock, for 10 ms or until the 68k has something to do (*POLL): it does that after a call.
 * Never back: is the 68k behind what was said last, that is said again until it is not */
FAST(void, Microseconds)(u32 *p)
{
    u32 hi, lo, again, from, a, b, d;
    register u32 *r3 __asm__("r3") = p;
    SHARED;
#define CLOCK do __asm__ volatile("mftbu %0\n\tmftb %1\n\tmftbu %2" : "=r"(hi), "=r"(lo), "=r"(again)); while (hi != again)
    p = r3;
    while (!*(volatile u8 *)s[POLL]) {
        CLOCK;
        from = s[TB];
        if (hi != s[TBU] || (d = lo - from) >= s[LIMIT]) break;
        a = s[USHI]; b = s[USLO];
        if (s[TBU] != hi || s[TB] != from) continue;    /* a timer's task was here just now */
        d = (unsigned long long)d * s[SCALE] >> 32;
        a += b + d < b; b += d;
        s[LASTHI] = p[0] = a; s[LASTLO] = p[1] = b;
        return;
    }
    r3 = p;
    __asm__ volatile("mr 2, %1\n\tsc\n\tmr 2, %2" : "+r"(r3) : "r"(s[IMPORT]), "r"(s) : "r4", "memory");
    CLOCK;
    a = p[0]; b = p[1];
    if (a < s[LASTHI] || (a == s[LASTHI] && b < s[LASTLO])) { p[0] = s[LASTHI]; p[1] = s[LASTLO]; return; }
    s[TBU] = 0xFFFFFFFF;
    s[TB] = lo; s[USHI] = s[LASTHI] = a; s[USLO] = s[LASTLO] = b;
    s[TBU] = hi;
}
/* not BlockMove: that one also tells the caches about new 68k code */
FAST(void, BlockMoveData)(const u8 *s, u8 *d, long n)
{
    typedef u32 __attribute__((may_alias, aligned(1))) w;
    long i;
    if (n <= 0) return;
    if ((u32)(d - s) >= (u32)n) {
        for (i = 0; i + 16 <= n; i += 16) {
            u32 a = *(w *)(s + i), b = *(w *)(s + i + 4), c = *(w *)(s + i + 8), e = *(w *)(s + i + 12);
            *(w *)(d + i) = a; *(w *)(d + i + 4) = b; *(w *)(d + i + 8) = c; *(w *)(d + i + 12) = e;
        }
        for (; i < n; i++) { d[i] = s[i]; __asm__ volatile("" : : : "memory"); }
    } else {
        for (i = n; i >= 4; i -= 4) *(w *)(d + i - 4) = *(w *)(s + i - 4);
        for (; i > 0; i--) { d[i - 1] = s[i - 1]; __asm__ volatile("" : : : "memory"); }
    }
}
