/* print.c - the Printing Manager (PrGlue, $A8FD): a Mac program prints on the Amiga's printer.
 *
 * The print record (TPrint, 120 bytes) describes a page at 72 dpi. Execintosh's own Page Setup (paper,
 * orientation) and Print (copies, pages) boxes are in window.c; a program adds items of its own to them
 * as on the Mac. PrOpenDoc gives the program a GrafPort over a 1-bit page bitmap; it draws each page
 * with QuickDraw between PrOpenPage and PrClosePage, and PrClosePage sends the page to printer.device
 * as a graphic dump (PRD_DUMPRPORT): the printer driver and port are the ones set in Printer prefs.
 * Printing is "draft" style (bJDocLoop = bDraftLoop): each page goes out as it is finished and a
 * program prints its copies itself; PrPicFile has nothing left to do. */
#include <exec/exec.h>
#include <devices/printer.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/view.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <string.h>
#include "mac.h"

extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
ULONG WinPrDialog(int job, ULONG hp);
int WinPrRun(ULONG d);
void QDInitOldPort(ULONG p);
void QDSetPort(ULONG p);
void QDFreePortParts(ULONG p, int pixmap);
void QDRgnSet(ULONG rgn, WORD t, WORD l, WORD b, WORD r);

#define PR_PAPER 82                     /* printX[0], [1]: Execintosh's paper (0 US Letter, 1 A4) and */
#define PR_LAND 84                      /* landscape flag, kept in the record's private part */
#define MARGH 18                        /* the margins of the printable area: 1/4 inch at the sides */
#define MARGV 29                        /* and about 0.4 inch at the top and bottom */
#define DPI 72                          /* the page's resolution: the screen's. (At 144 Word places its
                                         * text for the finer page but draws the letters at screen size:
                                         * the Font Manager's scaling for a printer port is not done yet.) */

static WORD PrErr;

/* the page rectangles for a paper and orientation */
void PrSetPage(ULONG hp, int paper, int land)
{
    ULONG p;
    int pw = paper ? 595 : 612, ph = paper ? 842 : 792, mh = MARGH, mv = MARGV, t;
    if (!hp || !(p = RL(hp)) || MMGetHandleSize(hp) < 120) return;
    if (land) { t = pw; pw = ph; ph = t; t = mh; mh = mv; mv = t; }
    WW(p, 3);                                                   /* iPrVersion */
    pw = pw * DPI / 72; ph = ph * DPI / 72; mh = mh * DPI / 72; mv = mv * DPI / 72;
    WW(p + 2, 0); WW(p + 4, DPI); WW(p + 6, DPI);               /* prInfo: iDev, iVRes, iHRes */
    WW(p + 8, 0); WW(p + 10, 0); WW(p + 12, ph - 2 * mv); WW(p + 14, pw - 2 * mh);   /* rPage */
    WW(p + 16, -mv); WW(p + 18, -mh); WW(p + 20, ph - mv); WW(p + 22, pw - mh);      /* rPaper */
    WW(p + 24, 0x0300); WW(p + 26, ph * 120 / DPI); WW(p + 28, pw * 120 / DPI);        /* prStl: wDev, iPageV, iPageH (1/120 inch) */
    WB(p + 30, 0); WB(p + 31, 0);
    memcpy((void *)(p + 32), (void *)(p + 2), 14);              /* prInfoPT */
    WW(p + 46, ((pw - 2 * mh + 15) >> 4) * 2);                  /* prXInfo: iRowBytes, iBandV, iBandH */
    WW(p + 48, ph - 2 * mv); WW(p + 50, pw - 2 * mh);
    WW(p + PR_PAPER, paper); WW(p + PR_LAND, land);
}
int PrPaper(ULONG hp) { return hp && RL(hp) ? (RW(RL(hp) + PR_PAPER) == 1) : 0; }
int PrLand(ULONG hp) { return hp && RL(hp) ? (RW(RL(hp) + PR_LAND) == 1) : 0; }

static void PrDefault(ULONG hp)
{
    ULONG p;
    if (!hp || !(p = RL(hp)) || MMGetHandleSize(hp) < 120) return;
    memset((void *)p, 0, 120);
    PrSetPage(hp, 0, 0);
    WW(p + 62, 1); WW(p + 64, 9999); WW(p + 66, 1);             /* prJob: first, last page, copies */
    WB(p + 68, 0);                                              /* bJDocLoop: bDraftLoop */
}
/* PrValidate: a record from elsewhere (a document saved on a Mac) gets Execintosh's page for its paper */
static int PrCheck(ULONG hp)
{
    ULONG p;
    if (!hp || !(p = RL(hp)) || MMGetHandleSize(hp) < 120) return 0;
    if (RW(p) != 3 || RW(p + 4) != DPI || RW(p + 6) != DPI || RW(p + PR_PAPER) > 1 || RW(p + PR_LAND) > 1) {
        int first = SW(p + 62), last = SW(p + 64), copies = SW(p + 66);
        PrDefault(hp);
        if (first >= 1 && last >= first) { WW(p + 62, first); WW(p + 64, last); }
        if (copies >= 1 && copies <= 99) WW(p + 66, copies);
        return 1;
    }
    WB(p + 68, 0);
    return 0;
}

/* ---- the page and the printer ---- */

static ULONG PPort, PBits, PRec;        /* the open document: its port, page bits, print record */
static int POurPort, PRB, PW, PH, PPage, PFirst, PLast, PLand;

/* one page to printer.device: the 1-bit bitmap (1 = black) as a graphic dump, the page's size on paper
 * given in thousandths of an inch. Landscape pages are turned a quarter left onto the paper first. */
static int DumpPage(void)
{
    struct MsgPort *mp;
    struct IODRPReq *io;
    struct BitMap bm;
    struct RastPort rp;
    struct ColorMap *cm;
    UBYTE *bits = (UBYTE *)PBits, *rot = 0;
    int w = PW, h = PH, rb = PRB, err;
    if (PLand) {                        /* (x, y) -> (y, w - 1 - x): the page's top goes to the left */
        int nrb = ((h + 15) >> 4) * 2, x, y;
        if (!(rot = AllocVec(nrb * w, MEMF_CLEAR))) return -108;
        for (y = 0; y < h; y++) {
            const UBYTE *s = bits + y * rb;
            for (x = 0; x < w; x++)
                if (s[x >> 3] & (0x80 >> (x & 7))) rot[(w - 1 - x) * nrb + (y >> 3)] |= 0x80 >> (y & 7);
        }
        bits = rot; rb = nrb; x = w; w = h; h = x;
    }
    if (!(cm = GetColorMap(2))) { FreeVec(rot); return -108; }
    SetRGB4CM(cm, 0, 15, 15, 15);
    SetRGB4CM(cm, 1, 0, 0, 0);
    InitBitMap(&bm, 1, w, h);
    bm.BytesPerRow = rb;
    bm.Planes[0] = bits;
    InitRastPort(&rp);
    rp.BitMap = &bm;
    err = -27;                                                  /* iIOAbort */
    if ((mp = CreateMsgPort())) {
        if ((io = (struct IODRPReq *)CreateIORequest(mp, sizeof(struct IODRPReq)))) {
            if (!OpenDevice((STRPTR)"printer.device", 0, (struct IORequest *)io, 0)) {
                io->io_Command = PRD_DUMPRPORT;
                io->io_RastPort = &rp;
                io->io_ColorMap = cm;
                io->io_Modes = 0x8004;                          /* HIRES|LACE: about square pixels */
                io->io_SrcX = 0; io->io_SrcY = 0;
                io->io_SrcWidth = w; io->io_SrcHeight = h;
                io->io_DestCols = (LONG)w * 1000 / DPI;         /* thousandths of an inch */
                io->io_DestRows = (LONG)h * 1000 / DPI;
                io->io_Special = SPECIAL_MILCOLS | SPECIAL_MILROWS;
                err = DoIO((struct IORequest *)io);
                Log("Print: page %d, %dx%d, to printer.device: error %d\n", PPage, w, h, err);
                if (err) err = -27;
                CloseDevice((struct IORequest *)io);
            } else Log("Print: printer.device does not open\n");
            DeleteIORequest((struct IORequest *)io);
        }
        DeleteMsgPort(mp);
    }
    FreeColorMap(cm);
    FreeVec(rot);
    return err;
}

/* PrOpenDoc(hPrint, pPrPort, pIOBuf): TPPrPort. A TPrPort is a GrafPort, its QDProcs, four longs and
 * two flags (178 bytes) */
static ULONG OpenDoc(ULONG hp, ULONG port)
{
    ULONG p = hp ? RL(hp) : 0;
    if (PPort) { Log("Print: PrOpenDoc while a document is open\n"); PrErr = -27; return 0; }
    PrCheck(hp);
    if (!p) { PrErr = -27; return 0; }
    PW = SW(p + 14) - SW(p + 10); PH = SW(p + 12) - SW(p + 8);
    if (PW <= 0 || PH <= 0) { PrErr = -27; return 0; }
    PRB = ((PW + 15) >> 4) * 2;
    if (!(PBits = MMNewPtr(PRB * PH, 1))) { PrErr = -108; return 0; }
    POurPort = !port;
    if (!port && !(port = MMNewPtr(178, 1))) { MMDisposePtr(PBits); PBits = 0; PrErr = -108; return 0; }
    QDInitOldPort(port);
    WL(port + 2, PBits); WW(port + 6, PRB);                     /* portBits: the page */
    WW(port + 8, SW(p + 8)); WW(port + 10, SW(p + 10)); WW(port + 12, SW(p + 12)); WW(port + 14, SW(p + 14));
    memcpy((void *)(port + 16), (void *)(p + 8), 8);            /* portRect = rPage */
    QDRgnSet(RL(port + 24), SW(p + 8), SW(p + 10), SW(p + 12), SW(p + 14));
    WB(port + 176, POurPort); WB(port + 177, 1);                /* fOurPtr, fOurBits */
    PPort = port; PRec = hp; PPage = 0;
    PFirst = SW(p + 62); PLast = SW(p + 64); PLand = RW(p + PR_LAND) == 1;
    if (PFirst < 1) PFirst = 1;
    if (PLast < PFirst) PLast = 9999;
    PrErr = 0;
    Log("Print: document open, page %dx%d%s, pages %d-%d, %d copies\n", PW, PH, PLand ? " landscape" : "", PFirst, PLast, SW(p + 66));
    return port;
}
static void CloseDoc(void)
{
    if (!PPort) return;
    if (PBits) MMDisposePtr(PBits);
    QDFreePortParts(PPort, 0);
    if (POurPort) MMDisposePtr(PPort);
    PPort = PBits = 0;
}

static ULONG T_PrGlue(Regs *r, ULONG sp)
{
    /* parameter bytes in bits 8-15: PrOpenDoc $04000C00 has 12, PrSetError $C0000200 2 (bits 16-23
     * were used: right only for PrintDefault/PrValidate & co, and PrSetError's 2 bytes left Photoshop
     * 4.0's stack two bytes off) */
    ULONG sel = RL(sp), res = sp + 4 + ((sel >> 8) & 0xFF);
    switch (sel >> 24) {
    case 0xC8: case 0xD0: case 0x80: case 0x88: case 0x94: case 0x90: case 0x9C: PrErr = 0; return res;   /* PrOpen, PrClose, PrDrvrOpen/Close, PrCtlCall, PrPurge, PrNoPurge */
    case 0xBA: WW(res, PrErr); return res;                      /* PrError */
    case 0xC0: PrErr = SW(sp + 4); return res;                  /* PrSetError */
    case 0x9A: WW(res, 3); return res;                          /* PrDrvrVers */
    case 0x20: PrDefault(RL(sp + 4)); return res;               /* PrintDefault */
    case 0x52: WB(res, PrCheck(RL(sp + 4))); return res;        /* PrValidate: changed? */
    case 0x3C: WL(res, WinPrDialog(0, RL(sp + 4))); return res; /* PrStlInit */
    case 0x44: WL(res, WinPrDialog(1, RL(sp + 4))); return res; /* PrJobInit */
    case 0x2A: case 0x32: {                                     /* PrStlDialog, PrJobDialog */
        ULONG hp = RL(sp + 4);
        PrCheck(hp);
        WB(res, WinPrRun(WinPrDialog((sel >> 24) == 0x32, hp)));
        PrCheck(hp);
        return res;
    }
    case 0x4A: {                                                /* PrDlgMain(hPrint, pDlgInit): BOOLEAN */
        ULONG hp = RL(sp + 8), init = RL(sp + 4), d;
        UWORD a[4];
        PrCheck(hp);
        a[0] = hp >> 16; a[1] = hp; a[2] = a[3] = 0;
        d = init ? Call68kStack(init, (ULONG)a, 8) : 0;
        WB(res, d ? WinPrRun(d) : 0);
        PrCheck(hp);
        return res;
    }
    case 0x58: return res;                                      /* PrJobMerge */
    case 0x04: WL(res, OpenDoc(RL(sp + 12), RL(sp + 8))); return res;   /* PrOpenDoc */
    case 0x08: CloseDoc(); return res;                          /* PrCloseDoc */
    case 0x10:                                                  /* PrOpenPage(port, pageFrame) */
        if (PPort) {
            PPage++;
            memset((void *)PBits, 0, PRB * PH);
            QDSetPort(PPort);
        }
        return res;
    case 0x18:                                                  /* PrClosePage */
        if (PPort && !PrErr && PPage >= PFirst && PPage <= PLast) { int e = DumpPage(); if (e) PrErr = e; }
        return res;
    case 0x60: return res;                                      /* PrPicFile: the pages went out already */
    case 0x70: if (RL(sp + 4)) WW(RL(sp + 4) + 2, 2); return res;   /* PrGeneral: iError = opNotImpl (Photoshop 4.0) */
    }
    { static int n; if (n++ < 8) Log("PrGlue $%08lX: not done\n", sel); }
    PrErr = -128;                                               /* iPrAbort */
    return res;
}

void PrintInstallTraps(void)
{
    SetTB(0xA8FD, T_PrGlue);
}
void PrintCleanup(void) { CloseDoc(); }
