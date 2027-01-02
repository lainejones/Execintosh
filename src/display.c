/* display.c - Execintosh: show the 640x480 chunky screen buffer. First version: an 8-bitplane AGA
 * (or RTG, whatever the mode database gives) 640-wide interlaced screen; rows that changed since the
 * last refresh are converted with WriteChunkyPixels, and the palette is loaded when the colour table
 * seed changes. Refreshed from the Time Manager poll (VBlank), every DISP_EVERY frames. */
#include <exec/exec.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/gfx.h>
#include <graphics/modeid.h>
#include <graphics/displayinfo.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/dos.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include <string.h>
#include "mac.h"

#define DISP_EVERY 5             /* VBlanks between refreshes of a big change */
#define SMALL_AREA (160 * 160)    /* a change this small (a cursor, a button) goes up at the next VBlank */

extern ULONG CTSeed;
void QDGetClut(int i, UWORD *rgb);
int InputOpen(struct Screen *scr);
int InputOpenWin(struct Window *w, int ox, int oy);
void InputClose(void);
void InputPoll(void);

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
static struct Screen *Scr;
static UBYTE *Shadow;
/* (LastSeed: below, starts unequal to CTSeed) */
static int Frame, Top;
static int DL, DT, DR = 640, DB = 480;   /* dirty box since the last refresh (all at first) */
/* and how wide it is in each 8 rows of the screen (BandR 0: nothing there). Many small sprites all over
 * the screen made one box of nearly all of it, and every refresh compared that (Time Pilot) */
static WORD BandL[1024 / 8 + 1], BandR[1024 / 8 + 1];
static int BandAll = 1;                  /* the box as it is, whatever the bands say (at first) */
void ScreenDirtyOnly(int l, int t, int r, int b);
static ULONG Pal[2 + 256 * 3];
static int UseC2P;              /* the screen is a standard 8-plane bitmap: Execintosh's own c2p */

/* VRAM: on an RTG screen whose bitmap is 8-bit chunky with 640-byte rows, the Mac screen buffer IS the
 * card's video memory (the bitmap stays locked while Execintosh runs). Nothing is compared, copied or
 * sent: what the program writes is on screen. Fast for a program that redraws big areas with long
 * writes (Marathon's 3D view: no shadow compare/copy, no WriteChunkyPixels - the Zorro III bus to the
 * ZZ9000 is the limit either way), slow for one that writes single bytes or reads the screen (video
 * memory over the bus: bytes 1.5 MB/s, longs and reads 5.7 MB/s on the A4000). The Mac cursor is then
 * drawn with save-under into the screen itself. The bitmap stays locked so it cannot be paged out of
 * video memory; every few seconds its address is checked all the same, and a move is logged. */
int WantVram;               /* 1: VRAM, 2: VRAMLOCK (the bitmap stays locked) */
ULONG WantModeID;           /* MODEID=: the screen mode to use (0: choose) */
static APTR VLock;
static UBYTE *Vram;
UBYTE *DisplayVram(void) { return Vram; }
static ULONG LastSeed;
/* the whole colour table goes to the screen again at the next refresh (qd.c, once the table is filled) */
void DisplayColoursAgain(void) { extern int ClutLo, ClutHi; ClutLo = 0; ClutHi = 255; LastSeed = ~CTSeed; }

/* WINDOW: the Mac screen in a window on the Workbench (default public) screen instead of a screen of
 * its own. On a screen deeper than 8 bits the picture goes through cybergraphics' WriteLUTPixelArray
 * with the Mac colour table; on 8 bits or less each Mac colour is drawn with the nearest pen the screen
 * can give (ObtainBestPen), so a Workbench with few colours shows a rough picture. */
int WindowMode;
struct Library *CyberGfxBase;
static struct Window *WWin;
static struct RastPort *OutRP;
static int OffX, OffY, WDeep;
static int FsX, FsY;                    /* full screen with SIZE=: where the smaller Mac screen sits on the Amiga screen */
static ULONG WLut[256];
static LONG WPen[256];
static UBYTE WPenOf[256];
#define MAXSCRW 1280
#define MAXSCRH 1024
int WantW, WantH;                /* SIZE=WxH */
static UBYTE WRow[MAXSCRW * 8];
static int WinSkip, WinAgain;    /* rows of the Mac screen not shown at the top (its menu bar); a second full draw is due */

/* the changed block out to the display: rows y0..y1-1, columns xl..xl+xw-1 of the Mac screen */
static void Out(int xl, int y0, int xw, int y1)
{
    if (!WindowMode) { WriteChunkyPixels(OutRP, FsX + xl, FsY + y0, FsX + xl + xw - 1, FsY + y1 - 1, Screen + y0 * SCRW + xl, SCRW); return; }
    if (y0 < WinSkip) y0 = WinSkip;         /* the Mac menu bar is not shown: the Amiga menus stand for it */
    if (y0 >= y1) return;
    if (WDeep) {
        WriteLUTPixelArray(Screen, xl, y0, SCRW, OutRP, WLut, OffX + xl, OffY + y0 - WinSkip, xw, y1 - y0, CTABFMT_XRGB8);
        return;
    }
    while (y0 < y1) {                       /* through the pens, 8 rows at a time */
        int n = y1 - y0 > 8 ? 8 : y1 - y0, y, x;
        for (y = 0; y < n; y++) {
            const UBYTE *src = Screen + (y0 + y) * SCRW + xl;
            UBYTE *dst = WRow + y * xw;
            for (x = 0; x < xw; x++) dst[x] = WPenOf[src[x]];
        }
        WriteChunkyPixels(OutRP, OffX + xl, OffY + y0 - WinSkip, OffX + xl + xw - 1, OffY + y0 - WinSkip + n - 1, WRow, xw);
        y0 += n;
    }
}
/* the Mac colours lo..hi changed: the lookup table or the pens follow, and everything is drawn again */
static void WinColours(int lo, int hi)
{
    static UWORD have[256][3];
    static UBYTE known[256];
    int i, changed = 0;
    for (i = lo; i <= hi; i++) {
        UWORD c[3];
        QDGetClut(i, c);
        /* the same colour as before: nothing to do. A program that sets its colour table again and again
         * (Word 5.1 while it makes a new window) had the whole window drawn again each time - a new
         * document took over 20 seconds on the A4000 */
        if (known[i] && have[i][0] == c[0] && have[i][1] == c[1] && have[i][2] == c[2]) continue;
        known[i] = 1; have[i][0] = c[0]; have[i][1] = c[1]; have[i][2] = c[2];
        changed = 1;
        if (WDeep) WLut[i] = ((ULONG)(c[0] >> 8) << 16) | ((ULONG)(c[1] >> 8) << 8) | (c[2] >> 8);
        else {
            struct ColorMap *cm = WWin->WScreen->ViewPort.ColorMap;
            if (WPen[i] >= 0) ReleasePen(cm, WPen[i]);
            WPen[i] = ObtainBestPen(cm, (ULONG)c[0] << 16 | c[0], (ULONG)c[1] << 16 | c[1], (ULONG)c[2] << 16 | c[2],
                                    OBP_Precision, PRECISION_IMAGE, TAG_DONE);
            WPenOf[i] = WPen[i] >= 0 ? WPen[i] : 1;
        }
    }
    if (!changed) return;
    for (i = 0; i < SCRW * SCRH; i++) Shadow[i] = ~Screen[i];       /* all of it differs: drawn again */
    ScreenDirtyOnly(0, 0, SCRW, SCRH);
}
/* WINDOW: the top rows of the Mac screen (its menu bar) hidden or shown again. While the Mac menus are
 * on the Amiga menu strip the Mac's own bar only repeats them, so the window starts below it and is that
 * much shorter; a program with no menu bar (a game) or no menus yet has the whole screen. The Mac side
 * is untouched: its bar is still drawn, and input.c's click for the Amiga menus still lands in it.
 * Returns the rows now hidden. */
int DisplayHideBar(int rows)
{
    int i;
    if (!WindowMode || !WWin) return 0;
    if (WinAgain && !--WinAgain) rows = WinSkip, i = 1; else i = 0;     /* (the window has its new size by now) */
    if (rows == WinSkip && !i) return WinSkip;
    if (rows != WinSkip) {
        WinSkip = rows;
        ChangeWindowBox(WWin, WWin->LeftEdge, WWin->TopEdge, WWin->Width, OffY + SCRH - WinSkip + WWin->BorderBottom);
        WinAgain = 2;
    }
    for (i = 0; i < SCRW * SCRH; i++) Shadow[i] = ~Screen[i];
    ScreenDirtyOnly(0, 0, SCRW, SCRH);
    return WinSkip;
}
static int OpenWin(void)
{
    struct Screen *ps = LockPubScreen(0);
    int i, depth, winTop = 0;
    if (!ps) return 0;
    depth = GetBitMapAttr(ps->RastPort.BitMap, BMA_DEPTH);
    {   /* the Mac screen's size: 640x480, or SIZE=WxH, or with SIZE=MAX as much of the Workbench screen
         * as a window can show under the screen's title bar - never less than 640x480. The width is a multiple of 32 and the
         * height one of 8 (the refresh works in such blocks). */
        int bar = ps->BarHeight + 1, top = ps->WBorTop + ps->Font->ta_YSize + 1;
        int w = WantW > 0 ? WantW : WantW < 0 ? ps->Width - ps->WBorLeft - ps->WBorRight : 640;
        int h = WantH > 0 ? WantH : WantH < 0 ? ps->Height - bar - top - ps->WBorBottom : 480;
        w &= ~31; h &= ~7;
        if (w > MAXSCRW) w = MAXSCRW;
        if (h > MAXSCRH) h = MAXSCRH;
        if (w < 640) w = 640;
        if (h < 480) h = 480;
        ScrW = w; ScrH = h;
        winTop = bar;
    }
    WWin = OpenWindowTags(0, WA_PubScreen, (ULONG)ps, WA_Left, 0, WA_Top, winTop, WA_InnerWidth, SCRW, WA_InnerHeight, SCRH,
                          WA_Title, (ULONG)"Execintosh", WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
                          WA_Activate, TRUE, WA_NewLookMenus, TRUE, WA_ReportMouse, TRUE, WA_SmartRefresh, TRUE,
                          WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_RAWKEY | IDCMP_CLOSEWINDOW | IDCMP_MENUPICK | IDCMP_MENUVERIFY, TAG_DONE);
    UnlockPubScreen(0, ps);
    if (!WWin) { Log("display: no room for a 640x480 window on the %dx%d Workbench screen: a screen of its own\n", ps->Width, ps->Height); ScrW = 640; ScrH = 480; return 0; }
    OutRP = WWin->RPort; OffX = WWin->BorderLeft; OffY = WWin->BorderTop;
    for (i = 0; i < 256; i++) WPen[i] = -1;
    WDeep = 0;
    if (depth > 8 && (CyberGfxBase = OpenLibrary("cybergraphics.library", 40))) WDeep = 1;
    else if (depth > 8) Log("display: a %d-bit screen but no cybergraphics.library: pens\n", depth);
    Scr = WWin->WScreen;
    DR = SCRW; DB = SCRH; BandAll = 1;
    { extern int TextClipR, TextClipB; TextClipR = SCRW; TextClipB = SCRH; }
    Log("display: Mac screen %dx%d in a window on the Workbench screen (%dx%d, %d bits), %s\n", SCRW, SCRH, Scr->Width, Scr->Height, depth,
        WDeep ? "WriteLUTPixelArray" : "nearest pens");
    return 1;
}
static ULONG Refreshes, RefSmall, RefBig, RefDirect;   /* counted for PROF */
static ULONG StCalls, StCuts, StFull, StWcp, StWcpKB, StBytes;   /* PROF: refresh calls, sweeps cut by the budget, full passes, WriteChunkyPixels calls */
static unsigned long long StWcpT, StGapMax, StLast;

/* ---- chunky to planar: 32 pixels -> 8 plane longs by five merge steps (tools/c2ptest.c checks
 * the sequence against a naive conversion) ---- */
#define MERGE(a, b, s, m) { ULONG t_ = (((a) >> (s)) ^ (b)) & (m); (b) ^= t_; (a) ^= t_ << (s); }
int C2PRow(const ULONG *src, ULONG *shadow, LONG offset, UBYTE **planes, LONG nblocks);   /* c2p.s */
static int C2P(int l, int t, int r, int b)
{
    int n = 0;
    {   /* the assembler loop (c2p.s); the C one below stays as its reference */
        struct BitMap *bm = Scr->RastPort.BitMap;
        int y;
        for (y = t; y < b; y++)
            n += C2PRow((const ULONG *)(Screen + y * SCRW + l), (ULONG *)(Shadow + y * SCRW + l),
                        (Top + y) * bm->BytesPerRow + ((FsX + l) >> 3), (UBYTE **)bm->Planes, (r - l) >> 5);
        return n;
    }
    struct BitMap *bm = Scr->RastPort.BitMap;
    ULONG bpr = bm->BytesPerRow;
    int y, x;
    for (y = t; y < b; y++) {
        const ULONG *src = (const ULONG *)(Screen + y * SCRW + l);
        ULONG *sh = (ULONG *)(Shadow + y * SCRW + l);
        ULONG off = (Top + y) * bpr + ((FsX + l) >> 3);
        ULONG *p0 = (ULONG *)(bm->Planes[0] + off), *p1 = (ULONG *)(bm->Planes[1] + off);
        ULONG *p2 = (ULONG *)(bm->Planes[2] + off), *p3 = (ULONG *)(bm->Planes[3] + off);
        ULONG *p4 = (ULONG *)(bm->Planes[4] + off), *p5 = (ULONG *)(bm->Planes[5] + off);
        ULONG *p6 = (ULONG *)(bm->Planes[6] + off), *p7 = (ULONG *)(bm->Planes[7] + off);
        for (x = l; x < r; x += 32, src += 8, sh += 8, p0++, p1++, p2++, p3++, p4++, p5++, p6++, p7++) {
            if (src[0] == sh[0] && src[1] == sh[1] && src[2] == sh[2] && src[3] == sh[3] &&
                src[4] == sh[4] && src[5] == sh[5] && src[6] == sh[6] && src[7] == sh[7]) continue;
            sh[0] = src[0]; sh[1] = src[1]; sh[2] = src[2]; sh[3] = src[3];
            sh[4] = src[4]; sh[5] = src[5]; sh[6] = src[6]; sh[7] = src[7];
            n++;
            {
            register ULONG a0 = src[7], a1 = src[6], a2 = src[5], a3 = src[4];
            register ULONG a4 = src[3], a5 = src[2], a6 = src[1], a7 = src[0];
            MERGE(a0, a4, 16, 0x0000FFFF); MERGE(a1, a5, 16, 0x0000FFFF);
            MERGE(a2, a6, 16, 0x0000FFFF); MERGE(a3, a7, 16, 0x0000FFFF);
            MERGE(a0, a2, 8, 0x00FF00FF); MERGE(a1, a3, 8, 0x00FF00FF);
            MERGE(a4, a6, 8, 0x00FF00FF); MERGE(a5, a7, 8, 0x00FF00FF);
            MERGE(a0, a1, 4, 0x0F0F0F0F); MERGE(a2, a3, 4, 0x0F0F0F0F);
            MERGE(a4, a5, 4, 0x0F0F0F0F); MERGE(a6, a7, 4, 0x0F0F0F0F);
            MERGE(a0, a4, 2, 0x33333333); MERGE(a1, a5, 2, 0x33333333);
            MERGE(a2, a6, 2, 0x33333333); MERGE(a3, a7, 2, 0x33333333);
            MERGE(a0, a2, 1, 0x55555555); MERGE(a1, a3, 1, 0x55555555);
            MERGE(a4, a6, 1, 0x55555555); MERGE(a5, a7, 1, 0x55555555);
            /* plane p is in a[((p >> 1) & 1) << 2 | (p & 1) << 1 | p >> 2] */
            *p0 = a0; *p1 = a2; *p2 = a4; *p3 = a6;
            *p4 = a1; *p5 = a3; *p6 = a5; *p7 = a7;
            }
        }
    }
    return n;
}

int DisplayOpen(void)
{
    ULONG mode;
    int aw, ah;
    IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary("graphics.library", 40);
    if (!IntuitionBase || !GfxBase) return 0;
    if (WindowMode && !OpenWin()) WindowMode = 0;
    if (WindowMode) {
        InputOpenWin(WWin, OffX, OffY);
        Shadow = AllocVec(SCRW * SCRH, MEMF_ANY);
        if (Shadow) memset(Shadow, 0, SCRW * SCRH);
        Top = 0; UseC2P = 0;
        return 1;
    }
    /* The screen mode: MODEID= when given; else a graphics card's 640x480x8 mode when cybergraphics.library
     * is there (PrismRTG, Picasso96, CyberGraphX); else what the mode database offers. BestModeID alone
     * picked an AGA mode on an A1200 with both AGA and a Radeon (reported on EAB): the game then ran
     * through our planar conversion, much slower than on the card. */
    /* SIZE=WxH without WINDOW: a smaller Mac screen in the middle of a 640x480 Amiga screen, for
     * programs made for the 512x342 of the first Macs that draw to the screen's corner whatever its
     * size (Defender of the Crown). The width is a multiple of 32, as the planar conversion needs. */
    aw = SCRW; ah = SCRH;
    if (WantW > 0 && WantH > 0 && WantW <= 640 && WantH <= 480) {
        ScrW = (WantW + 31) & ~31; ScrH = WantH;
        if (ScrW > 640) ScrW = 640;
        aw = 640; ah = 480;
        FsX = ((aw - ScrW) / 2) & ~31; FsY = (ah - ScrH) / 2;
        Log("display: Mac screen %dx%d at %d,%d of a %dx%d screen (SIZE)\n", ScrW, ScrH, FsX, FsY, aw, ah);
    }
    mode = WantModeID ? WantModeID : INVALID_ID;
    if (mode == INVALID_ID && (CyberGfxBase || (CyberGfxBase = OpenLibrary("cybergraphics.library", 40)))) {
        mode = BestCModeIDTags(CYBRBIDTG_NominalWidth, aw, CYBRBIDTG_NominalHeight, ah, CYBRBIDTG_Depth, 8, TAG_DONE);
        if (mode != INVALID_ID && !IsCyberModeID(mode)) mode = INVALID_ID;
    }
    if (mode == INVALID_ID) mode = BestModeID(BIDTAG_NominalWidth, aw, BIDTAG_NominalHeight, ah, BIDTAG_Depth, 8, TAG_DONE);
    if (mode == INVALID_ID) mode = HIRESLACE_KEY;
    {
        struct NameInfo ni;
        DisplayInfoHandle dh = FindDisplayInfo(mode);
        if (dh && GetDisplayInfoData(dh, (UBYTE *)&ni, sizeof ni, DTAG_NAME, mode) > 0)
            Log("display: screen mode $%08lX \"%s\"%s\n", mode, ni.Name, WantModeID ? " (MODEID)" : "");
        else Log("display: screen mode $%08lX%s\n", mode, WantModeID ? " (MODEID)" : "");
    }
    Scr = OpenScreenTags(0, SA_Width, aw, SA_Height, ah, SA_Depth, 8, SA_DisplayID, mode,
                         SA_Quiet, TRUE, SA_ShowTitle, FALSE, SA_Type, CUSTOMSCREEN, SA_Title, (ULONG)"Execintosh",
                         TAG_DONE);
    if (!Scr) { Log("display: cannot open a 640x480x8 screen\n"); return 0; }
    InputOpen(Scr);
    { extern void InputOrigin(int x, int y); InputOrigin(FsX, FsY); }
    OutRP = &Scr->RastPort;
    Shadow = AllocVec(SCRW * SCRH, MEMF_ANY);
    if (Shadow) memset(Shadow, 0, SCRW * SCRH);         /* what the new screen shows: colour 0 everywhere */
    if (Shadow && (FsX || FsY)) { SetRast(OutRP, 255); memset(Shadow, 255, SCRW * SCRH); }  /* a smaller Mac screen: the border round it black (255), not the Mac's white */
    Top = FsY;
    {
        struct BitMap *bm = Scr->RastPort.BitMap;
        UseC2P = GetBitMapAttr(bm, BMA_DEPTH) == 8 && (GetBitMapAttr(bm, BMA_FLAGS) & BMF_STANDARD) && !(bm->BytesPerRow & 3);
    }
    if (ScrBits != 8 && WantVram) { Log("display: VRAM does not go with DEPTH=%d: the normal way\n", ScrBits); WantVram = 0; }
    Log("display: screen mode $%08lX, %dx%d, %s\n", mode, Scr->Width, Scr->Height, UseC2P ? "own c2p (assembler)" : "WriteChunkyPixels");
    if (WantVram && !UseC2P) {
        ULONG base = 0, bpr = 0, fmt = ~0UL;
        if (!CyberGfxBase) CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
        if (CyberGfxBase)
            VLock = LockBitMapTags(Scr->RastPort.BitMap, LBMI_BASEADDRESS, (ULONG)&base, LBMI_BYTESPERROW, (ULONG)&bpr,
                                   LBMI_PIXFMT, (ULONG)&fmt, TAG_DONE);
        /* kept locked while Execintosh runs: the lock pins the bitmap in video memory (PrismRTG on a 2 MB
         * GBAPII++ pages bitmaps that are not on display and not locked out to fast RAM, and a screen
         * flipped to the back could move under the program's writes) */
        if (VLock && base && bpr == SCRW && fmt == PIXFMT_LUT8) Vram = (UBYTE *)base;
        /* The lock is given back at once unless VRAMLOCK asks to keep it. Picasso96 and CyberGraphX allow
         * no graphics or Intuition call while a bitmap is locked: kept for the whole run, the machine froze
         * (Picasso96 on UAE RTG, a Voodoo 3 and a Radeon behind a Mediator). The address of a screen on
         * display stays good without it; the check in DisplayRefresh logs it if it ever moves. */
        if (VLock && (!Vram || WantVram != 2)) { UnLockBitMap(VLock); VLock = 0; }
        Log("display: VRAM %s (base $%08lX, %lu bytes a row, pixel format %lu)\n",
            Vram ? VLock ? "on, bitmap kept locked: the Mac screen is the card's video memory" : "on: the Mac screen is the card's video memory" : "not possible here, the normal way", base, bpr, fmt);
    } else if (WantVram) Log("display: VRAM needs an RTG screen (this one is planar): the normal way\n");
    return 1;
}

/* does a row differ from the shadow? n bytes, a multiple of 32, both long-aligned (rows start on a
 * 32-pixel boundary): eight longs at a time instead of memcmp's bytes - the RTG sweep compares a lot */
#define BLKDIFF(p, q) ((p)[0] != (q)[0] || (p)[1] != (q)[1] || (p)[2] != (q)[2] || (p)[3] != (q)[3] || \
                       (p)[4] != (q)[4] || (p)[5] != (q)[5] || (p)[6] != (q)[6] || (p)[7] != (q)[7])
/* returns 1 and widens *lo..*hi (block numbers, hi exclusive) to the first and last differing block */
static int RowDiff(const UBYTE *a, const UBYTE *b, int n, int *lo, int *hi)
{
    const ULONG *p = (const ULONG *)a, *q = (const ULONG *)b;
    int nb = n >> 5, i, j;
    for (i = 0; i < nb; i++) if (BLKDIFF(p + i * 8, q + i * 8)) break;
    if (i == nb) return 0;
    for (j = nb - 1; j > i; j--) if (BLKDIFF(p + j * 8, q + j * 8)) break;
    if (i < *lo) *lo = i;
    if (j + 1 > *hi) *hi = j + 1;
    return 1;
}

/* convert a box of the chunky buffer (screen coordinates); returns how many 32-pixel blocks (or rows
 * with WriteChunkyPixels) had changed */
static int Convert(int l, int t, int r, int b)
{
    int y, y0 = -1, n = 0, w, lo = 9999, hi = 0;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (b > SCRH) b = SCRH;
    l &= ~31; r = (r + 31) & ~31;
    if (r > SCRW) r = SCRW;
    if (r <= l || b <= t) return 0;
    if (UseC2P) return C2P(l, t, r, b);                 /* compares, converts and copies to the shadow */
    w = r - l;
    {
    unsigned long long c0 = ProfOn ? ProfNow() : 0, cout = 0;
    if (G4There()) {                    /* a G4 finds the runs of changed rows, and makes the shadow the same */
        UWORD run[2 + 4 * 32];
        for (y = t; y < b; ) {
            int k, nr = G4Runs(Screen + y * SCRW + l, Shadow + y * SCRW + l, SCRW, w, b - y, run, 32);
            if (!nr) break;             /* it does not see this memory */
            for (k = 0; k < nr - 1; k++) {
                UWORD *q = run + 2 + 4 * k;
                unsigned long long m0 = ProfOn ? ProfNow() : 0;
                Out(l + q[2] * 32, y + q[0], (q[3] - q[2]) * 32, y + q[1]);
                if (ProfOn) {
                    StWcpT += ProfNow() - m0; StWcp++; StBytes += (ULONG)(q[3] - q[2]) * 32 * (q[1] - q[0]);
                    cout += ProfNow() - m0;
                    while (StBytes >= 1024) { StBytes -= 1024; StWcpKB++; }
                }
                n += q[1] - q[0];
            }
            y += run[1];
        }
        if (ProfOn) Prof[PR_ROWDIFF] += ProfNow() - c0 - cout;
        if (y >= b) return n;
        t = y; c0 = ProfOn ? ProfNow() : 0; cout = 0;
    }
    for (y = t; y <= b; y++) {
        int diff = y < b && RowDiff(Screen + y * SCRW + l, Shadow + y * SCRW + l, w, &lo, &hi);
        if (diff && y0 < 0) y0 = y;
        if (!diff && y0 >= 0) {   /* a run of changed rows: only its changed columns go to the card (a
                                   * small change on a full-width sweep was sent as whole rows) */
            int k, xl = l + lo * 32, xw = (hi - lo) * 32;
            if (ProfOn) {
                unsigned long long m0 = ProfNow(), w0;
                for (k = y0; k < y; k++) memcpy(Shadow + k * SCRW + xl, Screen + k * SCRW + xl, xw);
                w0 = ProfNow();
                Prof[PR_SHADOW] += w0 - m0;
                Out(xl, y0, xw, y);
                StWcpT += ProfNow() - w0; StWcp++; StBytes += (ULONG)xw * (y - y0);
                cout += ProfNow() - m0;
                while (StBytes >= 1024) { StBytes -= 1024; StWcpKB++; }
            } else {
                for (k = y0; k < y; k++) memcpy(Shadow + k * SCRW + xl, Screen + k * SCRW + xl, xw);
                Out(xl, y0, xw, y);
            }
            n += y - y0;
            y0 = -1; lo = 9999; hi = 0;
        }
    }
    if (ProfOn) Prof[PR_ROWDIFF] += ProfNow() - c0 - cout;
    }
    return n;
}

/* the marked changes of the box l,t,r,b: every 8 rows only as wide as something was drawn there.
 * Neighbours go up together unless that compares much more than they need (one call to the card) */
static void ConvertMarked(int l, int t, int r, int b)
{
    int i, j, e = (b + 7) >> 3;
    if (BandAll) { BandAll = 0; memset(BandR, 0, sizeof BandR); Convert(l, t, r, b); return; }
    for (i = t >> 3; i < e; i = j) {
        int gl, gr, sum;
        j = i + 1;
        if (!BandR[i]) continue;
        gl = BandL[i] & ~31; gr = (BandR[i] + 31) & ~31; sum = gr - gl;
        for (; j < e && BandR[j]; j++) {
            int nl = BandL[j] & ~31, nr = (BandR[j] + 31) & ~31, w = nr - nl;
            if (gl < nl) nl = gl;
            if (gr > nr) nr = gr;
            if ((nr - nl) * (j + 1 - i) > sum + w + 64) break;
            gl = nl; gr = nr; sum += w;
        }
        Convert(gl, i * 8 < t ? t : i * 8, gr, j * 8 > b ? b : j * 8);
    }
    memset(BandR, 0, sizeof BandR);
}

/* the sweep for direct writes: reading the whole screen and its shadow is 600 KB of memory traffic per
 * pass (25 ms on a 68060, several times that on a 68030), so of every 8 rows only two are compared; a
 * tile is compared (and converted) in full when one of them differs. Returns the changed blocks/rows. */
static int RowAny(int y)
{
    const ULONG *p = (const ULONG *)(Screen + y * SCRW), *q = (const ULONG *)(Shadow + y * SCRW);
    int i;
    for (i = 0; i < SCRW / 32; i++, p += 8, q += 8) if (BLKDIFF(p, q)) return 1;
    return 0;
}
/* how many 32-pixel blocks of a box differ from the shadow (*nb: blocks in the box); nothing converted */
static int Changed(int l, int t, int r, int b, int *nb)
{
    int y, x, n = 0;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (b > SCRH) b = SCRH;
    l &= ~31; r = (r + 31) & ~31;
    if (r > SCRW) r = SCRW;
    *nb = r > l && b > t ? ((r - l) >> 5) * (b - t) : 0;
    for (y = t; y < b; y++)
        for (x = l; x < r; x += 32) {
            const ULONG *p = (const ULONG *)(Screen + y * SCRW + x), *q = (const ULONG *)(Shadow + y * SCRW + x);
            if (BLKDIFF(p, q)) n++;
        }
    return n;
}
static int SweepBand(int t, int b)
{
    UBYTE tile[128];
    unsigned long long s0 = ProfOn ? ProfNow() : 0;
    int g4 = b - t <= 1024 && G4There() && G4Sample(Screen + t * SCRW, Shadow + t * SCRW, SCRW, SCRW & ~31, (b - t + 7) >> 3, tile);
    int y, n = 0, y0 = -1;      /* neighbouring changed tiles go up together: one call to the card, not one per tile */
    if (ProfOn && g4) Prof[PR_CMP] += ProfNow() - s0;
    for (y = t; y <= b; y += 8) {
        int diff;
        unsigned long long q0 = ProfOn ? ProfNow() : 0;
        diff = y < b && (g4 ? tile[(y - t) >> 3] : RowAny(y + 1) || RowAny(y + 5));
        if (ProfOn) Prof[PR_CMP] += ProfNow() - q0;
        if (diff && y0 < 0) y0 = y;
        if (!diff && y0 >= 0) { n += Convert(0, y0, SCRW, y > b ? b : y); y0 = -1; }
    }
    return n;
}

/* Called every VBlank. QuickDraw drawing marks a dirty box (ScreenDirty): a small one goes up at once,
 * a big one every DISP_EVERY VBlanks. Programs may also write the screen memory directly (Warcraft II
 * draws its cursor that way), so a band of rows is compared every VBlank as well; when a band finds
 * changes nobody marked, "direct" mode follows for 5 s: wider bands (the whole screen in 20 VBlanks)
 * and the area around the mouse every VBlank, so a cursor drawn by the program keeps up. */
#define BAND_SLOW 16
#define BAND_FAST 96
#define DIRECT_VBL 250
static int Band, Direct, BigWait = DISP_EVERY, JumpWait;
unsigned long long ProfNow(void);              /* E clock ticks (about 709 kHz) */
#define VBL_TICKS 14188                          /* one PAL VBlank in E clock ticks */
static WORD LastMX = -1000, LastMY = -1000;

/* ---- the Mac cursor: drawn by Execintosh into the picture that goes to the display, not left in the
 * Mac's screen memory. Each refresh paints it into the screen buffer, converts, and puts the program's
 * pixels back before returning, so the program never sees it (the Amiga pointer is blanked: it has
 * only three colours, and those came from the Mac palette's entries 17-19). ---- */
int CursorVisible(void);
void CursorRemap(void);
static UBYTE CurPix[256], CurMask[256], CurUnder[256], CurShown[256], ShownMask[256];
static int CurHX, CurHY, CurNew = 1, CurX = -1000, CurY = -1000, CurWas;
void DisplayCursorImage(const UBYTE *pix, const UBYTE *msk, int hx, int hy)
{
    memcpy(CurPix, pix, 256); memcpy(CurMask, msk, 256);
    CurHX = hx; CurHY = hy; CurNew = 1;
}
static void CurPaint(int x0, int y0, int put)
{
    int y, x;
    for (y = 0; y < 16; y++) {
        int yy = y0 + y;
        if (yy < 0 || yy >= SCRH) continue;
        for (x = 0; x < 16; x++) {
            int xx = x0 + x, i = y * 16 + x;
            if (xx < 0 || xx >= SCRW || !CurMask[i]) continue;
            if (put) { CurUnder[i] = Screen[yy * SCRW + xx]; Screen[yy * SCRW + xx] = CurPix[i]; }
            else Screen[yy * SCRW + xx] = CurUnder[i];
        }
    }
}

/* debug (with SHOTS): read the display's planes back and compare them with the shadow (what we think is
 * shown) and with the Mac screen; logs the box of each kind of difference. The cursor is left out. */
void DisplayCheck(void)
{
    struct BitMap *bm;
    int x, y, n1 = 0, n2 = 0, l1 = SCRW, t1 = SCRH, r1 = -1, b1 = -1, l2 = SCRW, t2 = SCRH, r2 = -1, b2 = -1;
    if (!Scr || !Screen || !Shadow || !UseC2P) return;
    bm = Scr->RastPort.BitMap;
    for (y = 0; y < SCRH; y++) {
        ULONG off = (Top + y) * bm->BytesPerRow + (FsX >> 3);
        for (x = 0; x < SCRW; x++) {
            int k, v = 0, i = y * SCRW + x;
            UBYTE m = 0x80 >> (x & 7);
            if (x >= CurX && x < CurX + 16 && y >= CurY && y < CurY + 16) continue;
            for (k = 0; k < 8; k++) if (bm->Planes[k][off + (x >> 3)] & m) v |= 1 << k;
            if (v != Shadow[i]) { n1++; if (x < l1) l1 = x; if (x > r1) r1 = x; if (y < t1) t1 = y; if (y > b1) b1 = y; }
            if (Shadow[i] != Screen[i]) { n2++; if (x < l2) l2 = x; if (x > r2) r2 = x; if (y < t2) t2 = y; if (y > b2) b2 = y; }
        }
    }
    if (n1) Log("displaycheck: display != shadow at %d pixels, box (%d,%d)-(%d,%d)\n", n1, l1, t1, r1, b1);
    if (n2) Log("displaycheck: shadow != Mac screen at %d pixels, box (%d,%d)-(%d,%d)\n", n2, l2, t2, r2, b2);
    if (!n1 && !n2) Log("displaycheck: all equal\n");
}

/* debug (ENV:ExecintoshBoxCheck): for 5 s after each mouse press, after every refresh, compare the
 * display with the Mac screen in the area round the mouse and in a ring outside it; log the frames where
 * they differ (the "box round the pointer") */
static int PlaneAt(struct BitMap *bm, int x, int y)
{
    ULONG off = (Top + y) * bm->BytesPerRow + ((FsX + x) >> 3);
    UBYTE m = 0x80 >> (x & 7);
    int k, v = 0;
    for (k = 0; k < 8; k++) if (bm->Planes[k][off] & m) v |= 1 << k;
    return v;
}
static void BoxCheck(void)
{
    static int on = -1, wasdown;
    static ULONG until;
    extern int InputButton(void);
    int down, x, y, in = 0, out = 0;
    WORD mx, my;
    struct BitMap *bm;
    if (on < 0) { char v[4]; on =GetVar((STRPTR)"ExecintoshBoxCheck", (STRPTR)v, sizeof v, 0) >= 0; if (on) Log("boxcheck on\n"); }
    if (!on || !UseC2P) return;
    down = InputButton();
    if (down && !wasdown) until = RL(LM_Ticks) + 300;
    wasdown = down;
    if ((LONG)(RL(LM_Ticks) - until) > 0) return;
    bm = Scr->RastPort.BitMap;
    mx = SW(LM_Mouse + 2); my = SW(LM_Mouse);
    for (y = my - 80; y < my + 96; y += 2) {
        if (y < 0 || y >= SCRH) continue;
        for (x = mx - 80; x < mx + 96; x += 2) {
            int inner;
            if (x < 0 || x >= SCRW) continue;
            if (x >= CurX && x < CurX + 16 && y >= CurY && y < CurY + 16) continue;
            inner = x >= mx - 32 && x < mx + 48 && y >= my - 32 && y < my + 48;
            if (PlaneAt(bm, x, y) != Screen[y * SCRW + x]) { if (inner) in++; else out++; }
        }
    }
    if (in || out) Log("boxcheck t=%ld mouse %d,%d: display != Mac screen at %d inside, %d outside (Direct %d)\n", RL(LM_Ticks), mx, my, in, out, Direct);
}

/* the pointer moved: only the pixels under its old and new masks go to the display (from the Mac screen,
 * which holds the pointer at its new place just now); the rest of their 32-pixel blocks is written as the
 * display already shows it (the shadow). Converting the whole blocks from the Mac screen showed a small
 * box of the new picture round the pointer while a new screen was still going up band by band. */
static void CurBlocks(int x0, int y0, const UBYTE *mask)
{
    static ULONG tmp[(16 + 64) / 4];
    struct BitMap *bm = Scr->RastPort.BitMap;
    int y, x, l = x0 < 0 ? 0 : x0 & ~31, r = (x0 + 16 + 31) & ~31, w;
    if (r > SCRW) r = SCRW;
    if (r <= l) return;
    w = r - l;
    for (y = 0; y < 16; y++) {
        int yy = y0 + y;
        UBYTE *t = (UBYTE *)tmp;
        if (yy < 0 || yy >= SCRH) continue;
        memcpy(t, Shadow + yy * SCRW + l, w);
        for (x = 0; x < 16; x++) {
            int xx = x0 + x;
            if (xx >= l && xx < r && mask[y * 16 + x]) t[xx - l] = Screen[yy * SCRW + xx];
        }
        C2PRow(tmp, (ULONG *)(Shadow + yy * SCRW + l), (Top + yy) * bm->BytesPerRow + ((FsX + l) >> 3), (UBYTE **)bm->Planes, w >> 5);
    }
}

static void DisplayRefresh2(int force);
/* VRAM: the cursor is in the screen itself, put back only where the program has not drawn since */
static void VramCursor(void)
{
    WORD mx = SW(LM_Mouse + 2), my = SW(LM_Mouse);
    int cvis, cx, cy, y, x;
    if (CTSeed != LastSeed) CursorRemap();
    cvis = CursorVisible();
    cx = mx - CurHX; cy = my - CurHY;
    if (cvis == CurWas && cx == CurX && cy == CurY && !CurNew) {
        /* not moved: where the program drew over it, that is what lies under it now, and it goes on top again */
        if (cvis)
            for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
                int xx = cx + x, yy = cy + y, i = y * 16 + x;
                UBYTE v;
                if (xx < 0 || xx >= SCRW || yy < 0 || yy >= SCRH || !ShownMask[i]) continue;
                if ((v = Screen[yy * SCRW + xx]) != CurShown[i]) { CurUnder[i] = v; Screen[yy * SCRW + xx] = CurShown[i]; }
            }
        return;
    }
    if (CurWas)
        for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
            int xx = CurX + x, yy = CurY + y, i = y * 16 + x;
            if (xx < 0 || xx >= SCRW || yy < 0 || yy >= SCRH || !ShownMask[i]) continue;
            if (Screen[yy * SCRW + xx] == CurShown[i]) Screen[yy * SCRW + xx] = CurUnder[i];
        }
    if (cvis) {
        CurPaint(cx, cy, 1);
        memcpy(ShownMask, CurMask, 256); memcpy(CurShown, CurPix, 256);
    }
    CurX = cx; CurY = cy; CurWas = cvis; CurNew = 0;
}
void DisplayRefresh(int force)
{
    int cvis, cx, cy;
    InputPoll();
    if (ProfOn) {       /* (here, not in DisplayRefresh2: with VRAM that one only runs for colour changes) */
        extern void GapReport(ULONG ms, int async); extern UWORD InTrap;
        unsigned long long t0 = ProfNow();
        StCalls++;
        if (StLast && t0 - StLast > 709379 / 4) GapReport((ULONG)((t0 - StLast) * 1000 / 709379), !InTrap);
        if (StLast && t0 - StLast > StGapMax) StGapMax = t0 - StLast;
        StLast = t0;
    }
    if (Vram && Scr) {
        static int chk;
        /* not before QuickDraw has its screen and colour table: the first colour load came too early here,
         * read an empty table, and colour 0 (white: the menu bar, every white window) stayed black */
        if (!Screen) return;
        if (++chk >= 250) {     /* still where it was? */
            ULONG base = 0;
            APTR h;
            chk = 0;
            if ((h = LockBitMapTags(Scr->RastPort.BitMap, LBMI_BASEADDRESS, (ULONG)&base, TAG_DONE))) UnLockBitMap(h);
            if (base != (ULONG)Vram) { static int said; if (!said++) Log("display: VRAM: the screen bitmap moved from $%08lX to $%08lX - the picture is lost from here\n", (ULONG)Vram, base); }
        }
        VramCursor();
        if (CTSeed != LastSeed) DisplayRefresh2(force);   /* only the colours */
        DL = SCRW; DT = SCRH; DR = 0; DB = 0;
        return;
    }
    if (!Scr || !Screen || !Shadow) return;
    if (DepthOn) DepthIn();
    {   /* the cursor goes in first: every conversion below shows it */
        WORD mx = SW(LM_Mouse + 2), my = SW(LM_Mouse);
        if (CTSeed != LastSeed) CursorRemap();      /* (the screen's colours change below) */
        cvis = CursorVisible();
        cx = mx - CurHX; cy = my - CurHY;
        if (cvis) CurPaint(cx, cy, 1);
        if (cvis != CurWas || cx != CurX || cy != CurY || CurNew) {
            if (UseC2P) {
                if (CurWas) CurBlocks(CurX, CurY, ShownMask);   /* where it was: the program's pixels again */
                if (cvis) { CurBlocks(cx, cy, CurMask); memcpy(ShownMask, CurMask, 256); }
            } else {
                if (CurWas) Convert(CurX, CurY, CurX + 16, CurY + 16);
                if (cvis) Convert(cx, cy, cx + 16, cy + 16);
            }
            CurX = cx; CurY = cy; CurWas = cvis; CurNew = 0;
        }
    }
    DisplayRefresh2(force);
    if (cvis) CurPaint(cx, cy, 0);
    BoxCheck();
}
static void DisplayRefresh2(int force)
{
    int dirty, small, l, t, r, b;
    unsigned long long t0;
    t0 = ProfOn ? ProfNow() : 0;

    if (CTSeed != LastSeed) {   /* only the colours that changed (palette animation changes a few at a time) */
        extern int ClutLo, ClutHi;
        int i, lo = ClutLo, hi = ClutHi, n;
        LastSeed = CTSeed;
        ClutLo = 256; ClutHi = -1;
        if (lo < 0 || hi > 255 || hi < lo) { lo = 0; hi = 255; }
        n = hi - lo + 1;
        Pal[0] = ((ULONG)n << 16) | lo;
        for (i = 0; i < n; i++) {
            UWORD c[3];
            QDGetClut(lo + i, c);
            Pal[1 + i * 3] = (ULONG)c[0] << 16 | c[0];
            Pal[2 + i * 3] = (ULONG)c[1] << 16 | c[1];
            Pal[3 + i * 3] = (ULONG)c[2] << 16 | c[2];
        }
        Pal[1 + n * 3] = 0;
        if (WindowMode) WinColours(lo, hi);
        else LoadRGB32(&Scr->ViewPort, Pal);
    }
    if (Vram) return;
    l = DL; t = DT; r = DR; b = DB;
    dirty = r > l && b > t;
    small = dirty && (r - l) * (b - t) <= SMALL_AREA;
    if (force || small || ++Frame >= BigWait) {
        Frame = 0;
        if (dirty) {
            Refreshes++;
            if (small) RefSmall++; else RefBig++;
            DL = SCRW; DT = SCRH; DR = 0; DB = 0;
            if (small) ConvertMarked(l, t, r, b);
            else {   /* a big change: the next one waits twice as long as this took (2 to DISP_EVERY VBlanks) */
                unsigned long long c0 = ProfNow();
                ConvertMarked(l, t, r, b);
                BigWait = 1 + (int)((ProfNow() - c0) * 2 / VBL_TICKS);   /* under half a VBlank: every VBlank */
                if (BigWait > DISP_EVERY) BigWait = DISP_EVERY;
            }
            dirty = 0;
        }
    }
    {   /* direct writes: the band (skipped while a marked change is still pending over it). Once a band
         * finds a change, the sweep goes on over the rest of the screen in the same VBlank (up to half a
         * VBlank of work), so a whole new picture, a highlighted button or a box goes up at once instead
         * of growing band by band over 20 VBlanks (Settlers II draws everything directly) */
        int scanned = 0, found = 0;
        static int Behind, Since;   /* a pass was cut off and the sweep has not been all round since */
        unsigned long long s0 = Direct ? ProfNow() : 0;
        WORD mx0 = SW(LM_Mouse + 2), my0 = SW(LM_Mouse);
        /* (not where a marked change is still waiting: that was taken for the program's own writing, and the
         * wide sweep stayed on for programs that never write the screen themselves) */
        if (Direct && !Behind && (!dirty || mx0 + 48 <= DL || mx0 - 32 >= DR || my0 + 48 <= DT || my0 - 32 >= DB)) {
            /* the area around the mouse first, where a program-drawn cursor is: a change there (a
             * clicked or highlighted button) starts the full sweep too, so the rest of the button does
             * not wait for the band to come round. Not while the sweep is behind the program: then the
             * area round the pointer was ahead of the rest of a new picture and showed as a box in the
             * old one (in every game); it waits its turn in the bands instead */
            WORD mx = SW(LM_Mouse + 2), my = SW(LM_Mouse);
            int nb, ch = Changed(mx - 32, my - 32, mx + 48, my + 48, &nb);
            if (ch * 2 > nb) {          /* most of it changed: a new picture, not a button - it goes up in
                                         * band order with the rest, from just above the mouse */
                Behind = 1; Since = 0;
                Band = my < 64 ? 0 : my >= SCRH ? 0 : ((my - 64) / 96) * 96;
            } else if (ch && Convert(mx - 32, my - 32, mx + 48, my + 48)) {   /* and the sweep starts just above the mouse */
                RefDirect++; found = 1;
                /* once per pass over the screen: a cursor that animates (the hourglass) changes here every
                 * VBlank, and jumping back each time left the rest of the screen without updates */
                if (JumpWait <= 0) { Band = my < 64 ? 0 : my >= SCRH ? 0 : ((my - 64) / 96) * 96; JumpWait = SCRH; }
            }
            if (LastMX != mx || LastMY != my) Convert(LastMX - 32, LastMY - 32, LastMX + 48, LastMY + 48);
            LastMX = mx; LastMY = my;
        }
        if (Direct) Direct--;
        do {
            int rows = Direct ? BAND_FAST : BAND_SLOW, bt = Band, bb = Band + rows;   /* multiples of 8 */
            if (bb > SCRH) bb = SCRH;
            if (!dirty || bb <= DT || bt >= DB) {
                if (SweepBand(bt, bb)) {
                    if (!Direct) { Log("display: the program writes the screen directly\n"); s0 = ProfNow(); }
                    Direct = DIRECT_VBL; RefDirect++; found = 1;
                }
            }
            Band = bb >= SCRH ? 0 : bb;
            scanned += bb - bt; JumpWait -= bb - bt;
        } while (found && scanned < SCRH && ProfNow() - s0 < VBL_TICKS / 2);
        if (found && scanned < SCRH) { Behind = 1; Since = 0; }
        else if (Behind && (Since += scanned) >= SCRH) Behind = 0;
        if (found) { if (scanned < SCRH) StCuts++; else StFull++; }
        {   /* and 8 rows compared exactly, going round in 60 VBlanks: what the sampling misses */
            static int Exact;
            if (dirty && Exact + 8 > DT && Exact < DB) ;        /* (a marked change waits there: next time) */
            else {
            if (Convert(0, Exact, SCRW, Exact + 8)) { if (!Direct) Log("display: the program writes the screen directly\n"); Direct = DIRECT_VBL; RefDirect++; }
            Exact = Exact + 8 >= SCRH ? 0 : Exact + 8;
            }
        }
    }
    if (ProfOn) Prof[PR_WCP] += ProfNow() - t0;
}

/* drawing into the screen buffer marks the area for the next refresh (screen coordinates) */
void ScreenDirtyOnly(int l, int t, int r, int b);
void ScreenDirty(int l, int t, int r, int b)
{
    if (DepthOn) {
        if (DepthStale) DepthIn();
        DepthMark(l < 0 ? 0 : l, t < 0 ? 0 : t, r > SCRW ? SCRW : r, b > SCRH ? SCRH : b);
    }
    ScreenDirtyOnly(l, t, r, b);
}
void ScreenDirtyOnly(int l, int t, int r, int b)
{
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > SCRW) r = SCRW;
    if (b > SCRH) b = SCRH;
    if (r <= l || b <= t) return;
    {
        int i, e = (b - 1) >> 3;
        for (i = t >> 3; i <= e; i++) {
            if (!BandR[i]) { BandL[i] = l; BandR[i] = r; continue; }
            if (l < BandL[i]) BandL[i] = l;
            if (r > BandR[i]) BandR[i] = r;
        }
    }
    if (l < DL) DL = l;
    if (t < DT) DT = t;
    if (r > DR) DR = r;
    if (b > DB) DB = b;
}

void DisplayClose(void)
{
    if (ProfOn && Refreshes) Log("display: %lu marked refreshes (%lu small, %lu big), %lu direct-write updates\n", Refreshes, RefSmall, RefBig, RefDirect);
    if (ProfOn) Log("display: %lu refresh calls (longest gap %lu ms); sweeps with changes: %lu complete, %lu cut by the time budget; WriteChunkyPixels %lu calls, %lu KB in %lu ms\n", StCalls, (ULONG)(StGapMax * 1000 / 709379), StFull, StCuts, StWcp, StWcpKB, (ULONG)(StWcpT * 1000 / 709379));
    if (WindowMode && WWin) {
        int i;
        if (!WDeep) for (i = 0; i < 256; i++) if (WPen[i] >= 0) ReleasePen(WWin->WScreen->ViewPort.ColorMap, WPen[i]);
        WWin = 0; Scr = 0;                      /* (InputClose closes the window) */
    }
    /* the lock goes before cybergraphics.library is closed (UnLockBitMap through a closed base crashed the A4000) */
    if (VLock) { UnLockBitMap(VLock); VLock = 0; }   /* (Vram stays set: qd.c must not free it as its own) */
    InputClose();
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    CyberGfxBase = 0;
    if (Scr) CloseScreen(Scr);
    Scr = 0;
    if (Shadow) FreeVec(Shadow);
    Shadow = 0;
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    GfxBase = 0; IntuitionBase = 0;
}
