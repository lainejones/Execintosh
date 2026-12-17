/* depth.c - Execintosh: a Mac screen of 2 or 16 colours (DEPTH=1, DEPTH=4).
 *
 * Programs of the black-and-white days draw straight into a screen of 1 bit per pixel, some early colour
 * ones into 4 bits, and refuse anything else (Beyond Dark Castle: "set the main screen to two colors";
 * Oids: 2 or 16 colours). QuickDraw, the windows and the display here all work on the 8-bit buffer
 * Screen. So the program gets a screen of its own depth (MacScreen: ScrnBase, the device's PixMap,
 * screenBits), and the two are kept the same:
 *   DepthIn   what the program wrote into MacScreen since the last time, into Screen - before a trap
 *             touches the screen, and before a display refresh
 *   DepthOut  what a trap drew into Screen, into MacScreen - when the trap ends, and before Mac code is
 *             called from inside one
 * A pixel in Screen is the colour number itself, 0 to 1 or 0 to 15. Fixed 8-bit colours some drawing code
 * uses come down to the nearest one; 255 is black, and inverting with 255 stays an inversion. */
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

int ScrBits = 8;                /* DEPTH=: 1, 4 or 8 */
int DepthStale;                 /* the program may have written to MacScreen since DepthIn (never set at 8 bits) */
int DepthOn;                    /* MacScreen is there */
UBYTE *MacScreen;
int MacRow;                     /* bytes a row */
static UBYTE *MacOld, *Dst;     /* MacScreen as last copied; the 8-bit buffer */
static ULONG X1[256][2];        /* a byte of 1-bit pixels -> 8 pixels */
static UWORD X4[256];
static UBYTE Down[256];         /* an 8-bit value -> the colour number */
static int OL = 32767, OT = 32767, OR, OB;      /* drawn by traps, not yet in MacScreen */

void ScreenDirtyOnly(int l, int t, int r, int b);

int DepthInit(UBYTE *screen, const UBYTE *near)
{
    int i, j;
    ULONG size;
    MacRow = SCRW * ScrBits / 8;
    size = MacRow * SCRH;
    MacScreen = AllocMem(size, MEMF_ANY);
    MacOld = AllocMem(size, MEMF_ANY);
    if (!MacScreen || !MacOld) { DepthFree(); return 0; }
    Dst = screen;
    for (i = 0; i < 256; i++) {
        UBYTE *p = (UBYTE *)X1[i];
        for (j = 0; j < 8; j++) p[j] = (i >> (7 - j)) & 1;
        X4[i] = (UWORD)((i & 0xF0) << 4 | (i & 15));
        Down[i] = i < (1 << ScrBits) ? i : i >= 256 - (1 << ScrBits) ? i & ((1 << ScrBits) - 1) : near[i];
    }
    memset(MacScreen, 0xFF, size); memset(MacOld, 0xFF, size);
    memset(Dst, (1 << ScrBits) - 1, SCRW * SCRH);       /* black */
    DepthOn = 1;
    return 1;
}
void DepthFree(void)
{
    ULONG size = MacRow * SCRH;
    DepthOn = DepthStale = 0;
    if (MacScreen) FreeMem(MacScreen, size);
    if (MacOld) FreeMem(MacOld, size);
    MacScreen = MacOld = 0;
}

void DepthMark(int l, int t, int r, int b)      /* (clipped to the screen by ScreenDirty) */
{
    if (l < OL) OL = l;
    if (t < OT) OT = t;
    if (r > OR) OR = r;
    if (b > OB) OB = b;
}

void DepthOut(void)
{
    int x, y, l = OL & ~31, r = (OR + 31) & ~31, t = OT, b = OB;
    if (!DepthOn || r <= l || b <= t) return;
    OL = OT = 32767; OR = OB = 0;
    if (r > SCRW) r = SCRW;
    for (y = t; y < b; y++) {
        UBYTE *p = Dst + y * SCRW + l;
        ULONG off = y * MacRow + l * ScrBits / 8;
        ULONG *d = (ULONG *)(MacScreen + off), *o = (ULONG *)(MacOld + off);
        if (ScrBits == 1) {
            for (x = l; x < r; x += 32) {
                ULONG v = 0;
                int i;
                for (i = 0; i < 8; i++, p += 4) {
                    ULONG q = *(ULONG *)p;
                    if (q & 0xFEFEFEFE) { p[0] = Down[p[0]]; p[1] = Down[p[1]]; p[2] = Down[p[2]]; p[3] = Down[p[3]]; q = *(ULONG *)p; }
                    v = v << 4 | ((q >> 21 | q >> 14 | q >> 7 | q) & 15);
                }
                *d++ = v; *o++ = v;
            }
        } else {
            for (x = l; x < r; x += 8) {
                ULONG v = 0;
                int i;
                for (i = 0; i < 2; i++, p += 4) {
                    ULONG q = *(ULONG *)p;
                    if (q & 0xF0F0F0F0) { p[0] = Down[p[0]]; p[1] = Down[p[1]]; p[2] = Down[p[2]]; p[3] = Down[p[3]]; q = *(ULONG *)p; }
                    v = v << 16 | (q >> 24 << 12 | (q >> 16 & 15) << 8 | (q >> 8 & 15) << 4 | (q & 15));
                }
                *d++ = v; *o++ = v;
            }
        }
    }
}

void DepthIn(void)
{
    const ULONG *p = (const ULONG *)MacScreen;
    ULONG *q = (ULONG *)MacOld;
    int nl = MacRow / 4, y, i, ppl = 32 / ScrBits, any = 0, l = 32767, r = 0, t = 0, b = 0;
    if (!DepthOn) return;
    DepthOut();
    DepthStale = 0;
    for (y = 0; y < SCRH; y++, p += nl, q += nl) {
        int lo = -1, hi = 0;
        for (i = 0; i + 3 < nl; i += 4)         /* (rows are a multiple of 4 longs, or the rest is compared below) */
            if (p[i] != q[i] || p[i + 1] != q[i + 1] || p[i + 2] != q[i + 2] || p[i + 3] != q[i + 3]) { if (lo < 0) lo = i; hi = i + 4; }
        for (; i < nl; i++) if (p[i] != q[i]) { if (lo < 0) lo = i; hi = i + 1; }
        if (lo < 0) continue;
        for (i = lo; i < hi; i++) {
            ULONG v = p[i];
            ULONG *d;
            if (v == q[i]) continue;
            q[i] = v;
            d = (ULONG *)(Dst + y * SCRW + i * ppl);
            if (ScrBits == 1) {
                const ULONG *e;
                e = X1[v >> 24]; d[0] = e[0]; d[1] = e[1];
                e = X1[v >> 16 & 255]; d[2] = e[0]; d[3] = e[1];
                e = X1[v >> 8 & 255]; d[4] = e[0]; d[5] = e[1];
                e = X1[v & 255]; d[6] = e[0]; d[7] = e[1];
            } else {
                d[0] = (ULONG)X4[v >> 24] << 16 | X4[v >> 16 & 255];
                d[1] = (ULONG)X4[v >> 8 & 255] << 16 | X4[v & 255];
            }
        }
        if (!any++) t = y;
        b = y + 1;
        if (lo < l) l = lo;
        if (hi > r) r = hi;
    }
    if (any) ScreenDirtyOnly(l * ppl, t, r * ppl, b);
}
