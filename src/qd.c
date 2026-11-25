/* qd.c - Execintosh: QuickDraw (classic + Color QuickDraw subset, 8-bit chunky only).
 *
 * The main screen is a 640x480 8-bit chunky buffer in Amiga memory ("Screen"); the GDevice, its
 * PixMap and colour table are real Mac structures in the Mac heap, so code that looks inside them
 * (GetMainDevice -> gdPMap -> baseAddr) finds the frame buffer and writes pixels directly.
 *
 * Regions are kept as their bounding box for now (rgnSize 10); operations that would make a
 * non-rectangular region are approximated and logged once. Text is not drawn yet (widths are
 * estimated). Pictures are not drawn. */
#include <exec/exec.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdio.h>
#include "mac.h"
#include "rgn.h"

#define SCRW 640
#define SCRH 480

UBYTE *Screen;                      /* frame buffer, SCRW x SCRH */
ULONG MainGD;                       /* GDHandle */
static ULONG MainPM;                /* PixMapHandle */
static ULONG MainCT;                /* CTabHandle */
static ULONG CurGD;
static ULONG QDGlobals;             /* address of thePort in the A5 world */
ULONG CTSeed = 100;
int ClutLo = 0, ClutHi = 255;        /* device colours changed since the display last loaded them (display.c) */
static int MapFlush;                /* DisposeGWorld: forget the CopyBits colour-map cache */

#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))
#define BOOLRES(a, v) WW(a, (v) ? 0x0100 : 0)
#define DEREF(h) RL(h)

static int Once(const char *what)
{
    static const char *seen[64];
    int i;
    for (i = 0; i < 64 && seen[i]; i++)
        if (seen[i] == what) return 0;
    if (i < 64) seen[i] = what;
    Log("QuickDraw: %s (not done yet; logged once)\n", what);
    return 1;
}

/* ---- the thePort variable ---- */
static ULONG ThePort(void) { return QDGlobals ? RL(QDGlobals) : 0; }
static void SetThePort(ULONG p) { if (QDGlobals) WL(QDGlobals, p); }
void QDSetThePort(ULONG p) { SetThePort(p); }

/* ---- colour tables ---- */

static void DefaultClut(ULONG ct)
{
    static const UBYTE ramp[10] = { 0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11 };
    int i, r, g, b;
    WL(ct, 8); WW(ct + 4, 0x8000); WW(ct + 6, 255);  /* ctSeed, ctFlags (device), ctSize */
    for (i = 0; i < 256; i++) {
        ULONG e = ct + 8 + i * 8;
        UBYTE cr, cg, cb;
        if (i < 215) {
            r = i / 36; g = (i / 6) % 6; b = i % 6;
            cr = (5 - r) * 0x33; cg = (5 - g) * 0x33; cb = (5 - b) * 0x33;
        } else if (i < 255) {
            UBYTE v = ramp[(i - 215) % 10];
            int k = (i - 215) / 10;
            cr = (k == 0 || k == 3) ? v : 0;
            cg = (k == 1 || k == 3) ? v : 0;
            cb = (k == 2 || k == 3) ? v : 0;
        } else
            cr = cg = cb = 0;
        WW(e, i);
        WW(e + 2, cr * 0x101); WW(e + 4, cg * 0x101); WW(e + 6, cb * 0x101);
    }
}

static ULONG DevCT(void) { return DEREF(MainCT); }

/* device entries the Palette Manager animates (pmAnimated, AnimateEntry/AnimatePalette): colour matching
 * against the screen never picks them, as on the Mac - their colour changes under the pixel (SimCity's
 * tool highlight over water flickered through the water's animation colours) */
UBYTE ClutAnimated[256];
static ULONG DevCT(void);
/* nearest entry of colour table ct (a ColorTable, not a handle) */
int CtIdx(ULONG ct, UWORD r, UWORD g, UWORD b)
{
    int i, best = 0, n = RW(ct + 6) + 1, dev = ct == DevCT();
    LONG bd = 0x7FFFFFFF;
    if (n > 256) n = 256;
    /* like the Palette Manager: black is 255 and white is 0 when those entries still hold them */
    if (n == 256 && (r | g | b) < 0x100 && RW(ct + 8 + 255 * 8 + 2) < 0x100 && RW(ct + 8 + 255 * 8 + 4) < 0x100 && RW(ct + 8 + 255 * 8 + 6) < 0x100)
        return 255;
    if ((r & g & b) >= 0xFF00 && RW(ct + 10) >= 0xFF00 && RW(ct + 12) >= 0xFF00 && RW(ct + 14) >= 0xFF00)
        return 0;
    for (i = 0; i < n; i++) {
        ULONG e = ct + 8 + i * 8;
        LONG dr, dg, db, d;
        if (dev && ClutAnimated[i]) continue;
        dr = (RW(e + 2) >> 8) - (r >> 8); dg = (RW(e + 4) >> 8) - (g >> 8); db = (RW(e + 6) >> 8) - (b >> 8);
        d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return best;
}
/* nearest index in the main device's colour table */
int Color2Idx(UWORD r, UWORD g, UWORD b) { return CtIdx(DevCT(), r, g, b); }

static int OldColorIdx(LONG c)
{
    switch (c) {
    case 33: return 255;            /* black */
    case 30: return 0;              /* white */
    case 205: return 35;            /* red */
    case 341: return 185;           /* green */
    case 409: return 210;           /* blue */
    case 273: return 180;           /* cyan */
    case 137: return 30;            /* magenta */
    case 69: return 5;              /* yellow */
    }
    return 255;
}

/* ---- bitmaps / pixmaps ---- */

typedef struct { UBYTE *base; LONG rb; WORD top, left, bottom, right; int depth; ULONG ct; } Bits;

static void PixOf(ULONG pm, Bits *b)
{
    b->base = (UBYTE *)RL(pm);
    b->rb = RW(pm + 4) & 0x3FFF;
    b->top = SW(pm + 6); b->left = SW(pm + 8); b->bottom = SW(pm + 10); b->right = SW(pm + 12);
    b->depth = RW(pm + 32);
    b->ct = (RL(pm + 42) && RL(RL(pm + 42))) ? RL(RL(pm + 42)) : 0;
}

/* bm = BitMap, PixMap, or the portBits field of a CGrafPort */
static void BitsOf(ULONG bm, Bits *b)
{
    UWORD rbw = RW(bm + 4);
    if ((rbw & 0xC000) == 0xC000) { PixOf(DEREF(RL(bm)), b); return; }
    if (rbw & 0x8000) { PixOf(bm, b); return; }
    b->base = (UBYTE *)RL(bm);
    b->rb = rbw & 0x3FFF;
    b->top = SW(bm + 6); b->left = SW(bm + 8); b->bottom = SW(bm + 10); b->right = SW(bm + 12);
    b->depth = 1;
    b->ct = 0;
    if (b->base == Screen) {
        /* a BitMap on the screen memory (screenBits in an old GrafPort: SimCity 2000's newspaper
         * animation): Color QuickDraw draws it at the screen's depth. As 1 bit per pixel its frames
         * landed 8x squeezed at the left edge and stayed there */
        b->depth = 8;
        b->ct = DevCT();
        if (b->rb < b->right - b->left) b->rb = b->right - b->left;
    }
}

static int IsCPort(ULONG p) { return (RW(p + 6) & 0xC000) == 0xC000; }
static ULONG PortCT(ULONG p)
{
    if (p && IsCPort(p) && RL(p + 2) && RL(RL(p + 2))) {
        ULONG cth = RL(RL(RL(p + 2)) + 42);
        if (cth && RL(cth)) return RL(cth);
    }
    return DevCT();
}
int QDPortColor(UWORD r, UWORD g, UWORD b) { extern ULONG QDThePort(void); return CtIdx(PortCT(QDThePort()), r, g, b); }

/* ---- regions (bounding box only) ---- */

static ULONG NewRgnH(void)
{
    ULONG h = MMNewHandle(10, 1);
    if (h) WW(RL(h), 10);
    return h;
}
static void RgnSet(ULONG h, WORD t, WORD l, WORD b, WORD r)
{
    ULONG p;
    if (!h || !RL(h)) return;
    if (MMGetHandleSize(h) != 10) MMSetHandleSize(h, 10);
    p = RL(h);
    if (b <= t || r <= l) t = l = b = r = 0;
    WW(p, 10); WW(p + 2, t); WW(p + 4, l); WW(p + 6, b); WW(p + 8, r);
}
typedef struct { WORD t, l, b, r; } R4;
static void RgnBox(ULONG h, R4 *x)
{
    ULONG p = (h && RL(h)) ? RL(h) : 0;
    if (!p) { x->t = x->l = x->b = x->r = 0; return; }
    x->t = SW(p + 2); x->l = SW(p + 4); x->b = SW(p + 6); x->r = SW(p + 8);
}
static void RdRect(ULONG a, R4 *x) { x->t = SW(a); x->l = SW(a + 2); x->b = SW(a + 4); x->r = SW(a + 6); }
static int REmpty(const R4 *x) { return x->b <= x->t || x->r <= x->l; }
static void RSect(R4 *a, const R4 *b)
{
    if (b->t > a->t) a->t = b->t;
    if (b->l > a->l) a->l = b->l;
    if (b->b < a->b) a->b = b->b;
    if (b->r < a->r) a->r = b->r;
    if (REmpty(a)) a->t = a->l = a->b = a->r = 0;
}

/* ---- drawing core ---- */

/* the area of the port that may be drawn, in local coordinates */
static void PortClip(ULONG port, R4 *c)
{
    R4 v, k;
    Bits b;
    RdRect(port + 16, c);
    RgnBox(RL(port + 24), &v); RSect(c, &v);
    RgnBox(RL(port + 28), &k); RSect(c, &k);
    BitsOf(port + 2, &b);
    v.t = b.top; v.l = b.left; v.b = b.bottom; v.r = b.right;
    RSect(c, &v);
}

/* drawing clip: a rectangle, or a real region when visRgn, clipRgn or a mask is not a rectangle */
typedef struct { R4 box; int complex; RgnB rg; } Clip;
static void ClipAnd(RgnB *a, ULONG h)
{
    RgnB b, t;
    RgnDecode(h, &b);
    RgnOp(a, &b, &t, RGN_SECT);
    RgnFree(a); RgnFree(&b);
    *a = t;
}
static void ClipMake(Clip *c, ULONG port, const R4 *box, ULONG mask)
{
    R4 k;
    int cv = 0, cc = 0, cm = 0;
    c->box = *box; c->complex = 0; c->rg.n = 0; c->rg.b = 0;
    if (port) { PortClip(port, &k); RSect(&c->box, &k); cv = !RgnIsRect(RL(port + 24)); cc = !RgnIsRect(RL(port + 28)); }
    if (mask) { RgnBox(mask, &k); RSect(&c->box, &k); cm = !RgnIsRect(mask); }
    if ((cv || cc || cm) && !REmpty(&c->box)) {
        RgnFromRect(&c->rg, c->box.t, c->box.l, c->box.b, c->box.r);
        if (cv) ClipAnd(&c->rg, RL(port + 24));
        if (cc) ClipAnd(&c->rg, RL(port + 28));
        if (cm) ClipAnd(&c->rg, mask);
        c->complex = 1;
    }
}
/* the drawable spans of row y within [l, r): pairs in out, returns the count of values */
static int ClipSpans(const Clip *c, WORD y, WORD l, WORD r, WORD *out)
{
    if (l < c->box.l) l = c->box.l;
    if (r > c->box.r) r = c->box.r;
    if (y < c->box.t || y >= c->box.b || l >= r) return 0;
    if (!c->complex) { out[0] = l; out[1] = r; return 2; }
    {
        const WORD *xs;
        int n = RgnRow(&c->rg, y, &xs), i, m = 0;
        for (i = 0; i + 1 < n; i += 2) {
            WORD a = xs[i] > l ? xs[i] : l, b = xs[i + 1] < r ? xs[i + 1] : r;
            if (a < b) { out[m++] = a; out[m++] = b; }
        }
        return m;
    }
}
static void ClipFree(Clip *c) { if (c->complex) RgnFree(&c->rg); }

void ScreenDirty(int l, int t, int r, int b);
static int PortFg(ULONG port) { return IsCPort(port) ? (RL(port + 80) & 0xFF) : OldColorIdx(RL(port + 80)); }
static int PortBk(ULONG port) { return IsCPort(port) ? (RL(port + 84) & 0xFF) : OldColorIdx(RL(port + 84)); }

/* a pattern source: either 8 bytes of 1-bit pattern, or an 8-bit pixel pattern */
typedef struct { const UBYTE *bits; UBYTE *pix; LONG prb; int w, h; } Pat;

static void PatFromPixPat(ULONG pph, Pat *p)
{
    ULONG pp = DEREF(pph);
    p->bits = 0; p->pix = 0;
    if (RW(pp) == 1 && RL(pp + 2) && RL(pp + 6)) {
        ULONG pm = DEREF(RL(pp + 2));
        if (RW(pm + 32) == 8) {
            p->pix = (UBYTE *)DEREF(RL(pp + 6));
            p->prb = RW(pm + 4) & 0x3FFF;
            p->h = SW(pm + 10) - SW(pm + 6);
            p->w = SW(pm + 12) - SW(pm + 8);
            if (p->w > 0 && p->h > 0) return;
        }
        p->pix = 0;
    }
    p->bits = (const UBYTE *)(pp + 20);
}
enum { PEN, BACK, FILL };
static void PortPat(ULONG port, int which, Pat *p)
{
    static const int off[3] = { 58, 32, 40 };
    if (IsCPort(port)) {
        ULONG h = RL(port + (which == FILL ? 62 : off[which]));
        if (h && RL(h)) { PatFromPixPat(h, p); return; }
        p->pix = 0;
        p->bits = (const UBYTE *)"\377\377\377\377\377\377\377\377";
        if (which == BACK) p->bits = (const UBYTE *)"\0\0\0\0\0\0\0\0";
        return;
    }
    p->pix = 0;
    p->bits = (const UBYTE *)(port + off[which]);
}

/* fill local rect (t,l,b,r) of port with a pattern in a pattern mode (8..15) */
static void FillAreaMask2(ULONG port, R4 rc, const Pat *pat, int mode, ULONG mask);
static void FillAreaMask(ULONG port, R4 rc, const Pat *pat, int mode, ULONG mask)
{
    unsigned long long t0 = ProfOn ? ProfNow() : 0;
    FillAreaMask2(port, rc, pat, mode, mask);
    if (ProfOn) Prof[PR_FILL] += ProfNow() - t0;
}
static void FillAreaMask2(ULONG port, R4 rc, const Pat *pat, int mode, ULONG mask)
{
    Clip cl;
    Bits b;
    int fg, bk, x, y, notp, si, ns;
    WORD sp[2 * MAXX];
    if (!port) return;
    BitsOf(port + 2, &b);
    if (b.depth == 1) {                                 /* 1-bit bitmap (masks): set bit = black */
        ClipMake(&cl, port, &rc, mask);
        rc = cl.box;
        mode &= 0x3F;
        notp = mode >= 12;
        mode = 8 + (mode & 3);
        for (y = rc.t; y < rc.b; y++)
        for (ns = ClipSpans(&cl, y, rc.l, rc.r, sp), si = 0; si < ns; si += 2)
            for (x = sp[si]; x < sp[si + 1]; x++) {
                int px = x - b.left, on;
                UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (px >> 3), bit = 0x80 >> (px & 7);
                if (pat->pix) on = pat->pix[((y - b.top) % pat->h) * pat->prb + (px % pat->w)] != 0;
                else on = (pat->bits[(y - b.top) & 7] >> (7 - (px & 7))) & 1;
                on ^= notp;
                switch (mode) {
                case 8: if (on) *d |= bit; else *d &= ~bit; break;
                case 9: if (on) *d |= bit; break;
                case 10: if (on) *d ^= bit; break;
                case 11: if (on) *d &= ~bit; break;
                }
            }
        ClipFree(&cl);
        return;
    }
    if (b.depth != 8) { Once("drawing into non-8-bit pixmaps"); return; }
    ClipMake(&cl, port, &rc, mask);
    rc = cl.box;
    if (REmpty(&rc)) { ClipFree(&cl); return; }
    if (b.base == Screen) ScreenDirty(rc.l - b.left, rc.t - b.top, rc.r - b.left, rc.b - b.top);
    fg = PortFg(port); bk = PortBk(port);
    { extern int TraceOn; static int nb; if (TraceOn && b.base == Screen && rc.b > 475 && nb < 12) { void CurTrapLog(const char *); char m[120]; nb++;
        sprintf(m, "fill (%d,%d)-(%d,%d) mode %d fg %d rgb %04X %04X %04X bk %d", rc.l, rc.t, rc.r, rc.b, mode, fg,
            IsCPort(port) ? RW(port + 36) : 0, IsCPort(port) ? RW(port + 38) : 0, IsCPort(port) ? RW(port + 40) : 0, bk); CurTrapLog(m); } }
    mode &= 0x3F;
    notp = mode >= 12;
    mode = 8 + (mode & 3);
    for (y = rc.t; y < rc.b; y++)
    for (ns = ClipSpans(&cl, y, rc.l, rc.r, sp), si = 0; si < ns; si += 2) {
        UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (sp[si] - b.left);
        int py = (y - b.top) & 7;
        for (x = sp[si]; x < sp[si + 1]; x++, d++) {
            int on, px = (x - b.left);
            UBYTE col;
            if (pat->pix) {
                col = pat->pix[((y - b.top) % pat->h) * pat->prb + (px % pat->w)];
                if (mode == 8) { *d = col; continue; }
                on = col != 0;
            } else
                on = (pat->bits[py] >> (7 - (px & 7))) & 1;
            on ^= notp;
            switch (mode) {
            case 8: *d = on ? fg : bk; break;               /* patCopy */
            case 9: if (on) *d = fg; break;                 /* patOr */
            case 10: if (on) *d ^= 0xFF; break;             /* patXor */
            case 11: if (on) *d = bk; break;                /* patBic */
            }
        }
    }
    ClipFree(&cl);
}
static void FillArea(ULONG port, R4 rc, const Pat *pat, int mode) { FillAreaMask(port, rc, pat, mode, 0); }

static void PaintR(R4 r) { Pat p; ULONG port = ThePort(); if (!port) return; PortPat(port, PEN, &p); FillArea(port, r, &p, SW(port + 56)); }
static void EraseR(R4 r) { Pat p; ULONG port = ThePort(); if (!port) return; PortPat(port, BACK, &p); FillArea(port, r, &p, 8); }
static void InvertR(R4 r)
{
    static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    Pat p = { all, 0, 0, 0, 0 };
    FillArea(ThePort(), r, &p, 10);
}
static void FillR(R4 r, ULONG pat8)
{
    Pat p = { (const UBYTE *)pat8, 0, 0, 0, 0 };
    FillArea(ThePort(), r, &p, 8);
}
static int RgnRecording;
static RgnB RecRgn;
static void RecShape(R4 r, int ow, int oh);
static void FrameR(R4 r)
{
    ULONG port = ThePort();
    WORD pw, ph;
    R4 e;
    if (!port || REmpty(&r)) return;
    if (RgnRecording) { RecShape(r, 0, 0); return; }
    ph = SW(port + 52); pw = SW(port + 54);
    if (pw <= 0 || ph <= 0 || SW(port + 66) < 0) return;
    if (r.r - r.l <= 2 * pw || r.b - r.t <= 2 * ph) { PaintR(r); return; }
    e = r; e.b = r.t + ph; PaintR(e);
    e = r; e.t = r.b - ph; PaintR(e);
    e = r; e.t = r.t + ph; e.b = r.b - ph; e.r = r.l + pw; PaintR(e);
    e.l = r.r - pw; e.r = r.r; PaintR(e);
}

/* line from the pen location to (v,h), moving the pen (and adding to an open polygon) */
static ULONG PolyH;
static void PolyLine(WORD v0, WORD h0, WORD v, WORD h);
static void LineToPt(WORD v, WORD h)
{
    ULONG port = ThePort();
    WORD v0, h0, pw, ph;
    int dx, dy, sx, sy, err;
    if (!port) return;
    v0 = SW(port + 48); h0 = SW(port + 50);
    WW(port + 48, v); WW(port + 50, h);
    if (PolyH) PolyLine(v0, h0, v, h);
    ph = SW(port + 52); pw = SW(port + 54);
    if (pw <= 0 || ph <= 0 || SW(port + 66) < 0) return;
    if (v0 == v || h0 == h) {           /* straight: one rectangle */
        R4 r;
        r.t = v0 < v ? v0 : v; r.b = (v0 > v ? v0 : v) + ph;
        r.l = h0 < h ? h0 : h; r.r = (h0 > h ? h0 : h) + pw;
        PaintR(r);
        return;
    }
    dx = h > h0 ? h - h0 : h0 - h; dy = v > v0 ? v - v0 : v0 - v;
    sx = h0 < h ? 1 : -1; sy = v0 < v ? 1 : -1;
    err = dx - dy;
    for (;;) {
        R4 r;
        int e2;
        r.t = v0; r.l = h0; r.b = v0 + ph; r.r = h0 + pw;
        PaintR(r);
        if (v0 == v && h0 == h) break;
        e2 = 2 * err;
        if (e2 > -dy) { err -= dy; h0 += sx; }
        if (e2 < dx) { err += dx; v0 += sy; }
    }
}

/* ---- CopyBits ---- */

int CopyBitsDebug;
static void QDCopyBits2(ULONG srcbm, ULONG dstbm, ULONG srcr, ULONG dstr, int mode, ULONG mask);
void QDCopyBits(ULONG srcbm, ULONG dstbm, ULONG srcr, ULONG dstr, int mode, ULONG mask)
{
    unsigned long long t0 = ProfOn ? ProfNow() : 0;
    QDCopyBits2(srcbm, dstbm, srcr, dstr, mode, mask);
    if (ProfOn) Prof[PR_COPYBITS] += ProfNow() - t0;
}
static void QDCopyBits2(ULONG srcbm, ULONG dstbm, ULONG srcr, ULONG dstr, int mode, ULONG mask)
{
    Bits s, d;
    R4 sr, dr, c, k;
    LONG sw, sh, dw, dh, x, y;
    ULONG port = ThePort();
    int fg, bk, transp, si, ns;
    const UBYTE *cm;
    Clip cl;
    WORD sp[2 * MAXX];
    BitsOf(srcbm, &s);
    BitsOf(dstbm, &d);
    RdRect(srcr, &sr);
    RdRect(dstr, &dr);
    if (REmpty(&sr) || REmpty(&dr)) return;
    if (d.depth != 8) { Once("CopyBits to a non-8-bit destination"); return; }
    if (s.depth != 8 && s.depth != 1) { Once("CopyBits from a 2/4/16/32-bit source"); return; }
    sw = sr.r - sr.l; sh = sr.b - sr.t; dw = dr.r - dr.l; dh = dr.b - dr.t;
    /* clip: destination bounds, the current port's clip if drawing into its bits, the mask */
    c.t = d.top; c.l = d.left; c.b = d.bottom; c.r = d.right;
    k = dr; RSect(&k, &c);
    {
        Bits pb;
        int own = 0;
        if (port) { BitsOf(port + 2, &pb); own = pb.base == d.base; }
        ClipMake(&cl, own ? port : 0, &k, mask);
        k = cl.box;
    }
    if (d.base == Screen) ScreenDirty(k.l - d.left, k.t - d.top, k.r - d.left, k.b - d.top);
    { extern int TraceOn; static int nb; if (TraceOn && d.base == Screen && k.b > 475 && k.t < k.b && nb < 12) { void CurTrapLog(const char *); char m[120]; nb++;
        sprintf(m, "copybits to (%d,%d)-(%d,%d) mode %d", k.l, k.t, k.r, k.b, mode); CurTrapLog(m); } }
    if (CopyBitsDebug > 0) {
        CopyBitsDebug--;
        Log("CopyBits d(%d,%d,%d,%d) s(%d,%d,%d,%d) %d-bit->%d-bit dstbase %s mode %d mask %s -> clip (%d,%d,%d,%d)\n",
            dr.t, dr.l, dr.b, dr.r, sr.t, sr.l, sr.b, sr.r, s.depth, d.depth,
            d.base == Screen ? "screen" : "other", mode, mask ? "yes" : "no", k.t, k.l, k.b, k.r);
    }
    fg = port ? PortFg(port) : 255;
    bk = port ? PortBk(port) : 0;
    mode &= ~64;                                    /* ditherCopy */
    transp = (mode == 36);
    if (mode != 0 && mode != 1 && mode != 3 && mode != 2 && !transp && mode != 4 && mode != 8) {
        Once("CopyBits mode other than srcCopy/srcOr/srcXor/srcBic/transparent");
        mode = 0;
    }
    {
        /* colour mapping when source and destination have different colour tables */
        static ULONG mcs, mcd, mhs, mhd;
        static UBYTE cmap[256];
        static int ident = 1;
        cm = 0;
        if (MapFlush) { mcs = mcd = 0; MapFlush = 0; }
        /* like the Mac: equal ctSeeds mean the pixels are already right for the destination */
        if (s.depth == 8 && s.ct && d.ct && s.ct != d.ct && RL(s.ct) != RL(d.ct)) {
            ULONG hs = RL(s.ct), hd = RL(d.ct), i;
            int ns2 = RW(s.ct + 6) + 1, nd2 = RW(d.ct + 6) + 1;
            if (ns2 > 256) ns2 = 256;
            if (nd2 > 256) nd2 = 256;
            if (RW(s.ct + 4) & 0xC000) hd = 0;          /* an index table does not depend on the destination */
            if (s.ct != mcs || d.ct != mcd || hs != mhs || hd != mhd) {
                mcs = s.ct; mcd = d.ct; mhs = hs; mhd = hd;
                { extern int TraceOn; static int nl; if (TraceOn && nl < 40) { nl++; Log("CopyBits map: src ct $%08lX seed %ld fl %04X v %d,%d,%d (%d) -> dst ct $%08lX seed %ld fl %04X (%d)\n", s.ct, RL(s.ct), RW(s.ct + 4), RW(s.ct + 8), RW(s.ct + 16), RW(s.ct + 8 + 100 * 8), ns2, d.ct, RL(d.ct), RW(d.ct + 4), nd2); } }
                ident = 1;
                for (i = 0; i < 256; i++) {
                    if ((int)i < ns2 && (RW(s.ct + 4) & 0xC000))
                        cmap[i] = RW(s.ct + 8 + i * 8);         /* index table: the value field is the device index */
                    else if ((int)i < ns2) {
                        ULONG e = s.ct + 8 + i * 8, de = d.ct + 8 + i * 8;
                        if ((int)i < nd2 && RW(e + 2) == RW(de + 2) && RW(e + 4) == RW(de + 4) && RW(e + 6) == RW(de + 6))
                            cmap[i] = i;
                        else cmap[i] = CtIdx(d.ct, RW(e + 2), RW(e + 4), RW(e + 6));
                    } else cmap[i] = i;
                    if (cmap[i] != i) ident = 0;
                }
            }
            if (!ident) cm = cmap;
        }
    }
    if (s.depth == 8 && sw == dw && sh == dh && (mode == 0 || mode == 8 || transp)) {
        /* fast path: no scaling, 8-bit source: whole spans at a time. Within one bitmap (ScrollRect,
         * SimCity 2000 scrolling its map) rows go bottom-up when the copy moves down and spans use
         * memmove, or the copy reads rows it has already overwritten (smeared map) */
        int up = s.base == d.base && dr.t > sr.t;
        for (y = up ? k.b - 1 : k.t; up ? y >= k.t : y < k.b; y += up ? -1 : 1) {
            LONG syy = sr.t + (y - dr.t);
            const UBYTE *srow;
            if (syy < s.top || syy >= s.bottom) continue;
            srow = s.base + (syy - s.top) * s.rb;
            for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
                LONG x0 = sp[si], x1 = sp[si + 1], sx0 = sr.l + (x0 - dr.l), n;
                UBYTE *dp;
                const UBYTE *sp8;
                if (sx0 < s.left) { x0 += s.left - sx0; sx0 = s.left; }
                if (sx0 + (x1 - x0) > s.right) x1 = x0 + (s.right - sx0);
                n = x1 - x0;
                if (n <= 0) continue;
                dp = d.base + (y - d.top) * d.rb + (x0 - d.left);
                sp8 = srow + (sx0 - s.left);
                if (transp) {
                    if (cm) { while (n--) { UBYTE v = cm[*sp8++]; if (v != bk) *dp = v; dp++; } }
                    else { while (n--) { UBYTE v = *sp8++; if (v != bk) *dp = v; dp++; } }
                } else if (cm) { while (n--) *dp++ = cm[*sp8++]; }
                else memmove(dp, sp8, n);
            }
        }
        ClipFree(&cl);
        return;
    }
    for (y = k.t; y < k.b; y++)
    for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
        LONG syy = sr.t + (sh == dh ? (y - dr.t) : ((y - dr.t) * sh) / dh);
        UBYTE *dp = d.base + (y - d.top) * d.rb + (sp[si] - d.left);
        UBYTE *srow;
        if (syy < s.top || syy >= s.bottom) continue;
        srow = s.base + (syy - s.top) * s.rb;
        for (x = sp[si]; x < sp[si + 1]; x++, dp++) {
            LONG sx = sr.l + (sw == dw ? (x - dr.l) : ((x - dr.l) * sw) / dw);
            UBYTE v;
            int on;
            if (sx < s.left || sx >= s.right) continue;
            if (s.depth == 8) {
                v = srow[sx - s.left];
                if (cm) v = cm[v];
                switch (mode) {
                case 0: case 8: *dp = v; break;
                case 1: if (v) *dp = v; break;                      /* srcOr: white (0) leaves the destination */
                case 2: *dp ^= v; break;
                case 3: if (v) *dp = bk; break;
                case 4: *dp = ~v; break;
                default: if (v != bk) *dp = v; break;               /* transparent */
                }
            } else {
                on = (srow[(sx - s.left) >> 3] >> (7 - ((sx - s.left) & 7))) & 1;
                switch (mode) {
                case 0: case 8: *dp = on ? fg : bk; break;
                case 1: if (on) *dp = fg; break;
                case 2: if (on) *dp ^= 0xFF; break;
                case 3: if (on) *dp = bk; break;
                case 4: *dp = on ? bk : fg; break;
                default: if (on) *dp = fg; break;
                }
            }
        }
    }
    ClipFree(&cl);
}

/* ---- ports ---- */

#define OURPP 0x574D7070UL                  /* 'WMpp' */
/* free what a port owns: regions, and for a colour port its PixMap record, grafVars and the
 * patterns it made itself (not ones the program gave it, not the colour table) */
void QDFreePortParts(ULONG p, int pixmap)
{
    static const int pat[3] = { 32, 58, 62 };
    int i;
    if (!p) return;
    if (RL(p + 24)) MMDisposeHandle(RL(p + 24));
    if (RL(p + 28)) MMDisposeHandle(RL(p + 28));
    WL(p + 24, 0); WL(p + 28, 0);
    if (!IsCPort(p)) return;
    for (i = 0; i < 3; i++) {
        ULONG h = RL(p + pat[i]);
        if (h && RL(h) && RL(RL(h) + 16) == OURPP) { MMDisposeHandle(h); WL(p + pat[i], 0); }
    }
    if (RL(p + 8)) { MMDisposeHandle(RL(p + 8)); WL(p + 8, 0); }
    if (pixmap && RL(p + 2)) { MMDisposeHandle(RL(p + 2)); WL(p + 2, 0); }
}
static ULONG NewPixPatOld(const UBYTE *bits)
{
    ULONG h = MMNewHandle(28, 1), p;
    if (!h) return 0;
    p = RL(h);
    memcpy((void *)(p + 20), bits, 8);
    WL(p + 16, OURPP);                      /* (patXMap: marks it as made by a port, freed with it) */
    return h;
}
static void SetPixPatBits(ULONG h, const UBYTE *bits)
{
    if (h && RL(h)) { WW(RL(h), 0); memcpy((void *)(RL(h) + 20), bits, 8); }
}

static const UBYTE PatBlack[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
static const UBYTE PatWhite[8] = { 0 };

static ULONG NewPixMapH(void)
{
    ULONG h = MMNewHandle(50, 1), pm;
    if (!h) return 0;
    pm = RL(h);
    WW(pm + 4, 0x8000);
    WW(pm + 22, 72); WW(pm + 26, 72);       /* hRes, vRes (Fixed 72.0: high word) */
    WW(pm + 32, 8); WW(pm + 34, 1); WW(pm + 36, 8);
    WL(pm + 42, MainCT);
    return h;
}

static void InitColorPort(ULONG p)
{
    ULONG pmh = RL(p + 2), pm;
    if (!pmh) { pmh = NewPixMapH(); WL(p + 2, pmh); }
    pm = RL(pmh);
    memcpy((void *)pm, (void *)DEREF(RL(DEREF(MainGD) + 22)), 50);
    /* a new port starts at the screen's top left whatever the device PixMap's bounds say (a program
     * that used the device's own PixMap in a port and moved its origin leaves them shifted) */
    if (SW(pm + 6) || SW(pm + 8)) {
        static int n;
        if (n++ < 4) Log("OpenCPort: screen device PixMap bounds were moved to (%d,%d); new port starts at (0,0)\n", -SW(pm + 8), -SW(pm + 6));
    }
    WW(pm + 6, 0); WW(pm + 8, 0); WW(pm + 10, SCRH); WW(pm + 12, SCRW);
    WW(p, 0);
    WW(p + 6, 0xC000);
    WL(p + 8, MMNewHandle(16, 1));          /* grafVars */
    WW(p + 12, 0); WW(p + 14, 0);
    WW(p + 16, 0); WW(p + 18, 0); WW(p + 20, SCRH); WW(p + 22, SCRW);
    if (!RL(p + 24)) WL(p + 24, NewRgnH());
    RgnSet(RL(p + 24), 0, 0, SCRH, SCRW);
    if (!RL(p + 28)) WL(p + 28, NewRgnH());
    RgnSet(RL(p + 28), -32767, -32767, 32767, 32767);
    WL(p + 32, NewPixPatOld(PatWhite));
    WW(p + 36, 0); WW(p + 38, 0); WW(p + 40, 0);
    WW(p + 42, 0xFFFF); WW(p + 44, 0xFFFF); WW(p + 46, 0xFFFF);
    WL(p + 48, 0);
    WW(p + 52, 1); WW(p + 54, 1);
    WW(p + 56, 8);
    WL(p + 58, NewPixPatOld(PatBlack));
    WL(p + 62, NewPixPatOld(PatBlack));
    WW(p + 66, 0);
    WW(p + 68, 0); WB(p + 70, 0); WB(p + 71, 0); WW(p + 72, 1); WW(p + 74, 0);
    WL(p + 76, 0);
    WL(p + 80, 255); WL(p + 84, 0);
    WW(p + 88, 0); WW(p + 90, 0);
    WL(p + 92, 0); WL(p + 96, 0); WL(p + 100, 0); WL(p + 104, 0);
    SetThePort(p);
}

static void InitOldPort(ULONG p)
{
    WW(p, 0);
    WL(p + 2, (ULONG)Screen); WW(p + 6, SCRW);
    WW(p + 8, 0); WW(p + 10, 0); WW(p + 12, SCRH); WW(p + 14, SCRW);
    WW(p + 16, 0); WW(p + 18, 0); WW(p + 20, SCRH); WW(p + 22, SCRW);
    if (!RL(p + 24)) WL(p + 24, NewRgnH());
    RgnSet(RL(p + 24), 0, 0, SCRH, SCRW);
    if (!RL(p + 28)) WL(p + 28, NewRgnH());
    RgnSet(RL(p + 28), -32767, -32767, 32767, 32767);
    memcpy((void *)(p + 32), PatWhite, 8);
    memcpy((void *)(p + 40), PatBlack, 8);
    WL(p + 48, 0); WW(p + 52, 1); WW(p + 54, 1); WW(p + 56, 8);
    memcpy((void *)(p + 58), PatBlack, 8);
    WW(p + 66, 0); WW(p + 68, 0); WB(p + 70, 0); WW(p + 72, 1); WW(p + 74, 0); WL(p + 76, 0);
    WL(p + 80, 33); WL(p + 84, 30);
    WW(p + 88, 0); WW(p + 90, 0); WL(p + 92, 0); WL(p + 96, 0); WL(p + 100, 0); WL(p + 104, 0);
    SetThePort(p);
}

/* ---- traps ---- */

static void MakeDevice(void)
{
    ULONG gd, pm, ct;
    if (MainGD) return;
    Screen = AllocMem(SCRW * SCRH, MEMF_ANY | MEMF_CLEAR);
    MainCT = MMNewHandle(8 + 256 * 8, 1);
    MainPM = NewPixMapH();
    MainGD = MMNewHandle(62, 1);
    if (!Screen || !MainCT || !MainPM || !MainGD) Fatal("no memory for the screen");
    memset(Screen, 255, SCRW * SCRH);       /* index 255 is black in Mac colour tables: the parts the game never draws stay black */
    MMSetFlags(MainCT, MPF_LOCK, 0); MMSetFlags(MainPM, MPF_LOCK, 0); MMSetFlags(MainGD, MPF_LOCK, 0);
    ct = RL(MainCT);
    DefaultClut(ct);
    WL(ct, CTSeed);
    pm = RL(MainPM);
    WL(pm, (ULONG)Screen);
    WW(pm + 4, 0x8000 | SCRW);
    WW(pm + 6, 0); WW(pm + 8, 0); WW(pm + 10, SCRH); WW(pm + 12, SCRW);
    WL(pm + 42, MainCT);
    gd = RL(MainGD);
    WW(gd + 0, -1);                         /* gdRefNum */
    WW(gd + 4, 0);                          /* clutType */
    WL(gd + 6, MMNewHandle(16, 1));         /* gdITable (not used by us) */
    WW(gd + 10, 4);
    WW(gd + 20, 0x8000 | 0x2000 | 0x0800 | 0x0400 | 0x0001);   /* active, screen, main, ramInit, colour */
    WL(gd + 22, MainPM);
    WL(gd + 30, 0);
    WW(gd + 34, 0); WW(gd + 36, 0); WW(gd + 38, SCRH); WW(gd + 40, SCRW);
    WL(gd + 42, 0x80);                      /* gdMode: 8 bpp */
    CurGD = MainGD;
    WL(LM_MainDevice, MainGD);
    WL(LM_DeviceList, MainGD);
    WL(LM_TheGDevice, MainGD);
    WL(LM_ScrnBase, (ULONG)Screen);
}

static ULONG T_InitGraf(Regs *r, ULONG sp)
{
    ULONG gp = RL(sp);
    static const UBYTE arrow[68] = {
        0x00,0x00,0x40,0x00,0x60,0x00,0x70,0x00,0x78,0x00,0x7C,0x00,0x7E,0x00,0x7F,0x00,
        0x7F,0x80,0x7C,0x00,0x6C,0x00,0x46,0x00,0x06,0x00,0x03,0x00,0x03,0x00,0x00,0x00,
        0xC0,0x00,0xE0,0x00,0xF0,0x00,0xF8,0x00,0xFC,0x00,0xFE,0x00,0xFF,0x00,0xFF,0x80,
        0xFF,0xC0,0xFF,0xE0,0xFE,0x00,0xEF,0x00,0xCF,0x00,0x87,0x80,0x07,0x80,0x03,0x80,
        0x00,0x01,0x00,0x01 };
    static const UBYTE gray[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 };
    static const UBYTE ltgray[8] = { 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 };
    static const UBYTE dkgray[8] = { 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD };
    MakeDevice();
    QDGlobals = gp;
    WL(MacA5, gp);
    WL(gp, 0);
    memcpy((void *)(gp - 8), PatWhite, 8);
    memcpy((void *)(gp - 16), PatBlack, 8);
    memcpy((void *)(gp - 24), gray, 8);
    memcpy((void *)(gp - 32), ltgray, 8);
    memcpy((void *)(gp - 40), dkgray, 8);
    memcpy((void *)(gp - 108), arrow, 68);
    WL(gp - 122, (ULONG)Screen); WW(gp - 118, SCRW);
    WW(gp - 116, 0); WW(gp - 114, 0); WW(gp - 112, SCRH); WW(gp - 110, SCRW);
    WL(gp - 126, 1);
    WB(LM_QDExist, 0);
    Log("InitGraf: QuickDraw globals at $%08lX, screen %dx%d at $%08lX\n", gp, SCRW, SCRH, (ULONG)Screen);
    return sp + 4;
}

static ULONG T_OpenPort(Regs *r, ULONG sp) { ULONG p = RL(sp); WL(p + 24, 0); WL(p + 28, 0); InitOldPort(p); return sp + 4; }
static ULONG T_InitPort(Regs *r, ULONG sp) { InitOldPort(RL(sp)); return sp + 4; }
static ULONG T_OpenCPort(Regs *r, ULONG sp) { ULONG p = RL(sp); WL(p + 2, 0); WL(p + 24, 0); WL(p + 28, 0); InitColorPort(p); return sp + 4; }
static ULONG T_InitCPort(Regs *r, ULONG sp) { InitColorPort(RL(sp)); return sp + 4; }
static ULONG T_ClosePort(Regs *r, ULONG sp)
{
    QDFreePortParts(RL(sp), 0);
    return sp + 4;
}
static ULONG T_SetPort(Regs *r, ULONG sp) { SetThePort(RL(sp)); return sp + 4; }
static ULONG T_GetPort(Regs *r, ULONG sp) { WL(RL(sp), ThePort()); return sp + 4; }
static ULONG T_SetPortBits(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (p && !IsCPort(p)) memcpy((void *)(p + 2), (void *)RL(sp), 14);
    else if (p) Once("SetPortBits on a colour port");
    return sp + 4;
}
static ULONG T_PortSize(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    WW(p + 20, SW(p + 16) + SW(sp)); WW(p + 22, SW(p + 18) + SW(sp + 2));
    return sp + 4;
}
static void SetBoundsOrigin(ULONG p, WORD dv, WORD dh)
{
    ULONG b = IsCPort(p) ? DEREF(RL(p + 2)) + 6 : p + 8;
    WW(b, SW(b) + dv); WW(b + 2, SW(b + 2) + dh); WW(b + 4, SW(b + 4) + dv); WW(b + 6, SW(b + 6) + dh);
}
static ULONG T_SetOrigin(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    WORD v = SW(sp), h = SW(sp + 2), dv = v - SW(p + 16), dh = h - SW(p + 18);
    WW(p + 16, v); WW(p + 18, h); WW(p + 20, SW(p + 20) + dv); WW(p + 22, SW(p + 22) + dh);
    SetBoundsOrigin(p, dv, dh);
    {   /* the visRgn moves with it */
        R4 x; RgnBox(RL(p + 24), &x);
        if (!REmpty(&x)) RgnSet(RL(p + 24), x.t + dv, x.l + dh, x.b + dv, x.r + dh);
    }
    return sp + 4;
}
static ULONG T_MovePortTo(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    WORD v = SW(sp), h = SW(sp + 2);
    ULONG b = IsCPort(p) ? DEREF(RL(p + 2)) + 6 : p + 8;
    WORD w = SW(b + 6) - SW(b + 2), hh = SW(b + 4) - SW(b);
    WW(b, -v + SW(p + 16)); WW(b + 2, -h + SW(p + 18)); WW(b + 4, SW(b) + hh); WW(b + 6, SW(b + 2) + w);
    return sp + 4;
}
static ULONG T_ClipRect(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), a = RL(sp);
    RgnSet(RL(p + 28), SW(a), SW(a + 2), SW(a + 4), SW(a + 6));
    return sp + 4;
}
static void CopyRgnH(ULONG s, ULONG d)
{
    ULONG n;
    if (!s || !RL(s) || !d) return;
    n = RW(RL(s));
    if (n < 10) n = 10;
    if (MMSetHandleSize(d, n)) return;
    memcpy((void *)RL(d), (void *)RL(s), n);
}
static ULONG T_SetClip(Regs *r, ULONG sp) { CopyRgnH(RL(sp), RL(ThePort() + 28)); return sp + 4; }
static ULONG T_GetClip(Regs *r, ULONG sp) { CopyRgnH(RL(ThePort() + 28), RL(sp)); return sp + 4; }

static ULONG T_PenSize(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 52, SW(sp)); WW(p + 54, SW(sp + 2)); return sp + 4; }
static ULONG T_PenMode(Regs *r, ULONG sp) { WW(ThePort() + 56, SW(sp)); return sp + 2; }
static ULONG T_PenPat(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (IsCPort(p)) SetPixPatBits(RL(p + 58), (UBYTE *)RL(sp));
    else memcpy((void *)(p + 58), (void *)RL(sp), 8);
    return sp + 4;
}
static ULONG T_BackPat(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (IsCPort(p)) SetPixPatBits(RL(p + 32), (UBYTE *)RL(sp));
    else memcpy((void *)(p + 32), (void *)RL(sp), 8);
    return sp + 4;
}
static ULONG T_PenNormal(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    WW(p + 52, 1); WW(p + 54, 1); WW(p + 56, 8);
    if (IsCPort(p)) SetPixPatBits(RL(p + 58), PatBlack); else memcpy((void *)(p + 58), PatBlack, 8);
    return sp;
}
static ULONG T_HidePen(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 66, SW(p + 66) - 1); return sp; }
static ULONG T_ShowPen(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 66, SW(p + 66) + 1); return sp; }
static ULONG T_GetPen(Regs *r, ULONG sp) { WL(RL(sp), RL(ThePort() + 48)); return sp + 4; }
static ULONG T_GetPenState(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), s = RL(sp);
    WL(s, RL(p + 48)); WL(s + 4, RL(p + 52)); WW(s + 8, RW(p + 56));
    if (IsCPort(p)) { WL(s + 10, RL(p + 58)); WL(s + 14, 0); }
    else memcpy((void *)(s + 10), (void *)(p + 58), 8);
    return sp + 4;
}
static ULONG T_SetPenState(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), s = RL(sp);
    WL(p + 48, RL(s)); WL(p + 52, RL(s + 4)); WW(p + 56, RW(s + 8));
    if (IsCPort(p)) { if (RL(s + 10) && !RL(s + 14)) WL(p + 58, RL(s + 10)); }
    else memcpy((void *)(p + 58), (void *)(s + 10), 8);
    return sp + 4;
}
static ULONG T_MoveTo(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 48, SW(sp)); WW(p + 50, SW(sp + 2)); return sp + 4; }
static ULONG T_Move(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 48, SW(p + 48) + SW(sp)); WW(p + 50, SW(p + 50) + SW(sp + 2)); return sp + 4; }
static ULONG T_LineTo(Regs *r, ULONG sp) { LineToPt(SW(sp), SW(sp + 2)); return sp + 4; }
static ULONG T_Line(Regs *r, ULONG sp) { ULONG p = ThePort(); LineToPt(SW(p + 48) + SW(sp), SW(p + 50) + SW(sp + 2)); return sp + 4; }

static ULONG T_TextFont(Regs *r, ULONG sp) { WW(ThePort() + 68, SW(sp)); return sp + 2; }
/* TextFace(face): Pascal pushes the Style byte in the high byte of its word, C (StyleParameter, a short)
 * in the low byte - SimCity 2000's bold labels came out plain */
static ULONG T_TextFace(Regs *r, ULONG sp) { UWORD v = RW(sp); WB(ThePort() + 70, (v & 0xFF) ? v & 0x7F : (v >> 8) & 0x7F); return sp + 2; }
static ULONG T_TextMode(Regs *r, ULONG sp) { WW(ThePort() + 72, SW(sp)); return sp + 2; }
static ULONG T_TextSize(Regs *r, ULONG sp) { WW(ThePort() + 74, SW(sp)); return sp + 2; }
static ULONG T_SpaceExtra(Regs *r, ULONG sp) { WL(ThePort() + 76, RL(sp)); return sp + 4; }

/* text: rendered with Amiga fonts in text.c, plotted here */
int TextDraw(const UBYTE *s, int n);
int TextWidthOf(const UBYTE *s, int n);
void TextFontInfo(ULONG fi);

/* copy a 1-bit text mask (rows of rowbytes) to local (v,h) of port in the text mode */
void QDTextPlot(ULONG port, WORD v, WORD h, const UBYTE *mask, int w, int hgt, int rowbytes)
{
    R4 k;
    Bits b;
    Clip cl;
    int x, y, fg, bk, mode = SW(port + 72) & 7, si, ns;
    WORD sp[2 * MAXX];
    BitsOf(port + 2, &b);
    if (b.depth != 8) return;
    k.t = v; k.l = h; k.b = v + hgt; k.r = h + w;
    ClipMake(&cl, port, &k, 0);
    k = cl.box;
    if (b.base == Screen) ScreenDirty(k.l - b.left, k.t - b.top, k.r - b.left, k.b - b.top);
    fg = PortFg(port); bk = PortBk(port);
    for (y = k.t; y < k.b; y++)
    for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
        const UBYTE *mrow = mask + (y - v) * rowbytes;
        UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (sp[si] - b.left);
        for (x = sp[si]; x < sp[si + 1]; x++, d++) {
            int mx = x - h, on = (mrow[mx >> 3] >> (7 - (mx & 7))) & 1;
            switch (mode) {
            case 0: *d = on ? fg : bk; break;               /* srcCopy */
            case 2: if (on) *d ^= 0xFF; break;              /* srcXor */
            case 3: if (on) *d = bk; break;                 /* srcBic */
            default: if (on) *d = fg; break;                /* srcOr */
            }
        }
    }
    ClipFree(&cl);
}
/* an icon at local (v,h): w x hgt pixels, pix8 = 8-bit colour indices of the Mac's standard
 * palette (clut 8) or 0 for a 1-bit icon (black), mask = 1 bit per pixel (rowbytes mrb) */
static void Clut8RGB(int i, UWORD *r, UWORD *g, UWORD *b)
{
    static const UBYTE ramp[10] = { 0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11 };
    UWORD v;
    if (i < 215) { *r = (5 - i / 36) * 0x3333; *g = (5 - (i / 6) % 6) * 0x3333; *b = (5 - i % 6) * 0x3333; return; }
    if (i == 255) { *r = *g = *b = 0; return; }
    v = ramp[(i - 215) % 10] * 0x101;
    *r = *g = *b = 0;
    switch ((i - 215) / 10) { case 0: *r = v; break; case 1: *g = v; break; case 2: *b = v; break; default: *r = *g = *b = v; }
}
void QDPlotIcon(ULONG port, WORD v, WORD h, const UBYTE *pix8, const UBYTE *icon1, int irb, const UBYTE *mask, int mrb, int w, int hgt)
{
    R4 k;
    Bits b;
    Clip cl;
    int x, y, si, ns, map[256], i;
    WORD sp[2 * MAXX];
    BitsOf(port + 2, &b);
    if (b.depth != 8) return;
    for (i = 0; i < 256; i++) map[i] = -1;
    k.t = v; k.l = h; k.b = v + hgt; k.r = h + w;
    ClipMake(&cl, port, &k, 0);
    k = cl.box;
    if (b.base == Screen) ScreenDirty(k.l - b.left, k.t - b.top, k.r - b.left, k.b - b.top);
    for (y = k.t; y < k.b; y++)
    for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
        UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (sp[si] - b.left);
        int iy = y - v;
        for (x = sp[si]; x < sp[si + 1]; x++, d++) {
            int ix = x - h, c;
            if (!((mask[iy * mrb + (ix >> 3)] >> (7 - (ix & 7))) & 1)) continue;
            if (pix8) {
                c = pix8[iy * w + ix];
                if (map[c] < 0) { UWORD r, g, bb; Clut8RGB(c, &r, &g, &bb); map[c] = CtIdx(PortCT(port), r, g, bb); }
                *d = map[c];
            } else *d = ((icon1[iy * irb + (ix >> 3)] >> (7 - (ix & 7))) & 1) ? CtIdx(PortCT(port), 0, 0, 0) : CtIdx(PortCT(port), 0xFFFF, 0xFFFF, 0xFFFF);
        }
    }
    ClipFree(&cl);
}
/* a colour icon at local (v,h): idx = one byte per pixel (w x hgt), its colours from the
 * ColorTable record ct (ctSeed, ctFlags, ctSize, then value/r/g/b entries), drawn through the
 * 1-bit mask (rowbytes mrb) */
void QDPlotIconCT(ULONG port, WORD v, WORD h, const UBYTE *idx, ULONG ct, const UBYTE *mask, int mrb, int w, int hgt)
{
    R4 k;
    Bits b;
    Clip cl;
    int x, y, si, ns, map[256], i, n = ct ? SW(ct + 6) + 1 : 0, byidx = ct && (RW(ct + 4) & 0x8000);
    WORD sp[2 * MAXX];
    BitsOf(port + 2, &b);
    if (b.depth != 8 || !ct) return;
    for (i = 0; i < 256; i++) map[i] = -1;
    for (i = 0; i < n && i < 256; i++) {
        ULONG e = ct + 8 + 8 * i;
        int val = byidx ? i : (RW(e) & 0xFF);
        if (map[val] < 0) map[val] = CtIdx(PortCT(port), RW(e + 2), RW(e + 4), RW(e + 6));
    }
    k.t = v; k.l = h; k.b = v + hgt; k.r = h + w;
    ClipMake(&cl, port, &k, 0);
    k = cl.box;
    if (b.base == Screen) ScreenDirty(k.l - b.left, k.t - b.top, k.r - b.left, k.b - b.top);
    for (y = k.t; y < k.b; y++)
    for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
        UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (sp[si] - b.left);
        int iy = y - v;
        for (x = sp[si]; x < sp[si + 1]; x++, d++) {
            int ix = x - h, c;
            if (!((mask[iy * mrb + (ix >> 3)] >> (7 - (ix & 7))) & 1)) continue;
            c = map[idx[iy * w + ix]];
            if (c >= 0) *d = c;
        }
    }
    ClipFree(&cl);
}
static void DrawTxt(const UBYTE *s, int n)
{
    ULONG p = ThePort();
    int w;
    if (!p || n <= 0) return;
    w = SW(p + 66) >= 0 ? TextDraw(s, n) : TextWidthOf(s, n);
    WW(p + 50, SW(p + 50) + w);
}
/* TETextBox in any port (an offscreen GWorld too): erase the box, then the text in the port's font
 * and colours, word-wrapped to the box width; CR breaks a line; just 0 left, 1 centre, -1 right */
void QDTextBox(const UBYTE *s, LONG len, ULONG box, int just)
{
    ULONG p = ThePort();
    R4 b;
    WORD fi[4];
    int lh, y, i = 0;
    if (!p) return;
    RdRect(box, &b);
    EraseR(b);
    TextFontInfo((ULONG)fi);
    lh = fi[0] + fi[1] + fi[3];
    if (lh <= 0) lh = 12;
    for (y = b.t + fi[0]; i < len && y - fi[0] < b.b; y += lh) {
        int st = i, end = i, brk = -1, w;
        while (end < len && s[end] != '\r') {           /* the longest run that fits, broken at a space */
            if (TextWidthOf(s + st, end - st + 1) > b.r - b.l && end > st) break;
            if (s[end] == ' ') brk = end;
            end++;
        }
        if (end < len && s[end] != '\r' && brk > st) end = brk;
        w = TextWidthOf(s + st, end - st);
        WW(p + 48, y);
        WW(p + 50, just > 0 ? b.l + (b.r - b.l - w) / 2 : just < 0 ? b.r - w : b.l);
        DrawTxt(s + st, end - st);
        i = end;
        if (i < len && (s[i] == '\r' || s[i] == ' ')) i++;
    }
}
/* for TextEdit (te.c): erase / invert a rectangle, draw text at a point, in the current port */
void QDEraseRect(WORD t, WORD l, WORD b, WORD r) { R4 x; x.t = t; x.l = l; x.b = b; x.r = r; if (!REmpty(&x)) EraseR(x); }
void QDInvertRect(WORD t, WORD l, WORD b, WORD r) { R4 x; x.t = t; x.l = l; x.b = b; x.r = r; if (!REmpty(&x)) InvertR(x); }
void QDTextAt(WORD v, WORD h, const UBYTE *s, int n) { ULONG p = ThePort(); if (!p) return; WW(p + 48, v); WW(p + 50, h); DrawTxt(s, n); }
static ULONG T_DrawChar(Regs *r, ULONG sp) { UBYTE c = RB(sp + 1); DrawTxt(&c, 1); return sp + 2; }
static ULONG T_DrawString(Regs *r, ULONG sp) { UBYTE *s = (UBYTE *)RL(sp); DrawTxt(s + 1, s[0]); return sp + 4; }
static ULONG T_DrawText(Regs *r, ULONG sp) { DrawTxt((UBYTE *)RL(sp + 4) + SW(sp + 2), SW(sp)); return sp + 8; }
static ULONG T_CharWidth(Regs *r, ULONG sp) { UBYTE c = RB(sp + 1); WW(sp + 2, TextWidthOf(&c, 1)); return sp + 2; }
static ULONG T_StringWidth(Regs *r, ULONG sp) { UBYTE *s = (UBYTE *)RL(sp); WW(sp + 4, TextWidthOf(s + 1, s[0])); return sp + 4; }
static ULONG T_TextWidth(Regs *r, ULONG sp) { WW(sp + 8, TextWidthOf((UBYTE *)RL(sp + 4) + SW(sp + 2), SW(sp))); return sp + 8; }
static ULONG T_GetFontInfo(Regs *r, ULONG sp) { TextFontInfo(RL(sp)); return sp + 4; }

/* rectangles */
static void RArg(ULONG a, R4 *x) { RdRect(a, x); }
static ULONG T_PaintRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); PaintR(x); return sp + 4; }
static ULONG T_EraseRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); EraseR(x); return sp + 4; }
static ULONG T_InvertRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); InvertR(x); return sp + 4; }
static ULONG T_FrameRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); FrameR(x); return sp + 4; }
static ULONG T_FillRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); FillR(x, RL(sp)); return sp + 8; }
static ULONG T_FillCRect(Regs *r, ULONG sp)
{
    R4 x; Pat p;
    RArg(RL(sp + 4), &x);
    PatFromPixPat(RL(sp), &p);
    FillArea(ThePort(), x, &p, 8);
    return sp + 8;
}
/* ovals and round rects: drawn as rectangles for now */
/* ---- ovals and round rectangles: drawn row by row with the rectangle fills. The corners are quarter
 * ellipses of ow x oh (an oval is a round rect whose corners are the whole rect). Integer maths only. */
static LONG ISqrt(LONG v)
{
    LONG x = v, y;
    if (v <= 0) return 0;
    y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}
/* how far row y is inset on each side */
static int ShapeInset(const R4 *r, int y, int ow, int oh)
{
    LONG d, B = oh, A = ow, x;
    if (ow <= 0 || oh <= 0) return 0;
    if (2 * y + 1 < 2 * r->t + oh) d = (2 * r->t + oh) - (2 * y + 1);          /* top corners */
    else if (2 * y + 1 > 2 * r->b - oh) d = (2 * y + 1) - (2 * r->b - oh);     /* bottom corners */
    else return 0;
    if (d >= B) return ow / 2;
    x = A * ISqrt(B * B - d * d) / B;
    return (A - x + 1) / 2;
}
/* op: 0 paint, 1 erase, 2 invert, 3 fill (pat8), 4 frame */
/* OpenRgn..CloseRgn: framed rects, round rects and ovals are XORed into the region being recorded */
static int ShapeInset(const R4 *r, int y, int ow, int oh);
static void RecShape(R4 r, int ow, int oh)
{
    RgnB acc = RecRgn, row, out;
    int y;
    RgnB sh; RgnFromRect(&sh, 0, 0, 0, 0);
    for (y = r.t; y < r.b; y++) {
        int o = ShapeInset(&r, y, ow, oh);
        if (r.r - o <= r.l + o) continue;
        RgnFromRect(&row, y, r.l + o, y + 1, r.r - o);
        RgnOp(&sh, &row, &out, RGN_UNION);
        RgnFree(&sh); RgnFree(&row);
        sh = out;
    }
    RgnOp(&acc, &sh, &out, RGN_XOR);
    RgnFree(&acc); RgnFree(&sh);
    RecRgn = out;
}
static void Shape(R4 r, int ow, int oh, int op, ULONG pat8)
{
    ULONG port = ThePort();
    Pat p;
    int mode, y;
    static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    if (!port || REmpty(&r)) return;
    if (ow > r.r - r.l) ow = r.r - r.l;
    if (oh > r.b - r.t) oh = r.b - r.t;
    if (RgnRecording && op == 4) { RecShape(r, ow, oh); return; }
    switch (op) {
    case 1: PortPat(port, BACK, &p); mode = 8; break;
    case 2: p.bits = all; p.pix = 0; mode = 10; break;
    case 3: p.bits = (const UBYTE *)pat8; p.pix = 0; mode = 8; break;
    default: PortPat(port, PEN, &p); mode = SW(port + 56); break;
    }
    if (op == 4) {
        WORD ph = SW(port + 52), pw = SW(port + 54);
        R4 in = r;
        if (pw <= 0 || ph <= 0 || SW(port + 66) < 0) return;
        in.l += pw; in.r -= pw; in.t += ph; in.b -= ph;
        for (y = r.t; y < r.b; y++) {
            int o = ShapeInset(&r, y, ow, oh);
            R4 row;
            row.t = y; row.b = y + 1;
            if (y >= in.t && y < in.b && in.r > in.l) {
                int i = ShapeInset(&in, y, ow - 2 * pw, oh - 2 * ph);
                row.l = r.l + o; row.r = in.l + i; if (row.r > row.l) FillArea(port, row, &p, mode);
                row.l = in.r - i; row.r = r.r - o; if (row.r > row.l) FillArea(port, row, &p, mode);
            } else {
                row.l = r.l + o; row.r = r.r - o;
                if (row.r > row.l) FillArea(port, row, &p, mode);
            }
        }
        return;
    }
    for (y = r.t; y < r.b; y++) {
        int o = ShapeInset(&r, y, ow, oh);
        R4 row;
        row.t = y; row.b = y + 1; row.l = r.l + o; row.r = r.r - o;
        if (row.r > row.l) FillArea(port, row, &p, mode);
    }
}
static ULONG T_PaintOval(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); Shape(x, x.r - x.l, x.b - x.t, 0, 0); return sp + 4; }
static ULONG T_EraseOval(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); Shape(x, x.r - x.l, x.b - x.t, 1, 0); return sp + 4; }
static ULONG T_InvertOval(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); Shape(x, x.r - x.l, x.b - x.t, 2, 0); return sp + 4; }
static ULONG T_FrameOval(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); Shape(x, x.r - x.l, x.b - x.t, 4, 0); return sp + 4; }
static ULONG T_FillOval(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); Shape(x, x.r - x.l, x.b - x.t, 3, RL(sp)); return sp + 8; }
static ULONG T_PaintRoundRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); Shape(x, SW(sp + 2), SW(sp), 0, 0); return sp + 8; }
static ULONG T_EraseRoundRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); Shape(x, SW(sp + 2), SW(sp), 1, 0); return sp + 8; }
static ULONG T_FrameRoundRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); Shape(x, SW(sp + 2), SW(sp), 4, 0); return sp + 8; }
static ULONG T_InvertRoundRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); Shape(x, SW(sp + 2), SW(sp), 2, 0); return sp + 8; }
static ULONG T_FillRoundRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 8), &x); Shape(x, SW(sp + 6), SW(sp + 4), 3, RL(sp)); return sp + 12; }

/* ---- polygons: polySize, polyBBox, then points (v,h). OpenPoly hides the pen; while it is open
 * every LineTo/Line adds a point (the first one also adds where the pen started). */
static void PolyAdd(WORD v, WORD h)
{
    ULONG n;
    if (!PolyH) return;
    n = SW(RL(PolyH));
    if (n >= 32000 || MMSetHandleSize(PolyH, n + 4)) return;
    WW(RL(PolyH) + n, v); WW(RL(PolyH) + n + 2, h);
    WW(RL(PolyH), n + 4);
}
static void PolyLine(WORD v0, WORD h0, WORD v, WORD h)
{
    if (SW(RL(PolyH)) == 10) PolyAdd(v0, h0);
    PolyAdd(v, h);
}
/* op as Shape: 0 paint, 1 erase, 2 invert, 3 fill, 4 frame */
static void PolyDraw(ULONG ph, int op, ULONG pat8)
{
    ULONG port = ThePort(), pp;
    int n, i, y, mode;
    WORD top, bot;
    Pat p;
    static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    if (!port || !ph || !RL(ph)) return;
    n = (SW(RL(ph)) - 10) / 4;
    if (n < 2) return;
    if (op == 4) {
        WORD sv = SW(port + 48), sh = SW(port + 50);
        pp = RL(ph) + 10;
        WW(port + 48, SW(pp)); WW(port + 50, SW(pp + 2));
        for (i = 1; i < n; i++) LineToPt(SW(pp + i * 4), SW(pp + i * 4 + 2));
        WW(port + 48, sv); WW(port + 50, sh);
        return;
    }
    switch (op) {
    case 1: PortPat(port, BACK, &p); mode = 8; break;
    case 2: p.bits = all; p.pix = 0; mode = 10; break;
    case 3: p.bits = (const UBYTE *)pat8; p.pix = 0; mode = 8; break;
    default: PortPat(port, PEN, &p); mode = SW(port + 56); break;
    }
    top = SW(RL(ph) + 2); bot = SW(RL(ph) + 6);
    for (y = top; y < bot; y++) {
        LONG xs[64];
        int k = 0, a, b;
        pp = RL(ph) + 10;                    /* (the handle does not move while we draw) */
        for (i = 0; i < n; i++) {           /* edges crossing the row's centre line, x in 1/256 pixels */
            LONG v1 = SW(pp + i * 4), h1 = SW(pp + i * 4 + 2);
            LONG v2 = SW(pp + ((i + 1) % n) * 4), h2 = SW(pp + ((i + 1) % n) * 4 + 2);
            LONG yc = 2 * y + 1;
            if ((2 * v1 <= yc) == (2 * v2 <= yc) || k >= 64) continue;
            xs[k++] = (h1 * 512 + (h2 - h1) * 256 * (yc - 2 * v1) / (v2 - v1)) / 2;
        }
        for (a = 1; a < k; a++) for (b = a; b > 0 && xs[b - 1] > xs[b]; b--) { LONG t = xs[b]; xs[b] = xs[b - 1]; xs[b - 1] = t; }
        for (a = 0; a + 1 < k; a += 2) {    /* pixels whose centres lie inside, even-odd rule */
            R4 row;
            row.t = y; row.b = y + 1;
            row.l = (xs[a] + 127) >> 8; row.r = (xs[a + 1] + 127) >> 8;
            if (row.r > row.l) FillArea(port, row, &p, mode);
        }
    }
}
static ULONG T_OpenPoly(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (PolyH) MMDisposeHandle(PolyH);
    PolyH = MMNewHandle(10, 1);
    if (PolyH) WW(RL(PolyH), 10);
    if (p) WW(p + 66, SW(p + 66) - 1);
    WL(sp, PolyH);
    return sp;
}
static ULONG T_ClosePoly(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (PolyH) {
        ULONG q = RL(PolyH);
        int n = (SW(q) - 10) / 4, i;
        WORD t = 32767, l = 32767, b = -32768, rr = -32768;
        for (i = 0; i < n; i++) {
            WORD v = SW(q + 10 + i * 4), h = SW(q + 12 + i * 4);
            if (v < t) t = v;
            if (v > b) b = v;
            if (h < l) l = h;
            if (h > rr) rr = h;
        }
        if (!n) t = l = b = rr = 0;
        WW(q + 2, t); WW(q + 4, l); WW(q + 6, b); WW(q + 8, rr);
        {
            extern int TraceOn;
            if (TraceOn) {
                Log("  ClosePoly %d points:", n);
                for (i = 0; i < n && i < 8; i++) Log(" (%d,%d)", SW(q + 12 + i * 4), SW(q + 10 + i * 4));
                Log(" port $%08lX origin %d,%d\n", p, p ? SW(p + 18) : 0, p ? SW(p + 16) : 0);
            }
        }
        PolyH = 0;
    }
    if (p) WW(p + 66, SW(p + 66) + 1);
    return sp;
}
static ULONG T_KillPoly(Regs *r, ULONG sp) { if (RL(sp)) MMDisposeHandle(RL(sp)); return sp + 4; }
static ULONG T_OffsetPoly(Regs *r, ULONG sp)
{
    ULONG ph = RL(sp + 4), q;
    WORD dv = SW(sp), dh = SW(sp + 2);
    int i, n;
    if (ph && (q = RL(ph))) {
        n = (SW(q) - 2) / 4;               /* the bounding box moves too */
        for (i = 0; i < n; i++) { WW(q + 2 + i * 4, SW(q + 2 + i * 4) + dv); WW(q + 4 + i * 4, SW(q + 4 + i * 4) + dh); }
    }
    return sp + 8;
}
static ULONG T_FramePoly(Regs *r, ULONG sp) { PolyDraw(RL(sp), 4, 0); return sp + 4; }
static ULONG T_PaintPoly(Regs *r, ULONG sp) { PolyDraw(RL(sp), 0, 0); return sp + 4; }
static ULONG T_ErasePoly(Regs *r, ULONG sp) { PolyDraw(RL(sp), 1, 0); return sp + 4; }
static ULONG T_InvertPoly(Regs *r, ULONG sp) { PolyDraw(RL(sp), 2, 0); return sp + 4; }
static ULONG T_FillPoly(Regs *r, ULONG sp) { PolyDraw(RL(sp + 4), 3, RL(sp)); return sp + 8; }

static ULONG T_CopyBits(Regs *r, ULONG sp)
{
    QDCopyBits(RL(sp + 18), RL(sp + 14), RL(sp + 10), RL(sp + 6), SW(sp + 4), RL(sp));
    return sp + 22;
}
/* StdBits(srcBits, srcRect, dstRect, mode, maskRgn): the CopyBits bottleneck, into the current port
 * (SimCity 2000 calls it directly) */
static ULONG T_StdBits(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (p) QDCopyBits(RL(sp + 14), p + 2, RL(sp + 10), RL(sp + 6), SW(sp + 4), RL(sp));
    return sp + 18;
}
static ULONG T_ScrollRect(Regs *r, ULONG sp)
{
    /* ScrollRect(r, dh, dv, updateRgn): the part of r that stays inside r moves by dh,dv; the strips
     * it uncovers are erased and returned as the update region (SimCity 2000 redraws only those when
     * it scrolls its map - an empty region left old map pieces there: "tearing") */
    ULONG p = ThePort(), up = RL(sp), rp = RL(sp + 8);
    WORD dv = SW(sp + 4), dh = SW(sp + 6);
    R4 rc, dst, a, b;
    UBYTE sr8[8], dr8[8];
    RgnB ra, rb, ru;
    if (!p) return sp + 12;
    RdRect(rp, &rc);
    dst.t = rc.t + dv; dst.l = rc.l + dh; dst.b = rc.b + dv; dst.r = rc.r + dh;
    RSect(&dst, &rc);
    if (!REmpty(&dst)) {
        WW(dr8, dst.t); WW(dr8 + 2, dst.l); WW(dr8 + 4, dst.b); WW(dr8 + 6, dst.r);
        WW(sr8, dst.t - dv); WW(sr8 + 2, dst.l - dh); WW(sr8 + 4, dst.b - dv); WW(sr8 + 6, dst.r - dh);
        QDCopyBits(p + 2, p + 2, (ULONG)sr8, (ULONG)dr8, 0, 0);
    }
    /* the uncovered strips: a horizontal one (dv) and a vertical one (dh) */
    a = rc; b = rc;
    if (dv > 0) a.b = rc.t + dv; else if (dv < 0) a.t = rc.b + dv; else a.b = a.t;
    if (dh > 0) b.r = rc.l + dh; else if (dh < 0) b.l = rc.r + dh; else b.r = b.l;
    if (REmpty(&dst)) { a = rc; b.r = b.l; }            /* scrolled right out: all of it */
    if (!REmpty(&a)) EraseR(a);
    if (!REmpty(&b)) EraseR(b);
    if (up) {
        RgnFromRect(&ra, a.t, a.l, REmpty(&a) ? a.t : a.b, REmpty(&a) ? a.l : a.r);
        RgnFromRect(&rb, b.t, b.l, REmpty(&b) ? b.t : b.b, REmpty(&b) ? b.l : b.r);
        RgnOp(&ra, &rb, &ru, RGN_UNION);
        RgnEncode(&ru, up);
        RgnFree(&ra); RgnFree(&rb); RgnFree(&ru);
    }
    return sp + 12;
}

/* regions */
static ULONG T_NewRgn(Regs *r, ULONG sp) { WL(sp, NewRgnH()); return sp; }
static ULONG T_DisposeRgn(Regs *r, ULONG sp) { if (RL(sp)) MMDisposeHandle(RL(sp)); return sp + 4; }
static ULONG T_CopyRgn(Regs *r, ULONG sp) { CopyRgnH(RL(sp + 4), RL(sp)); return sp + 8; }
static ULONG T_SetEmptyRgn(Regs *r, ULONG sp) { RgnSet(RL(sp), 0, 0, 0, 0); return sp + 4; }
static ULONG T_SetRectRgn(Regs *r, ULONG sp) { RgnSet(RL(sp + 8), SW(sp + 4), SW(sp + 6), SW(sp), SW(sp + 2)); return sp + 12; }
static ULONG T_RectRgn(Regs *r, ULONG sp)
{
    ULONG a = RL(sp), h = RL(sp + 4);
    extern int TraceOn;
    if (TraceOn) Log("  RectRgn h=$%08lX p=$%08lX size %ld\n", h, h ? RL(h) : 0, h && RL(h) ? MMGetHandleSize(h) : -1);
    RgnSet(h, SW(a), SW(a + 2), SW(a + 4), SW(a + 6));
    if (TraceOn) Log("  RectRgn done\n");
    return sp + 8;
}
static ULONG T_OffsetRgn(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 4);
    if (RgnIsRect(h)) {
        R4 x; RgnBox(h, &x);
        if (!REmpty(&x)) RgnSet(h, x.t + SW(sp), x.l + SW(sp + 2), x.b + SW(sp), x.r + SW(sp + 2));
    } else {
        RgnB a;
        RgnDecode(h, &a);
        RgnOffset(&a, SW(sp), SW(sp + 2));
        RgnEncode(&a, h);
        RgnFree(&a);
    }
    return sp + 8;
}
static ULONG T_InsetRgn(Regs *r, ULONG sp)
{
    R4 x; RgnBox(RL(sp + 4), &x);
    if (!RgnIsRect(RL(sp + 4))) Once("InsetRgn of a non-rectangular region (bounding box used)");
    RgnSet(RL(sp + 4), x.t + SW(sp), x.l + SW(sp + 2), x.b - SW(sp), x.r - SW(sp + 2));
    return sp + 8;
}
static ULONG T_EmptyRgn(Regs *r, ULONG sp) { R4 x; RgnBox(RL(sp), &x); BOOLRES(sp + 4, REmpty(&x)); return sp + 4; }
static ULONG T_EqualRgn(Regs *r, ULONG sp)
{
    ULONG a = RL(sp), b = RL(sp + 4);
    int eq = a && b && RL(a) && RL(b) && RW(RL(a)) == RW(RL(b)) && !memcmp((void *)RL(a), (void *)RL(b), RW(RL(a)) < 10 ? 10 : RW(RL(a)));
    BOOLRES(sp + 8, eq);
    return sp + 8;
}
/* srcA, srcB, dst */
static void RgnOpTrap(ULONG sp, int op)
{
    ULONG ha = RL(sp + 8), hb = RL(sp + 4), hd = RL(sp);
    RgnB a, b, d;
    RgnDecode(ha, &a);
    RgnDecode(hb, &b);
    RgnOp(&a, &b, &d, op);
    RgnEncode(&d, hd);
    RgnFree(&a); RgnFree(&b); RgnFree(&d);
}
static ULONG T_SectRgn(Regs *r, ULONG sp)
{
    if (RgnIsRect(RL(sp + 8)) && RgnIsRect(RL(sp + 4))) {
        R4 a, b; RgnBox(RL(sp + 8), &a); RgnBox(RL(sp + 4), &b); RSect(&a, &b);
        RgnSet(RL(sp), a.t, a.l, a.b, a.r);
    } else RgnOpTrap(sp, RGN_SECT);
    return sp + 12;
}
static ULONG T_UnionRgn(Regs *r, ULONG sp) { RgnOpTrap(sp, RGN_UNION); return sp + 12; }
static ULONG T_DiffRgn(Regs *r, ULONG sp) { RgnOpTrap(sp, RGN_DIFF); return sp + 12; }
static ULONG T_XorRgn(Regs *r, ULONG sp) { RgnOpTrap(sp, RGN_XOR); return sp + 12; }
static ULONG T_PtInRgn(Regs *r, ULONG sp)
{
    ULONG h = RL(sp);
    WORD v = SW(sp + 4), hh = SW(sp + 6);
    if (RgnIsRect(h)) {
        R4 x; RgnBox(h, &x);
        BOOLRES(sp + 8, v >= x.t && v < x.b && hh >= x.l && hh < x.r);
    } else {
        RgnB a;
        RgnDecode(h, &a);
        BOOLRES(sp + 8, RgnContains(&a, v, hh));
        RgnFree(&a);
    }
    return sp + 8;
}
static ULONG T_RectInRgn(Regs *r, ULONG sp)
{
    R4 x, a; RgnBox(RL(sp), &x); RdRect(RL(sp + 4), &a); RSect(&a, &x);
    if (!REmpty(&a) && !RgnIsRect(RL(sp))) {
        RgnB g, t, s;
        RgnDecode(RL(sp), &g);
        RgnFromRect(&t, a.t, a.l, a.b, a.r);
        RgnOp(&g, &t, &s, RGN_SECT);
        BOOLRES(sp + 8, s.n > 0);
        RgnFree(&g); RgnFree(&t); RgnFree(&s);
        return sp + 8;
    }
    BOOLRES(sp + 8, !REmpty(&a));
    return sp + 8;
}
/* fill a region of the current port with a pattern in a mode */
static void FillRgnWith(ULONG h, int which, ULONG pat8, int mode)
{
    ULONG port = ThePort();
    Pat p;
    R4 x;
    if (!port) return;
    RgnBox(h, &x);
    if (pat8) { p.bits = (const UBYTE *)pat8; p.pix = 0; }
    else if (which >= 0) PortPat(port, which, &p);
    else { static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 }; p.bits = all; p.pix = 0; }
    FillAreaMask(port, x, &p, mode, RgnIsRect(h) ? 0 : h);
}
static ULONG T_PaintRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), PEN, 0, ThePort() ? SW(ThePort() + 56) : 8); return sp + 4; }
static ULONG T_EraseRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), BACK, 0, 8); return sp + 4; }
static ULONG T_InvertRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), -1, 0, 10); return sp + 4; }
static ULONG T_FrameRgn(Regs *r, ULONG sp) { R4 x; RgnBox(RL(sp), &x); FrameR(x); return sp + 4; }
static ULONG T_FillRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp + 4), FILL, RL(sp), 8); return sp + 8; }
static ULONG T_OpenRgn(Regs *r, ULONG sp)          /* starts recording; the pen is hidden meanwhile */
{
    ULONG p = ThePort();
    if (RgnRecording) RgnFree(&RecRgn);
    RgnFromRect(&RecRgn, 0, 0, 0, 0);
    RgnRecording = 1;
    if (p) WW(p + 66, SW(p + 66) - 1);
    return sp;
}
static ULONG T_CloseRgn(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (!RgnRecording) { RgnSet(RL(sp), 0, 0, 0, 0); return sp + 4; }
    RgnEncode(&RecRgn, RL(sp));
    RgnFree(&RecRgn);
    RgnRecording = 0;
    if (p) WW(p + 66, SW(p + 66) + 1);
    return sp + 4;
}

/* coordinates */
static void Bounds(ULONG p, WORD *t, WORD *l)
{
    Bits b; BitsOf(p + 2, &b); *t = b.top; *l = b.left;
}
static ULONG T_LocalToGlobal(Regs *r, ULONG sp)
{
    ULONG a = RL(sp); WORD t, l; Bounds(ThePort(), &t, &l);
    WW(a, SW(a) - t); WW(a + 2, SW(a + 2) - l);
    return sp + 4;
}
void QDGlobalToLocal(ULONG a) { WORD t, l; if (!ThePort()) return; Bounds(ThePort(), &t, &l); WW(a, SW(a) + t); WW(a + 2, SW(a + 2) + l); }
static ULONG T_GlobalToLocal(Regs *r, ULONG sp)
{
    ULONG a = RL(sp); WORD t, l; Bounds(ThePort(), &t, &l);
    WW(a, SW(a) + t); WW(a + 2, SW(a + 2) + l);
    return sp + 4;
}
static ULONG T_GetPixel(Regs *r, ULONG sp)
{
    ULONG p = ThePort(); Bits b; WORD v = SW(sp), h = SW(sp + 2);
    BitsOf(p + 2, &b);
    BOOLRES(sp + 4, b.depth == 8 && v >= b.top && v < b.bottom && h >= b.left && h < b.right &&
                    b.base[(v - b.top) * b.rb + h - b.left] != 0);
    return sp + 4;
}
static ULONG T_Random(Regs *r, ULONG sp)
{
    ULONG s = QDGlobals ? RL(QDGlobals - 126) : 1;
    s = (ULONG)(((unsigned long long)s * 16807) % 0x7FFFFFFF);
    if (QDGlobals) WL(QDGlobals - 126, s);
    WW(sp, (s & 0xFFFF) == 0x8000 ? 0 : s);
    return sp;
}

/* colour */
static void SetFg(ULONG p, UWORD rr, UWORD g, UWORD b)
{
    if (IsCPort(p)) { WW(p + 36, rr); WW(p + 38, g); WW(p + 40, b); WL(p + 80, CtIdx(PortCT(p), rr, g, b)); }
}
static void SetBk(ULONG p, UWORD rr, UWORD g, UWORD b)
{
    if (IsCPort(p)) { WW(p + 42, rr); WW(p + 44, g); WW(p + 46, b); WL(p + 84, CtIdx(PortCT(p), rr, g, b)); }
}
/* SaveFore/SaveBack/RestoreFore/RestoreBack (Palette Manager): a ColorSpec of the port's colour */
void QDSaveColor(ULONG spec, int back)
{
    ULONG p = ThePort();
    WW(spec, 0);
    if (IsCPort(p)) { memcpy((void *)(spec + 2), (void *)(p + (back ? 42 : 36)), 6); WW(spec, RL(p + (back ? 84 : 80))); }
    else memset((void *)(spec + 2), back ? 0xFF : 0, 6);
}
void QDPortBack(ULONG p, const UWORD *c) { SetBk(p, c[0], c[1], c[2]); }
void QDRestoreColor(ULONG spec, int back)
{
    ULONG p = ThePort();
    if (back) SetBk(p, RW(spec + 2), RW(spec + 4), RW(spec + 6));
    else SetFg(p, RW(spec + 2), RW(spec + 4), RW(spec + 6));
}
static ULONG T_RGBForeColor(Regs *r, ULONG sp) { ULONG c = RL(sp); SetFg(ThePort(), RW(c), RW(c + 2), RW(c + 4)); return sp + 4; }
static ULONG T_RGBBackColor(Regs *r, ULONG sp) { ULONG c = RL(sp); SetBk(ThePort(), RW(c), RW(c + 2), RW(c + 4)); return sp + 4; }
static ULONG T_GetForeColor(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), c = RL(sp);
    if (IsCPort(p)) memcpy((void *)c, (void *)(p + 36), 6); else memset((void *)c, 0, 6);
    return sp + 4;
}
static ULONG T_GetBackColor(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), c = RL(sp);
    if (IsCPort(p)) memcpy((void *)c, (void *)(p + 42), 6); else memset((void *)c, 0xFF, 6);
    return sp + 4;
}
static void OldToRGB(LONG c, UWORD *rgb)
{
    ULONG e = DevCT() + 8 + OldColorIdx(c) * 8;
    rgb[0] = RW(e + 2); rgb[1] = RW(e + 4); rgb[2] = RW(e + 6);
}
static ULONG T_ForeColor(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (IsCPort(p)) { UWORD c[3]; OldToRGB(RL(sp), c); SetFg(p, c[0], c[1], c[2]); }
    else WL(p + 80, RL(sp));
    return sp + 4;
}
static ULONG T_BackColor(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (IsCPort(p)) { UWORD c[3]; OldToRGB(RL(sp), c); SetBk(p, c[0], c[1], c[2]); }
    else WL(p + 84, RL(sp));
    return sp + 4;
}
static ULONG T_Color2Index(Regs *r, ULONG sp) { ULONG c = RL(sp); WL(sp + 4, Color2Idx(RW(c), RW(c + 2), RW(c + 4))); return sp + 4; }
static ULONG T_Index2Color(Regs *r, ULONG sp)
{
    ULONG e = DevCT() + 8 + (RL(sp + 4) & 0xFF) * 8, c = RL(sp);
    WW(c, RW(e + 2)); WW(c + 2, RW(e + 4)); WW(c + 4, RW(e + 6));
    return sp + 8;
}
static ULONG T_GetCTable(Regs *r, ULONG sp)
{
    WORD id = SW(sp);
    ULONG h = ResGet(0x636C7574, id, 0), nh = 0;      /* 'clut' */
    if (h && RL(h)) {
        ULONG n = MMGetHandleSize(h);
        nh = MMNewHandle(n, 0);
        if (nh) memcpy((void *)RL(nh), (void *)RL(h), n);
    } else if (id == 8 || id == 72 || id == 40) {
        nh = MMNewHandle(8 + 256 * 8, 0);
        if (nh) { DefaultClut(RL(nh)); WW(RL(nh) + 4, 0); }
    }
    if (!nh) Log("GetCTable(%d): not available\n", id);
    WL(sp + 2, nh);
    return sp + 2;
}
static ULONG T_DisposeCTable(Regs *r, ULONG sp) { if (RL(sp) && RL(sp) != MainCT) MMDisposeHandle(RL(sp)); return sp + 4; }
void DbgLog(Regs *r, const char *what, long a, long b);
static ULONG T_GetCTSeed(Regs *r, ULONG sp) { ClutLo = 0; ClutHi = 255; WL(sp, ++CTSeed); DbgLog(r, "GetCTSeed", CTSeed, 0); return sp; }
static ULONG T_QDError(Regs *r, ULONG sp) { WW(sp, 0); return sp; }

/* set entries of the device CLUT: used by the Palette Manager and SetEntries */
void QDSetClut(int start, int n, const UWORD *rgb)
{
    ULONG ct = DevCT();
    int i;
    for (i = 0; i < n && start + i < 256; i++) {
        ULONG e = ct + 8 + (start + i) * 8;
        WW(e + 2, rgb[i * 3]); WW(e + 4, rgb[i * 3 + 1]); WW(e + 6, rgb[i * 3 + 2]);
    }
    if (n > 0) { if (start < ClutLo) ClutLo = start; if (start + n - 1 > ClutHi) ClutHi = start + n - 1 > 255 ? 255 : start + n - 1; }
    WL(ct, ++CTSeed);
}
/* palette animation (AnimateEntry/AnimatePalette): the colours change on the screen, but the device
 * table keeps its ctSeed, as on the Mac. Otherwise every CopyBits from a GWorld made with the old seed
 * is remapped by RGB, and pixels of animated entries (SimCity's water) land on a fixed entry of the
 * same colour: the tool outline left frozen water colours where it passed. */
void QDAnimClut(int start, int n, const UWORD *rgb)
{
    ULONG ct = DevCT(), seed = RL(ct);
    int i;
    for (i = start; i < start + n && i < 256; i++) if (!ClutAnimated[i]) { ClutAnimated[i] = 1; MapFlush = 1; }
    QDSetClut(start, n, rgb);
    WL(ct, seed);
}
/* a palette was activated: its pmAnimated entries are the animated ones from now on */
void QDSetAnimated(int i, int on)
{
    if (i > 0 && i < 255 && ClutAnimated[i] != (on != 0)) { ClutAnimated[i] = on != 0; MapFlush = 1; }
}
void QDGetClut(int i, UWORD *rgb)
{
    ULONG e = DevCT() + 8 + (i & 255) * 8;
    rgb[0] = RW(e + 2); rgb[1] = RW(e + 4); rgb[2] = RW(e + 6);
}
static ULONG T_SetEntries(Regs *r, ULONG sp)
{
    ULONG tab = RL(sp);
    WORD cnt = SW(sp + 4), start = SW(sp + 6), i;
    DbgLog(r, "SetEntries", start, cnt);
    for (i = 0; i <= cnt; i++) {
        ULONG e = tab + i * 8;
        int idx = start >= 0 ? start + i : RW(e);
        UWORD c[3] = { RW(e + 2), RW(e + 4), RW(e + 6) };
        QDSetClut(idx, 1, c);
    }
    return sp + 8;
}

/* devices */
static ULONG T_GetMainDevice(Regs *r, ULONG sp) { WL(sp, MainGD); return sp; }
static ULONG T_GetDeviceList(Regs *r, ULONG sp) { WL(sp, MainGD); return sp; }
static ULONG T_GetGDevice(Regs *r, ULONG sp) { WL(sp, CurGD); return sp; }
static ULONG T_SetGDevice(Regs *r, ULONG sp) { CurGD = RL(sp); WL(LM_TheGDevice, CurGD); return sp + 4; }
static ULONG T_GetNextDevice(Regs *r, ULONG sp) { WL(sp + 4, 0); return sp + 4; }
static ULONG T_TestDeviceAttribute(Regs *r, ULONG sp)
{
    ULONG gd = RL(sp + 2);
    WORD a = SW(sp);
    BOOLRES(sp + 6, gd && RL(gd) && (RW(RL(gd) + 20) >> a) & 1);
    return sp + 6;
}
static ULONG T_SetDeviceAttribute(Regs *r, ULONG sp)
{
    ULONG gd = RL(sp + 4);
    WORD a = SW(sp + 2);
    if (gd && RL(gd)) {
        UWORD f = RW(RL(gd) + 20);
        if (RB(sp)) f |= 1 << a; else f &= ~(1 << a);
        WW(RL(gd) + 20, f);
    }
    return sp + 8;
}
static ULONG T_MakeITable(Regs *r, ULONG sp) { return sp + 10; }
static ULONG T_GetGrayRgnHandle(Regs *r, ULONG sp) { WL(sp, RL(LM_GrayRgn)); return sp; }

/* pixel patterns, pixmaps */
static ULONG T_NewPixPat(Regs *r, ULONG sp) { WL(sp, NewPixPatOld(PatBlack)); return sp; }
static ULONG T_DisposePixPat(Regs *r, ULONG sp) { return sp + 4; }
static ULONG T_GetPixPat(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x70706174, SW(sp), 0), nh = 0;  /* 'ppat': only the 1-bit part */
    if (h && RL(h)) nh = NewPixPatOld((UBYTE *)(RL(h) + 20));
    WL(sp + 2, nh);
    return sp + 2;
}
static ULONG T_PenPixPat(Regs *r, ULONG sp) { ULONG p = ThePort(); if (IsCPort(p)) WL(p + 58, RL(sp)); return sp + 4; }
static ULONG T_BackPixPat(Regs *r, ULONG sp) { ULONG p = ThePort(); if (IsCPort(p)) WL(p + 32, RL(sp)); return sp + 4; }
static ULONG T_NewPixMap(Regs *r, ULONG sp) { WL(sp, NewPixMapH()); return sp; }
static ULONG T_DisposePixMap(Regs *r, ULONG sp) { return sp + 4; }
static ULONG T_CopyPixMap(Regs *r, ULONG sp)
{
    if (RL(sp) && RL(sp + 4)) memcpy((void *)RL(RL(sp)), (void *)RL(RL(sp + 4)), 50);
    return sp + 8;
}

/* pictures: not drawn yet */
static ULONG T_GetPicture(Regs *r, ULONG sp) { WL(sp + 2, ResGet(0x50494354, SW(sp), 0)); return sp + 2; }
void QDDrawPicture(ULONG pich, ULONG dst);
static ULONG T_DrawPicture(Regs *r, ULONG sp) { QDDrawPicture(RL(sp + 4), RL(sp)); return sp + 8; }
static ULONG T_KillPicture(Regs *r, ULONG sp) { return sp + 4; }

/* ---- GWorlds (QDExtensions, selector in d0: high word = argument bytes) ---- */

static ULONG NewGW(R4 *b, int depth, ULONG ctab)
{
    ULONG p = MMNewPtr(108 + 64, 1), pmh, pm, buf, cth;
    LONG w = b->r - b->l, h = b->b - b->t, rb = (w + 3) & ~3;
    if (!p) return 0;
    if (depth != 0 && depth != 8) Log("NewGWorld: depth %d requested, using 8\n", depth);
    buf = MMNewPtr(rb * h, 1);
    pmh = NewPixMapH();
    if (!buf || !pmh) return 0;
    WL(p + 2, pmh);
    InitColorPort(p);
    pm = RL(pmh);
    WL(pm, buf); WW(pm + 4, 0x8000 | rb);
    WW(pm + 6, b->t); WW(pm + 8, b->l); WW(pm + 10, b->b); WW(pm + 12, b->r);
    WW(p + 16, b->t); WW(p + 18, b->l); WW(p + 20, b->b); WW(p + 22, b->r);
    RgnSet(RL(p + 24), b->t, b->l, b->b, b->r);
    WL(p + 108, MainGD);
    /* own colour table: a copy of the one given, or the standard 8-bit table */
    if (ctab && RL(ctab)) {
        ULONG n = MMGetHandleSize(ctab);
        cth = MMNewHandle(n, 0);
        if (cth) memcpy((void *)RL(cth), (void *)RL(ctab), n);
    } else {
        cth = MMNewHandle(8 + 256 * 8, 0);
        if (cth) { DefaultClut(RL(cth)); WW(RL(cth) + 4, 0); }
    }
    if (cth) WL(pm + 42, cth);
    return p;
}
static ULONG T_QDExtensions(Regs *r, ULONG sp)
{
    ULONG d0 = r->d[0], pop = d0 >> 16;
    switch (d0 & 0xFFFF) {
    case 0x00: {                                    /* NewGWorld */
        R4 b; ULONG save = ThePort(), gw;
        RdRect(RL(sp + 12), &b);
        gw = NewGW(&b, SW(sp + 16), RL(sp + 8));
        SetThePort(save);
        WL(RL(sp + 18), gw);
        WW(sp + 22, gw ? 0 : memFullErr);
        { extern ULONG MMAppFree(void); Log("NewGWorld %dx%d depth %d -> $%08lX (heap free %ld KB)\n", b.r - b.l, b.b - b.t, SW(sp + 16), gw, MMAppFree() / 1024); }
        break;
    }
    case 0x01: BOOLRES(sp + 4, 1); break;           /* LockPixels */
    case 0x02: break;                               /* UnlockPixels */
    case 0x03: {                                    /* UpdateGWorld: only a new colour table is taken */
        ULONG gw = RL(sp + 18) ? RL(RL(sp + 18)) : 0, ct = RL(sp + 8);
        DbgLog(r, "UpdateGWorld", ct, RL(sp));
        if (gw && ct && RL(ct) && RL(gw + 2) && RL(RL(gw + 2))) {
            ULONG pm = RL(RL(gw + 2)), cth = RL(pm + 42), n = MMGetHandleSize(ct);
            if (cth && cth != ct && !MMSetHandleSize(cth, n)) memcpy((void *)RL(cth), (void *)RL(ct), n);
        }
        WL(sp + 22, 0);
        break;
    }
    case 0x04: {                                    /* DisposeGWorld: pixels, colour table, PixMap, regions, port */
        ULONG gw = RL(sp), pmh, pm;
        if (!gw) break;
        if (ThePort() == gw) SetThePort(0);
        pmh = RL(gw + 2);
        if (pmh && (pm = RL(pmh))) {
            if (RL(pm)) MMDisposePtr(RL(pm));
            if (RL(pm + 42)) MMDisposeHandle(RL(pm + 42));
        }
        QDFreePortParts(gw, 1);
        MMDisposePtr(gw);
        MapFlush = 1;
        break;
    }
    case 0x05: WL(RL(sp + 4), ThePort()); WL(RL(sp), CurGD); break;     /* GetGWorld */
    case 0x06: SetThePort(RL(sp + 4)); if (RL(sp)) CurGD = RL(sp); break;   /* SetGWorld */
    case 0x07: case 0x08: case 0x09: case 0x0A: DbgLog(r, "GWChanged", d0 & 0xFFFF, RL(sp)); break;  /* CTabChanged ... GDeviceChanged */
    case 0x0B: case 0x0C: break;                    /* Allow/NoPurgePixels */
    case 0x0D: WL(sp + 4, 0); break;                /* GetPixelsState */
    case 0x0E: break;                               /* SetPixelsState */
    case 0x0F: WL(sp + 4, RL(RL(RL(sp)))); break;   /* GetPixBaseAddr */
    case 0x12: WL(sp + 4, MainGD); break;           /* GetGWorldDevice */
    case 0x13: BOOLRES(sp + 4, 1); break;           /* QDDone */
    case 0x14: WL(sp, 0x0130); break;               /* OffscreenVersion */
    case 0x16: BOOLRES(sp + 4, 1); break;           /* PixMap32Bit */
    case 0x17: WL(sp + 4, RL(RL(sp) + 2)); break;   /* GetGWorldPixMap */
    default:
        Fatal("QDExtensions selector $%04lX not implemented", d0 & 0xFFFF);
    }
    return sp + pop;
}

void QDDumpScreen(const char *path)
{
    BPTR f;
    int i;
    UBYTE pal[768], hdr[32];
    if (!Screen) return;
    for (i = 0; i < 256; i++) {
        UWORD c[3];
        QDGetClut(i, c);
        pal[i * 3] = c[0] >> 8; pal[i * 3 + 1] = c[1] >> 8; pal[i * 3 + 2] = c[2] >> 8;
    }
    f = Open((STRPTR)path, MODE_NEWFILE);
    if (!f) return;
    /* our own simple format: "WMSHOT" w h, 768 bytes palette, w*h index bytes (tools/shot2png.py) */
    memcpy(hdr, "WMSHOT01", 8);
    WW(hdr + 8, SCRW); WW(hdr + 10, SCRH);
    Write(f, hdr, 12);
    Write(f, pal, 768);
    Write(f, Screen, SCRW * SCRH);
    Close(f);
    Log("screen saved to %s\n", path);
    {
        ULONG p = ThePort(), vr, cr, pmh, pm;
        if (p) {
            vr = RL(p + 24); cr = RL(p + 28); pmh = RL(p + 2);
            pm = (RW(p + 6) & 0xC000) == 0xC000 && pmh ? RL(pmh) : p + 2;
            Log("  port $%08lX rect (%d,%d)-(%d,%d) bounds (%d,%d)-(%d,%d) base $%08lX vis (%d,%d)-(%d,%d) clip (%d,%d)-(%d,%d)\n", p,
                SW(p + 18), SW(p + 16), SW(p + 22), SW(p + 20),
                SW(pm + 8), SW(pm + 6), SW(pm + 12), SW(pm + 10), RL(pm),
                vr && RL(vr) ? SW(RL(vr) + 4) : -1, vr && RL(vr) ? SW(RL(vr) + 2) : -1, vr && RL(vr) ? SW(RL(vr) + 8) : -1, vr && RL(vr) ? SW(RL(vr) + 6) : -1,
                cr && RL(cr) ? SW(RL(cr) + 4) : -1, cr && RL(cr) ? SW(RL(cr) + 2) : -1, cr && RL(cr) ? SW(RL(cr) + 8) : -1, cr && RL(cr) ? SW(RL(cr) + 6) : -1);
        }
    }
    { extern void WinDump(void); WinDump(); }
}

void QDCleanup(void)
{
    if (Screen) FreeMem(Screen, SCRW * SCRH);
    Screen = 0;
}

ULONG QDThePort(void) { return ThePort(); }
ULONG QDMainDevice(void) { return MainGD; }
void QDSetPort(ULONG p) { SetThePort(p); }
void QDFrameRectAt(ULONG a) { R4 x; RdRect(a, &x); FrameR(x); }
void QDInitCPort(ULONG p) { InitColorPort(p); }
ULONG QDNewRgn(void) { return NewRgnH(); }
void QDRgnSet(ULONG h, WORD t, WORD l, WORD b, WORD r) { RgnSet(h, t, l, b, r); }

void QDInstallTraps(void)
{
    SetTB(0xA86E, T_InitGraf);
    SetTB(0xA86F, T_OpenPort);
    SetTB(0xA86D, T_InitPort);
    SetTB(0xA87D, T_ClosePort);
    SetTB(0xAA00, T_OpenCPort);
    SetTB(0xAA01, T_InitCPort);
    SetTB(0xAA02, T_ClosePort);         /* CloseCPort */
    SetTB(0xA873, T_SetPort);
    SetTB(0xA874, T_GetPort);
    SetTB(0xA875, T_SetPortBits);
    SetTB(0xA876, T_PortSize);
    SetTB(0xA877, T_MovePortTo);
    SetTB(0xA878, T_SetOrigin);
    SetTB(0xA879, T_SetClip);
    SetTB(0xA87A, T_GetClip);
    SetTB(0xA87B, T_ClipRect);
    SetTB(0xA87C, T_BackPat);
    SetTB(0xA89B, T_PenSize);
    SetTB(0xA89C, T_PenMode);
    SetTB(0xA89D, T_PenPat);
    SetTB(0xA89E, T_PenNormal);
    SetTB(0xA896, T_HidePen);
    SetTB(0xA897, T_ShowPen);
    SetTB(0xA89A, T_GetPen);
    SetTB(0xA898, T_GetPenState);
    SetTB(0xA899, T_SetPenState);
    SetTB(0xA893, T_MoveTo);
    SetTB(0xA894, T_Move);
    SetTB(0xA891, T_LineTo);
    SetTB(0xA892, T_Line);
    SetTB(0xA887, T_TextFont);
    SetTB(0xA888, T_TextFace);
    SetTB(0xA889, T_TextMode);
    SetTB(0xA88A, T_TextSize);
    SetTB(0xA88E, T_SpaceExtra);
    SetTB(0xA883, T_DrawChar);
    SetTB(0xA884, T_DrawString);
    SetTB(0xA885, T_DrawText);
    SetTB(0xA88D, T_CharWidth);
    SetTB(0xA88C, T_StringWidth);
    SetTB(0xA886, T_TextWidth);
    SetTB(0xA88B, T_GetFontInfo);
    SetTB(0xA8A1, T_FrameRect);
    SetTB(0xA8A2, T_PaintRect);
    SetTB(0xA8A3, T_EraseRect);
    SetTB(0xA8A4, T_InvertRect);
    SetTB(0xA8A5, T_FillRect);
    SetTB(0xAA0E, T_FillCRect);
    SetTB(0xA8B7, T_FrameOval);
    SetTB(0xA8B8, T_PaintOval);
    SetTB(0xA8B9, T_EraseOval);
    SetTB(0xA8BA, T_InvertOval);
    SetTB(0xA8BB, T_FillOval);
    SetTB(0xA8B0, T_FrameRoundRect);
    SetTB(0xA8B1, T_PaintRoundRect);
    SetTB(0xA8B2, T_EraseRoundRect);
    SetTB(0xA8B3, T_InvertRoundRect);
    SetTB(0xA8B4, T_FillRoundRect);
    SetTB(0xA8CB, T_OpenPoly);
    SetTB(0xA8CC, T_ClosePoly);
    SetTB(0xA8CD, T_KillPoly);
    SetTB(0xA8CE, T_OffsetPoly);
    SetTB(0xA8C6, T_FramePoly);
    SetTB(0xA8C7, T_PaintPoly);
    SetTB(0xA8C8, T_ErasePoly);
    SetTB(0xA8C9, T_InvertPoly);
    SetTB(0xA8CA, T_FillPoly);
    SetTB(0xA8EC, T_CopyBits);
    SetTB(0xA8EB, T_StdBits);
    SetTB(0xA8EF, T_ScrollRect);
    SetTB(0xA8D8, T_NewRgn);
    SetTB(0xA8D9, T_DisposeRgn);
    SetTB(0xA8DC, T_CopyRgn);
    SetTB(0xA8DD, T_SetEmptyRgn);
    SetTB(0xA8DE, T_SetRectRgn);
    SetTB(0xA8DF, T_RectRgn);
    SetTB(0xA8E0, T_OffsetRgn);
    SetTB(0xA8E1, T_InsetRgn);
    SetTB(0xA8E2, T_EmptyRgn);
    SetTB(0xA8E3, T_EqualRgn);
    SetTB(0xA8E4, T_SectRgn);
    SetTB(0xA8E5, T_UnionRgn);
    SetTB(0xA8E6, T_DiffRgn);
    SetTB(0xA8E7, T_XorRgn);
    SetTB(0xA8E8, T_PtInRgn);
    SetTB(0xA8E9, T_RectInRgn);
    SetTB(0xA8D2, T_FrameRgn);
    SetTB(0xA8D3, T_PaintRgn);
    SetTB(0xA8D4, T_EraseRgn);
    SetTB(0xA8D5, T_InvertRgn);
    SetTB(0xA8D6, T_FillRgn);
    SetTB(0xA8DA, T_OpenRgn);
    SetTB(0xA8DB, T_CloseRgn);
    SetTB(0xA870, T_LocalToGlobal);
    SetTB(0xA871, T_GlobalToLocal);
    SetTB(0xA865, T_GetPixel);
    SetTB(0xA861, T_Random);
    SetTB(0xAA14, T_RGBForeColor);
    SetTB(0xAA15, T_RGBBackColor);
    SetTB(0xAA19, T_GetForeColor);
    SetTB(0xAA1A, T_GetBackColor);
    SetTB(0xA862, T_ForeColor);
    SetTB(0xA863, T_BackColor);
    SetTB(0xAA33, T_Color2Index);
    SetTB(0xAA34, T_Index2Color);
    SetTB(0xAA18, T_GetCTable);
    SetTB(0xAA24, T_DisposeCTable);
    SetTB(0xAA28, T_GetCTSeed);
    SetTB(0xAA40, T_QDError);
    SetTB(0xAA3F, T_SetEntries);
    SetTB(0xAA2A, T_GetMainDevice);
    SetTB(0xAA29, T_GetDeviceList);
    SetTB(0xAA32, T_GetGDevice);
    SetTB(0xAA31, T_SetGDevice);
    SetTB(0xAA2B, T_GetNextDevice);
    SetTB(0xAA2C, T_TestDeviceAttribute);
    SetTB(0xAA2D, T_SetDeviceAttribute);
    SetTB(0xAA39, T_MakeITable);
    SetTB(0xAA07, T_NewPixPat);
    SetTB(0xAA08, T_DisposePixPat);
    SetTB(0xAA0C, T_GetPixPat);
    SetTB(0xAA0A, T_PenPixPat);
    SetTB(0xAA0B, T_BackPixPat);
    SetTB(0xAA03, T_NewPixMap);
    SetTB(0xAA04, T_DisposePixMap);
    SetTB(0xAA05, T_CopyPixMap);
    SetTB(0xA9BC, T_GetPicture);
    SetTB(0xA8F6, T_DrawPicture);
    SetTB(0xA8F5, T_KillPicture);
    SetTB(0xAB1D, T_QDExtensions);
    (void)T_GetGrayRgnHandle;
}
