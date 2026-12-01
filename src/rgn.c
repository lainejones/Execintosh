/* rgn.c - Execintosh: real QuickDraw regions. A region handle holds rgnSize, rgnBBox and, unless it
 * is a plain rectangle (rgnSize 10), inversion lines: for each y where the shape changes, the
 * y value, the x values where the inside/outside state flips, then $7FFF; the data ends with
 * $7FFF. Here a region is worked on as horizontal bands, each with a sorted list of x intervals.
 * Set operations (union, intersection, difference, xor) combine two band lists. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <stdlib.h>
#include <string.h>
#include "mac.h"
#include "rgn.h"

static Band *NewBands(int n) { return (Band *)malloc(sizeof(Band) * (n > 0 ? n : 1)); }

void RgnFree(RgnB *r) { if (r->b) free(r->b); r->b = 0; r->n = 0; }

/* decode a region handle */
int RgnDecode(ULONG h, RgnB *out)
{
    ULONG p;
    UWORD size;
    out->n = 0; out->b = 0;
    if (!h || !(p = RL(h))) return 0;
    size = RW(p);
    if (size <= 10) {                               /* rectangle (or empty) */
        WORD t = SW(p + 2), l = SW(p + 4), bo = SW(p + 6), r = SW(p + 8);
        if (bo <= t || r <= l) return 1;
        out->b = NewBands(1);
        out->b[0].t = t; out->b[0].b = bo; out->b[0].n = 2; out->b[0].x[0] = l; out->b[0].x[1] = r;
        out->n = 1;
        return 1;
    } else {
        /* walk the inversion lines; the current x set is kept as a sorted toggle list */
        WORD cur[MAXX];
        int nc = 0, cap = 16;
        ULONG q = p + 10, end = p + size;
        out->b = NewBands(cap);
        while (q + 2 <= end) {
            WORD y = SW(q), x;
            q += 2;
            if (y == 0x7FFF) break;
            if (out->n && out->b[out->n - 1].b == 0x7FFF) out->b[out->n - 1].b = y;   /* close the open band */
            while (q + 2 <= end && (x = SW(q)) != 0x7FFF) {             /* toggle x in cur */
                int i, j;
                q += 2;
                for (i = 0; i < nc && cur[i] < x; i++) ;
                if (i < nc && cur[i] == x) { for (j = i; j < nc - 1; j++) cur[j] = cur[j + 1]; nc--; }
                else if (nc < MAXX) { for (j = nc; j > i; j--) cur[j] = cur[j - 1]; cur[i] = x; nc++; }
            }
            q += 2;
            if (nc) {
                if (out->n == cap) { cap *= 2; out->b = (Band *)realloc(out->b, sizeof(Band) * cap); }
                out->b[out->n].t = y; out->b[out->n].b = 0x7FFF;
                out->b[out->n].n = nc; memcpy(out->b[out->n].x, cur, nc * sizeof(WORD));
                out->n++;
            }
        }
        if (out->n && out->b[out->n - 1].b == 0x7FFF) out->n--;          /* malformed: drop open band */
        return 1;
    }
}

/* merge adjacent bands with equal interval lists, drop empty bands */
static void Normalize(RgnB *r)
{
    int i, o = 0;
    for (i = 0; i < r->n; i++) {
        Band *b = &r->b[i];
        if (!b->n || b->b <= b->t) continue;
        if (o && r->b[o - 1].b == b->t && r->b[o - 1].n == b->n && !memcmp(r->b[o - 1].x, b->x, b->n * sizeof(WORD)))
            r->b[o - 1].b = b->b;
        else r->b[o++] = *b;
    }
    r->n = o;
}

/* encode into handle h (resized): at every band edge, emit the x values whose state changes */
static int SymDiff(const WORD *p, int np, const WORD *c, int nc, WORD *o)
{
    int a = 0, k = 0, n = 0;
    while (a < np || k < nc) {
        if (k >= nc || (a < np && p[a] < c[k])) o[n++] = p[a++];
        else if (a >= np || c[k] < p[a]) o[n++] = c[k++];
        else { a++; k++; }
    }
    return n;
}
void RgnEncode(const RgnB *r, ULONG h)
{
    ULONG p, q, len;
    WORD t = 0, l = 0, bo = 0, rt = 0, ys[1024];
    int i, j, ny = 0, pass;
    for (i = 0; i < r->n; i++) {
        const Band *b = &r->b[i];
        if (!i || b->t < t) t = b->t;
        if (!i || b->b > bo) bo = b->b;
        if (!i || b->x[0] < l) l = b->x[0];
        if (!i || b->x[b->n - 1] > rt) rt = b->x[b->n - 1];
        if (ny < 1022) { ys[ny++] = b->t; ys[ny++] = b->b; }
    }
    if (r->n == 0 || (r->n == 1 && r->b[0].n == 2)) {
        if (MMGetHandleSize(h) != 10) MMSetHandleSize(h, 10);
        p = RL(h);
        if (!r->n) t = l = bo = rt = 0;
        WW(p, 10); WW(p + 2, t); WW(p + 4, l); WW(p + 6, bo); WW(p + 8, rt);
        return;
    }
    for (i = 1; i < ny; i++) { WORD v = ys[i]; for (j = i; j > 0 && ys[j - 1] > v; j--) ys[j] = ys[j - 1]; ys[j] = v; }
    for (i = 0, j = 0; i < ny; i++) if (!j || ys[j - 1] != ys[i]) ys[j++] = ys[i];
    ny = j;
    len = 0;
    for (pass = 0; pass < 2; pass++) {
        const WORD *prev = 0;
        int np = 0;
        q = pass ? RL(h) + 10 : 0;
        len = 10;
        for (i = 0; i < ny; i++) {
            const WORD *cur = 0;
            int nc = 0, nt, k;
            WORD tog[2 * MAXX];
            for (k = 0; k < r->n; k++) if (ys[i] >= r->b[k].t && ys[i] < r->b[k].b) { cur = r->b[k].x; nc = r->b[k].n; break; }
            nt = SymDiff(prev, np, cur, nc, tog);
            if (nt) {
                len += 2 + 2 * nt + 2;
                if (pass) {
                    WW(q, ys[i]); q += 2;
                    for (k = 0; k < nt; k++) { WW(q, tog[k]); q += 2; }
                    WW(q, 0x7FFF); q += 2;
                }
            }
            prev = cur; np = nc;
        }
        len += 2;
        if (pass) WW(q, 0x7FFF);
        else if (MMSetHandleSize(h, len)) return;
    }
    p = RL(h);
    WW(p, len); WW(p + 2, t); WW(p + 4, l); WW(p + 6, bo); WW(p + 8, rt);
}

/* combine two interval lists */
static int Combine(const WORD *a, int na, const WORD *b, int nb, WORD *o, int op)
{
    WORD xs[4 * MAXX];
    int nx = 0, i = 0, j = 0, n = 0, k;
    /* all boundaries, sorted, unique */
    while (i < na || j < nb) {
        WORD v = (j >= nb || (i < na && a[i] <= b[j])) ? a[i] : b[j];
        if (i < na && a[i] == v) i++;
        if (j < nb && b[j] == v) j++;
        if (!nx || xs[nx - 1] != v) xs[nx++] = v;
    }
    {
        int inA = 0, inB = 0, was = 0;
        i = j = 0;
        for (k = 0; k < nx; k++) {
            int now;
            while (i < na && a[i] <= xs[k]) { inA = !inA; i++; }
            while (j < nb && b[j] <= xs[k]) { inB = !inB; j++; }
            switch (op) {
            case RGN_UNION: now = inA || inB; break;
            case RGN_SECT: now = inA && inB; break;
            case RGN_DIFF: now = inA && !inB; break;
            default: now = inA != inB; break;
            }
            if (now != was && n < MAXX) { o[n++] = xs[k]; was = now; }
        }
    }
    return n & ~1;
}

void RgnOp(const RgnB *a, const RgnB *b, RgnB *out, int op)
{
    WORD ys[1024];
    int ny = 0, i, j, k;
    /* band boundaries of both */
    for (k = 0; k < 2; k++) {
        const RgnB *r = k ? b : a;
        for (i = 0; i < r->n && ny < 1022; i++) { ys[ny++] = r->b[i].t; ys[ny++] = r->b[i].b; }
    }
    /* sort (insertion) and unique */
    for (i = 1; i < ny; i++) { WORD v = ys[i]; for (j = i; j > 0 && ys[j - 1] > v; j--) ys[j] = ys[j - 1]; ys[j] = v; }
    for (i = 0, j = 0; i < ny; i++) if (!j || ys[j - 1] != ys[i]) ys[j++] = ys[i];
    ny = j;
    out->b = NewBands(ny);
    out->n = 0;
    {
        int ia = 0, ib = 0;
        for (i = 0; i + 1 < ny; i++) {
            WORD t = ys[i], bo = ys[i + 1];
            const Band *ba = 0, *bb = 0;
            Band *o = &out->b[out->n];
            while (ia < a->n && a->b[ia].b <= t) ia++;
            while (ib < b->n && b->b[ib].b <= t) ib++;
            if (ia < a->n && a->b[ia].t <= t) ba = &a->b[ia];
            if (ib < b->n && b->b[ib].t <= t) bb = &b->b[ib];
            o->t = t; o->b = bo;
            o->n = Combine(ba ? ba->x : 0, ba ? ba->n : 0, bb ? bb->x : 0, bb ? bb->n : 0, o->x, op);
            if (o->n) out->n++;
        }
    }
    Normalize(out);
}

int RgnIsRect(ULONG h) { return !h || !RL(h) || RW(RL(h)) <= 10; }

/* the x intervals of row y (n values, pairs), or 0 */
int RgnRow(const RgnB *r, WORD y, const WORD **xs)
{
    int i;
    for (i = 0; i < r->n; i++)
        if (y >= r->b[i].t && y < r->b[i].b) { *xs = r->b[i].x; return r->b[i].n; }
    return 0;
}

int RgnContains(const RgnB *r, WORD v, WORD h)
{
    const WORD *xs;
    int n = RgnRow(r, v, &xs), i;
    for (i = 0; i + 1 < n; i += 2) if (h >= xs[i] && h < xs[i + 1]) return 1;
    return 0;
}

void RgnOffset(RgnB *r, WORD dv, WORD dh)
{
    int i, k;
    for (i = 0; i < r->n; i++) {
        r->b[i].t += dv; r->b[i].b += dv;
        for (k = 0; k < r->b[i].n; k++) r->b[i].x[k] += dh;
    }
}

/* BitMapToRegion: the set pixels of a 1-bit image (rows from base, rb bytes apart, covering
 * (t,l)-(bo,rt)). Each row's runs of 1 bits make a band; equal rows next to each other are merged.
 * Returns 0, or 1 when a row had more runs than a band holds (the extra ones are left out). */
int RgnFromBits(RgnB *r, const UBYTE *base, LONG rb, WORD t, WORD l, WORD bo, WORD rt)
{
    int cap = 16, y, x, w = rt - l, over = 0;
    r->n = 0;
    r->b = NewBands(cap);
    for (y = t; y < bo; y++) {
        const UBYTE *row = base + (LONG)(y - t) * rb;
        WORD xs[MAXX];
        int n = 0, in = 0;
        for (x = 0; x < w; x++) {
            int bit;
            if (!in && !(x & 7) && !row[x >> 3]) { x += 7; continue; }     /* a whole clear byte */
            bit = (row[x >> 3] >> (7 - (x & 7))) & 1;
            if (bit != in) {
                if (n < MAXX) xs[n++] = l + x; else over = 1;
                in = bit;
            }
        }
        if (in) { if (n < MAXX) xs[n++] = rt; else { n--; over = 1; } }
        if (n & 1) n--;
        if (!n) continue;
        if (r->n && r->b[r->n - 1].b == y && r->b[r->n - 1].n == n && !memcmp(r->b[r->n - 1].x, xs, n * sizeof(WORD))) {
            r->b[r->n - 1].b = y + 1;
            continue;
        }
        if (r->n == cap) { cap *= 2; r->b = (Band *)realloc(r->b, sizeof(Band) * cap); }
        r->b[r->n].t = y; r->b[r->n].b = y + 1; r->b[r->n].n = n;
        memcpy(r->b[r->n].x, xs, n * sizeof(WORD));
        r->n++;
    }
    return over;
}

void RgnFromRect(RgnB *r, WORD t, WORD l, WORD bo, WORD rt)
{
    r->n = 0;
    r->b = NewBands(1);
    if (bo <= t || rt <= l) return;
    r->b[0].t = t; r->b[0].b = bo; r->b[0].n = 2; r->b[0].x[0] = l; r->b[0].x[1] = rt;
    r->n = 1;
}
