/* work.c - Execintosh: native code for the G4 of a MiniKick machine; src/g4.c calls work() with the job first.
 * No tables and no calls to anything outside: the code has to run at any address, and work() has to be the
 * first function. Build: tools/g4/mk.sh makes src/g4code.h */
typedef unsigned char u8;
typedef unsigned long __attribute__((may_alias, aligned(1))) u32;
static int itab(const u8 *c, u8 *out, int n);
static int copy(int how, u8 *d, int drb, const u8 *s, int srb, int w, int h, const u8 *cm);
static int runs(const u8 *a, u8 *b, int stride, int w, int h, unsigned short *out, int max);
static int sample(const u8 *a, const u8 *b, int stride, int w, int n, u8 *out);
static int stretch(const u32 *q);
#define P(x) ((u8 *)(x))

int work(unsigned long job, unsigned long a, unsigned long b, unsigned long c, unsigned long d, unsigned long e, unsigned long f, unsigned long g)
{
    switch (job & 255) {
    case 1: return itab(P(a), P(b), c);
    case 2: return copy(job, P(a), b, P(c), d, e, f, P(g));
    case 3: return runs(P(a), P(b), c, d, e, (unsigned short *)f, g);
    case 4: return sample(P(a), P(b), c, d, e, P(f));
    case 5: return stretch((const u32 *)a);
    }
    return 0;
}

/* The inverse colour table. c: 256 entries of red, green, blue, use (0: animated, leave it out). out: 4096
 * cells, r4 g4 b4, each the entry nearest to it, weights 3/4/2, the lowest number on a tie: the answers of
 * ITabBuild in src/qd.c */
static int itab(const unsigned char *c, unsigned char *out, int n)
{
    int lv, e, bl;
    for (lv = 0; lv < 256; lv++) {
        int rg[256], cb[256], no[256], nc = 0, k, lim = 0x7FFFFFFF, r = (lv >> 4) * 17, g = (lv & 15) * 17;
        for (e = 0; e < n; e++) {               /* only entries that can be the nearest for some blue */
            const unsigned char *p = c + 4 * e;
            int dr = p[0] - r, dg = p[1] - g, w = p[2] > 127 ? p[2] : 255 - p[2];
            if (!p[3]) continue;
            rg[e] = dr * dr * 3 + dg * dg * 4;
            if (rg[e] + w * w * 2 < lim) lim = rg[e] + w * w * 2;
        }
        for (e = 0; e < n; e++)
            if (c[4 * e + 3] && rg[e] <= lim) { rg[nc] = rg[e]; cb[nc] = c[4 * e + 2]; no[nc++] = e; }  /* nc <= e */
        for (bl = 0; bl < 16; bl++) {
            int bd = 0x7FFFFFFF, best = 0, b = bl * 17;
            for (k = 0; k < nc; k++) {
                int d = cb[k] - b;
                d = d * d * 2 + rg[k];
                if (d < bd) { bd = d; best = no[k]; }
            }
            *out++ = best;
        }
    }
    return 1;
}

/* CopyBits, 8 bits, not scaled, one rectangle. how: $100 leave out what is the background (bits 16-23), $200
 * from the last row to the first; cm: colour map or 0. In a plain copy a row may overlap itself (memmove) */
static int copy(int how, u8 *d, int drb, const u8 *s, int srb, int w, int h, const u8 *cm)
{
    int bk = how >> 16 & 255, i;
    if (how & 0x200) { d += drb * (h - 1); s += srb * (h - 1); drb = -drb; srb = -srb; }
    for (; h > 0; h--, d += drb, s += srb) {
        if (how & 0x100) {
            if (cm) for (i = 0; i < w; i++) { int v = cm[s[i]]; if (v != bk) d[i] = v; }
            else for (i = 0; i < w; i++) { int v = s[i]; if (v != bk) d[i] = v; }
        } else if (cm) for (i = 0; i < w; i++) d[i] = cm[s[i]];
        else if ((unsigned long)(d - s) >= (unsigned long)w) {
            for (i = 0; i + 16 <= w; i += 16) {
                u32 *q = (u32 *)(d + i); const u32 *p = (const u32 *)(s + i);
                unsigned long x = p[0], y = p[1], z = p[2], v = p[3];
                q[0] = x; q[1] = y; q[2] = z; q[3] = v;
            }
            for (; i + 4 <= w; i += 4) *(u32 *)(d + i) = *(const u32 *)(s + i);
            for (; i < w; i++) d[i] = s[i];
        } else {
            for (i = w; i >= 4; i -= 4) *(u32 *)(d + i - 4) = *(const u32 *)(s + i - 4);
            for (; i > 0; i--) d[i - 1] = s[i - 1];
        }
    }
    return 1;
}

/* CopyBits, 8 bits, scaled, one rectangle. q: how (as in copy), to, its row length, width, height, from (the source rectangle's first pixel),
 * its row length, colour map or 0, how far the first pixel is from the destination rectangle's left and top, then the rectangles' widths and
 * heights, source and destination. Pixel x comes from x * sw / dw, the 68k's rounding */
static int stretch(const u32 *q)
{
    int how = q[0], drb = q[2], w = q[3], h = q[4], srb = q[6], bk = how >> 16 & 255, i, y, last = -1;
    u8 *d = P(q[1]); const u8 *s = P(q[5]), *cm = P(q[7]);
    unsigned long x0 = q[8], y0 = q[9], sw = q[10], dw = q[11], sh = q[12], dh = q[13], step = sw / dw, part = sw % dw, at = x0 * sw / dw, rest = x0 * sw % dw;
    for (y = 0; y < h; y++, d += drb) {
        int from = (y0 + y) * sh / dh;
        const u8 *p = s + from * srb + at;
        unsigned long r = rest;
        if (from == last && !(how & 0x100)) { copy(0, d, 0, d - drb, 0, w, 1, 0); continue; }
        last = from;
        if (dw == 2 * sw && !r && !(how & 0x100) && !(w & 1)) {         /* twice as wide */
            if (cm) for (i = 0; i < w; i += 2) d[i] = d[i + 1] = cm[*p++];
            else for (i = 0; i < w; i += 2) d[i] = d[i + 1] = *p++;
            continue;
        }
        for (i = 0; i < w; i++) {
            int v = cm ? cm[*p] : *p;
            if (!(how & 0x100) || v != bk) d[i] = v;
            p += step; r += part;
            if (r >= dw) { r -= dw; p++; }
        }
    }
    return 1;
}

/* a block of 32 pixels */
static inline int differs(const u8 *a, const u8 *b)
{
    const u32 *p = (const u32 *)a, *q = (const u32 *)b;
    return ((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]) | (p[4] ^ q[4]) | (p[5] ^ q[5]) | (p[6] ^ q[6]) | (p[7] ^ q[7])) != 0;
}

/* Runs of rows where a differs from b, the shadow, which then becomes the same: first row, the one after the
 * last, first block, the one after the last. Returns how many + 1; out[0..1] is the row to go on from when
 * there were more than max, the runs begin at out[2] */
static int runs(const u8 *a, u8 *b, int stride, int w, int h, unsigned short *out, int max)
{
    int y, y0 = -1, lo = 9999, hi = 0, n = 0, nb = w >> 5, i, j, k;
    for (y = 0; y <= h; y++) {
        const u8 *p = a + y * stride; const u8 *q = b + y * stride;
        i = nb;
        if (y < h) for (i = 0; i < nb && !differs(p + i * 32, q + i * 32); i++) ;
        if (i < nb) {
            for (j = nb - 1; j > i && !differs(p + j * 32, q + j * 32); j--) ;
            if (y0 < 0) y0 = y;
            if (i < lo) lo = i;
            if (j + 1 > hi) hi = j + 1;
        } else if (y0 >= 0) {
            unsigned short *o = out + 2 + 4 * n;
            for (k = y0; k < y; k++) copy(0, b + k * stride + lo * 32, 0, a + k * stride + lo * 32, 0, (hi - lo) * 32, 1, 0);
            o[0] = y0; o[1] = y; o[2] = lo; o[3] = hi;
            y0 = -1; lo = 9999; hi = 0;
            if (++n == max) { y++; break; }
        }
    }
    out[0] = 0; out[1] = y > h ? h : y;
    return n + 1;
}

/* n tiles of 8 rows: does their row 1 or 5 differ? */
static int sample(const u8 *a, const u8 *b, int stride, int w, int n, u8 *out)
{
    int t, k, i;
    for (t = 0; t < n; t++, a += 8 * stride, b += 8 * stride) {
        out[t] = 0;
        for (k = 1; k < 6 && !out[t]; k += 4)
            for (i = 0; i < w; i += 32) if (differs(a + k * stride + i, b + k * stride + i)) { out[t] = 1; break; }
    }
    return 1;
}
