/* palette.c - Execintosh: Palette Manager on the one 8-bit screen. Palette entry i is device colour i
 * (a full-screen game sets up an explicit/animated palette, which is what that gives); courteous
 * entries leave the device alone. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdlib.h>
#include "mac.h"

#define BOOLRES(a, v) WW(a, (v) ? 0x0100 : 0)
void QDSetClut(int start, int n, const UWORD *rgb);
void QDAnimClut(int start, int n, const UWORD *rgb);
void QDSetAnimated(int i, int on);
void QDGetClut(int i, UWORD *rgb);
int Color2Idx(UWORD r, UWORD g, UWORD b);
ULONG QDThePort(void);
void QDSaveColor(ULONG spec, int back), QDRestoreColor(ULONG spec, int back);

#define PM_HDR 16
#define CI 16
#define pmCourteous 0
#define pmTolerant 2
#define pmAnimated 4
#define pmExplicit 8

static ULONG LastCT, LastAnimCT;
static ULONG AppPalette;        /* default palette (SetPalette on window -1, or the last one set) */
/* each window's own palette */
#define NWP 16
static struct { ULONG win, pal; } WinPal[NWP];
static ULONG PalOf(ULONG win)
{
    int i;
    for (i = 0; i < NWP; i++) if (WinPal[i].win && WinPal[i].win == win) return WinPal[i].pal;
    return AppPalette;
}
static void SetPalOf(ULONG win, ULONG pal)
{
    int i, fr = -1;
    if (win == 0xFFFFFFFF || !win) { AppPalette = pal; return; }
    for (i = 0; i < NWP; i++) {
        if (WinPal[i].win == win) { WinPal[i].pal = pal; return; }
        if (!WinPal[i].win && fr < 0) fr = i;
    }
    if (fr >= 0) { WinPal[fr].win = win; WinPal[fr].pal = pal; }
    if (!AppPalette) AppPalette = pal;
}

static ULONG NewPal(int n, ULONG ct, int usage, int tol)
{
    ULONG h = MMNewHandle(PM_HDR + n * CI, 1), p;
    int i;
    if (!h) return 0;
    p = RL(h);
    WW(p, n);
    for (i = 0; i < n; i++) {
        ULONG e = p + PM_HDR + i * CI;
        if (ct && RL(ct) && i <= SW(RL(ct) + 6)) memcpy((void *)e, (void *)(RL(ct) + 8 + i * 8 + 2), 6);
        WW(e + 6, usage); WW(e + 8, tol);
    }
    return h;
}

/* the Palette Manager never changes device entries 0 (white) and 255 (black); only SetEntries
 * does. Warcraft II's palette has white in entry 255, and its pictures use 255 for black outlines:
 * taking it made a white halo round the title screen's figures. */
static void PMSetClut(int i, const UWORD *c)
{
    if (i <= 0 || i >= 255) return;
    QDSetClut(i, 1, (UWORD *)c);
}
/* animation: the device table keeps its ctSeed (qd.c QDAnimClut) */
static void PMAnimClut(int i, const UWORD *c)
{
    if (i <= 0 || i >= 255) return;
    QDAnimClut(i, 1, c);
}

static void Activate(ULONG ph)
{
    ULONG p;
    int i, n;
    if (!ph || !(p = RL(ph))) return;
    n = SW(p);
    for (i = 1; i < 255; i++) QDSetAnimated(i, i < n && (RW(p + PM_HDR + i * CI + 6) & pmAnimated));
    {   /* a palette of tolerant colours the screen can already show, every one within its tolerance:
         * nothing changes, as on the Mac (Photoshop 4.0's document palette, ordered differently from
         * the screen's, recoloured everything on the screen). If any is missing the palette goes in
         * entry by entry as before: Railroad Tycoon writes pixel values to the screen itself and
         * needs its colours at their own indices (its black world screen came out orange) */
        int have = 1;
        for (i = 0; have && i < n && i < 256; i++) {
            ULONG e = p + PM_HDR + i * CI;
            UWORD u = RW(e + 6), d[3], tol = RW(e + 8);
            if (u & (pmAnimated | pmExplicit)) have = 0;
            else if (u & pmTolerant) {
                QDGetClut(Color2Idx(RW(e), RW(e + 2), RW(e + 4)), d);
                if (abs((int)d[0] - RW(e)) > tol || abs((int)d[1] - RW(e + 2)) > tol || abs((int)d[2] - RW(e + 4)) > tol) have = 0;
            }
        }
        if (have) return;
    }
    for (i = 0; i < n && i < 256; i++) {
        ULONG e = p + PM_HDR + i * CI;
        UWORD u = RW(e + 6);
        if (u & (pmTolerant | pmAnimated | pmExplicit)) {
            UWORD c[3] = { RW(e), RW(e + 2), RW(e + 4) };
            PMSetClut(i, c);
        }
    }
}

static ULONG T_NewPalette(Regs *r, ULONG sp)
{
    ULONG h = NewPal(SW(sp + 8), RL(sp + 4), SW(sp + 2), SW(sp));
    WL(sp + 10, h);
    return sp + 10;
}
static ULONG T_GetNewPalette(Regs *r, ULONG sp)
{
    ULONG h = ResGet(0x706C7474, SW(sp), 0), nh = 0;      /* 'pltt' has the Palette layout */
    if (h && RL(h)) {
        ULONG n = MMGetHandleSize(h);
        nh = MMNewHandle(n, 0);
        if (nh) memcpy((void *)RL(nh), (void *)RL(h), n);
    }
    WL(sp + 2, nh);
    return sp + 2;
}
/* GetNewCWindow: a 'pltt' with the WIND's ID becomes the window's palette (Palette Manager rule).
 * Civilization II's dialog windows (WIND/pltt 1000) build their textures from GetPalette(window):
 * without it the grey marble came out in the default colours, red and green noise. */
void PalForWindowRes(ULONG win, WORD id)
{
    ULONG h = ResGet(0x706C7474, id, 0), nh, n;
    if (!win || !h || !RL(h)) return;
    n = MMGetHandleSize(h);
    if (!(nh = MMNewHandle(n, 0))) return;
    memcpy((void *)RL(nh), (void *)RL(h), n);
    SetPalOf(win, nh);
}
static ULONG T_DisposePalette(Regs *r, ULONG sp)
{
    int i;
    if (RL(sp) == AppPalette) AppPalette = 0;
    for (i = 0; i < NWP; i++) if (WinPal[i].pal == RL(sp)) WinPal[i].win = WinPal[i].pal = 0;
    return sp + 4;
}
void DbgLog(Regs *r, const char *what, long a, long b);
/* ActivatePalette(window): only the front window's palette reaches the screen (Warcraft II activates
 * a background window's during its fade: that showed the title picture in the default colours) */
static ULONG T_ActivatePalette(Regs *r, ULONG sp)
{
    ULONG w = RL(sp);
    DbgLog(r, "ActivatePalette", w, PalOf(w));
    ULONG f = RL(LM_WindowList);
    while (f && !RB(f + 110)) f = RL(f + 144);         /* the front visible window (visible, nextWindow) */
    if (!f || w == f) Activate(PalOf(w));
    return sp + 4;
}
/* SetPalette/NSetPalette(dstWindow, srcPalette, updates): only the front window's palette reaches the screen */
static ULONG T_SetPalette(Regs *r, ULONG sp)
{
    ULONG w = RL(sp + 6), pal = RL(sp + 2);
    DbgLog(r, "SetPalette", w, pal);
    SetPalOf(w, pal);
    if (w == 0xFFFFFFFF || w == RL(LM_WindowList)) Activate(pal);
    return sp + 10;
}
static ULONG T_GetPalette(Regs *r, ULONG sp) { WL(sp + 4, PalOf(RL(sp))); return sp + 4; }
static ULONG T_PmForeColor(Regs *r, ULONG sp)
{
    ULONG p = QDThePort();
    int i = SW(sp) & 255;
    UWORD c[3];
    QDGetClut(i, c);
    if (p && (RW(p + 6) & 0xC000) == 0xC000) { WW(p + 36, c[0]); WW(p + 38, c[1]); WW(p + 40, c[2]); WL(p + 80, i); }
    return sp + 2;
}
static ULONG T_PmBackColor(Regs *r, ULONG sp)
{
    ULONG p = QDThePort();
    int i = SW(sp) & 255;
    UWORD c[3];
    QDGetClut(i, c);
    if (p && (RW(p + 6) & 0xC000) == 0xC000) { WW(p + 42, c[0]); WW(p + 44, c[1]); WW(p + 46, c[2]); WL(p + 84, i); }
    return sp + 2;
}
static ULONG Entry(ULONG ph, int i)
{
    ULONG p = (ph && RL(ph)) ? RL(ph) : 0;
    if (!p || i < 0 || i >= SW(p)) return 0;
    return p + PM_HDR + i * CI;
}
static ULONG T_AnimateEntry(Regs *r, ULONG sp)
{
    int i = SW(sp + 4);
    ULONG c = RL(sp), e = Entry(PalOf(RL(sp + 6)), i);
    DbgLog(r, "AnimateEntry", i, 0);
    UWORD rgb[3] = { RW(c), RW(c + 2), RW(c + 4) };
    if (e) memcpy((void *)e, (void *)c, 6);
    PMAnimClut(i, rgb);
    return sp + 10;
}
static ULONG T_AnimatePalette(Regs *r, ULONG sp)
{
    int len = SW(sp), dst = SW(sp + 2), src = SW(sp + 4), i;
    ULONG ct = RL(sp + 6);
    DbgLog(r, "AnimatePalette", dst, len);
    LastAnimCT = ct;
    if (!ct || !RL(ct)) return sp + 14;
    for (i = 0; i < len; i++) {
        ULONG ce = RL(ct) + 8 + (src + i) * 8 + 2, e = Entry(PalOf(RL(sp + 10)), dst + i);
        UWORD rgb[3] = { RW(ce), RW(ce + 2), RW(ce + 4) };
        if (e) memcpy((void *)e, (void *)ce, 6);
        PMAnimClut(dst + i, rgb);
    }
    return sp + 14;
}
static ULONG T_GetEntryColor(Regs *r, ULONG sp)
{
    ULONG e = Entry(RL(sp + 6), SW(sp + 4));
    if (e) memcpy((void *)RL(sp), (void *)e, 6); else memset((void *)RL(sp), 0, 6);
    return sp + 10;
}
static ULONG T_SetEntryColor(Regs *r, ULONG sp)
{
    ULONG e = Entry(RL(sp + 6), SW(sp + 4));
    if (e) memcpy((void *)e, (void *)RL(sp), 6);
    return sp + 10;
}
static ULONG T_GetEntryUsage(Regs *r, ULONG sp)
{
    ULONG e = Entry(RL(sp + 10), SW(sp + 8));
    WW(RL(sp + 4), e ? RW(e + 6) : 0); WW(RL(sp), e ? RW(e + 8) : 0);
    return sp + 14;
}
static ULONG T_SetEntryUsage(Regs *r, ULONG sp)
{
    ULONG e = Entry(RL(sp + 6), SW(sp + 4));
    if (e) { if (SW(sp + 2) != -1) WW(e + 6, SW(sp + 2)); if (SW(sp) != -1) WW(e + 8, SW(sp)); }
    return sp + 10;
}
static ULONG T_CTab2Palette(Regs *r, ULONG sp)
{
    ULONG ct = RL(sp + 8), ph = RL(sp + 4), p;
    int n, i;
    DbgLog(r, "CTab2Palette", ct, ph);
    LastCT = ct;
    if (!ct || !RL(ct) || !ph) return sp + 12;
    n = SW(RL(ct) + 6) + 1;
    if (MMSetHandleSize(ph, PM_HDR + n * CI)) return sp + 12;
    p = RL(ph);
    WW(p, n);
    for (i = 0; i < n; i++) {
        ULONG e = p + PM_HDR + i * CI;
        memcpy((void *)e, (void *)(RL(ct) + 8 + i * 8 + 2), 6);
        WW(e + 6, SW(sp + 2)); WW(e + 8, SW(sp));
    }
    return sp + 12;
}
static ULONG T_Palette2CTab(Regs *r, ULONG sp)
{
    ULONG ph = RL(sp + 4), ct = RL(sp), p, c;
    int n, i;
    if (!ph || !(p = RL(ph)) || !ct) return sp + 8;
    n = SW(p);
    if (MMSetHandleSize(ct, 8 + n * 8)) return sp + 8;
    c = RL(ct);
    WL(c, 0); WW(c + 4, 0); WW(c + 6, n - 1);
    for (i = 0; i < n; i++) { WW(c + 8 + i * 8, i); memcpy((void *)(c + 10 + i * 8), (void *)(p + PM_HDR + i * CI), 6); }
    return sp + 8;
}
static ULONG T_CopyPalette(Regs *r, ULONG sp)
{
    int cnt = SW(sp), de = SW(sp + 2), se = SW(sp + 4), i;
    ULONG src = RL(sp + 10), dst = RL(sp + 6);
    for (i = 0; i < cnt; i++) {
        ULONG a = Entry(src, se + i), b = Entry(dst, de + i);
        if (a && b) memcpy((void *)b, (void *)a, CI);
    }
    return sp + 14;
}
/* PaletteDispatch: d0 = (argument bytes << 8) | selector */
static ULONG T_PaletteDispatch(Regs *r, ULONG sp)
{
    UWORD d0 = r->d[0];
    ULONG pop = d0 >> 8;
    switch (d0 & 0xFF) {
    /* SetDepth and HasDepth(gd, depth, whichFlags, flags): flags at sp, whichFlags sp+2, depth sp+4. The
     * screen stays at its depth; HasDepth says yes to it and to the smaller ones an 8-bit card also has
     * (SimLife Color asks for 4 bits) */
    case 0x13: WW(sp + pop, RW(sp + 4) == ScrBits ? 0 : 1); Log("SetDepth %d\n", SW(sp + 4)); break;
    case 0x14: {
        int dep = SW(sp + 4);
        WW(sp + pop, (dep == 1 || dep == 2 || dep == 4 || dep == 8) && dep <= ScrBits ? 0x0100 : 0);
        { static int n; if (n++ < 16) Log("HasDepth %d -> %s\n", dep, RW(sp + pop) ? "yes" : "no"); }
        break;
    }
    case 0x15: WW(sp + pop, 0x0202); break;                         /* PMgrVersion */
    case 0x16: break;                                               /* SetPaletteUpdates */
    case 0x17: WW(sp + pop, 0); break;                              /* GetPaletteUpdates */
    case 0x03: break;                                               /* ResizePalette */
    case 0x0D: case 0x0E: QDSaveColor(RL(sp), (d0 & 0xFF) == 0x0E); break;     /* SaveFore/SaveBack(VAR ColorSpec) */
    case 0x0F: case 0x10: QDRestoreColor(RL(sp), (d0 & 0xFF) == 0x10); break;  /* RestoreFore/RestoreBack */
    case 0x19: {    /* GetGray(device, backGround, VAR foreGround): BOOLEAN - the colour halfway between */
        ULONG fg = RL(sp), bg = RL(sp + 4);
        int i;
        pop = 12;       /* (its selector is $1219, but the arguments are 12 bytes: Photoshop 3.0.4 crashed
                         * on the 6 bytes too many taken off its stack) */
        for (i = 0; i < 6; i += 2) WW(fg + i, (RW(fg + i) + RW(bg + i)) / 2);
        WW(sp + pop, 0x0100);
        break;
    }
    default:
        Log("PaletteDispatch $%04X: not implemented, result 0\n", d0);
        if (pop < 64) WW(sp + pop, 0);
    }
    return sp + pop;
}

/* debug: device CLUT, last CTab2Palette table, last AnimatePalette table, the app palette (256 x RGB16 each) */

void PalDump(const char *path)
{
    static UWORD buf[4][256][3];
    BPTR fh;
    int i;
    memset(buf, 0, sizeof buf);
    for (i = 0; i < 256; i++) {
        ULONG e;
        QDGetClut(i, buf[0][i]);
        if (LastCT && RL(LastCT) && i <= SW(RL(LastCT) + 6)) memcpy(buf[1][i], (void *)(RL(LastCT) + 10 + i * 8), 6);
        if (LastAnimCT && RL(LastAnimCT) && i <= SW(RL(LastAnimCT) + 6)) memcpy(buf[2][i], (void *)(RL(LastAnimCT) + 10 + i * 8), 6);
        if ((e = Entry(AppPalette, i))) memcpy(buf[3][i], (void *)e, 6);
    }
    if ((fh = Open((STRPTR)path, MODE_NEWFILE))) { Write(fh, buf, sizeof buf); Close(fh); }
}

void PalInstallTraps(void)
{
    SetTB(0xAA91, T_NewPalette);
    SetTB(0xAA92, T_GetNewPalette);
    SetTB(0xAA93, T_DisposePalette);
    SetTB(0xAA94, T_ActivatePalette);
    SetTB(0xAA95, T_SetPalette);
    SetTB(0xAA96, T_GetPalette);
    SetTB(0xAA97, T_PmForeColor);
    SetTB(0xAA98, T_PmBackColor);
    SetTB(0xAA99, T_AnimateEntry);
    SetTB(0xAA9A, T_AnimatePalette);
    SetTB(0xAA9B, T_GetEntryColor);
    SetTB(0xAA9C, T_SetEntryColor);
    SetTB(0xAA9D, T_GetEntryUsage);
    SetTB(0xAA9E, T_SetEntryUsage);
    SetTB(0xAA9F, T_CTab2Palette);
    SetTB(0xAAA0, T_Palette2CTab);
    SetTB(0xAAA1, T_CopyPalette);
    SetTB(0xAAA2, T_PaletteDispatch);
}
