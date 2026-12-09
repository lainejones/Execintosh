/* icon.c - Execintosh: Icon Utilities (IconDispatch $ABC9: PlotIconID, IconIDToRgn) and DeviceLoop.
 *
 * An icon family is ICN#/ics# (1-bit icon + mask) with icl8/ics8 (8-bit, standard Mac palette)
 * when there is one. The icon is centred in the rectangle at its own size (no scaling); the
 * transform (selected, disabled ...) is not applied. IconIDToRgn gives the mask's bounding box.
 * Warcraft II's own controls (CDEF 1101, 1107) plot their arrows and check boxes this way. */
#include <exec/types.h>
#include <string.h>
#include "mac.h"

ULONG QDThePort(void);
ULONG QDMainDevice(void);
void QDRgnSet(ULONG h, WORD t, WORD l, WORD b, WORD r);
void QDPlotIcon(ULONG port, WORD v, WORD h, const UBYTE *pix8, const UBYTE *icon1, int irb, const UBYTE *mask, int mrb, int w, int hgt);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);

#define OST(a,b,c,d) (((ULONG)(a) << 24) | ((ULONG)(b) << 16) | ((c) << 8) | (d))

/* find the icon for a rectangle: size 32 (icl8 / ICN#) or 16 (ics8 / ics#) */
static int IconFor(WORD id, int want, const UBYTE **pix8, const UBYTE **icon1, const UBYTE **mask)
{
    int sizes[2], i;
    sizes[0] = want >= 32 ? 32 : 16; sizes[1] = sizes[0] == 32 ? 16 : 32;
    for (i = 0; i < 2; i++) {
        int n = sizes[i];
        ULONG h1 = ResGet(n == 32 ? OST('I','C','N','#') : OST('i','c','s','#'), id, 0);
        ULONG h8 = ResGet(n == 32 ? OST('i','c','l','8') : OST('i','c','s','8'), id, 0);
        if (h1 && RL(h1)) {
            *icon1 = (const UBYTE *)RL(h1);
            *mask = *icon1 + n * n / 8;
            *pix8 = h8 && RL(h8) ? (const UBYTE *)RL(h8) : 0;
            return n;
        }
    }
    return 0;
}

static ULONG T_IconDispatch(Regs *r, ULONG sp)
{
    UWORD sel = r->d[0];
    int nb = (sel >> 8) * 2;
    WORD err = 0;
    switch (sel & 0xFF) {
    case 0x00: {                                    /* PlotIconID(rect, align, transform, resID) */
        ULONG rc = RL(sp + 6);
        const UBYTE *p8, *i1, *m;
        int t = SW(rc), l = SW(rc + 2), w = SW(rc + 6) - l, h = SW(rc + 4) - t;
        int n = IconFor(SW(sp), w < h ? w : h, &p8, &i1, &m);
        if (!n) { err = -192; break; }              /* resNotFound */
        QDPlotIcon(QDThePort(), t + (h - n) / 2, l + (w - n) / 2, p8, i1, n / 8, m, n / 8, n, n);
        break;
    }
    case 0x13: {                                    /* IconIDToRgn(rgn, rect, align, iconID) */
        ULONG rc = RL(sp + 4), rgn = RL(sp + 8);
        const UBYTE *p8, *i1, *m;
        int t = SW(rc), l = SW(rc + 2), w = SW(rc + 6) - l, h = SW(rc + 4) - t, x, y, x0 = 99, y0 = 99, x1 = -1, y1 = -1;
        int n = IconFor(SW(sp), w < h ? w : h, &p8, &i1, &m);
        if (!n) { err = -192; break; }
        for (y = 0; y < n; y++) for (x = 0; x < n; x++)
            if ((m[y * (n / 8) + (x >> 3)] >> (7 - (x & 7))) & 1) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        t += (h - n) / 2; l += (w - n) / 2;
        if (x1 < 0) QDRgnSet(rgn, 0, 0, 0, 0);
        else QDRgnSet(rgn, t + y0, l + x0, t + y1 + 1, l + x1 + 1);
        break;
    }
    /* icon suites: a small handle with 'ISUI' and the resource ID; plotted from the resources like
     * PlotIconID (ClarisWorks 2.1's tool panel: GetIconSuite + PlotIconSuite, nothing drawn before) */
    case 0x01: {                                    /* GetIconSuite(VAR suite, resID, selector) */
        ULONG h = MMNewHandle(8, 1);
        if (h) { WL(RL(h), 0x49535549); WW(RL(h) + 4, SW(sp + 4)); }
        WL(RL(sp + 6), h);
        if (!h) err = -108;
        break;
    }
    case 0x03: {                                    /* PlotIconSuite(rect, align, transform, suite) */
        ULONG rc = RL(sp + 8), s = RL(sp);
        const UBYTE *p8, *i1, *m;
        int t = SW(rc), l = SW(rc + 2), w = SW(rc + 6) - l, h = SW(rc + 4) - t, n;
        if (!s || !RL(s) || RL(RL(s)) != 0x49535549) { err = -50; break; }
        n = IconFor(SW(RL(s) + 4), w < h ? w : h, &p8, &i1, &m);
        if (!n) { err = -192; break; }
        QDPlotIcon(QDThePort(), t + (h - n) / 2, l + (w - n) / 2, p8, i1, n / 8, m, n / 8, n, n);
        break;
    }
    case 0x02:                                      /* DisposeIconSuite(suite, disposeData) */
        if (RL(sp + 2) && RL(RL(sp + 2)) == 0x49535549) MMDisposeHandle(RL(sp + 2));
        break;
    default: { static int said; if (said++ < 20) Log("IconDispatch $%04X not done (noErr)\n", sel); }
    }
    WW(sp + nb, err);
    return sp + nb;
}

/* Colour icons ('cicn'). The resource is a CIcon record: iconPMap (PixMap, 50 bytes), iconMask
 * and iconBMap (BitMap, 14 each), iconData (4), then the mask and 1-bit image data, the colour
 * table and the pixel data. GetCIcon returns a handle to the record with the mask and 1-bit data
 * after it (iconMaskData), pmTable a ColorTable handle and iconData the pixels, as the Mac does.
 * PlotCIcon draws it at the rectangle's top left (no scaling), through the mask.
 * Colonization's radio buttons and other controls are drawn with them. */
void QDPlotIconCT(ULONG port, WORD v, WORD h, const UBYTE *idx, ULONG ct, const UBYTE *mask, int mrb, int w, int hgt);
#define CI_HEAD 82
static ULONG T_GetCIcon(Regs *r, ULONG sp)
{
    ULONG res = ResGet(OST('c','i','c','n'), SW(sp), 0), p, len, h = 0, ct = 0, px = 0;
    WORD hgt, mrb, brb, prb;
    if (res && (p = RL(res)) && (len = MMGetHandleSize(res)) > CI_HEAD) {
        ULONG mlen, blen, ctoff, ctlen, plen;
        hgt = SW(p + 10) - SW(p + 6);                      /* iconPMap bounds */
        prb = RW(p + 4) & 0x3FFF;
        mrb = RW(p + 50 + 4); brb = RW(p + 64 + 4);
        mlen = (ULONG)mrb * hgt; blen = (ULONG)brb * hgt;
        ctoff = CI_HEAD + mlen + blen;
        if (hgt > 0 && ctoff + 8 <= len) {
            ctlen = 8 + 8 * ((ULONG)RW(p + ctoff + 6) + 1);
            plen = (ULONG)prb * hgt;
            if (ctoff + ctlen + plen <= len && (h = MMNewHandle(CI_HEAD + mlen + blen, 0))
                && (ct = MMNewHandle(ctlen, 0)) && (px = MMNewHandle(plen ? plen : 1, 0))) {
                p = RL(res);                                /* (allocating cannot move it, but be safe) */
                memcpy((void *)RL(h), (void *)p, CI_HEAD + mlen + blen);
                memcpy((void *)RL(ct), (void *)(p + ctoff), ctlen);
                memcpy((void *)RL(px), (void *)(p + ctoff + ctlen), plen);
                WL(RL(h) + 42, ct);                         /* iconPMap.pmTable */
                WL(RL(h) + 78, px);                         /* iconData */
                WL(RL(h), 0); WL(RL(h) + 50, 0); WL(RL(h) + 64, 0);    /* baseAddrs: set when plotted */
            } else {
                if (h) MMDisposeHandle(h);
                if (ct) MMDisposeHandle(ct);
                h = 0;
            }
        }
    }
    if (!h) Log("GetCIcon %d: no usable cicn\n", SW(sp));
    WL(sp + 2, h);
    return sp + 2;
}
static ULONG T_PlotCIcon(Regs *r, ULONG sp)
{
    ULONG ih = RL(sp), rc = RL(sp + 4), p, ct, px;
    static UBYTE idx[128 * 128];
    int w, hgt, prb, depth, mrb, x, y;
    if (!ih || !(p = RL(ih)) || !rc) return sp + 8;
    ct = RL(p + 42) ? RL(RL(p + 42)) : 0;
    px = RL(p + 78) ? RL(RL(p + 78)) : 0;
    w = SW(p + 12) - SW(p + 8); hgt = SW(p + 10) - SW(p + 6);
    prb = RW(p + 4) & 0x3FFF; depth = RW(p + 32); mrb = RW(p + 54);
    if (!ct || !px || w <= 0 || hgt <= 0 || w * hgt > (int)sizeof idx || (depth != 1 && depth != 2 && depth != 4 && depth != 8)) return sp + 8;
    for (y = 0; y < hgt; y++)
        for (x = 0; x < w; x++) {
            int bit = x * depth;
            UBYTE v = RB(px + y * prb + (bit >> 3));
            idx[y * w + x] = (v >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
        }
    QDPlotIconCT(QDThePort(), SW(rc), SW(rc + 2), idx, ct, (const UBYTE *)(p + CI_HEAD), mrb, w, hgt);
    return sp + 8;
}
static ULONG T_DisposeCIcon(Regs *r, ULONG sp)
{
    ULONG ih = RL(sp), p;
    if (ih && (p = RL(ih))) {
        if (RL(p + 42)) MMDisposeHandle(RL(p + 42));
        if (RL(p + 78)) MMDisposeHandle(RL(p + 78));
    }
    if (ih) MMDisposeHandle(ih);
    return sp + 4;
}

/* DeviceLoop(drawingRgn, drawingProc, userData, flags): one screen here, so call the program's
 * drawingProc(depth, deviceFlags, targetDevice, userData) once */
static ULONG T_DeviceLoop(Regs *r, ULONG sp)
{
    ULONG proc = RL(sp + 8), ud = RL(sp + 4), gd = QDMainDevice();
    UWORD a[6];
    if (proc) {
        a[0] = ud >> 16; a[1] = ud;                 /* Pascal order: lowest address = last parameter */
        a[2] = gd >> 16; a[3] = gd;
        a[4] = gd && RL(gd) ? RW(RL(gd) + 20) : 1;  /* gdFlags */
        a[5] = 8;                                   /* depth */
        Call68kStack(proc, (ULONG)a, 12);
    }
    return sp + 16;
}

void IconInstallTraps(void)
{
    SetTB(0xABC9, T_IconDispatch);
    SetTB(0xABCA, T_DeviceLoop);
    SetTB(0xAA1E, T_GetCIcon);
    SetTB(0xAA1F, T_PlotCIcon);
    SetTB(0xAA25, T_DisposeCIcon);
}
