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
#include <math.h>
#include "mac.h"
#include "rgn.h"


UBYTE *Screen;                      /* frame buffer, SCRW x SCRH */
ULONG MainGD;                       /* GDHandle */
static ULONG MainPM;                /* PixMapHandle */
static ULONG MainCT;                /* CTabHandle */
static ULONG CurGD;
static ULONG QDGlobals;             /* address of thePort in the A5 world */
ULONG CTSeed = 100;
static int ITabDirty = 1;               /* the device inverse table needs building (ITabCheck) */
static int ITLo = 256, ITHi = -1, ITFull = 1;   /* device entries changed since it was built; or all of it */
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
/* the Mac's 16 standard colours ('clut' 4) */
static const UWORD C16[16][3] = {
    { 0xFFFF, 0xFFFF, 0xFFFF }, { 0xFC00, 0xF37D, 0x052F }, { 0xFFFF, 0x648A, 0x028C }, { 0xDD6B, 0x08C2, 0x06A2 },
    { 0xF2D7, 0x0856, 0x84EC }, { 0x46E3, 0x0000, 0xA53E }, { 0x0000, 0x0000, 0xD400 }, { 0x0241, 0xAB54, 0xEAFF },
    { 0x1F21, 0xB793, 0x1431 }, { 0x0000, 0x64AF, 0x11B0 }, { 0x5600, 0x2C9D, 0x0524 }, { 0x90D7, 0x7160, 0x3A34 },
    { 0xC000, 0xC000, 0xC000 }, { 0x8000, 0x8000, 0x8000 }, { 0x4000, 0x4000, 0x4000 }, { 0, 0, 0 } };

/* device entries the Palette Manager animates (pmAnimated, AnimateEntry/AnimatePalette): colour matching
 * against the screen never picks them, as on the Mac - their colour changes under the pixel (SimCity's
 * tool highlight over water flickered through the water's animation colours) */
UBYTE ClutAnimated[256];
static ULONG DevCT(void);
/* nearest entry of colour table ct (a ColorTable, not a handle) */
extern ULONG CTSeed;
static struct CtC { ULONG key; UBYTE idx; UWORD gen; } CtCache[2048];
static UWORD CtGen = 1;         /* an answer of another generation is forgotten (a game that animates one colour every frame had 16 KB cleared for it) */
static ULONG CtCacheSeed, CtCacheGen, CtAnimGen;       /* CtAnimGen: the animated-entry flags changed */
/* the same for other tables (an offscreen GWorld has a copy of its own; Time Pilot sets a colour 20 times
 * a frame there, and 256 comparisons took 1 ms on a 68030). The program may change such a table without a
 * word: an exact match is looked for again up to its old place, for any other answer the table's sum must
 * be the same */
static struct CtO { ULONG ct, key, sum; UWORD n; UBYTE idx, exact; } CtOther[256];
static ULONG CtSum(ULONG ct, int n)
{
    const ULONG *p = (const ULONG *)(ct + 8);
    ULONG a = n, b = 0;
    for (; n >= 4; n -= 4, p += 8) {
        a += p[0]; b += a; a += p[1]; b += a; a += p[2]; b += a; a += p[3]; b += a;
        a += p[4]; b += a; a += p[5]; b += a; a += p[6]; b += a; a += p[7]; b += a;
    }
    for (; n > 0; n--, p += 2) { a += p[0]; b += a; a += p[1]; b += a; }
    return b ^ (a << 7);
}
int CtIdx(ULONG ct, UWORD r, UWORD g, UWORD b)
{
    int i, best = 0, n = RW(ct + 6) + 1, dev = ct == DevCT();
    struct CtC *ch = 0;
    struct CtO *co = 0;
    LONG bd = 0x7FFFFFFF;
    if (n > 256) n = 256;
    /* like the Palette Manager: black is 255 and white is 0 when those entries still hold them */
    if (n == 256 && (r | g | b) < 0x100 && RW(ct + 8 + 255 * 8 + 2) < 0x100 && RW(ct + 8 + 255 * 8 + 4) < 0x100 && RW(ct + 8 + 255 * 8 + 6) < 0x100)
        return 255;
    if ((r & g & b) >= 0xFF00 && RW(ct + 10) >= 0xFF00 && RW(ct + 12) >= 0xFF00 && RW(ct + 14) >= 0xFF00)
        return 0;
    if (dev) {
        /* the screen's table: answers are remembered until its colours change. A picture with a
         * 256-entry colour table asks 256 times, and Word 5.1 draws 42 such pictures for one new
         * document - 65000 comparisons each, 0.2 s a picture on a 68060 */
        ULONG key = ((ULONG)(r >> 8) << 16) | ((ULONG)(g >> 8) << 8) | (b >> 8);
        if (CtCacheSeed != CTSeed || CtCacheGen != CtAnimGen) { if (!++CtGen) { memset(CtCache, 0, sizeof CtCache); CtGen = 1; } CtCacheSeed = CTSeed; CtCacheGen = CtAnimGen; }
        ch = &CtCache[(key * 2654435761UL) >> 21];
        if (ch->key == (key | 0x80000000UL) && ch->gen == CtGen) return ch->idx;
        ch->key = key | 0x80000000UL; ch->gen = CtGen;
    } else if (n > 16) {
        ULONG key = ((ULONG)(r >> 8) << 16) | ((ULONG)(g >> 8) << 8) | (b >> 8);
        co = &CtOther[((key ^ (ct >> 3)) * 2654435761UL) >> 24];
        if (co->ct == ct && co->key == key && co->n == n) {
            if (co->exact) {
                /* the first entry that has the colour, as the search below finds it: in a fade many have the
                 * same one, and which of them it is shows when they change again (Colonization) */
                ULONG e = ct + 8;
                for (i = 0; i <= co->idx; i++, e += 8)
                    if (RB(e + 2) == r >> 8 && RB(e + 4) == g >> 8 && RB(e + 6) == b >> 8) return i;
            } else if (CtSum(ct, n) == co->sum) return co->idx;
        }
        co->ct = ct; co->key = key; co->n = n;
    }
    for (i = 0; i < n; i++) {
        ULONG e = ct + 8 + i * 8;
        LONG dr, dg, db, d;
        if (dev && ClutAnimated[i]) continue;
        dr = (RW(e + 2) >> 8) - (r >> 8);
        if ((d = dr * dr * 3) >= bd) continue;
        dg = (RW(e + 4) >> 8) - (g >> 8);
        if ((d += dg * dg * 4) >= bd) continue;
        db = (RW(e + 6) >> 8) - (b >> 8);
        d += db * db * 2;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    if (ch) ch->idx = best;
    if (co) { co->idx = best; co->exact = !bd; if (bd) co->sum = CtSum(ct, n); }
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

/* DEPTH=: a map that lies in the program's low-colour screen is drawn in the 8-bit one */
static ULONG DevCT(void);
static void LowScreen(Bits *b)
{
    LONG off = b->base - MacScreen, y;
    if (off < 0 || off >= MacRow * SCRH || b->rb != MacRow) return;
    if (DepthStale) DepthIn();
    y = off / MacRow;
    b->top -= y; b->left -= (off - y * MacRow) * 8 / ScrBits;       /* a map that starts inside the screen: the same pixels seen from its corner */
    b->base = Screen; b->rb = SCRW; b->depth = 8; b->ct = DevCT();
}

static void PixOf(ULONG pm, Bits *b)
{
    b->base = (UBYTE *)RL(pm);
    b->rb = RW(pm + 4) & 0x3FFF;
    b->top = SW(pm + 6); b->left = SW(pm + 8); b->bottom = SW(pm + 10); b->right = SW(pm + 12);
    b->depth = RW(pm + 32);
    b->ct = (RL(pm + 42) && RL(RL(pm + 42))) ? RL(RL(pm + 42)) : 0;
    if (DepthOn) LowScreen(b);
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
    if (DepthOn) LowScreen(b);
    else if (b->base == Screen) {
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
    /* not portRect: QuickDraw clips to visRgn, clipRgn and the bits' bounds only. Microsoft Excel 4.0
     * leaves the portRect of its offscreen port empty - its toolbar buttons stayed undrawn (noise) */
    RgnBox(RL(port + 24), c);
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

/* a window's visible picture (its visRgn, not its clipRgn), kept by local position: MoveWindow carries
 * it to the new place as the Mac does. Without it, a moved dialog of Photoshop 4.0 kept what was on the
 * screen there - Photoshop redraws only some of its items on the update. */
void ScreenDirty(int l, int t, int r, int b);
typedef struct { R4 r; LONG w; UBYTE *pix, *ok; } VisSave;
static int VisClip(ULONG port, Clip *cl, R4 *k)
{
    static ULONG wide;
    ULONG clip = RL(port + 28);
    k->t = SW(port + 16); k->l = SW(port + 18); k->b = SW(port + 20); k->r = SW(port + 22);
    if (k->b <= k->t || k->r <= k->l || (LONG)(k->b - k->t) * (k->r - k->l) > (LONG)SCRW * SCRH) return 0;
    if (!wide && (wide = NewRgnH())) RgnSet(wide, -32767, -32767, 32767, 32767);
    if (wide) WL(port + 28, wide);
    ClipMake(cl, port, k, 0);
    WL(port + 28, clip);
    return 1;
}
void *QDVisSave(ULONG port)
{
    Bits b;
    Clip cl;
    R4 k;
    VisSave *v;
    WORD sp[2 * MAXX];
    int y, si, ns;
    if (!port || !RL(port + 2)) return 0;
    BitsOf(port + 2, &b);
    if (b.depth != 8 || b.base != Screen || !VisClip(port, &cl, &k)) return 0;
    v = AllocVec(sizeof *v + 2 * (LONG)(k.b - k.t) * (k.r - k.l), MEMF_ANY | MEMF_CLEAR);
    if (!v) { ClipFree(&cl); return 0; }
    v->r = k; v->w = k.r - k.l;
    v->pix = (UBYTE *)(v + 1); v->ok = v->pix + (LONG)(k.b - k.t) * v->w;
    for (y = k.t; y < k.b; y++)
        for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
            LONG o = (LONG)(y - k.t) * v->w + (sp[si] - k.l);
            memcpy(v->pix + o, b.base + (LONG)(y - b.top) * b.rb + (sp[si] - b.left), sp[si + 1] - sp[si]);
            memset(v->ok + o, 1, sp[si + 1] - sp[si]);
        }
    ClipFree(&cl);
    return v;
}
void QDVisRestore(ULONG port, void *vp)
{
    VisSave *v = vp;
    Bits b;
    Clip cl;
    R4 k;
    WORD sp[2 * MAXX];
    int y, x, si, ns;
    if (!v) return;
    BitsOf(port + 2, &b);
    if (b.depth == 8 && b.base == Screen && VisClip(port, &cl, &k)) {
        if (k.t < v->r.t) k.t = v->r.t;
        if (k.l < v->r.l) k.l = v->r.l;
        if (k.b > v->r.b) k.b = v->r.b;
        if (k.r > v->r.r) k.r = v->r.r;
        for (y = k.t; y < k.b; y++)
            for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2)
                for (x = sp[si]; x < sp[si + 1]; x++) {
                    LONG o = (LONG)(y - v->r.t) * v->w + (x - v->r.l);
                    if (v->ok[o]) b.base[(LONG)(y - b.top) * b.rb + (x - b.left)] = v->pix[o];
                }
        ClipFree(&cl);
        if (k.b > k.t && k.r > k.l) ScreenDirty(k.l - b.left, k.t - b.top, k.r - b.left, k.b - b.top);
    }
    FreeVec(v);
}

void ScreenDirty(int l, int t, int r, int b);
static int PortFg(ULONG port) { return IsCPort(port) ? (RL(port + 80) & 0xFF) : OldColorIdx(RL(port + 80)); }
static int PortBk(ULONG port) { return IsCPort(port) ? (RL(port + 84) & 0xFF) : OldColorIdx(RL(port + 84)); }
/* a port's colours in a 1-bit bitmap: 1 = black (the nearer of black and white, as the Mac's 1-bit
 * inverse table gives). By the colour, not the index: a program's own colour table need not have
 * white at 0 (Railroad Tycoon's world screen came out in the window colour instead of black) */
static int Bit1(ULONG port, int bk)
{
    ULONG c;
    if (!IsCPort(port)) return RL(port + (bk ? 84 : 80)) != 30;         /* whiteColor */
    c = port + (bk ? 42 : 36);
    return (ULONG)RW(c) + RW(c + 2) + RW(c + 4) < 3 * 0x8000UL;
}

/* a pattern source: either 8 bytes of 1-bit pattern, or an 8-bit pixel pattern */
typedef struct { const UBYTE *bits; UBYTE *pix; LONG prb; int w, h; } Pat;

static void PatFromPixPat(ULONG pph, Pat *p)
{
    ULONG pp = DEREF(pph);
    p->bits = 0; p->pix = 0;
    if (RW(pp) == 1 && RL(pp + 2) && RL(pp + 6)) {
        ULONG pm = DEREF(RL(pp + 2));
        int depth = RW(pm + 32);
        p->h = SW(pm + 10) - SW(pm + 6);
        p->w = SW(pm + 12) - SW(pm + 8);
        if (depth == 8 && DEREF(RL(pp + 6))) {
            p->pix = (UBYTE *)DEREF(RL(pp + 6));
            p->prb = RW(pm + 4) & 0x3FFF;
            if (p->w > 0 && p->h > 0) return;
        } else if ((depth == 1 || depth == 2 || depth == 4) && p->w > 0 && p->h > 0 && p->w <= 64 && p->h <= 64
                   && DEREF(RL(pp + 6))) {
            /* a 1/2/4-bit pattern (Photoshop 4.0's dialog and palette backgrounds): expanded through its
             * own colour table to screen indexes; two buffers, for a pen and a back pattern at once */
            static UBYTE buf[2][64 * 64];
            static int which;
            UBYTE map[16], *o = buf[which ^= 1];
            const UBYTE *src = (const UBYTE *)DEREF(RL(pp + 6));
            ULONG ct = RL(pm + 42) ? DEREF(RL(pm + 42)) : 0;
            LONG rb = RW(pm + 4) & 0x3FFF;
            int i, x, y, n = 1 << depth, ppb = 8 / depth;
            for (i = 0; i < n; i++) {
                if (ct && i <= SW(ct + 6)) map[i] = Color2Idx(RW(ct + 10 + i * 8), RW(ct + 12 + i * 8), RW(ct + 14 + i * 8));
                else map[i] = i == 0 ? Color2Idx(0xFFFF, 0xFFFF, 0xFFFF) : Color2Idx(0, 0, 0);
            }
            for (y = 0; y < p->h; y++)
                for (x = 0; x < p->w; x++) {
                    UBYTE b = src[y * rb + x / ppb];
                    int sh = 8 - depth * (x % ppb + 1);
                    o[y * p->w + x] = map[(b >> sh) & (n - 1)];
                }
            p->pix = o; p->prb = p->w;
            return;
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
/* n pixels of one colour, in long words: the library's memset writes bytes, and a full screen took 65 ms on a G4 Mac mini's 68k */
static void Row8(UBYTE *d, int c, int n)
{
    ULONG v = (UBYTE)c * 0x01010101UL, *p;
    while (n > 0 && ((ULONG)d & 3)) { *d++ = c; n--; }
    for (p = (ULONG *)d; n >= 32; n -= 32, p += 8) { p[0] = v; p[1] = v; p[2] = v; p[3] = v; p[4] = v; p[5] = v; p[6] = v; p[7] = v; }
    for (; n >= 4; n -= 4) *p++ = v;
    for (d = (UBYTE *)p; n > 0; n--) *d++ = c;
}
/* pixels x0 up to x1 of a 1-bit row with one row of a pattern (pb: its set bits), whole bytes at a time; fgb, bkb: the colours. An
 * erased 640 x 50 mask took 65 ms one by one (Command & Conquer draws its captions through one) */
static void Row1(UBYTE *row, int x0, int x1, int pb, int mode, int fgb, int bkb)
{
    UBYTE v = (fgb ? pb : 0) | (bkb ? ~pb : 0), *d = row + (x0 >> 3), *e = row + ((x1 - 1) >> 3), m = 0xFF >> (x0 & 7), last = 0xFF << (7 - ((x1 - 1) & 7));
    if (x1 <= x0) return;
    for (;; d++, m = 0xFF) {
        UBYTE on;
        if (d == e) m &= last;
        else if (m == 0xFF && mode == 8) { int n = e - d; memset(d, v, n); d = e; m = last; }
        on = pb & m;
        if (mode == 8) *d = (*d & ~m) | (v & m);
        else if (mode == 10) *d ^= on;
        else if (mode == 9 ? fgb : bkb) *d |= on;
        else *d &= ~on;
        if (d == e) return;
    }
}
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
        /* the colours count: Photoshop 4's Type Tool draws white text on black */
        int fgb = Bit1(port, 0), bkb = Bit1(port, 1);
        ClipMake(&cl, port, &rc, mask);
        rc = cl.box;
        mode &= 0x3F;
        notp = mode >= 12;
        mode = 8 + (mode & 3);
        for (y = rc.t; y < rc.b; y++)
        for (ns = ClipSpans(&cl, y, rc.l, rc.r, sp), si = 0; si < ns; si += 2)
            if (!pat->pix) Row1(b.base + (LONG)(y - b.top) * b.rb, sp[si] - b.left, sp[si + 1] - b.left, (notp ? ~pat->bits[(y - b.top) & 7] : pat->bits[(y - b.top) & 7]) & 255, mode, fgb, bkb);
            else for (x = sp[si]; x < sp[si + 1]; x++) {
                int px = x - b.left, on;
                UBYTE *d = b.base + (LONG)(y - b.top) * b.rb + (px >> 3), bit = 0x80 >> (px & 7);
                on = pat->pix[((y - b.top) % pat->h) * pat->prb + (px % pat->w)] != 0;
                on ^= notp;
                switch (mode) {
                case 8: if (on ? fgb : bkb) *d |= bit; else *d &= ~bit; break;
                case 9: if (on) { if (fgb) *d |= bit; else *d &= ~bit; } break;
                case 10: if (on) *d ^= bit; break;
                case 11: if (on) { if (bkb) *d |= bit; else *d &= ~bit; } break;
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
        if (!pat->pix) {
            /* a row of an 8x8 pattern without the per-pixel work: all one colour (most fills are solid:
             * erasing a window, painting a background), nothing to do, or eight pixels repeated.
             * SimCity 2000 paints its city window black before each full redraw: 265000 pixels took a
             * third of a second one by one, and the screen and the pointer waited that long */
            UBYTE pb = notp ? ~pat->bits[py] : pat->bits[py];
            int len = sp[si + 1] - sp[si], k;
            if (pb == 0xFF || pb == 0) {
                if (mode == 8) { Row8(d, pb ? fg : bk, len); continue; }
                if (mode == 9) { if (pb) Row8(d, fg, len); continue; }
                if (mode == 11) { if (pb) Row8(d, bk, len); continue; }
                if (!pb) continue;                          /* patXor with nothing set */
            } else if (mode == 8) {
                UBYTE tile[8];
                int px0 = sp[si] - b.left;
                for (k = 0; k < 8; k++) tile[k] = (pb >> (7 - k)) & 1 ? fg : bk;
                for (k = 0; k < len; k++) d[k] = tile[(px0 + k) & 7];
                continue;
            }
        } else if (mode == 8 && pat->w > 0 && pat->h > 0) {
            /* a row of a colour pattern: one colour, or its pixels in turn (px and y - b.top are not negative: inside the pixels) */
            const UBYTE *q = pat->pix + ((y - b.top) % pat->h) * pat->prb;
            int len = sp[si + 1] - sp[si], k, at = (sp[si] - b.left) % pat->w;
            for (k = 1; k < pat->w && q[k] == q[0]; k++) ;
            if (k == pat->w) { Row8(d, q[0], len); continue; }
            for (k = 0; k < len; k++) { d[k] = q[at]; if (++at == pat->w) at = 0; }
            continue;
        }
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
/* lines drawn while a region is open: their edges, filled even-odd at CloseRgn (as QuickDraw does,
 * a line from v0 to v1 inverts everything to its right on rows v0..v1-1). Railroad Tycoon's WDEF 303
 * outlines its windows' torn bottom edge this way. */
static WORD *RecEdge;
static int RecEdges, RecEdgeMax;
static void RecLine(WORD v0, WORD h0, WORD v, WORD h)
{
    if (v0 == v) return;                    /* a horizontal line inverts nothing */
    if (RecEdges == RecEdgeMax) {
        int m = RecEdgeMax ? RecEdgeMax * 2 : 256;
        WORD *n = AllocVec(m * 8, MEMF_ANY);
        if (!n) return;
        if (RecEdge) { memcpy(n, RecEdge, RecEdges * 8); FreeVec(RecEdge); }
        RecEdge = n; RecEdgeMax = m;
    }
    RecEdge[RecEdges * 4] = v0; RecEdge[RecEdges * 4 + 1] = h0;
    RecEdge[RecEdges * 4 + 2] = v; RecEdge[RecEdges * 4 + 3] = h;
    RecEdges++;
}
static void RecLinesClose(void)
{
    WORD top = 32767, bot = -32768, y;
    int i, k, a, b;
    RgnB sh, row, out;
    if (!RecEdges) return;
    for (i = 0; i < RecEdges; i++) {
        WORD v0 = RecEdge[i * 4], v1 = RecEdge[i * 4 + 2];
        if (v0 < top) top = v0;
        if (v1 < top) top = v1;
        if (v0 > bot) bot = v0;
        if (v1 > bot) bot = v1;
    }
    RgnFromRect(&sh, 0, 0, 0, 0);
    for (y = top; y < bot; y++) {
        LONG xs[64];
        k = 0;
        for (i = 0; i < RecEdges && k < 64; i++) {
            LONG v0 = RecEdge[i * 4], h0 = RecEdge[i * 4 + 1], v1 = RecEdge[i * 4 + 2], h1 = RecEdge[i * 4 + 3];
            if (v0 > v1) { LONG t = v0; v0 = v1; v1 = t; t = h0; h0 = h1; h1 = t; }
            if (y < v0 || y >= v1) continue;
            xs[k++] = h0 + (h1 - h0) * (y - v0) / (v1 - v0);
        }
        for (a = 1; a < k; a++) for (b = a; b > 0 && xs[b - 1] > xs[b]; b--) { LONG t = xs[b]; xs[b] = xs[b - 1]; xs[b - 1] = t; }
        for (a = 0; a + 1 < k; a += 2) {
            if (xs[a + 1] <= xs[a]) continue;
            RgnFromRect(&row, y, xs[a], y + 1, xs[a + 1]);
            RgnOp(&sh, &row, &out, RGN_UNION);
            RgnFree(&sh); RgnFree(&row);
            sh = out;
        }
    }
    RgnOp(&RecRgn, &sh, &out, RGN_XOR);
    RgnFree(&RecRgn); RgnFree(&sh);
    RecRgn = out;
    RecEdges = 0;
}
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
static ULONG PicH, PicPort;
static void PicLine(ULONG p, WORD v0, WORD h0, WORD v, WORD h);
static void PicText(ULONG p, const UBYTE *s, int n);
static void PicRect(int op, ULONG rect, ULONG pat);
static void LineToPt(WORD v, WORD h)
{
    ULONG port = ThePort();
    WORD v0, h0, pw, ph;
    int dx, dy, sx, sy, err;
    if (!port) return;
    v0 = SW(port + 48); h0 = SW(port + 50);
    WW(port + 48, v); WW(port + 50, h);
    if (PicH) PicLine(port, v0, h0, v, h);
    if (PolyH) PolyLine(v0, h0, v, h);
    if (RgnRecording) { RecLine(v0, h0, v, h); return; }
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
/* n bits from bit sx of a row to bit dx of another, in a CopyBits mode 0 to 7 */
static void Blit1(UBYTE *drow, LONG dx, const UBYTE *srow, LONG sx, LONG n, int mode)
{
    ULONG *d = (ULONG *)(drow + (dx >> 5) * 4);
    LONG lead = dx & 31, end = lead + n;        /* in bits from *d */
    const UBYTE *s;
    ULONG inv = mode & 4 ? ~0UL : 0;
    int sh, op = mode & 3;
    sx -= lead;                                 /* the source bit that belongs to the first bit of *d */
    s = srow + (sx >> 3); sh = sx & 7;
    for (; end > 0; end -= 32, lead = 0, s += 4, d++) {
        ULONG v = *(const ULONG *)s, m = ~0UL;
        if (sh) v = v << sh | s[4] >> (8 - sh);
        v ^= inv;
        if (lead) m >>= lead;
        if (end < 32) m &= ~0UL << (32 - end);
        if (op == 0) *d = m == ~0UL ? v : (*d & ~m) | (v & m);
        else if (op == 1) *d |= v & m;
        else if (op == 2) *d ^= v & m;
        else *d &= ~(v & m);
    }
}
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
    UBYTE pmap[16];
    Clip cl;
    WORD sp[2 * MAXX];
    BitsOf(srcbm, &s);
    BitsOf(dstbm, &d);
    RdRect(srcr, &sr);
    RdRect(dstr, &dr);
    if (REmpty(&sr) || REmpty(&dr)) return;
    if (d.depth != 8 && d.depth != 1) { Once("CopyBits to a 2/4/16/32-bit destination"); return; }
    if (s.depth == 16 || s.depth == 32) {
        /* a 16/32-bit source (Photoshop 4.0's filter previews): the source rectangle as an 8-bit pixmap
         * in the screen's colours, then copied as usual */
        R4 ss = sr;
        UBYTE pm[50], *b8;
        LONG w, h, rb8;
        ULONG lastc = 0xFFFFFFFF;
        int lasti = 0;
        if (ss.t < s.top) ss.t = s.top;
        if (ss.l < s.left) ss.l = s.left;
        if (ss.b > s.bottom) ss.b = s.bottom;
        if (ss.r > s.right) ss.r = s.right;
        w = ss.r - ss.l; h = ss.b - ss.t;
        if (w <= 0 || h <= 0 || !s.base) return;
        rb8 = (w + 3) & ~3;
        if (!(b8 = AllocVec(rb8 * h, MEMF_ANY))) return;
        for (y = 0; y < h; y++) {
            const UBYTE *row = s.base + (LONG)(ss.t + y - s.top) * s.rb;
            for (x = 0; x < w; x++) {
                UWORD r, g, b;
                ULONG cc;
                if (s.depth == 32) { const UBYTE *px = row + (ss.l + x - s.left) * 4; r = px[1]; g = px[2]; b = px[3]; }
                else { UWORD v = (row[(ss.l + x - s.left) * 2] << 8) | row[(ss.l + x - s.left) * 2 + 1];
                       r = ((v >> 10) & 31) * 255 / 31; g = ((v >> 5) & 31) * 255 / 31; b = (v & 31) * 255 / 31; }
                cc = ((ULONG)r << 16) | (g << 8) | b;
                if (cc != lastc) { lastc = cc; lasti = Color2Idx(r * 0x101, g * 0x101, b * 0x101); }
                b8[y * rb8 + x] = lasti;
            }
        }
        memset(pm, 0, sizeof pm);
        WL(pm, (ULONG)b8);
        WW(pm + 4, rb8 | 0x8000);
        WW(pm + 6, ss.t); WW(pm + 8, ss.l); WW(pm + 10, ss.b); WW(pm + 12, ss.r);
        WW(pm + 32, 8); WW(pm + 34, 1); WW(pm + 36, 8);
        QDCopyBits2((ULONG)pm, dstbm, srcr, dstr, mode, mask);
        FreeVec(b8);
        return;
    }
    if (s.depth != 8 && s.depth != 4 && s.depth != 2 && s.depth != 1) { Once("CopyBits from an odd-depth source"); return; }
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
    /* 1 bit to 1 bit, not scaled: whole longs. With DEPTH=1 "the screen" is the program's own 1-bit one:
     * Beyond Dark Castle copies its whole picture there for every frame (0.45 s each, pixel by pixel) */
    {
        int dscr = DepthOn && ScrBits == 1 && d.base == Screen, sscr = DepthOn && ScrBits == 1 && s.base == Screen;
        if ((d.depth == 1 || dscr) && (s.depth == 1 || sscr) && !(dscr && sscr) && s.base != d.base && dw == sw && dh == sh && mode >= 0 && mode < 8
            && (!dscr || !port || ((PortFg(port) == 1 || PortFg(port) == 255) && PortBk(port) == 0))) {
            UBYTE *db = d.base, *sb = s.base;
            LONG drb = d.rb, srb = s.rb;
            if (dscr || sscr) { if (DepthStale) DepthIn(); DepthOut(); }
            if (dscr) { db = MacScreen; drb = MacRow; }
            if (sscr) { sb = MacScreen; srb = MacRow; }
            if (k.t < dr.t + (s.top - sr.t)) k.t = dr.t + (s.top - sr.t);
            if (k.b > dr.t + (s.bottom - sr.t)) k.b = dr.t + (s.bottom - sr.t);
            for (y = k.t; y < k.b; y++) {
                const UBYTE *srow = sb + (sr.t + (y - dr.t) - s.top) * srb;
                UBYTE *drow = db + (y - d.top) * drb;
                for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
                    LONG x0 = sp[si], x1 = sp[si + 1], sx = sr.l + (x0 - dr.l) - s.left, over;
                    if (sx < 0) { x0 -= sx; sx = 0; }
                    over = sx + (x1 - x0) - (s.right - s.left);
                    if (over > 0) x1 -= over;
                    if (x1 > x0) Blit1(drow, x0 - d.left, srow, sx, x1 - x0, mode);
                }
            }
            if (dscr) DepthStale = 1;           /* fetched into Screen when next needed */
            ClipFree(&cl);
            return;
        }
    }
    if (d.base == Screen) ScreenDirty(k.l - d.left, k.t - d.top, k.r - d.left, k.b - d.top);
    { extern int TraceOn; static int nb; if (TraceOn && d.base == Screen && k.b > 475 && k.t < k.b && nb < 12) { void CurTrapLog(const char *); char m[120]; nb++;
        sprintf(m, "copybits to (%d,%d)-(%d,%d) mode %d", k.l, k.t, k.r, k.b, mode); CurTrapLog(m); } }
    { extern int TraceOn; static int nt; if (TraceOn && nt < 6000) { void CurTrapLog(const char *); char m[160]; nt++;
        sprintf(m, "copybits %d-bit base $%08lX rb %ld (%ld,%ld)-(%ld,%ld) -> %d-bit rb %ld %s (%ld,%ld)-(%ld,%ld) mode %d%s", s.depth, (ULONG)s.base, (long)s.rb,
            (long)sr.l, (long)sr.t, (long)sr.r, (long)sr.b, d.depth, (long)d.rb, d.base == Screen ? "screen" : "off",
            (long)dr.l, (long)dr.t, (long)dr.r, (long)dr.b, mode, mask ? " mask" : ""); CurTrapLog(m); } }
    { extern int TraceOn; static int nd; if (TraceOn && nd < 6 && d.base == Screen && s.base != Screen && s.depth == 8 && s.rb <= 40) { nd++;
        Log("  src bits $%08lX: rowBytes $%04X pmVersion %d packType %d pixelType %d pixelSize %d cmpCount %d cmpSize %d pmTable $%08lX; data %08lX %08lX %08lX %08lX\n", srcbm, RW(srcbm + 4), RW(srcbm + 14), RW(srcbm + 16), RW(srcbm + 30), RW(srcbm + 32), RW(srcbm + 34), RW(srcbm + 36), RL(srcbm + 42),
            RL((ULONG)s.base), RL((ULONG)s.base + 4), RL((ULONG)s.base + 8), RL((ULONG)s.base + 12));
        if ((RW(srcbm + 4) & 0x8000) && RL(srcbm + 42) && RL(RL(srcbm + 42))) { ULONG ct = RL(RL(srcbm + 42)); Log("  its table: seed $%08lX flags $%04X size %d; %04X:%04X %04X %04X, %04X:%04X %04X %04X\n", RL(ct), RW(ct + 4), SW(ct + 6), RW(ct + 8), RW(ct + 10), RW(ct + 12), RW(ct + 14), RW(ct + 16), RW(ct + 18), RW(ct + 20), RW(ct + 22)); } } }
    if (CopyBitsDebug > 0) {
        CopyBitsDebug--;
        Log("CopyBits d(%d,%d,%d,%d) s(%d,%d,%d,%d) %d-bit->%d-bit dstbase %s mode %d mask %s -> clip (%d,%d,%d,%d)\n",
            dr.t, dr.l, dr.b, dr.r, sr.t, sr.l, sr.b, sr.r, s.depth, d.depth,
            d.base == Screen ? "screen" : "other", mode, mask ? "yes" : "no", k.t, k.l, k.b, k.r);
    }
    if (d.depth == 1) {
        /* into a 1-bit bitmap (Ms. MacPerson draws its sprite mask sheets, version 1 pictures, into one
         * and makes regions of them with BitMapToRegion). A deeper source pixel is black unless it is
         * index 0 (white). Modes: srcCopy/srcOr/srcXor/srcBic, +4 = the source inverted; transparent
         * acts as srcOr, others as srcCopy. */
        int op = mode == 36 ? 1 : (mode & ~7) ? 0 : (mode & 3), inv = !(mode & ~7) && (mode & 4);
        for (y = k.t; y < k.b; y++) {
            LONG syy = sr.t + (dh == sh ? y - dr.t : (y - dr.t) * sh / dh);
            const UBYTE *srow;
            UBYTE *drow = d.base + (y - d.top) * d.rb;
            if (syy < s.top || syy >= s.bottom) continue;
            srow = s.base + (syy - s.top) * s.rb;
            for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2)
                for (x = sp[si]; x < sp[si + 1]; x++) {
                    LONG sx = sr.l + (dw == sw ? x - dr.l : (x - dr.l) * sw / dw) - s.left, dx = x - d.left;
                    int sb, db, m = 0x80 >> (dx & 7);
                    if (sx < 0 || sx >= s.right - s.left) continue;
                    if (s.depth == 1) sb = (srow[sx >> 3] >> (7 - (sx & 7))) & 1;
                    else if (s.depth == 8) sb = srow[sx] != 0;
                    else { LONG bit = sx * s.depth; sb = ((srow[bit >> 3] >> (8 - s.depth - (bit & 7))) & ((1 << s.depth) - 1)) != 0; }
                    sb ^= inv;
                    db = (drow[dx >> 3] & m) != 0;
                    db = op == 0 ? sb : op == 1 ? (db | sb) : op == 2 ? (db ^ sb) : (db & !sb);
                    if (db) drow[dx >> 3] |= m; else drow[dx >> 3] &= ~m;
                }
        }
        ClipFree(&cl);
        return;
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
            int itab = RW(s.ct + 4) & 0xC000;
            /* a screen-type table whose value fields are all 0 names no device colours: its colours count
             * (Lode Runner: The Legend Returns; every colour of its backdrop came out as 0, white) */
            if (itab && ns2 > 2 && !RW(s.ct + 8 + 8) && !RW(s.ct + 8 + 2 * 8) && !RW(s.ct + 8 + (ns2 - 1) * 8)) itab = 0;
            if (itab) hd = 0;                           /* an index table does not depend on the destination */
            if (s.ct != mcs || d.ct != mcd || hs != mhs || hd != mhd) {
                mcs = s.ct; mcd = d.ct; mhs = hs; mhd = hd;
                { extern int TraceOn; static int nl; if (TraceOn && nl < 40) { nl++; Log("CopyBits map: src ct $%08lX seed %ld fl %04X v %d,%d,%d (%d) -> dst ct $%08lX seed %ld fl %04X (%d)\n", s.ct, RL(s.ct), RW(s.ct + 4), RW(s.ct + 8), RW(s.ct + 16), RW(s.ct + 8 + 100 * 8), ns2, d.ct, RL(d.ct), RW(d.ct + 4), nd2); } }
                ident = 1;
                for (i = 0; i < 256; i++) {
                    if ((int)i < ns2 && itab)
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
    if (s.depth == 4 || s.depth == 2) {
        /* 2/4-bit source (Railroad Tycoon builds its map in 4-bit pixmaps): each source colour to the
         * nearest destination index; without a colour table, 0 = background, the rest = foreground */
        int i, n = 1 << s.depth;
        ULONG dct = d.ct ? d.ct : DevCT();
        for (i = 0; i < n; i++) pmap[i] = i ? fg : bk;
        if (s.ct && dct) {
            int ns2 = RW(s.ct + 6) + 1;
            for (i = 0; i < ns2 && i < 256; i++) {
                ULONG e = s.ct + 8 + i * 8;
                int idx = (RW(s.ct + 4) & 0x8000) ? i : (RW(e) & 0xFF);
                if (idx < n) pmap[idx] = CtIdx(dct, RW(e + 2), RW(e + 4), RW(e + 6));
            }
        }
    }
    if ((s.depth == 4 || s.depth == 2) && sw == dw && sh == dh && (mode == 0 || mode == 8)) {
        /* fast path for 2/4-bit sources, unscaled srcCopy: Railroad Tycoon copies its map after every
         * step of building the world */
        int dsh = s.depth, msk = (1 << dsh) - 1;
        for (y = k.t; y < k.b; y++) {
            LONG syy = sr.t + (y - dr.t);
            const UBYTE *srow;
            if (syy < s.top || syy >= s.bottom) continue;
            srow = s.base + (syy - s.top) * s.rb;
            for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
                LONG x0 = sp[si], x1 = sp[si + 1], sx = sr.l + (x0 - dr.l) - s.left, n;
                UBYTE *dp;
                if (sx < 0) { x0 -= sx; sx = 0; }
                if (sx + (x1 - x0) > s.right - s.left) x1 = x0 + (s.right - s.left - sx);
                n = x1 - x0;
                if (n <= 0) continue;
                dp = d.base + (y - d.top) * d.rb + (x0 - d.left);
                if (dsh == 4) {
                    const UBYTE *q = srow + (sx >> 1);
                    if (sx & 1) { *dp++ = pmap[*q++ & 15]; n--; }
                    while (n >= 2) { UBYTE b = *q++; dp[0] = pmap[b >> 4]; dp[1] = pmap[b & 15]; dp += 2; n -= 2; }
                    if (n) *dp = pmap[*q >> 4];
                } else {
                    LONG bit = sx * 2;
                    while (n--) { *dp++ = pmap[(srow[bit >> 3] >> (6 - (bit & 7))) & msk]; bit += 2; }
                }
            }
        }
        ClipFree(&cl);
        return;
    }
    if (s.depth == 8 && sw == dw && sh == dh && (mode == 0 || mode == 8 || transp)) {
        /* fast path: no scaling, 8-bit source: whole spans at a time. Within one bitmap (ScrollRect,
         * SimCity 2000 scrolling its map) rows go bottom-up when the copy moves down and spans use
         * memmove, or the copy reads rows it has already overwritten (smeared map) */
        int up = s.base == d.base && dr.t > sr.t;
        if (!cl.complex) {                              /* one rectangle: a G4 copies it at once */
            LONG x0 = k.l, x1 = k.r, y0 = k.t, y1 = k.b, sx0 = sr.l + (x0 - dr.l);
            if (sx0 < s.left) { x0 += s.left - sx0; sx0 = s.left; }
            if (sx0 + (x1 - x0) > s.right) x1 = x0 + (s.right - sx0);
            if (sr.t + (y0 - dr.t) < s.top) y0 = s.top - sr.t + dr.t;
            if (sr.t + (y1 - dr.t) > s.bottom) y1 = s.bottom - sr.t + dr.t;
            if (G4There() && G4Copy(d.base + (y0 - d.top) * d.rb + (x0 - d.left), d.rb, s.base + (sr.t + (y0 - dr.t) - s.top) * s.rb + (sx0 - s.left), s.rb,
                       x1 - x0, y1 - y0, cm, transp, bk, up)) { ClipFree(&cl); return; }
            /* a small sprite, as it is: one loop, not a library call per row (Time Pilot copies 17 a frame) */
            if (!cm && !transp && x1 > x0 && y1 > y0 && x1 - x0 <= 128) {
                UBYTE *dq = d.base + (y0 - d.top) * d.rb + (x0 - d.left);
                const UBYTE *sq = s.base + (sr.t + (y0 - dr.t) - s.top) * s.rb + (sx0 - s.left);
                LONG w = x1 - x0, h = y1 - y0;
                if (sq + (h - 1) * s.rb + w <= dq || dq + (h - 1) * d.rb + w <= sq) {        /* (not over itself) */
                    for (; h > 0; h--, dq += d.rb, sq += s.rb) {
                        UBYTE *a = dq;
                        const UBYTE *q = sq;
                        LONG n = w;
                        while (n > 0 && ((ULONG)a & 3)) { *a++ = *q++; n--; }
                        for (; n >= 4; n -= 4, a += 4, q += 4) *(ULONG *)a = *(const ULONG *)q;
                        while (n-- > 0) *a++ = *q++;
                    }
                    ClipFree(&cl);
                    return;
                }
            }
        }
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
    if (s.depth == 8 && !cl.complex && (mode == 0 || mode == 8 || transp) && s.base != d.base && sr.l >= s.left && sr.r <= s.right && sr.t >= s.top && sr.b <= s.bottom
        && k.l >= dr.l && k.t >= dr.t && sw > 0 && sh > 0 && G4There()) {     /* scaled, one rectangle */
        ULONG q[14];
        q[0] = (transp ? 0x100 : 0) | (ULONG)(bk & 255) << 16;
        q[1] = (ULONG)(d.base + (k.t - d.top) * d.rb + (k.l - d.left)); q[2] = d.rb; q[3] = k.r - k.l; q[4] = k.b - k.t;
        q[5] = (ULONG)(s.base + (sr.t - s.top) * s.rb + (sr.l - s.left)); q[6] = s.rb; q[7] = (ULONG)cm;
        q[8] = k.l - dr.l; q[9] = k.t - dr.t; q[10] = sw; q[11] = dw; q[12] = sh; q[13] = dh;
        if (G4Stretch(q)) { ClipFree(&cl); return; }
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
            if (s.depth == 8 || s.depth == 4 || s.depth == 2) {
                if (s.depth == 8) {
                    v = srow[sx - s.left];
                    if (cm) v = cm[v];
                } else {
                    int bit = (sx - s.left) * s.depth;
                    v = pmap[(srow[bit >> 3] >> (8 - s.depth - (bit & 7))) & ((1 << s.depth) - 1)];
                }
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

static void InitColorPortRest(ULONG p, int t, int l, int b, int rt);
static int IsOwnGD(ULONG h);
static ULONG NewPixMapOwnCT(void);
static void InitColorPort(ULONG p)
{
    ULONG pmh = RL(p + 2), pm;
    if (!pmh && IsOwnGD(CurGD) && RL(RL(CurGD) + 22)) {
        /* a new port on the program's own device (NewGDevice): the port uses the device's PixMap
         * itself, and its rectangle is the PixMap's bounds. Shared, not copied: Marathon resizes its
         * off-screen world by changing only gdPMap's bounds and rowBytes (and shrinking the pixel
         * buffer), and its renderer reads the port's PixMap - with a copy that kept the old 448-byte
         * rows, the 3D view was drawn far past the 224-wide buffer, over Marathon's own code */
        pmh = RL(DEREF(CurGD) + 22);
        WL(p + 2, pmh);
        pm = RL(pmh);
        InitColorPortRest(p, SW(pm + 6), SW(pm + 8), SW(pm + 10), SW(pm + 12));
        return;
    }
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
    InitColorPortRest(p, 0, 0, SCRH, SCRW);
}

/* the rest of a colour port, PixMap set: port rectangle and visRgn (t,l,b,r), pens, patterns, colours */
static void InitColorPortRest(ULONG p, int t, int l, int b, int rt)
{
    WW(p, 0);
    WW(p + 6, 0xC000);
    WL(p + 8, MMNewHandle(16, 1));          /* grafVars */
    WW(p + 12, 0); WW(p + 14, 0);
    WW(p + 16, t); WW(p + 18, l); WW(p + 20, b); WW(p + 22, rt);
    if (!RL(p + 24)) WL(p + 24, NewRgnH());
    RgnSet(RL(p + 24), t, l, b, rt);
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
    WL(p + 2, SCRBASE); WW(p + 6, SCRROW);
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

/* DEPTH=1, 4: the device's colour table holds the Mac's 2 or 16 standard colours (and after them white,
 * so that no other entry is ever a nearer match; black in 255) */
static void LowDevice(ULONG ct)
{
    static UBYTE near[256];
    static ULONG big[2 + 512];
    int i, n = 1 << ScrBits;
    for (i = 0; i < 256; i++) {
        ULONG e = ct + 8 + i * 8;
        const UWORD *c = C16[ScrBits == 1 ? (i == 1 ? 15 : 0) : i < 16 ? i : 0];
        if (i == 255) c = C16[15];
        WW(e, i); WW(e + 2, c[0]); WW(e + 4, c[1]); WW(e + 6, c[2]);
    }
    WW(ct + 6, n - 1);
    DefaultClut((ULONG)big);
    for (i = 0; i < 256; i++) {
        ULONG e = (ULONG)big + 8 + i * 8;
        near[i] = CtIdx(ct, RW(e + 2), RW(e + 4), RW(e + 6));
    }
    if (!DepthInit(Screen, near)) { Log("display: no memory for DEPTH=%d\n", ScrBits); Fatal("no memory for the screen"); }
    Log("display: the Mac screen has %d colours (DEPTH=%d), %d bytes a row at $%08lX\n", n, ScrBits, MacRow, (ULONG)MacScreen);
}
static void MakeDevice(void)
{
    ULONG gd, pm, ct;
    if (MainGD) return;
    {   /* VRAM (display.c): the card's video memory is the screen buffer */
        extern UBYTE *DisplayVram(void);
        Screen = DisplayVram();
        if (!Screen) Screen = AllocMem(SCRW * SCRH, MEMF_ANY | MEMF_CLEAR);
    }
    MainCT = MMNewHandle(8 + 256 * 8, 1);
    MainPM = NewPixMapH();
    MainGD = MMNewHandle(62, 1);
    if (!Screen || !MainCT || !MainPM || !MainGD) Fatal("no memory for the screen");
    memset(Screen, 255, SCRW * SCRH);       /* index 255 is black in Mac colour tables: the parts the game never draws stay black */
    MMSetFlags(MainCT, MPF_LOCK, 0); MMSetFlags(MainPM, MPF_LOCK, 0); MMSetFlags(MainGD, MPF_LOCK, 0);
    { extern MacHandle MMNoDispose[3]; MMNoDispose[0] = MainCT; MMNoDispose[1] = MainPM; MMNoDispose[2] = MainGD; }
    ct = RL(MainCT);
    DefaultClut(ct);
    WL(ct, CTSeed);
    pm = RL(MainPM);
    if (ScrBits != 8) LowDevice(ct);
    WL(pm, SCRBASE);
    WW(pm + 4, 0x8000 | SCRROW);
    WW(pm + 32, ScrBits); WW(pm + 36, ScrBits);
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
    if (ScrBits == 1) WW(gd + 20, RW(gd + 20) & ~1);    /* black and white */
    CurGD = MainGD;
    WL(LM_MainDevice, MainGD);
    WL(LM_DeviceList, MainGD);
    WL(LM_TheGDevice, MainGD);
    WL(LM_ScrnBase, SCRBASE);
    WW(0x106, SCRROW);                        /* ScreenRow: bytes per screen row (games that draw to the screen
                                             * step rows by it: Railroad Tycoon's text) */
    { extern void DisplayColoursAgain(void); DisplayColoursAgain(); }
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
    WL(gp - 122, SCRBASE); WW(gp - 118, SCRROW);
    WW(gp - 116, 0); WW(gp - 114, 0); WW(gp - 112, SCRH); WW(gp - 110, SCRW);
    WL(gp - 126, 1);
    WB(LM_QDExist, 0);
    Log("InitGraf: QuickDraw globals at $%08lX, screen %dx%d at $%08lX\n", gp, SCRW, SCRH, SCRBASE);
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
/* SetPortPix(pixMapHandle): the current colour port draws into that pixel map from now on. Microsoft
 * Word 5.1 draws every line of text and its ruler into an offscreen pixel map this way and copies it
 * to the window (unimplemented, the copy brought noise and no text) */
static ULONG T_SetPortPix(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), pm = RL(sp);
    if (p && IsCPort(p) && pm) WL(p + 2, pm);
    return sp + 4;
}
static struct { ULONG port, own, off; } PBSave[8];     /* colour ports drawing into a BitMap: their own PixMap handle, and the one for the BitMap */
static ULONG T_SetPortBits(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (p && !IsCPort(p)) memcpy((void *)(p + 2), (void *)RL(sp), 14);
    else if (p && RL(p + 2) && RL(RL(p + 2))) {
        /* a colour port: every window here is one, also those of programs written for the first
         * Macs, which draw a window's picture into a BitMap of their own this way (The King of
         * Chicago builds each scene so). The port gets a second PixMap that describes the BitMap,
         * until the program gives the port its old bits back: the screen's, or the 14 bytes it
         * saved from the port. Those 14 bytes hold the port's own PixMap handle, and the program
         * also copies to the screen through them while the port draws elsewhere - so the port's
         * own PixMap must stay what it was */
        ULONG bm = RL(sp);
        int i, f = -1;
        for (i = 0; i < 8; i++) { if (PBSave[i].port == p) break; if (!PBSave[i].port && f < 0) f = i; }
        if ((RW(bm + 4) & 0xC000) == 0xC000 || RL(bm) == SCRBASE) {
            if (i < 8) { WL(p + 2, PBSave[i].own); PBSave[i].port = 0; }
        } else {
            if (i == 8 && f >= 0) {
                i = f;
                if (!PBSave[i].off) PBSave[i].off = NewPixMapH();
                if (PBSave[i].off) { PBSave[i].port = p; PBSave[i].own = RL(p + 2); } else i = 8;
            }
            if (i < 8) {
                ULONG pm = RL(PBSave[i].off);
                memcpy((void *)pm, (void *)RL(PBSave[i].own), 50);
                WL(pm, RL(bm)); WW(pm + 4, (RW(bm + 4) & 0x3FFF) | 0x8000);
                memcpy((void *)(pm + 6), (void *)(bm + 6), 8);
                WW(pm + 32, 1); WW(pm + 34, 1); WW(pm + 36, 1); WL(pm + 42, 0);
                WL(p + 2, PBSave[i].off);
            } else Once("SetPortBits: more than 8 colour ports drawing into BitMaps");
        }
    }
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
    {   /* the visRgn moves with it - all of it: a window partly covered keeps its shape (Photoshop 4 sets
         * the origin before each redraw of its document; made a rectangle, its image went over the
         * "Save changes?" alert in front) */
        ULONG h = RL(p + 24);
        if (RgnIsRect(h)) {
            R4 x; RgnBox(h, &x);
            if (!REmpty(&x)) RgnSet(h, x.t + dv, x.l + dh, x.b + dv, x.r + dh);
        } else { RgnB a; RgnDecode(h, &a); RgnOffset(&a, dv, dh); RgnEncode(&a, h); RgnFree(&a); }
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
    { extern int TraceOn; if (TraceOn) Log("  ClipRect port $%08lX (%d,%d)-(%d,%d)\n", p, SW(a + 2), SW(a), SW(a + 6), SW(a + 4)); }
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
static ULONG T_SetClip(Regs *r, ULONG sp)
{
    CopyRgnH(RL(sp), RL(ThePort() + 28));
    { extern int TraceOn; if (TraceOn) { R4 x; RgnBox(RL(sp), &x); Log("  SetClip port $%08lX from $%08lX (%d,%d)-(%d,%d)\n", ThePort(), RL(sp), x.l, x.t, x.r, x.b); } }
    return sp + 4;
}
static ULONG T_GetClip(Regs *r, ULONG sp) { CopyRgnH(RL(ThePort() + 28), RL(sp)); return sp + 4; }

static ULONG T_PenSize(Regs *r, ULONG sp) { ULONG p = ThePort(); WW(p + 52, SW(sp)); WW(p + 54, SW(sp + 2)); return sp + 4; }
static ULONG T_PenMode(Regs *r, ULONG sp) { WW(ThePort() + 56, SW(sp)); return sp + 2; }
/* a Pattern argument that is a pattern field of the current port itself (pnPat at 58, bkPat at 32,
 * fillPixPat at 62). In a colour port those fields hold PixPat handles, not bits: Photoshop 4.0's palette
 * WDEF calls PenPat(&port->pnPat) on the Window Manager port - an old-style port on the Mac, a colour
 * port here - and framed its title bars in a pattern made of two handle addresses, different in every
 * build. The bits of that PixPat instead. */
static ULONG PatArg(ULONG pat)
{
    ULONG p = ThePort(), h = 0;
    if (!p || !IsCPort(p)) return pat;
    if (pat == p + 58) h = RL(p + 58);
    else if (pat == p + 32) h = RL(p + 32);
    else if (pat == p + 62) h = RL(p + 62);
    return h && RL(h) ? RL(h) + 20 : pat;
}
static ULONG T_PenPat(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), pat = PatArg(RL(sp));
    if (IsCPort(p)) SetPixPatBits(RL(p + 58), (UBYTE *)pat);
    else memcpy((void *)(p + 58), (void *)pat, 8);
    return sp + 4;
}
static ULONG T_BackPat(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), pat = PatArg(RL(sp));
    if (IsCPort(p)) SetPixPatBits(RL(p + 32), (UBYTE *)pat);
    else memcpy((void *)(p + 32), (void *)pat, 8);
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
/* a Style argument (TextFace, SetItemStyle): which byte of the pushed word holds it */
UBYTE StyleArg(Regs *r, UWORD v)
{
    int k, by = -1;
    /* the push before the trap decides: move.b/clr.b -(sp) = Pascal, the byte in the high half and junk
     * below it (Photoshop 4.0's popup CDEF: junk bit 2, its Format text came out underlined);
     * move.w/clr.w -(sp) = C. 0, 1 or 2 extension words are tried. (r->pc is past the trap word.) */
    if (!(r->pc & 1))
        for (k = 4; k <= 8 && by < 0; k += 2) {
            UWORD op = RW(r->pc - k);
            if ((op >> 8) == 0x1F || op == 0x4227) by = 1;
            else if ((op >> 8) == 0x3F || op == 0x4267) by = 0;
        }
    if (by < 0) by = !(v & 0xFF);                       /* (unknown: the old guess) */
    return (by ? v >> 8 : v) & 0x7F;
}
static ULONG T_TextFace(Regs *r, ULONG sp) { WB(ThePort() + 70, StyleArg(r, RW(sp))); return sp + 2; }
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
    if (b.depth != 8 && b.depth != 1) return;
    k.t = v; k.l = h; k.b = v + hgt; k.r = h + w;
    ClipMake(&cl, port, &k, 0);
    k = cl.box;
    if (b.depth == 1) {                     /* a 1-bit port: set bit = black; the port's colours count */
        int fgb = Bit1(port, 0), bkb = Bit1(port, 1);
        for (y = k.t; y < k.b; y++)
        for (ns = ClipSpans(&cl, y, k.l, k.r, sp), si = 0; si < ns; si += 2) {
            const UBYTE *mrow = mask + (y - v) * rowbytes;
            UBYTE *drow = b.base + (LONG)(y - b.top) * b.rb;
            for (x = sp[si]; x < sp[si + 1]; x++) {
                int mx = x - h, on = (mrow[mx >> 3] >> (7 - (mx & 7))) & 1, px = x - b.left;
                UBYTE bit = 0x80 >> (px & 7), *d = drow + (px >> 3);
                switch (mode) {
                case 0: if (on ? fgb : bkb) *d |= bit; else *d &= ~bit; break;
                case 2: if (on) *d ^= bit; break;
                case 3: if (on) { if (bkb) *d |= bit; else *d &= ~bit; } break;
                default: if (on) { if (fgb) *d |= bit; else *d &= ~bit; } break;
                }
            }
        }
        ClipFree(&cl);
        return;
    }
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
    if (PicH) PicText(p, s, n);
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
        WW(p + 50, just == 1 ? b.l + (b.r - b.l - w) / 2 : just == -1 ? b.r - w : b.l);    /* -2: teFlushLeft */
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
/* the Font Manager's width table (WidthTabHandle $B2A, WidthPtr $B10): 256 Fixed character widths of the
 * current port's font, then fID, size and face (Inside Macintosh: Text, the WidthTable record). The Mac
 * fills it whenever text is measured; programs read it straight from low memory - Microsoft Word 5.1 calls
 * CharWidth and then takes every width from it to place the insertion point (with no table every width
 * was 0 and a click anywhere in a line went to its end). Kept up to date by the measuring calls, with the
 * widths of the last few fonts cached. */
static ULONG WTabH;
static struct { int used; WORD font, size; UBYTE face; ULONG w[256]; } WCache[6];
static int WCacheNext;
static void WidthTab(void)
{
    ULONG p = ThePort(), t;
    WORD font, size;
    UBYTE face;
    int i;
    if (!p) return;
    if (!WTabH && !(WTabH = MMNewHandle(1072, 1))) return;
    if (!(t = RL(WTabH))) return;
    font = SW(p + 68); face = RB(p + 70); size = SW(p + 74);
    WL(0xB2A, WTabH); WL(0xB10, t);
    if (SW(t + 1036) == font && SW(t + 1038) == size && RB(t + 1041) == face && RW(t + 1070) == 256) return;
    for (i = 0; i < 6; i++) if (WCache[i].used && WCache[i].font == font && WCache[i].size == size && WCache[i].face == face) break;
    if (i == 6) {
        i = WCacheNext; WCacheNext = (WCacheNext + 1) % 6;
        { extern void TextWidths(ULONG *); TextWidths(WCache[i].w); }
        WCache[i].used = 1; WCache[i].font = font; WCache[i].size = size; WCache[i].face = face;
    }
    memcpy((void *)t, WCache[i].w, 1024);
    WL(t + 1028, RL(p + 76));                   /* sExtra */
    WW(t + 1036, font); WW(t + 1038, size); WW(t + 1040, face);   /* fID, fSize, face */
    WL(t + 1044, 0x00010001); WL(t + 1048, 0x00010001);           /* inNumer, inDenom 1:1 */
    WW(t + 1052, font); WB(t + 1059, face);     /* aFID, aFace */
    /* vOutput, hOutput, vFactor, hFactor: 8.8 fixed point, 1.0 = $100 (Word scales every width by hOutput/256) */
    WW(t + 1060, 0x100); WW(t + 1062, 0x100); WW(t + 1064, 0x100); WW(t + 1066, 0x100);
    WW(t + 1068, size); WW(t + 1070, 256);      /* aSize, tabSize */
}
static ULONG T_CharWidth(Regs *r, ULONG sp) { UBYTE c = RB(sp + 1); WidthTab(); WW(sp + 2, TextWidthOf(&c, 1)); return sp + 2; }
static ULONG T_StringWidth(Regs *r, ULONG sp) { UBYTE *s = (UBYTE *)RL(sp); WidthTab(); WW(sp + 4, TextWidthOf(s + 1, s[0])); return sp + 4; }
static ULONG T_TextWidth(Regs *r, ULONG sp) { WidthTab(); WW(sp + 8, TextWidthOf((UBYTE *)RL(sp + 4) + SW(sp + 2), SW(sp))); return sp + 8; }
static ULONG T_GetFontInfo(Regs *r, ULONG sp) { WidthTab(); TextFontInfo(RL(sp)); return sp + 4; }
/* FMSwapFont(inRec: FMInput): FMOutPtr. FMInput: family 0, size 2, face 4. FMOutput: errNum 0, fontHandle 2,
 * bold/italic/ul/shadow pixels 6-11, extra 12, ascent 13, descent 14, widMax 15, leading 16, curStyle 17,
 * numer 18, denom 22. Civilization II lays out its dialogs by ascent+descent+leading from it; the NIL of
 * the old auto-stub made it read address 0 and size a 4-line note 1100 pixels tall. */
static ULONG T_FMSwapFont(Regs *r, ULONG sp)
{
    static ULONG out;
    ULONG in = RL(sp), port = ThePort(), fi[2];
    UWORD fam, size;
    UBYTE face;
    if (!out) out = MMNewPtr(26, 1);
    if (!out || !port) { WL(sp + 4, out); return sp + 4; }
    fam = SW(port + 68); face = RB(port + 70); size = SW(port + 74);
    WW(port + 68, RW(in)); WB(port + 70, RB(in + 4)); WW(port + 74, RW(in + 2));
    WidthTab();
    TextFontInfo((ULONG)fi);
    WW(port + 68, fam); WB(port + 70, face); WW(port + 74, size);
    memset((void *)out, 0, 26);
    WB(out + 6, (RB(in + 4) & 1) ? 1 : 0);              /* boldPixels */
    WB(out + 13, RW((ULONG)fi)); WB(out + 14, RW((ULONG)fi + 2)); WB(out + 15, RW((ULONG)fi + 4)); WB(out + 16, RW((ULONG)fi + 6));
    WB(out + 17, RB(in + 4));
    WL(out + 18, 0x00010001); WL(out + 22, 0x00010001);
    WL(sp + 4, out);
    return sp + 4;
}
/* FontMetrics(VAR FMetricRec): ascent, descent, leading, widMax as Fixed, then a width table handle
 * (256 Fixed character widths first). Photoshop 4's Type Tool measures text with it */
static ULONG T_FontMetrics(Regs *r, ULONG sp)
{
    ULONG m = RL(sp);
    WORD asc, desc, wid, lead;
    TextFontInfo(m);
    asc = SW(m); desc = SW(m + 2); wid = SW(m + 4); lead = SW(m + 6);
    WL(m, (ULONG)asc << 16); WL(m + 4, (ULONG)desc << 16); WL(m + 8, (ULONG)lead << 16); WL(m + 12, (ULONG)wid << 16);
    WidthTab();
    WL(m + 16, WTabH);
    return sp + 4;
}

/* rectangles */
static void RArg(ULONG a, R4 *x) { RdRect(a, x); }
/* (while a picture is recorded the pen is hidden - OpenPicture's HidePen - and a rectangle is only recorded) */
#define PICHIDDEN() (PicH && ThePort() == PicPort && SW(PicPort + 66) < 0)
static ULONG T_PaintRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); if (PicH) PicRect(0x31, RL(sp), 0); if (!PICHIDDEN()) PaintR(x); return sp + 4; }
static ULONG T_EraseRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); if (PicH) PicRect(0x32, RL(sp), 0); if (!PICHIDDEN()) EraseR(x); return sp + 4; }
static ULONG T_InvertRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); if (PicH) PicRect(0x33, RL(sp), 0); if (!PICHIDDEN()) InvertR(x); return sp + 4; }
static ULONG T_FrameRect(Regs *r, ULONG sp) { R4 x; RArg(RL(sp), &x); if (PicH) PicRect(0x30, RL(sp), 0); if (!PICHIDDEN()) FrameR(x); return sp + 4; }
/* MapPt(VAR pt, srcRect, dstRect), MapRect(VAR r, srcRect, dstRect): a point in srcRect to the same place
 * in dstRect. Microsoft Word 5.1's Print Preview scales its pages with them (auto-stubbed, the page
 * filled the window and nothing was at its place). */
static void MapXY(ULONG pt, ULONG src, ULONG dst)
{
    LONG sh = SW(src + 4) - SW(src), sw = SW(src + 6) - SW(src + 2), dh = SW(dst + 4) - SW(dst), dw = SW(dst + 6) - SW(dst + 2);
    if (sh) WW(pt, (WORD)(((LONG)SW(pt) - SW(src)) * dh / sh + SW(dst)));
    if (sw) WW(pt + 2, (WORD)(((LONG)SW(pt + 2) - SW(src + 2)) * dw / sw + SW(dst + 2)));
}
static ULONG T_MapPt(Regs *r, ULONG sp) { MapXY(RL(sp + 8), RL(sp + 4), RL(sp)); return sp + 12; }
static ULONG T_MapRect(Regs *r, ULONG sp) { MapXY(RL(sp + 8), RL(sp + 4), RL(sp)); MapXY(RL(sp + 8) + 4, RL(sp + 4), RL(sp)); return sp + 12; }
/* recorded too: Word 5.1 shades table cells and paragraphs with it (missing in Print Preview before) */
static ULONG T_FillRect(Regs *r, ULONG sp) { R4 x; ULONG pat = PatArg(RL(sp)); RArg(RL(sp + 4), &x); if (PicH) PicRect(0x34, RL(sp + 4), pat); if (!PICHIDDEN()) FillR(x, pat); return sp + 8; }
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
    if (PICHIDDEN()) return;                    /* a picture open: the pen is hidden, nothing on the screen */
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

/* ---- arcs: a wedge of the oval in r, from startAngle over arcAngle degrees (clockwise from 12 o'clock,
 * negative = the other way), angles taken against the rectangle as the Mac does (45 is its corner).
 * Each row of the oval is cut into the runs whose pixels lie inside the angles; FrameArc keeps only
 * the rim, a pen wide. (MacDraw Pro fills its colour wheel with FillArc) */
static int InArc(double nx, double ny, int st, int ar)
{
    double a = atan2(nx, -ny) * (180.0 / 3.14159265358979);
    if (a < 0) a += 360;
    a -= st;
    while (a < 0) a += 360;
    while (a >= 360) a -= 360;
    return a <= ar;
}
static void ArcShape(R4 r, int st, int ar, int op, ULONG pat8)
{
    ULONG port = ThePort();
    Pat p;
    int mode, y, x, ow = r.r - r.l, oh = r.b - r.t, pw = 0, ph = 0;
    double cx = (r.l + r.r) / 2.0, cy = (r.t + r.b) / 2.0, hw = ow / 2.0, hh = oh / 2.0;
    static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    R4 in;
    if (!port || REmpty(&r) || PICHIDDEN()) return;
    if (ar <= -360 || ar >= 360) { Shape(r, ow, oh, op, pat8); return; }
    if (ar < 0) { st += ar; ar = -ar; }
    st %= 360; if (st < 0) st += 360;
    switch (op) {
    case 1: PortPat(port, BACK, &p); mode = 8; break;
    case 2: p.bits = all; p.pix = 0; mode = 10; break;
    case 3: p.bits = (const UBYTE *)pat8; p.pix = 0; mode = 8; break;
    default: PortPat(port, PEN, &p); mode = SW(port + 56); break;
    }
    if (op == 4) {
        ph = SW(port + 52); pw = SW(port + 54);
        if (pw <= 0 || ph <= 0 || SW(port + 66) < 0) return;
    }
    in = r; in.l += pw; in.r -= pw; in.t += ph; in.b -= ph;
    for (y = r.t; y < r.b; y++) {
        int o = ShapeInset(&r, y, ow, oh), i0 = 0, i1 = 0, run = -1;
        int hasin = op == 4 && y >= in.t && y < in.b && in.r > in.l;
        if (hasin) { int i = ShapeInset(&in, y, ow - 2 * pw, oh - 2 * ph); i0 = in.l + i; i1 = in.r - i; }
        for (x = r.l + o; x <= r.r - o; x++) {
            int on = x < r.r - o && !(hasin && x >= i0 && x < i1) &&
                     InArc((x + 0.5 - cx) / (hw > 0 ? hw : 1), (y + 0.5 - cy) / (hh > 0 ? hh : 1), st, ar);
            if (on && run < 0) run = x;
            else if (!on && run >= 0) {
                R4 row; row.t = y; row.b = y + 1; row.l = run; row.r = x;
                FillArea(port, row, &p, mode);
                run = -1;
            }
        }
    }
}
static ULONG T_FrameArc(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); ArcShape(x, SW(sp + 2), SW(sp), 4, 0); return sp + 8; }
static ULONG T_PaintArc(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); ArcShape(x, SW(sp + 2), SW(sp), 0, 0); return sp + 8; }
static ULONG T_EraseArc(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); ArcShape(x, SW(sp + 2), SW(sp), 1, 0); return sp + 8; }
static ULONG T_InvertArc(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 4), &x); ArcShape(x, SW(sp + 2), SW(sp), 2, 0); return sp + 8; }
static ULONG T_FillArc(Regs *r, ULONG sp) { R4 x; RArg(RL(sp + 8), &x); ArcShape(x, SW(sp + 6), SW(sp + 4), 3, RL(sp)); return sp + 12; }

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
    if (n < 2 || PICHIDDEN()) return;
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
    extern void WinSBarsAfterCopy(ULONG dstBits, ULONG dstRect);
    QDCopyBits(RL(sp + 18), RL(sp + 14), RL(sp + 10), RL(sp + 6), SW(sp + 4), RL(sp));
    WinSBarsAfterCopy(RL(sp + 14), RL(sp + 6));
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
/* GetIcon(id): Handle, PlotIcon(rect, icon): the 32x32 'ICON' (HyperCard's buttons had none) */
static ULONG T_GetIcon(Regs *r, ULONG sp) { WL(sp + 2, ResGet(0x49434F4E, SW(sp), 0)); return sp + 2; }
static ULONG T_PlotIcon(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), h = RL(sp), rc = RL(sp + 4);
    static UWORD bm[7];
    if (!p || !rc || !h || !RL(h) || MMGetHandleSize(h) < 128) return sp + 8;
    bm[0] = RL(h) >> 16; bm[1] = RL(h); bm[2] = 4;
    bm[3] = bm[4] = 0; bm[5] = bm[6] = 32;
    QDCopyBits((ULONG)bm, p + 2, (ULONG)(bm + 3), rc, 0, 0);
    return sp + 8;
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
static ULONG T_CopyRgn(Regs *r, ULONG sp)
{
    extern int TraceOn;
    CopyRgnH(RL(sp + 4), RL(sp));
    if (TraceOn) { R4 d; RgnBox(RL(sp), &d); Log("  CopyRgn $%08lX -> $%08lX (%d,%d)-(%d,%d)\n", RL(sp + 4), RL(sp), d.l, d.t, d.r, d.b); }
    return sp + 8;
}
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
        /* the box words plus the offset, 16-bit, as on the Mac: a wide-open region moved by SetOrigin's
         * amount wraps and is moved back again. ClarisImpact offsets its window's wide-open clipRgn by
         * -19 and +19; kept as "empty" after the first, the clip stayed empty and no click in the
         * drawing area counted. Only the empty region (all zero) stays as it is. */
        ULONG p = RL(h);
        WORD dv = SW(sp), dh = SW(sp + 2);
        if (p && (RW(p + 2) | RW(p + 4) | RW(p + 6) | RW(p + 8))) {
            WW(p + 2, (UWORD)(SW(p + 2) + dv)); WW(p + 4, (UWORD)(SW(p + 4) + dh));
            WW(p + 6, (UWORD)(SW(p + 6) + dv)); WW(p + 8, (UWORD)(SW(p + 8) + dh));
        }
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
/* TRACE: a region operation's operands and result (boxes) */
static void TraceRgn3(const char *op, ULONG sp, int pre)
{
    extern int TraceOn;
    static R4 a, b;
    R4 d;
    if (!TraceOn) return;
    if (pre) { RgnBox(RL(sp + 8), &a); RgnBox(RL(sp + 4), &b); return; }
    RgnBox(RL(sp), &d);
    Log("  %s $%08lX (%d,%d)-(%d,%d), $%08lX (%d,%d)-(%d,%d) -> $%08lX (%d,%d)-(%d,%d) [clip $%08lX]\n", op, RL(sp + 8), a.l, a.t, a.r, a.b,
        RL(sp + 4), b.l, b.t, b.r, b.b, RL(sp), d.l, d.t, d.r, d.b, ThePort() ? RL(ThePort() + 28) : 0);
}
static ULONG T_SectRgn(Regs *r, ULONG sp)
{
    TraceRgn3("SectRgn", sp, 1);
    if (RgnIsRect(RL(sp + 8)) && RgnIsRect(RL(sp + 4))) {
        R4 a, b; RgnBox(RL(sp + 8), &a); RgnBox(RL(sp + 4), &b); RSect(&a, &b);
        RgnSet(RL(sp), a.t, a.l, a.b, a.r);
    } else RgnOpTrap(sp, RGN_SECT);
    TraceRgn3("SectRgn", sp, 0);
    return sp + 12;
}
static ULONG T_UnionRgn(Regs *r, ULONG sp) { TraceRgn3("UnionRgn", sp, 1); RgnOpTrap(sp, RGN_UNION); TraceRgn3("UnionRgn", sp, 0); return sp + 12; }
static ULONG T_DiffRgn(Regs *r, ULONG sp) { TraceRgn3("DiffRgn", sp, 1); RgnOpTrap(sp, RGN_DIFF); TraceRgn3("DiffRgn", sp, 0); return sp + 12; }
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
    { extern int TraceOn; if (TraceOn) { R4 x; RgnBox(h, &x); ULONG p = ThePort(), fw = RL(0x9D6); RgnBox(h, &x); Log("  PtInRgn (%d,%d) in $%08lX (%d,%d)-(%d,%d)%s -> %d [port $%08lX vis $%08lX clip $%08lX; front $%08lX struc $%08lX cont $%08lX upd $%08lX]\n", hh, v, h, x.l, x.t, x.r, x.b, RgnIsRect(h) ? "" : " (shaped)", RB(sp + 8), p, p ? RL(p + 24) : 0, p ? RL(p + 28) : 0, fw, fw ? RL(fw + 114) : 0, fw ? RL(fw + 118) : 0, fw ? RL(fw + 122) : 0); } }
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
    /* a picture open: the pen is hidden, so nothing reaches the screen, as on the Mac. Word 5.1 records
     * its ribbon's grey background (PaintRgn) into a picture; drawn here, ScrollRect later carried it
     * into the document under the ruler as grey blocks */
    if (!port || PICHIDDEN()) return;
    RgnBox(h, &x);
    if (pat8) { p.bits = (const UBYTE *)pat8; p.pix = 0; }
    else if (which >= 0) PortPat(port, which, &p);
    else { static const UBYTE all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 }; p.bits = all; p.pix = 0; }
    FillAreaMask(port, x, &p, mode, RgnIsRect(h) ? 0 : h);
}
static ULONG T_PaintRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), PEN, 0, ThePort() ? SW(ThePort() + 56) : 8); return sp + 4; }
static ULONG T_EraseRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), BACK, 0, 8); return sp + 4; }
static ULONG T_InvertRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp), -1, 0, 10); return sp + 4; }
static ULONG T_FrameRgn(Regs *r, ULONG sp) { R4 x; RgnBox(RL(sp), &x); if (!PICHIDDEN()) FrameR(x); return sp + 4; }
static ULONG T_FillRgn(Regs *r, ULONG sp) { FillRgnWith(RL(sp + 4), FILL, PatArg(RL(sp)), 8); return sp + 8; }
static ULONG T_OpenRgn(Regs *r, ULONG sp)          /* starts recording; the pen is hidden meanwhile */
{
    ULONG p = ThePort();
    if (RgnRecording) RgnFree(&RecRgn);
    RgnFromRect(&RecRgn, 0, 0, 0, 0);
    RecEdges = 0;
    RgnRecording = 1;
    if (p) WW(p + 66, SW(p + 66) - 1);
    return sp;
}
static ULONG T_CloseRgn(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    if (!RgnRecording) { RgnSet(RL(sp), 0, 0, 0, 0); return sp + 4; }
    RecLinesClose();
    RgnEncode(&RecRgn, RL(sp));
    RgnFree(&RecRgn);
    RgnRecording = 0;
    if (p) WW(p + 66, SW(p + 66) + 1);
    return sp + 4;
}

/* BitMapToRegion(region, bMap): OSErr. The set pixels of a 1-bit BitMap or PixMap, in its bounds'
 * coordinates (Ms. MacPerson builds its sprite masks this way). pixmapTooDeepErr for deeper pixels,
 * rgnTooBigErr if a row has more runs than our bands hold. */
static ULONG T_BitMapToRegion(Regs *r, ULONG sp)
{
    ULONG rgn = RL(sp + 4);
    Bits b;
    RgnB g;
    WORD err = 0;
    BitsOf(RL(sp), &b);
    if (b.depth != 1) err = -148;
    else {
        if (RgnFromBits(&g, b.base, b.rb, b.top, b.left, b.bottom, b.right)) err = -500;
        RgnEncode(&g, rgn);
        RgnFree(&g);
    }
    WW(sp + 8, err);
    return sp + 8;
}

/* CopyMask(srcBits, maskBits, dstBits, srcRect, maskRect, dstRect): srcCopy where the 1-bit mask is
 * set. The mask's set pixels become a region moved to dstRect and CopyBits does the rest (no
 * stretching of the mask). Microsoft Excel 5.0 builds its toolbar buttons with it: they were empty. */
static ULONG T_CopyMask(Regs *r, ULONG sp)
{
    ULONG dr = RL(sp), mr = RL(sp + 4), rgn = 0;
    Bits m;
    RgnB g;
    BitsOf(RL(sp + 16), &m);
    if (m.depth == 1 && (rgn = MMNewHandle(10, 1))) {
        RgnFromBits(&g, m.base, m.rb, m.top, m.left, m.bottom, m.right);
        RgnOffset(&g, SW(dr) - SW(mr), SW(dr + 2) - SW(mr + 2));
        RgnEncode(&g, rgn);
        RgnFree(&g);
    }
    QDCopyBits(RL(sp + 20), RL(sp + 12), RL(sp + 8), dr, 0, rgn);
    if (rgn) MMDisposeHandle(rgn);
    return sp + 24;
}

/* PixMap32Bit(pmHandle): BOOLEAN - is the PixMap's base address a 32-bit one that needs SwapMMUMode?
 * Never here. The trap being there is how a program finds 32-Bit QuickDraw: without it Prince of
 * Persia took the machine for a black-and-white one and ran from its 1-bit pictures. */
static ULONG T_PixMap32Bit(Regs *r, ULONG sp) { WW(sp + 4, 0); return sp + 4; }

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
/* GetCPixel(h, v, VAR rgb): the colour of a pixel of the port's bits (8-bit only; else black) */
static ULONG T_GetCPixel(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), rgb = RL(sp), ct; Bits b; WORD v = SW(sp + 4), h = SW(sp + 6);
    UWORD c[3] = { 0, 0, 0 };
    BitsOf(p + 2, &b);
    ct = b.ct ? b.ct : DevCT();
    if (b.depth == 8 && ct && v >= b.top && v < b.bottom && h >= b.left && h < b.right) {
        int idx = b.base[(v - b.top) * b.rb + h - b.left];
        if (idx <= SW(ct + 6)) { c[0] = RW(ct + 8 + idx * 8 + 2); c[1] = RW(ct + 8 + idx * 8 + 4); c[2] = RW(ct + 8 + idx * 8 + 6); }
    }
    WW(rgb, c[0]); WW(rgb + 2, c[1]); WW(rgb + 4, c[2]);
    return sp + 8;
}
/* GetPattern(id): the 'PAT ' resource (SimCity 1.4c) */
static ULONG T_GetPattern(Regs *r, ULONG sp) { WL(sp + 2, ResGet(0x50415420, SW(sp), 0)); return sp + 2; }
/* ProtectEntry and ReserveEntry(index, BOOLEAN): Execintosh's colour table has no protected entries */
static ULONG T_Pop4Quiet(Regs *r, ULONG sp) { return sp + 4; }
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
static ULONG T_RGBForeColor(Regs *r, ULONG sp)
{
    extern int TraceOn;
    ULONG c = RL(sp);
    SetFg(ThePort(), RW(c), RW(c + 2), RW(c + 4));
    if (TraceOn) Log("  RGBForeColor %04X %04X %04X port $%08lX (%s) fgColor %ld\n", RW(c), RW(c + 2), RW(c + 4), ThePort(), IsCPort(ThePort()) ? "colour" : "old", RL(ThePort() + 80));
    return sp + 4;
}
static ULONG T_RGBBackColor(Regs *r, ULONG sp)
{
    extern int TraceOn;
    ULONG c = RL(sp);
    SetBk(ThePort(), RW(c), RW(c + 2), RW(c + 4));
    if (TraceOn) Log("  RGBBackColor %04X %04X %04X port $%08lX (%s) bkColor %ld\n", RW(c), RW(c + 2), RW(c + 4), ThePort(), IsCPort(ThePort()) ? "colour" : "old", RL(ThePort() + 84));
    return sp + 4;
}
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
static ULONG T_Color2Index(Regs *r, ULONG sp)
{
    extern int TraceOn;
    ULONG c = RL(sp);
    WL(sp + 4, Color2Idx(RW(c), RW(c + 2), RW(c + 4)));
    if (TraceOn) Log("  Color2Index %04X %04X %04X -> %ld\n", RW(c), RW(c + 2), RW(c + 4), RL(sp + 4));
    return sp + 4;
}
/* InvertColor(VAR c): the complement, as the device's colour table has it. Microsoft Excel 4.0 builds
 * its cell colours with it */
static ULONG T_InvertColor(Regs *r, ULONG sp)
{
    extern int TraceOn;
    ULONG c = RL(sp), e;
    UWORD or_ = RW(c), og = RW(c + 2), ob = RW(c + 4);
    e = DevCT() + 8 + (Color2Idx((UWORD)~or_, (UWORD)~og, (UWORD)~ob) & 0xFF) * 8;
    WW(c, RW(e + 2)); WW(c + 2, RW(e + 4)); WW(c + 4, RW(e + 6));
    if (TraceOn) Log("  InvertColor %04X %04X %04X -> %04X %04X %04X\n", or_, og, ob, RW(c), RW(c + 2), RW(c + 4));
    return sp + 4;
}
static ULONG T_Index2Color(Regs *r, ULONG sp)
{
    ULONG e = DevCT() + 8 + (RL(sp + 4) & 0xFF) * 8, c = RL(sp);
    WW(c, RW(e + 2)); WW(c + 2, RW(e + 4)); WW(c + 4, RW(e + 6));
    { extern int TraceOn; if (TraceOn) Log("  Index2Color %ld -> %04X %04X %04X\n", RL(sp + 4), RW(c), RW(c + 2), RW(c + 4)); }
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
    } else {
        /* the System's standard tables: 1, 2, 4 (and 65, 66, 68) the default colours of 1, 2 and 4 bits,
         * 33, 34, 36 the grey ramps. ClarisWorks 5.0 draws its button bar icons through GetCTable(4) */
        int grey = id >= 33 && id <= 36, d = id & 15, n = 1 << d, i;
        if ((d == 1 || d == 2 || d == 4) && (id == d || id == 32 + d || id == 64 + d) && (nh = MMNewHandle(8 + n * 8, 1))) {
            ULONG ct = RL(nh);
            WL(ct, id); WW(ct + 4, 0); WW(ct + 6, n - 1);
            for (i = 0; i < n; i++) {
                ULONG e = ct + 8 + i * 8;
                UWORD g = (UWORD)(0xFFFF - (ULONG)0xFFFF * i / (n - 1));
                WW(e, i);
                if (grey || d < 4) { WW(e + 2, g); WW(e + 4, g); WW(e + 6, g); }
                else { WW(e + 2, C16[i][0]); WW(e + 4, C16[i][1]); WW(e + 6, C16[i][2]); }
            }
        }
    }
    if (!nh) Log("GetCTable(%d): not available\n", id);
    else WW(LM_ResErr, noErr);      /* a System table is there on a Mac: The Incredible Machine asks ResError after
                                     * GetCTable(8) and calls -192 a damaged program */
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
    ITabDirty = 1;
    if (n > 0) { if (start < ITLo) ITLo = start; if (start + n - 1 > ITHi) ITHi = start + n - 1; }
}
/* palette animation (AnimateEntry/AnimatePalette): the colours change on the screen, but the device
 * table keeps its ctSeed, as on the Mac. Otherwise every CopyBits from a GWorld made with the old seed
 * is remapped by RGB, and pixels of animated entries (SimCity's water) land on a fixed entry of the
 * same colour: the tool outline left frozen water colours where it passed. */
void QDAnimClut(int start, int n, const UWORD *rgb)
{
    ULONG ct = DevCT(), seed = RL(ct);
    int i, fresh = 0, dirty = ITabDirty, lo = ITLo, hi = ITHi;
    for (i = start; i < start + n && i < 256; i++) if (!ClutAnimated[i]) { ClutAnimated[i] = 1; MapFlush = 1; CtAnimGen++; fresh = 1; }
    QDSetClut(start, n, rgb);
    WL(ct, seed);
    /* The inverse table leaves animated entries out, so new colours for entries that were animated
     * already do not change it. SimCity 2000 cycles some 30 colours all the time and asks for the device
     * list every second or two: each ask built the whole table again (4096 cells times 256 colours),
     * and for that long - half a second on a 68060 - nothing reached the screen and the pointer stood
     * still. Only an entry that is animated from now on means a rebuild (it leaves the table). */
    if (fresh) ITFull = ITabDirty = 1;
    else { ITabDirty = dirty; ITLo = lo; ITHi = hi; }
}
/* a palette was activated: its pmAnimated entries are the animated ones from now on */
void QDSetAnimated(int i, int on)
{
    if (i > 0 && i < 255 && ClutAnimated[i] != (on != 0)) { ClutAnimated[i] = on != 0; MapFlush = 1; CtAnimGen++; ITFull = ITabDirty = 1; }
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

/* SaveEntries(srcTable, resultTable, VAR selection): the entries the selection lists (count - 1, then
 * the indices) out of a table, one after the other; RestoreEntries puts them back. A nil table is the
 * device's; its seed stays as it was (Inside Macintosh V). Goblins 3 sets its whole palette with
 * RestoreEntries. */
static ULONG T_SaveEntries(Regs *r, ULONG sp)
{
    ULONG sel = RL(sp), rh = RL(sp + 4), sh = RL(sp + 8);
    ULONG src = sh ? RL(sh) : DevCT(), dst = rh ? RL(rh) : 0;
    WORD n = SW(sel), i;
    DbgLog(r, "SaveEntries", n, 0);
    if (rh && n >= 0 && MMGetHandleSize(rh) < (ULONG)(8 + (n + 1) * 8)) {
        /* the result table grows to fit, as on the Mac: The Incredible Machine 3 passes NewHandle(0) for all
         * 256 entries, and writing past it broke the heap (its next NewPtr never came back) */
        if (MMSetHandleSize(rh, 8 + (n + 1) * 8)) return sp + 12;
        dst = RL(rh);
        if (dst) { WL(dst, 0); WW(dst + 4, 0); }
    }
    if (!src || !dst) return sp + 12;
    for (i = 0; i <= n; i++) {
        WORD idx = SW(sel + 2 + i * 2);
        if (idx < 0 || idx > SW(src + 6)) { WW(sel + 2 + i * 2, (UWORD)-152); continue; }   /* colReqErr */
        WL(dst + 8 + i * 8, RL(src + 8 + idx * 8));
        WL(dst + 12 + i * 8, RL(src + 12 + idx * 8));
    }
    WW(dst + 6, n);
    return sp + 12;
}
static ULONG T_RestoreEntries(Regs *r, ULONG sp)
{
    ULONG sel = RL(sp), dh = RL(sp + 4), sh = RL(sp + 8);
    ULONG src = sh ? RL(sh) : 0, dst = dh ? RL(dh) : DevCT();
    WORD n = SW(sel), i;
    DbgLog(r, "RestoreEntries", n, 0);
    ULONG seed;
    if (!src || !dst) return sp + 12;
    seed = RL(dst);
    for (i = 0; i <= n; i++) {
        WORD idx = SW(sel + 2 + i * 2);
        ULONG e = src + 8 + i * 8;
        UWORD c[3] = { RW(e + 2), RW(e + 4), RW(e + 6) };
        if (idx < 0 || idx > SW(dst + 6)) { WW(sel + 2 + i * 2, (UWORD)-152); continue; }
        if (dst == DevCT()) QDSetClut(idx, 1, c);
        else { WW(dst + 10 + idx * 8, c[0]); WW(dst + 12 + idx * 8, c[1]); WW(dst + 14 + idx * 8, c[2]); }
    }
    WL(dst, seed);
    return sp + 12;
}

/* devices */
/* the main device's inverse table (gdITable): 4 bits per component, index = r4 g4 b4, each cell the
 * nearest colour of the device table. Photoshop 4 converts colours with it itself (a table of zeros
 * made its layer thumbnails dotted grey instead of white). Rebuilt when the device colours changed,
 * the next time a program asks for the device. */
/* The whole table at once: the colours are read once, and each component's weighted squared
 * difference to the 16 levels is a table, so a cell costs three lookups per entry instead of a CtIdx
 * call (256 entries read through the Mac memory macros, three multiplies each) - Dark Castle's fades
 * rebuilt it every step and took minutes on the 68030. Same answers as CtIdx for the device table
 * (weights 3/4/2 on 8-bit values, animated entries skipped, the lowest index on a tie, the white and
 * black rules for the first and last cell); another table goes through CtIdx. */
static void ITabBuild(ULONG ith, ULONG ct)
{
    static ULONG dr[16][256], dg[16][256], db[16][256];
    static UBYTE use[256];
    ULONG t;
    int i, n, e, lv;
    if (!ith || MMSetHandleSize(ith, 6 + 4096) || !(t = RL(ith))) return;
    WL(t, RL(ct)); WW(t + 4, 4);
    if (ct != DevCT()) {
        static const UBYTE none[256];
        n = RW(ct + 6) + 1;
        if (n > 0 && G4InvTable((UBYTE *)t + 6, ct, n > 256 ? 256 : n, none)) {
            WB(t + 6, CtIdx(ct, 0, 0, 0)); WB(t + 6 + 4095, CtIdx(ct, 0xFFFF, 0xFFFF, 0xFFFF));
            return;
        }
        for (i = 0; i < 4096; i++)
            WB(t + 6 + i, CtIdx(ct, ((i >> 8) & 15) * 0x1111, ((i >> 4) & 15) * 0x1111, (i & 15) * 0x1111));
        return;
    }
    n = RW(ct + 6) + 1;
    if (n > 256) n = 256;
    if (G4InvTable((UBYTE *)t + 6, ct, n, ClutAnimated)) {      /* a G4 made it; CtIdx's black and white rules */
        WB(t + 6, CtIdx(ct, 0, 0, 0)); WB(t + 6 + 4095, CtIdx(ct, 0xFFFF, 0xFFFF, 0xFFFF));
        return;
    }
    for (e = 0; e < n; e++) {
        ULONG p = ct + 8 + e * 8;
        LONG r = RW(p + 2) >> 8, g = RW(p + 4) >> 8, b = RW(p + 6) >> 8;
        use[e] = !ClutAnimated[e];
        for (lv = 0; lv < 16; lv++) {
            LONG x = lv * 0x11;
            dr[lv][e] = (ULONG)((r - x) * (r - x) * 3);
            dg[lv][e] = (ULONG)((g - x) * (g - x) * 4);
            db[lv][e] = (ULONG)((b - x) * (b - x) * 2);
        }
    }
    /* The 16 cells of one red and green level share that part of the difference, and only the entries
     * whose red-green part is no worse than the best entry's worst case over all blue levels can win
     * one of them: the others are left out of the 16 scans (most of a 256-colour table is). The first
     * build after a new colour table took 0.7 s here with every entry scanned for every cell. */
    for (lv = 0; lv < 256; lv++) {
        static ULONG rg[256], mx[256];
        static UBYTE cand[256];
        const ULONG *pr = dr[lv >> 4], *pg = dg[lv & 15];
        ULONG lim = 0xFFFFFFFF;
        int nc = 0, c, bl;
        if (!lv) for (e = 0; e < n; e++) { ULONG p = ct + 8 + e * 8; LONG b = RW(p + 6) >> 8, w = b > 127 ? b : 255 - b; mx[e] = (ULONG)(w * w * 2); }
        for (e = 0; e < n; e++) {
            if (!use[e]) continue;
            rg[e] = pr[e] + pg[e];
            if (rg[e] + mx[e] < lim) lim = rg[e] + mx[e];
        }
        for (e = 0; e < n; e++) if (use[e] && rg[e] <= lim) cand[nc++] = e;
        for (bl = 0; bl < 16; bl++) {
            const ULONG *pb = db[bl];
            ULONG bd = 0xFFFFFFFF;
            int best = 0;
            i = lv << 4 | bl;
            if (i == 0 || i == 4095) {              /* CtIdx's black and white rules */
                WB(t + 6 + i, CtIdx(ct, ((i >> 8) & 15) * 0x1111, ((i >> 4) & 15) * 0x1111, (i & 15) * 0x1111));
                continue;
            }
            for (c = 0; c < nc; c++) {
                ULONG d;
                e = cand[c];
                d = rg[e] + pb[e];
                if (d < bd) { bd = d; best = e; if (!d) break; }
            }
            WB(t + 6 + i, best);
        }
    }
}
/* Only a few entries changed (palette animation through SetEntryColor: Dark Castle changes some every
 * frame, and each full rebuild - 4096 cells times 256 entries - took seconds on a 68030: its Great
 * Hall stood still): each cell keeps its entry unless a changed one is now nearer, and a cell whose
 * own entry changed is worked out again. Same answers as CtIdx (weights, skipped animated entries,
 * the lowest index on a tie); entries 0 and 255 (its white and black rules) mean a full rebuild. */
static void ITabUpdate(ULONG t, ULONG ct, int lo, int hi)
{
    int i, k;
    LONG er[16], eg[16], eb[16];
    int ok[16];
    for (k = lo; k <= hi; k++) {
        ULONG e = ct + 8 + k * 8;
        er[k - lo] = RW(e + 2) >> 8; eg[k - lo] = RW(e + 4) >> 8; eb[k - lo] = RW(e + 6) >> 8;
        ok[k - lo] = !ClutAnimated[k];
    }
    for (i = 1; i < 4095; i++) {
        LONG r = ((i >> 8) & 15) * 0x11, g = ((i >> 4) & 15) * 0x11, b = (i & 15) * 0x11, bd, d, dr, dg, db;
        int best = RB(t + 6 + i);
        ULONG e;
        if (best >= lo && best <= hi) {         /* its own colour changed: work it out again */
            WB(t + 6 + i, CtIdx(ct, (UWORD)(r * 0x101), (UWORD)(g * 0x101), (UWORD)(b * 0x101)));
            continue;
        }
        e = ct + 8 + best * 8;
        dr = (RW(e + 2) >> 8) - r; dg = (RW(e + 4) >> 8) - g; db = (RW(e + 6) >> 8) - b;
        bd = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        for (k = lo; k <= hi; k++) {
            if (!ok[k - lo]) continue;
            dr = er[k - lo] - r; dg = eg[k - lo] - g; db = eb[k - lo] - b;
            d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
            if (d < bd || (d == bd && k < best)) { bd = d; best = k; }
        }
        WB(t + 6 + i, best);
    }
}
static void ITabCheck(void)
{
    ULONG gd, ith, t;
    static ULONG lastfull, nfull;
    if (!ITabDirty || !MainGD || !(gd = RL(MainGD))) return;
    ith = RL(gd + 6);
    if (G4There()) ITabBuild(ith, DevCT());                     /* a few ms: always all of it, and at once */
    else if (!ITFull && ITHi >= ITLo && ITHi - ITLo < 16 && ITLo > 0 && ITHi < 255 && ith && (t = RL(ith))
        && MMGetHandleSize(ith) >= 6 + 4096)
        ITabUpdate(t, DevCT(), ITLo, ITHi);
    else {
        /* a full rebuild at most every 30 ticks: X-Wing sets all 256 colours and asks for the device
         * every frame of its fades and in flight, and a rebuild per frame took seconds each (its flight
         * never showed). The table stays marked dirty, so the next ask after the colours settle gets
         * it right; only a program that reads gdITable itself in a fade sees it up to 30 ticks old. */
        ULONG now = RL(0x16A);
        if (nfull && now - lastfull < 30) return;
        lastfull = now; nfull++;
        ITabBuild(ith, DevCT());
    }
    ITabDirty = 0;
    if (ith && (t = RL(ith))) WL(t, RL(DevCT()));      /* (the table's seed: the colours it was made for) */
    ITFull = 0; ITLo = 256; ITHi = -1;
}
static ULONG T_GetMainDevice(Regs *r, ULONG sp) { ITabCheck(); WL(sp, MainGD); return sp; }
static ULONG T_GetDeviceList(Regs *r, ULONG sp) { ITabCheck(); WL(sp, MainGD); return sp; }
static ULONG T_GetMaxDevice(Regs *r, ULONG sp) { WL(sp + 4, MainGD); return sp + 4; }   /* (globalRect): one screen */
static ULONG T_GetGDevice(Regs *r, ULONG sp) { ITabCheck(); WL(sp, CurGD); return sp; }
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
/* MakeITable(cTabH, iTabH, res): an inverse table (always 4-bit resolution); nil: the device's */
static ULONG T_MakeITable(Regs *r, ULONG sp)
{
    ULONG gd = MainGD ? RL(MainGD) : 0, ith = RL(sp + 2), cth = RL(sp + 6);
    if (!ith && gd) ith = RL(gd + 6);
    ITabBuild(ith, cth && RL(cth) ? RL(cth) : DevCT());
    return sp + 10;
}
static ULONG T_GetGrayRgnHandle(Regs *r, ULONG sp) { WL(sp, RL(LM_GrayRgn)); return sp; }

/* NewGDevice(refNum, mode): an off-screen device of the program's own, with a PixMap (and colour
 * table) and an inverse table of its own. Marathon builds its 3D view's off-screen world this way
 * (on a Mac whose trap table has no $AB03): it fills in the device and its PixMap, SetGDevice, then
 * OpenCPort, whose port takes the device's PixMap (InitColorPort). Mode -1: left for the program to
 * fill in; any other mode gives an 8-bit device like the screen, with an empty rectangle. */
#define MAXOWNGD 8
static ULONG OwnGD[MAXOWNGD];
static int IsOwnGD(ULONG h) { int i; for (i = 0; h && i < MAXOWNGD; i++) if (OwnGD[i] == h) return 1; return 0; }
static ULONG T_NewGDevice(Regs *r, ULONG sp)
{
    WORD ref = SW(sp + 4);
    LONG mode = (LONG)RL(sp);
    ULONG h = MMNewHandle(62, 1), gd;
    int i;
    if (h) {
        gd = RL(h);
        WW(gd + 0, ref);
        WL(gd + 6, MMNewHandle(6 + 4096, 1));       /* gdITable */
        WW(gd + 10, 4);                              /* gdResPref */
        WL(gd + 22, NewPixMapOwnCT());               /* gdPMap */
        if (!RL(gd + 6) || !RL(gd + 22)) { Log("NewGDevice: no memory\n"); h = 0; }
        else {
            if (mode != -1) { WW(gd + 20, 0x0001); WL(gd + 42, 0x80); }   /* colour, 8 bpp */
            for (i = 0; i < MAXOWNGD && OwnGD[i]; i++) ;
            if (i < MAXOWNGD) OwnGD[i] = h;
            else Log("NewGDevice: more than %d devices; ports opened on the extra ones copy the screen\n", MAXOWNGD);
        }
    }
    Log("NewGDevice(refNum %d, mode %ld) -> $%08lX\n", ref, mode, h);
    WL(sp + 6, h);
    return sp + 6;
}
static ULONG T_DisposeGDevice(Regs *r, ULONG sp)
{
    ULONG h = RL(sp), gd;
    int i;
    if (h && h != MainGD && IsOwnGD(h)) {
        for (i = 0; i < MAXOWNGD; i++) if (OwnGD[i] == h) OwnGD[i] = 0;
        if (CurGD == h) { CurGD = MainGD; WL(LM_TheGDevice, CurGD); }
        gd = RL(h);
        if (RL(gd + 6)) MMDisposeHandle(RL(gd + 6));
        if (RL(gd + 22)) {
            ULONG ct = RL(RL(RL(gd + 22)) + 42);
            if (ct && ct != MainCT) MMDisposeHandle(ct);
            MMDisposeHandle(RL(gd + 22));
        }
        MMDisposeHandle(h);
    }
    return sp + 4;
}

/* pixel patterns, pixmaps */
/* NewPixMap's PixMap has a colour table of its own (a copy of the screen's), as on the Mac: a program
 * may dispose it and put in its own (Photoshop 4.0) */
static ULONG NewPixMapOwnCT(void)
{
    ULONG pmh = NewPixMapH(), ct;
    if (!pmh) return 0;
    ct = MMNewHandle(MMGetHandleSize(MainCT), 0);
    if (ct) memcpy((void *)RL(ct), (void *)RL(MainCT), MMGetHandleSize(MainCT));
    WL(RL(pmh) + 42, ct);
    return pmh;
}
/* NewPixPat: a full colour pattern (type 1) with its own PixMap, empty pattern data and the black
 * 1-bit pattern; the program fills it in (Photoshop 4.0 reads patMap's pmTable straight away) */
static ULONG T_NewPixPat(Regs *r, ULONG sp)
{
    ULONG h = MMNewHandle(28, 1), pp;
    if (h) {
        pp = RL(h);
        WW(pp, 1);
        WL(pp + 2, NewPixMapOwnCT());
        WL(pp + 6, MMNewHandle(0, 0));
        WL(pp + 10, MMNewHandle(0, 0));
        WW(pp + 14, -1);
        memcpy((void *)(pp + 20), PatBlack, 8);
    }
    WL(sp, h);
    return sp;
}
/* MakeRGBPat(ppat, rgb): on the Mac a pattern that dithers to the colour; here a full 8x8 pattern of the
 * nearest screen colour, and black or white in the 1-bit pattern (SimAnt fills its soil with them; the
 * empty pattern drew noise) */
static ULONG T_MakeRGBPat(Regs *r, ULONG sp)
{
    ULONG h = RL(sp + 4), rgb = RL(sp), pp, pm, dh;
    UWORD cr = RW(rgb), cg = RW(rgb + 2), cb = RW(rgb + 4);
    int i;
    if (!h || !(pp = RL(h))) return sp + 8;
    if (!RL(pp + 2)) { ULONG nm = NewPixMapOwnCT(); pp = RL(h); WL(pp + 2, nm); }
    if (!RL(pp + 6)) { ULONG nd = MMNewHandle(64, 0); pp = RL(h); WL(pp + 6, nd); }
    else MMSetHandleSize(RL(pp + 6), 64);
    pp = RL(h);
    pm = RL(pp + 2) ? RL(RL(pp + 2)) : 0;
    dh = RL(pp + 6);
    if (!pm || !dh || !RL(dh)) return sp + 8;
    WW(pm + 4, 0x8008); WW(pm + 6, 0); WW(pm + 8, 0); WW(pm + 10, 8); WW(pm + 12, 8);
    WW(pm + 32, 8);
    memset((void *)RL(dh), Color2Idx(cr, cg, cb), 64);
    WW(pp, 1);
    WW(pp + 14, -1);
    for (i = 0; i < 8; i++) WB(pp + 20 + i, (ULONG)cr + cg + cb < 3 * 0x8000UL ? 0xFF : 0x00);
    return sp + 8;
}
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
/* SetStdProcs/SetStdCProcs(VAR procs): the standard bottleneck routines, as callable stubs of the
 * Std* traps (Photoshop 4.0 fills a CQDProcs record this way) */
static const UWORD StdProcTraps[20] = {
    0xA882, 0xA890, 0xA8A0, 0xA8AF, 0xA8B6, 0xA8BD, 0xA8C5, 0xA8D1, 0xA8EB, 0xA8F1, 0xA8ED, 0xA8EE, 0xA8F0,
    0xABF8, 0, 0, 0, 0, 0, 0 };   /* text line rect rRect oval arc poly rgn bits comment txMeas getPic putPic; opcode, newProc1-6 */
static void StdProcs(ULONG p, int n)
{
    extern ULONG TrapStub(UWORD trap);
    int i;
    for (i = 0; i < n; i++) WL(p + 4 * i, StdProcTraps[i] ? TrapStub(StdProcTraps[i]) : 0);
}
static ULONG T_SetStdProcs(Regs *r, ULONG sp) { if (RL(sp)) StdProcs(RL(sp), 13); return sp + 4; }
static ULONG T_SetStdCProcs(Regs *r, ULONG sp) { if (RL(sp)) StdProcs(RL(sp), 20); return sp + 4; }
static ULONG T_NewPixMap(Regs *r, ULONG sp)
{
    ULONG h = NewPixMapOwnCT();
    ULONG dm = CurGD && RL(CurGD) ? RL(RL(CurGD) + 22) : 0;
    if (h && dm && RL(dm)) memcpy((void *)RL(h), (void *)RL(dm), 42);       /* all but the colour table as in the current device's map: Oids reads the screen's size and depth here */
    WL(sp, h);
    return sp;
}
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
/* ---- pictures: recording (OpenPicture ... ClosePicture) and the drawing commands of DrawPicture ----
 * Text, lines and rectangles drawn in the port between OpenPicture and ClosePicture are written down as
 * a version 2 picture; pict.c's DrawPicture gives the same opcodes back to PicPlay, which draws them
 * scaled from the picture's frame to the destination. Microsoft Word 5.1's Print Preview records each
 * page this way and plays it into the small page on the screen (without OpenPicture it said "Not enough
 * memory to preview page"). The drawing also happens in the port while it is recorded, as on the Mac. */
static ULONG PicMine[8];
static LONG PicLen;
static struct { WORD tf, ts, tm; UBYTE face; WORD psv, psh, pm; UBYTE pat[8]; UWORD fg[3]; int any; } PicSt;
static void PicPut(const void *d, int n)
{
    if (!PicH || MMSetHandleSize(PicH, PicLen + n)) { PicH = 0; return; }
    memcpy((void *)(RL(PicH) + PicLen), d, n);
    PicLen += n;
}
static void PicW(UWORD w) { UBYTE b[2]; b[0] = w >> 8; b[1] = w; PicPut(b, 2); }
static void PicFgOf(ULONG p, UWORD *c)
{
    if (IsCPort(p)) { c[0] = RW(p + 36); c[1] = RW(p + 38); c[2] = RW(p + 40); }
    else OldToRGB(RL(p + 80), c);
}
static const UBYTE *PicPenPat(ULONG p) { return IsCPort(p) ? (RL(p + 58) && RL(RL(p + 58)) ? (const UBYTE *)(RL(RL(p + 58)) + 20) : PatBlack) : (const UBYTE *)(p + 58); }
/* what changed in the port since the last command: the colour, and the text or the pen settings */
static void PicState(ULONG p, int text)
{
    UWORD c[3];
    int first = !(PicSt.any & (text ? 1 : 2));
    PicFgOf(p, c);
    if (!PicSt.any || memcmp(c, PicSt.fg, 6)) { PicW(0x001A); PicW(c[0]); PicW(c[1]); PicW(c[2]); memcpy(PicSt.fg, c, 6); }
    if (text) {
        if (first || PicSt.tf != SW(p + 68)) { PicSt.tf = SW(p + 68); PicW(0x0003); PicW(PicSt.tf); }
        if (first || PicSt.face != RB(p + 70)) { PicSt.face = RB(p + 70); PicW(0x0004); PicW(PicSt.face << 8); }
        if (first || PicSt.tm != SW(p + 72)) { PicSt.tm = SW(p + 72); PicW(0x0005); PicW(PicSt.tm); }
        if (first || PicSt.ts != SW(p + 74)) { PicSt.ts = SW(p + 74); PicW(0x000D); PicW(PicSt.ts); }
    } else {
        const UBYTE *pat = PicPenPat(p);
        if (first || PicSt.psv != SW(p + 52) || PicSt.psh != SW(p + 54)) { PicSt.psv = SW(p + 52); PicSt.psh = SW(p + 54); PicW(0x0007); PicW(PicSt.psv); PicW(PicSt.psh); }
        if (first || PicSt.pm != SW(p + 56)) { PicSt.pm = SW(p + 56); PicW(0x0008); PicW(PicSt.pm); }
        if (first || memcmp(PicSt.pat, pat, 8)) { memcpy(PicSt.pat, pat, 8); PicW(0x0009); PicPut(pat, 8); }
    }
    PicSt.any |= text ? 1 : 2;
}
static int PicOn(ULONG p) { return PicH && p == PicPort && RL(p + 96) == PicH; }
static void PicText(ULONG p, const UBYTE *s, int n)
{
    if (!PicOn(p) || n <= 0) return;
    PicState(p, 1);
    while (n > 0 && PicH) {
        int k = n > 255 ? 255 : n;
        UBYTE c = k;
        PicW(0x0028); PicW(SW(p + 48)); PicW(SW(p + 50)); PicPut(&c, 1); PicPut(s, k);
        if (PicLen & 1) { c = 0; PicPut(&c, 1); }
        if (k < n) WW(p + 50, SW(p + 50));      /* (a run longer than 255: the rest at the same point - rare) */
        s += k; n -= k;
    }
}
static void PicPen(ULONG p)
{
    PicState(p, 0);
}
static void PicLine(ULONG p, WORD v0, WORD h0, WORD v, WORD h)
{
    if (!PicOn(p)) return;
    PicPen(p);
    PicW(0x0020); PicW(v0); PicW(h0); PicW(v); PicW(h);
}
static void PicRect(int op, ULONG rect, ULONG pat)
{
    ULONG p = ThePort();
    if (!p || !PicOn(p)) return;
    PicPen(p);
    if (op == 0x34 && pat) { PicW(0x000A); PicPut((void *)pat, 8); }
    PicW(op); PicPut((void *)rect, 8);
}
static ULONG T_OpenPicture(Regs *r, ULONG sp)
{
    ULONG p = ThePort(), h = 0, fr = RL(sp);
    if (p && !PicH && (h = MMNewHandle(10, 1))) {
        static const UBYTE hd[4] = { 0x00, 0x11, 0x02, 0xFF };
        int i;
        PicH = h; PicPort = p; PicLen = 0; PicSt.any = 0;
        PicW(0); PicPut((void *)fr, 8);                 /* picSize (set at the end), picFrame */
        PicPut(hd, 4);
        PicW(0x0C00); PicW(0xFFFE); PicW(0); PicW(72); PicW(0); PicW(72); PicW(0); PicPut((void *)fr, 8); PicW(0x4578); PicW(0x6563);   /* reserved: "Exec", see pict.c */
        PicW(0x0001); PicW(10); PicPut((void *)fr, 8);  /* the clip: the frame */
        for (i = 7; i > 0; i--) PicMine[i] = PicMine[i - 1];
        PicMine[0] = h;
        if (PicH) { WL(p + 96, h); WW(p + 66, SW(p + 66) - 1); }   /* HidePen, as OpenPicture does: nothing drawn while recording */
        else { h = 0; PicPort = 0; }
    }
    { static int n; if (n < 12) { n++; Log("OpenPicture port $%08lX frame %d,%d,%d,%d -> $%08lX\n", p, SW(fr), SW(fr + 2), SW(fr + 4), SW(fr + 6), h); } }
    WL(sp + 4, h);
    return sp + 4;
}
static ULONG T_ClosePicture(Regs *r, ULONG sp)
{
    ULONG p = ThePort();
    { static int n; if (n < 12) { n++; Log("ClosePicture port $%08lX, recording %s, %ld bytes\n", p, PicH ? "ok" : PicPort ? "LOST (out of memory)" : "none", PicLen); } }
    if (PicH) {
        PicW(0x00FF);
        if (PicH) WW(RL(PicH), (UWORD)PicLen);
    }
    /* the pen back even when the recording was lost on the way (PicPut: no memory to grow it) */
    if (PicPort) { WL(PicPort + 96, 0); WW(PicPort + 66, SW(PicPort + 66) + 1); }   /* ShowPen */
    else if (p) WL(p + 96, 0);
    PicH = 0; PicPort = 0;
    return sp;
}
/* KillPicture: a picture recorded here is freed; one from a resource stays (the Resource Manager's) */
static ULONG T_KillPicture(Regs *r, ULONG sp)
{
    int i;
    for (i = 0; i < 8; i++) if (PicMine[i] && PicMine[i] == RL(sp) && PicMine[i] != PicH) { MMDisposeHandle(PicMine[i]); PicMine[i] = 0; }
    return sp + 4;
}

/* DrawPicture's drawing commands. PicPlayBegin keeps the port's pen, text and colour settings and
 * PicPlayEnd puts them back; PicPlay draws one command (operands at d), 0 = not one of these. */
static struct { ULONG port; WORD f[4], d[4]; WORD tv, th, ts; UBYTE save[40], pat[8], fill[8]; UBYTE fg[6]; ULONG fgi; int on; } PP;
static WORD PicX(WORD h) { LONG w = PP.f[3] - PP.f[1]; return w > 0 ? (WORD)(PP.d[1] + ((LONG)h - PP.f[1]) * (PP.d[3] - PP.d[1]) / w) : h; }
static WORD PicY(WORD v) { LONG w = PP.f[2] - PP.f[0]; return w > 0 ? (WORD)(PP.d[0] + ((LONG)v - PP.f[0]) * (PP.d[2] - PP.d[0]) / w) : v; }
static UWORD PW(const UBYTE *d) { return (d[0] << 8) | d[1]; }
void QDPicPlayBegin(const WORD *frame, ULONG dst)
{
    ULONG p = ThePort();
    PP.on = 0;
    if (!p) return;
    PP.port = p; PP.on = 1;
    memcpy(PP.f, frame, 8);
    PP.d[0] = SW(dst); PP.d[1] = SW(dst + 2); PP.d[2] = SW(dst + 4); PP.d[3] = SW(dst + 6);
    memcpy(PP.save, (void *)(p + 48), 30);              /* pnLoc ... txSize, spExtra */
    memcpy(PP.pat, PicPenPat(p), 8);
    memcpy(PP.fg, (void *)(p + 36), 6); PP.fgi = RL(p + 80);
    PP.ts = SW(p + 74); PP.tv = PP.f[0]; PP.th = PP.f[1];
}
void QDPicPlayEnd(void)
{
    ULONG p = PP.port;
    if (!PP.on) return;
    PP.on = 0;
    if (IsCPort(p)) {
        ULONG h = RL(p + 58);
        memcpy((void *)(p + 48), PP.save, 10); memcpy((void *)(p + 66), PP.save + 18, 12);
        WL(p + 58, h); SetPixPatBits(h, PP.pat);
        memcpy((void *)(p + 36), PP.fg, 6);
    } else memcpy((void *)(p + 48), PP.save, 30);
    WL(p + 80, PP.fgi);
}
static void PicPlayText(WORD v, WORD h, const UBYTE *s, int n)
{
    ULONG p = PP.port;
    LONG fh = PP.f[2] - PP.f[0], sz = PP.ts ? PP.ts : 12;
    extern int TextScaleNum, TextScaleDen;
    PP.tv = v; PP.th = h;
    WW(p + 48, PicY(v)); WW(p + 50, PicX(h));
    if (fh > 0 && PP.d[2] - PP.d[0] < fh && sz * (PP.d[2] - PP.d[0]) / fh < 9) {
        /* too small for a font of that size: the text at its own size, shrunk (text.c) */
        WW(p + 74, (WORD)sz);
        TextScaleNum = PP.d[2] - PP.d[0]; TextScaleDen = fh;
        DrawTxt(s, n);
        TextScaleNum = TextScaleDen = 0;
        return;
    }
    if (fh > 0) sz = sz * (PP.d[2] - PP.d[0]) / fh;
    if (sz < 1) sz = 1;
    WW(p + 74, (WORD)sz);
    DrawTxt(s, n);
}
int QDPicPlay(UWORD op, const UBYTE *d)
{
    ULONG p = PP.port;
    R4 x;
    if (!PP.on || ThePort() != p) return 0;
    switch (op) {
    case 0x0003: WW(p + 68, PW(d)); return 1;
    case 0x0004: WB(p + 70, d[0]); return 1;
    case 0x0005: WW(p + 72, PW(d)); return 1;
    case 0x000D: PP.ts = PW(d); return 1;
    case 0x0007: {
        LONG fh = PP.f[2] - PP.f[0], fw = PP.f[3] - PP.f[1], v = (WORD)PW(d), h = (WORD)PW(d + 2);
        if (fh > 0) v = v * (PP.d[2] - PP.d[0]) / fh;
        if (fw > 0) h = h * (PP.d[3] - PP.d[1]) / fw;
        WW(p + 52, v < 1 && PW(d) ? 1 : (WORD)v); WW(p + 54, h < 1 && PW(d + 2) ? 1 : (WORD)h);
        return 1;
    }
    case 0x0008: WW(p + 56, PW(d)); return 1;
    case 0x0009: if (IsCPort(p)) SetPixPatBits(RL(p + 58), d); else memcpy((void *)(p + 58), d, 8); return 1;
    case 0x001A: if (IsCPort(p)) SetFg(p, PW(d), PW(d + 2), PW(d + 4)); else WL(p + 80, (PW(d) | PW(d + 2) | PW(d + 4)) < 0x8000 ? 33 : 30); return 1;
    case 0x0028: PicPlayText(PW(d), PW(d + 2), d + 5, d[4]); return 1;
    case 0x0029: PicPlayText(PP.tv, PP.th + d[0], d + 2, d[1]); return 1;
    case 0x002A: PicPlayText(PP.tv + d[0], PP.th, d + 2, d[1]); return 1;
    case 0x002B: PicPlayText(PP.tv + d[1], PP.th + d[0], d + 3, d[2]); return 1;
    case 0x0020:
        WW(p + 48, PicY(PW(d))); WW(p + 50, PicX(PW(d + 2)));
        LineToPt(PicY(PW(d + 4)), PicX(PW(d + 6)));
        return 1;
    case 0x000A: memcpy(PP.fill, d, 8); return 1;                  /* FillPat, for fillRect */
    case 0x0030: case 0x0031: case 0x0032: case 0x0033: case 0x0034:
        x.t = PicY(PW(d)); x.l = PicX(PW(d + 2)); x.b = PicY(PW(d + 4)); x.r = PicX(PW(d + 6));
        if (op == 0x30) FrameR(x); else if (op == 0x31) PaintR(x); else if (op == 0x32) EraseR(x);
        else if (op == 0x33) InvertR(x); else FillR(x, (ULONG)PP.fill);
        return 1;
    }
    return 0;
}

/* ---- GWorlds (QDExtensions, selector in d0: high word = argument bytes) ---- */

static ULONG NewGW(R4 *b, int depth, ULONG ctab, ULONG flags)
{
    ULONG p = MMNewPtr(108 + 64, 1), pmh, pm, buf, cth;
    /* rows as QuickDraw makes them: padded to 16 bytes plus 16 more (512 pixels wide: 528 bytes a row).
     * Prince of Persia 2 keeps a precomputed dissolve table in its options file, made on a Mac, with the
     * source offsets for that row length; with rows of exactly 512 its dissolves came out sheared */
    LONG w = b->r - b->l, h = b->b - b->t, rb = ((w + 15) & ~15) + 16;
    if (!p) return 0;
    if (depth == 0 && ScrBits == 1) depth = 1;
    /* 1-bit: a real 1-bit pixmap. Photoshop 4's Type Tool draws its text into one at 4x size and
     * reads the bits itself to make the anti-aliased text */
    if (depth == 1) rb = ((w + 15) >> 4) * 2;
    else if (depth != 0 && depth != 8) Log("NewGWorld: depth %d requested, using 8\n", depth);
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
    /* own colour table: a copy of the one given, or the standard 8-bit table - also when another
     * depth was asked for (Photoshop 4.0 asks for 1-bit ones): a 2-colour table cannot describe our
     * 8-bit pixels */
    if (depth == 1) {
        WW(pm + 32, 1); WW(pm + 34, 1); WW(pm + 36, 1);
        cth = MMNewHandle(8 + 2 * 8, 1);            /* white, black */
        if (cth) { ULONG t = RL(cth); WW(t + 6, 1); WW(t + 8, 0); WW(t + 10, 0xFFFF); WW(t + 12, 0xFFFF); WW(t + 14, 0xFFFF); WW(t + 16, 1); }
    } else if ((flags & 2) && MainCT) {
        /* noNewDevice: no device of its own, so the screen's colour table itself (the same handle, as
         * on the Mac). Prince of Persia 2 makes its back buffer this way and animates the screen's
         * palette: with a table of its own the buffer's pixels were matched to the nearest screen
         * colours at every copy, and with all of those animated only black and white were left */
        cth = MainCT;
    } else if (ctab && RL(ctab) && (depth == 0 || depth == 8)) {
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
/* a GWorld's own device, made when it is asked for (one made with noNewDevice has the screen's). Its PixMap
 * is the GWorld's: Marathon 1.2 resizes its view by changing gdPMap's bounds and rowBytes - handed the
 * screen's device, it did that to the screen */
static ULONG GwDevice(ULONG gw)
{
    ULONG h, g, pm;
    if (!gw || !RL(gw + 2) || !(pm = RL(RL(gw + 2)))) return MainGD;
    if (RL(gw + 108) != MainGD || RL(pm + 42) == MainCT) return RL(gw + 108);
    if (!(h = MMNewHandle(62, 1))) return MainGD;
    g = RL(h);
    memcpy((void *)g, (void *)RL(MainGD), 62);
    WW(g, 0);                                       /* no driver */
    WW(g + 20, 0x0401 | (RW(g + 20) & 1));          /* not a screen, not active: ramInit, colour */
    WL(g + 22, RL(gw + 2));
    WL(g + 30, 0);                                  /* last in the list */
    memcpy((void *)(g + 34), (void *)(pm + 6), 8);
    WL(gw + 108, h);
    return h;
}
static ULONG T_QDExtensions(Regs *r, ULONG sp)
{
    ULONG d0 = r->d[0], pop = d0 >> 16;
    switch (d0 & 0xFFFF) {
    case 0x00: {                                    /* NewGWorld */
        R4 b; ULONG save = ThePort(), gw;
        RdRect(RL(sp + 12), &b);
        gw = NewGW(&b, SW(sp + 16), RL(sp + 8), RL(sp));
        SetThePort(save);
        WL(RL(sp + 18), gw);
        WW(sp + 22, gw ? 0 : memFullErr);
        { extern ULONG MMAppFree(void); Log("NewGWorld %dx%d depth %d -> $%08lX (heap free %ld KB)\n", b.r - b.l, b.b - b.t, SW(sp + 16), gw, MMAppFree() / 1024); }
        break;
    }
    case 0x01: BOOLRES(sp + 4, 1); break;           /* LockPixels */
    case 0x02: break;                               /* UnlockPixels */
    case 0x03: {                                    /* UpdateGWorld: a new size and a new colour table are taken */
        ULONG gw = RL(sp + 18) ? RL(RL(sp + 18)) : 0, ct = RL(sp + 8);
        DbgLog(r, "UpdateGWorld", ct, RL(sp));
        if (gw && ct && RL(ct) && RL(gw + 2) && RL(RL(gw + 2))) {
            ULONG pm = RL(RL(gw + 2)), cth = RL(pm + 42), n = MMGetHandleSize(ct);
            if (cth && cth != ct && cth != MainCT && !MMSetHandleSize(cth, n)) memcpy((void *)RL(cth), (void *)RL(ct), n);
        }
        WL(sp + 22, 0);
        if (gw && RL(sp + 12) && RL(gw + 2) && RL(RL(gw + 2))) {
            /* Marathon 1.2 makes its view with the largest size and then sets the size chosen in its
             * preferences; left as it was, its rows did not fit and its renderer wrote all over the screen */
            ULONG pm = RL(RL(gw + 2)), old = RL(pm);
            R4 b;
            LONG w, h, rb;
            RdRect(RL(sp + 12), &b);
            w = b.r - b.l; h = b.b - b.t;
            if (w > 0 && h > 0 && (w != SW(pm + 12) - SW(pm + 8) || h != SW(pm + 10) - SW(pm + 6))) {
                ULONG buf;
                rb = RW(pm + 32) == 1 ? ((w + 15) >> 4) * 2 : ((w + 15) & ~15) + 16;
                if (!(buf = MMNewPtr(rb * h, 1))) WL(sp + 22, 0x80000000UL);    /* gwFlagErr */
                else {
                    WL(pm, buf); WW(pm + 4, 0x8000 | rb);
                    if (old) MMDisposePtr(old);
                    WL(sp + 22, 0x00180000UL);      /* newRowBytes, reallocPix */
                }
            }
            if (!RL(sp + 22) || RL(sp + 22) == 0x00180000UL) {
                WW(pm + 6, b.t); WW(pm + 8, b.l); WW(pm + 10, b.b); WW(pm + 12, b.r);
                WW(gw + 16, b.t); WW(gw + 18, b.l); WW(gw + 20, b.b); WW(gw + 22, b.r);
                RgnSet(RL(gw + 24), b.t, b.l, b.b, b.r);
                if (RL(gw + 108) && RL(gw + 108) != MainGD) memcpy((void *)(RL(RL(gw + 108)) + 34), (void *)(pm + 6), 8);
            }
        }
        break;
    }
    case 0x04: {                                    /* DisposeGWorld: pixels, colour table, PixMap, regions, port */
        ULONG gw = RL(sp), pmh, pm;
        if (!gw) break;
        { extern ULONG PpcDspBack; if (gw == PpcDspBack) { Log("DisposeGWorld of DrawSprocket's back buffer: left alone\n"); break; } }   /* Command & Conquer, after a film */
        if (ThePort() == gw) SetThePort(0);
        if (RL(gw + 108) && RL(gw + 108) != MainGD) {
            if (CurGD == RL(gw + 108)) { CurGD = MainGD; WL(LM_TheGDevice, CurGD); }
            MMDisposeHandle(RL(gw + 108));
        }
        pmh = RL(gw + 2);
        if (pmh && (pm = RL(pmh))) {
            if (RL(pm)) MMDisposePtr(RL(pm));
            if (RL(pm + 42) && RL(pm + 42) != MainCT) MMDisposeHandle(RL(pm + 42));   /* (not the screen's: noNewDevice) */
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
    case 0x12: WL(sp + 4, GwDevice(RL(sp))); break; /* GetGWorldDevice */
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
    { extern UBYTE *DisplayVram(void); if (Screen && Screen != DisplayVram()) FreeMem(Screen, SCRW * SCRH); }
    Screen = 0;
    DepthFree();
    G4Cleanup();
}

ULONG QDThePort(void) { return ThePort(); }
ULONG QDMainDevice(void) { return MainGD; }
void QDSetPort(ULONG p) { SetThePort(p); }
void QDFrameRectAt(ULONG a) { R4 x; RdRect(a, &x); FrameR(x); }
void QDInitCPort(ULONG p) { InitColorPort(p); }
void QDInitOldPort(ULONG p) { InitOldPort(p); }
void QDOpenOldPort(ULONG p) { ULONG save = ThePort(); WL(p + 24, 0); WL(p + 28, 0); InitOldPort(p); if (save) SetThePort(save); }   /* an old-style GrafPort on the screen (window.c: GetWMgrPort) */
ULONG QDNewRgn(void) { return NewRgnH(); }
void QDRgnSet(ULONG h, WORD t, WORD l, WORD b, WORD r) { RgnSet(h, t, l, b, r); }
/* a region handle from region data as a picture holds it (size word first), moved by dv, dh (pict.c:
 * the mask of a BitsRgn/PackBitsRgn) */
ULONG QDRgnFromData(const UBYTE *data, ULONG size, int dv, int dh)
{
    ULONG h = size >= 10 ? MMNewHandle(size, 0) : 0;
    if (!h) return 0;
    memcpy((void *)RL(h), data, size);
    if (dv || dh) {
        if (RgnIsRect(h)) { R4 x; RgnBox(h, &x); RgnSet(h, x.t + dv, x.l + dh, x.b + dv, x.r + dh); }
        else { RgnB a; RgnDecode(h, &a); RgnOffset(&a, dv, dh); RgnEncode(&a, h); RgnFree(&a); }
    }
    return h;
}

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
    SetTB(0xAA06, T_SetPortPix);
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
    SetTB(0xA901, T_FMSwapFont);
    SetTB(0xA835, T_FontMetrics);
    SetTB(0xA8A1, T_FrameRect);
    SetTB(0xA8A2, T_PaintRect);
    SetTB(0xA8A3, T_EraseRect);
    SetTB(0xA8A4, T_InvertRect);
    SetTB(0xA8A5, T_FillRect);
    SetTB(0xA8F9, T_MapPt);
    SetTB(0xA8FA, T_MapRect);
    SetTB(0xAA0E, T_FillCRect);
    SetTB(0xA8B7, T_FrameOval);
    SetTB(0xA8B8, T_PaintOval);
    SetTB(0xA8B9, T_EraseOval);
    SetTB(0xA8BA, T_InvertOval);
    SetTB(0xA8BB, T_FillOval);
    SetTB(0xA8BE, T_FrameArc);
    SetTB(0xA8BF, T_PaintArc);
    SetTB(0xA8C0, T_EraseArc);
    SetTB(0xA8C1, T_InvertArc);
    SetTB(0xA8C2, T_FillArc);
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
    SetTB(0xA8D7, T_BitMapToRegion);
    SetTB(0xA817, T_CopyMask);
    SetTB(0xAB03, T_PixMap32Bit);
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
    SetTB(0xAA17, T_GetCPixel);
    SetTB(0xA9B8, T_GetPattern);
    SetTB(0xAA3D, T_Pop4Quiet);
    SetTB(0xAA3E, T_Pop4Quiet);
    SetTB(0xA861, T_Random);
    SetTB(0xAA14, T_RGBForeColor);
    SetTB(0xAA15, T_RGBBackColor);
    SetTB(0xAA19, T_GetForeColor);
    SetTB(0xAA1A, T_GetBackColor);
    SetTB(0xA862, T_ForeColor);
    SetTB(0xA863, T_BackColor);
    SetTB(0xAA33, T_Color2Index);
    SetTB(0xAA34, T_Index2Color);
    SetTB(0xAA35, T_InvertColor);
    SetTB(0xAA18, T_GetCTable);
    SetTB(0xAA24, T_DisposeCTable);
    SetTB(0xAA28, T_GetCTSeed);
    SetTB(0xAA40, T_QDError);
    SetTB(0xAA3F, T_SetEntries);
    SetTB(0xAA49, T_SaveEntries);
    SetTB(0xAA4A, T_RestoreEntries);
    SetTB(0xAA2A, T_GetMainDevice);
    SetTB(0xAA29, T_GetDeviceList);
    SetTB(0xAA27, T_GetMaxDevice);
    SetTB(0xAA32, T_GetGDevice);
    SetTB(0xAA31, T_SetGDevice);
    SetTB(0xAA2B, T_GetNextDevice);
    SetTB(0xAA2C, T_TestDeviceAttribute);
    SetTB(0xAA2D, T_SetDeviceAttribute);
    SetTB(0xAA39, T_MakeITable);
    SetTB(0xAA2F, T_NewGDevice);
    SetTB(0xAA30, T_DisposeGDevice);
    SetTB(0xAA07, T_NewPixPat);
    SetTB(0xAA0D, T_MakeRGBPat);
    SetTB(0xAA08, T_DisposePixPat);
    SetTB(0xAA0C, T_GetPixPat);
    SetTB(0xAA0A, T_PenPixPat);
    SetTB(0xAA0B, T_BackPixPat);
    SetTB(0xAA03, T_NewPixMap);
    SetTB(0xA8EA, T_SetStdProcs);
    SetTB(0xAA4E, T_SetStdCProcs);
    SetTB(0xAA04, T_DisposePixMap);
    SetTB(0xAA05, T_CopyPixMap);
    SetTB(0xA9BC, T_GetPicture);
    SetTB(0xA9BB, T_GetIcon);
    SetTB(0xA94B, T_PlotIcon);
    SetTB(0xA8F6, T_DrawPicture);
    SetTB(0xA8F5, T_KillPicture);
    SetTB(0xA8F3, T_OpenPicture);
    SetTB(0xA8F4, T_ClosePicture);
    SetTB(0xAB1D, T_QDExtensions);
    (void)T_GetGrayRgnHandle;
}
