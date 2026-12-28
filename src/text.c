/* text.c - Execintosh: QuickDraw text with Amiga fonts. Mac fonts are not available, so every font
 * family is drawn with an Amiga disk font (helvetica.font by default, courier for Monaco/Courier,
 * times for Times/New York) at the nearest size, bold/italic/underline as soft styles. A string is
 * rendered by graphics.library into a 1-bit bitmap and copied into the port's 8-bit pixels in
 * the foreground colour (the background is left alone, as in srcOr, the usual text mode). */
#include <exec/exec.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/text.h>
#include <libraries/diskfont.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/diskfont.h>
#include <dos/dos.h>
#include <proto/dos.h>
#include <string.h>
#include "mac.h"

/* work buffers of the text drawing, kept between calls; TextCleanup frees them */
static UBYTE *SP, *MP, *RB0;
static ULONG SPSize, MPSize, RBSize;

struct Library *DiskfontBase;
ULONG QDThePort(void);
void QDTextPlot(ULONG port, WORD v, WORD h, const UBYTE *mask, int w, int hgt, int rowbytes);

#define MAXF 12
static struct { WORD fam, size; struct TextFont *tf; } FCache[MAXF];
static int NF;
static struct RastPort RP;
static struct BitMap *BM;
static int BMW, BMH;

static const char *FamilyFont(WORD fam)
{
    switch (fam) {
    case 4: case 22: return "courier.font";        /* Monaco, Courier */
    case 2: case 20: return "times.font";          /* New York, Times */
    }
    return "helvetica.font";
}

static struct TextFont *GetTF(WORD fam, WORD size)
{
    int i;
    struct TextAttr ta;
    struct TextFont *tf;
    if (size <= 0) size = 12;
    for (i = 0; i < NF; i++) if (FCache[i].fam == fam && FCache[i].size == size) return FCache[i].tf;
    if (!DiskfontBase) DiskfontBase = OpenLibrary("diskfont.library", 37);
    ta.ta_Name = (STRPTR)FamilyFont(fam);
    /* small sizes are scaled by diskfont: programs that shrink text until it fits (SimCity 2000's
     * newspaper asks for 8, 6, 5 ... 1) loop forever if every size comes back as 9 */
    ta.ta_YSize = size < 3 ? 3 : size;
    ta.ta_Style = 0;
    tf = 0;
    /* a designed (unscaled) font of exactly that size first: diskfont's scaling drops pixels (courier
     * has no 9, so Monaco 9 - Railroad Tycoon's menus - came out unreadable). For Monaco/Courier
     * helvetica is next (it has 9; Monaco 9 is 6 pixels wide, topaz 8 - too wide for the game's
     * boxes), then topaz. Only then a scaled font, so small sizes still differ. */
    ta.ta_Flags = FPF_DESIGNED;
    if (DiskfontBase && (tf = OpenDiskFont(&ta)) && tf->tf_YSize != ta.ta_YSize) { CloseFont(tf); tf = 0; }
    if (!tf && (fam == 4 || fam == 22)) {
        static const char *alt[2] = { "helvetica.font", "topaz.font" };
        STRPTR name = ta.ta_Name;
        int k;
        for (k = 0; k < 2 && !tf; k++) {
            ta.ta_Name = (STRPTR)alt[k];
            if ((tf = DiskfontBase ? OpenDiskFont(&ta) : OpenFont(&ta)) && tf->tf_YSize != ta.ta_YSize) { CloseFont(tf); tf = 0; }
        }
        if (!tf) ta.ta_Name = name;
    }
    ta.ta_Flags = 0;
    if (!tf) tf = DiskfontBase ? OpenDiskFont(&ta) : 0;
    if (!tf) { ta.ta_Name = (STRPTR)"topaz.font"; ta.ta_YSize = 8; tf = OpenFont(&ta); }
    if (NF < MAXF) { FCache[NF].fam = fam; FCache[NF].size = size; FCache[NF].tf = tf; NF++; }
    Log("text: font family %d size %d -> %s %d\n", fam, size, (char *)ta.ta_Name, tf ? tf->tf_YSize : 0);
    return tf;
}

/* Mac bitmap fonts in the program's own resources (Civilization ships CivTimes, family 216, and a
 * font per civilization): when the family has a 1-bit FONT/NFNT at the asked size (plain style), text
 * is drawn with its glyphs and metrics, in Mac Roman as it comes; otherwise with an Amiga font.
 * The record is copied out of its handle. Layout (words): fontType, firstChar, lastChar, widMax,
 * kernMax, nDescent, fRectWidth, fRectHeight, owTLoc, ascent, descent, leading, rowWords, then the
 * strike (rowWords*2 bytes x fRectHeight rows), the location table and the offset/width table, each
 * with lastChar-firstChar+3 entries (the one after lastChar is the missing-character glyph). */
#define MAXMF 16
static struct { WORD fam, size; UWORD *f; } MF[MAXMF];
static int NMF;
#define FW(f, i) ((f)[i])
/* Mac fonts from the user's own Mac: resource files in FONTS:Mac (a System file's resource fork, a font
 * suitcase, raw or as AppleDouble "._NAME"). Only their FOND/NFNT/FONT resources are kept. They give
 * fonts the program does not have itself: in the System file Chicago 12 (the system font, family 0:\n * buttons, dialogs), Geneva 9 and 12, Monaco 9. */
#define MAXXR 400
static struct { ULONG type; WORD id; UBYTE *d; ULONG len; } XR[MAXXR];
static int NXR, XLoaded;
static ULONG B32(const UBYTE *p) { return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3]; }
static UWORD B16(const UBYTE *p) { return (UWORD)((p[0] << 8) | p[1]); }
static void XAddFork(const UBYTE *b, ULONG len)
{
    ULONG doff, moff, nt, i, j;
    const UBYTE *map, *tl;
    if (len < 30) return;
    doff = B32(b); moff = B32(b + 4);
    if (moff + 30 > len || doff >= len) return;
    map = b + moff; tl = map + B16(map + 24);
    if (tl + 2 > b + len || B16(tl) == 0xFFFF) return;
    nt = B16(tl) + 1;
    for (i = 0; i < nt && tl + 10 + 8 * i <= b + len; i++) {
        const UBYTE *te = tl + 2 + 8 * i;
        ULONG type = B32(te), n = B16(te + 4) + 1;
        const UBYTE *rl = tl + B16(te + 6);
        if (type != 0x464F4E44 && type != 0x4E464E54 && type != 0x464F4E54 && type != 0x73666E74) continue;    /* FOND NFNT FONT sfnt */
        for (j = 0; j < n && NXR < MAXXR && rl + 12 * j + 12 <= b + len; j++) {
            const UBYTE *re = rl + 12 * j;
            ULONG off = doff + (B32(re + 4) & 0xFFFFFF), l;
            if (off + 4 > len || (l = B32(b + off)) > len - off - 4) continue;
            if (!(XR[NXR].d = AllocVec(l + 2, MEMF_ANY))) return;
            memcpy(XR[NXR].d, b + off + 4, l);
            XR[NXR].type = type; XR[NXR].id = (WORD)B16(re); XR[NXR].len = l;
            NXR++;
        }
    }
}
static void XLoad(void)
{
    BPTR lock, fh;
    struct FileInfoBlock *fib;
    XLoaded = 1;
    if (!(lock = Lock((STRPTR)"FONTS:Mac", ACCESS_READ))) return;
    if ((fib = AllocDosObject(DOS_FIB, 0))) {
        if (Examine(lock, fib)) while (ExNext(lock, fib)) {
            BPTR old;
            UBYTE *buf;
            LONG n = fib->fib_Size;
            if (fib->fib_DirEntryType > 0 || n < 30) continue;
            old = CurrentDir(lock);
            fh = Open(fib->fib_FileName, MODE_OLDFILE);
            CurrentDir(old);
            if (!fh) continue;
            if ((buf = AllocVec(n, MEMF_ANY)) && Read(fh, buf, n) == n) {
                int k, ne = B16(buf + 24);
                if (B32(buf) == 0x00051607) {                 /* AppleDouble: entry 2 is the resource fork */
                    for (k = 0; k < ne && 26 + 12 * k + 12 <= n; k++)
                        if (B32(buf + 26 + 12 * k) == 2 && B32(buf + 30 + 12 * k) + B32(buf + 34 + 12 * k) <= (ULONG)n)
                            XAddFork(buf + B32(buf + 30 + 12 * k), B32(buf + 34 + 12 * k));
                } else XAddFork(buf, n);
            }
            if (buf) FreeVec(buf);
            Close(fh);
        }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
    Log("text: %d Mac font resources from FONTS:Mac\n", NXR);
}
static const UBYTE *XGet(ULONG type, WORD id, ULONG *len)
{
    int i;
    for (i = 0; i < NXR; i++) if (XR[i].type == type && XR[i].id == id) { *len = XR[i].len; return XR[i].d; }
    return 0;
}
/* the FOND of a family from FONTS:Mac (family 0 is Chicago, FOND 16383 in Mac OS 8), or 0 (res.c) */
const UBYTE *TextSysFOND(WORD fam, ULONG *len)
{
    const UBYTE *p;
    if (!XLoaded) XLoad();
    if ((p = XGet(0x464F4E44, fam, len))) return p;
    return fam == 0 ? XGet(0x464F4E44, 16383, len) : 0;
}
/* an 'NFNT'/'FONT' from FONTS:Mac by ID, or 0 (res.c) */
const UBYTE *TextSysFontRes(ULONG type, WORD id, ULONG *len)
{
    if (!XLoaded) XLoad();
    return XGet(type, id, len);
}
/* a bitmap font in the program's resources; *len its size */
static const UBYTE *ProgFont(WORD fam, WORD size, ULONG *len)
{
    int i, n;
    ULONG h = 0, p;
    if ((p = ResGet(0x464F4E44, fam, 0)) && (p = RL(p))) {          /* 'FOND': its font association table */
        n = (WORD)RW(p + 52) + 1;
        for (i = 0; i < n && i < 64 && !h; i++) {
            ULONG e = p + 54 + 6 * i;
            if (SW(e) == size && RW(e + 2) == 0) {
                h = ResGet(0x4E464E54, SW(e + 4), 0);                 /* 'NFNT' */
                if (!h) h = ResGet(0x464F4E54, SW(e + 4), 0);         /* 'FONT' */
            }
        }
    }
    /* FONT IDs are family * 128 + size, families up to 511 (Word 5.1: ".Word Chicago" is 511, FONT -116;
     * its FOND points at a font that is not there) */
    if (!h && fam > 0 && fam < 512 && size > 0 && size < 128) h = ResGet(0x464F4E54, (WORD)(fam * 128 + size), 0);
    if (!h || !RL(h)) return 0;
    *len = MMGetHandleSize(h);
    return (const UBYTE *)RL(h);
}
/* a font from FONTS:Mac by family; the system font (family 0) is Chicago, FOND 16383 in Mac OS 8 */
static const UBYTE *SysFont(WORD fam, WORD size, ULONG *len)
{
    WORD fonds[2];
    const UBYTE *p;
    ULONG fl;
    int k, i, n;
    if (!XLoaded) XLoad();
    fonds[0] = fam; fonds[1] = fam == 0 ? 16383 : fam;
    for (k = 0; k < 2; k++) {
        if (!(p = XGet(0x464F4E44, fonds[k], &fl)) || fl < 54) continue;
        n = (WORD)B16(p + 52) + 1;
        for (i = 0; i < n && i < 64 && 54 + 6 * i + 6 <= (int)fl; i++)
            if ((WORD)B16(p + 54 + 6 * i) == size && B16(p + 56 + 6 * i) == 0) {
                WORD id = (WORD)B16(p + 58 + 6 * i);
                const UBYTE *d = XGet(0x4E464E54, id, len);
                return d ? d : XGet(0x464F4E54, id, len);
            }
    }
    return 0;
}
/* Sizes the Mac has only as TrueType (Helvetica 16 in Colonization's popups) are drawn with the Amiga
 * font, but each character is placed by the Mac's own advance width, so lines are as long and wrap
 * where they do on the Mac. The widths come from the family's 'sfnt' in FONTS:Mac (FOND association
 * entry with size 0): hdmx for that pixel size if present, else hmtx scaled and rounded. */
#define MAXTW 8
static struct { WORD fam, size; UBYTE *w; } TW[MAXTW];
static int NTW;
static const UBYTE *SfntTable(const UBYTE *s, ULONG len, ULONG tag, ULONG *tl)
{
    int i, n = len >= 12 ? B16(s + 4) : 0;
    for (i = 0; i < n && 12 + 16 * i + 16 <= len; i++) {
        const UBYTE *e = s + 12 + 16 * i;
        if (B32(e) == tag && B32(e + 8) + B32(e + 12) <= len) { *tl = B32(e + 12); return s + B32(e + 8); }
    }
    return 0;
}
static const UBYTE *TTWidths(WORD fam, WORD size)
{
    int i, k, n;
    ULONG fl, sl = 0, l1, l2, l3, l4, l5 = 0;
    const UBYTE *p, *s = 0, *head, *hhea, *hmtx, *cmap, *hdmx, *map0 = 0;
    UBYTE *w = 0;
    WORD fonds[2];
    for (i = 0; i < NTW; i++) if (TW[i].fam == fam && TW[i].size == size) return TW[i].w;
    if (!XLoaded) XLoad();
    fonds[0] = fam; fonds[1] = fam == 0 ? 16383 : fam;
    for (k = 0; k < 2 && !s; k++) {
        if (!(p = XGet(0x464F4E44, fonds[k], &fl)) || fl < 54) continue;
        n = (WORD)B16(p + 52) + 1;
        for (i = 0; i < n && i < 64 && 54 + 6 * i + 6 <= (int)fl && !s; i++)
            if (B16(p + 54 + 6 * i) == 0 && B16(p + 56 + 6 * i) == 0)
                s = XGet(0x73666E74, (WORD)B16(p + 58 + 6 * i), &sl);
    }
    if (s && (head = SfntTable(s, sl, 0x68656164, &l1)) && l1 >= 20 && (hhea = SfntTable(s, sl, 0x68686561, &l2)) && l2 >= 36
        && (hmtx = SfntTable(s, sl, 0x686D7478, &l3)) && (cmap = SfntTable(s, sl, 0x636D6170, &l4)) && l4 >= 4) {
        UWORD upem = B16(head + 18), nhm = B16(hhea + 34);
        n = B16(cmap + 2);
        for (i = 0; i < n && 4 + 8 * i + 8 <= l4; i++) {          /* Macintosh, Roman: format 0, 256 glyph ids */
            ULONG off = B32(cmap + 8 + 8 * i);
            if (B16(cmap + 4 + 8 * i) == 1 && B16(cmap + 6 + 8 * i) == 0 && off + 262 <= l4 && B16(cmap + off) == 0)
                map0 = cmap + off + 6;
        }
        hdmx = SfntTable(s, sl, 0x68646D78, &l5);
        if (map0 && upem && nhm && 4 * (ULONG)nhm <= l3 && (w = AllocVec(256, MEMF_ANY))) {
            const UBYTE *rec = 0;
            if (hdmx && l5 >= 8) {
                ULONG rs = B32(hdmx + 4);
                for (i = 0; i < (WORD)B16(hdmx + 2) && 8 + rs * (i + 1) <= l5; i++)
                    if (hdmx[8 + rs * i] == size) rec = hdmx + 8 + rs * i + 2;
            }
            for (i = 0; i < 256; i++) {
                UBYTE g = map0[i];
                ULONG adv = B16(hmtx + 4 * (g < nhm ? g : nhm - 1));
                w[i] = rec && g + 2 < (int)B32(hdmx + 4) ? rec[g] : (UBYTE)((adv * size + upem / 2) / upem);
            }
            Log("text: family %d size %d places characters by the Mac's TrueType widths (%s)\n", fam, size, rec ? "hdmx" : "hmtx");
        }
    }
    if (NTW < MAXTW) { TW[NTW].fam = fam; TW[NTW].size = size; TW[NTW].w = w; NTW++; }
    return w;
}
/* the port's font family; applFont (1) is the application font, ApFontID */
static WORD PortFam(ULONG port)
{
    WORD fam = SW(port + 68);
    return fam == 1 ? SW(0x984) : fam;
}
static const UBYTE *PortTTW(ULONG port)
{
    return port ? TTWidths(PortFam(port), SW(port + 74) > 0 ? SW(port + 74) : 12) : 0;
}
static int TTWidth(const UBYTE *tw, const UBYTE *s, int n, UBYTE face)
{
    int i, w = 0;
    for (i = 0; i < n; i++) w += tw[s[i]];
    return w + ((face & 1) ? n : 0);
}

static UWORD *MacFont(WORD fam, WORD size)
{
    int i, n, sys = 0;
    ULONG len = 0;
    UWORD *f = 0;
    const UWORD *src;
    WORD rerr = SW(LM_ResErr);
    for (i = 0; i < NMF; i++) if (MF[i].fam == fam && MF[i].size == size) return MF[i].f;
    src = (const UWORD *)ProgFont(fam, size, &len);
    WW(LM_ResErr, rerr);                        /* looking was ours, not the program's */
    if (!src) { src = (const UWORD *)SysFont(fam, size, &len); sys = 1; }
    if (src && len > 26) {
        n = (WORD)FW(src, 2) - (WORD)FW(src, 1) + 3;
        /* 1-bit fonts only, and the tables must lie inside the resource */
        if ((FW(src, 0) & 0x000C) == 0 && n > 2 && n < 260 && FW(src, 7) > 0 && FW(src, 12) > 0
            && 26 + (ULONG)FW(src, 12) * 2 * FW(src, 7) + 2 * n <= len && 16 + 2 * (ULONG)FW(src, 8) + 2 * (n - 1) <= len     /* (the end marker may be missing: Geneva 9) */
            && (f = AllocVec(len, MEMF_ANY)))
            memcpy(f, src, len);
    }
    if (NMF < MAXMF) { MF[NMF].fam = fam; MF[NMF].size = size; MF[NMF].f = f; NMF++; }
    if (f) Log("text: font family %d size %d -> %s bitmap font (ascent %d, descent %d)\n", fam, size, sys ? "the Mac's (FONTS:Mac)" : "the program's", FW(f, 9), FW(f, 10));
    return f;
}
static const UWORD *MLoc(const UWORD *f) { return f + 13 + FW(f, 12) * FW(f, 7); }
static const UWORD *MOw(const UWORD *f) { return f + 8 + FW(f, 8); }
/* glyph index of character c (the missing glyph when the font lacks it) */
static int MIdx(const UWORD *f, UBYTE c)
{
    int first = FW(f, 1), last = FW(f, 2), miss = last - first + 1;
    if (c < first || c > last || MOw(f)[c - first] == 0xFFFF) return miss;
    return c - first;
}
/* NUL, tab and return are empty and zero wide in the Mac's own fonts; in a font without them they are
 * not the missing-character box either (Microsoft Excel 4.0 draws its Paste Function rows with the
 * string's closing NUL: a box after every name) */
static int MNoGlyph(const UWORD *f, UBYTE c) { return (c == 0 || c == 9 || c == 13) && MIdx(f, c) == FW(f, 2) - FW(f, 1) + 1; }
static int MWidth(const UWORD *f, const UBYTE *s, int n, UBYTE face)
{
    int i, w = 0;
    for (i = 0; i < n; i++) { UWORD ow = MOw(f)[MIdx(f, s[i])]; if (MNoGlyph(f, s[i])) continue; if (ow != 0xFFFF) w += ow & 0xFF; }
    return w + ((face & 1) ? n : 0);
}
/* set the strike bits of each glyph into a 1-bit plane, pen starting at x0 */
static void MRender(const UWORD *f, const UBYTE *s, int n, UBYTE face, UBYTE *plane, int rb, int x0)
{
    const UBYTE *img = (const UBYTE *)(f + 13);
    int srb = FW(f, 12) * 2, fh = FW(f, 7), kmax = (WORD)FW(f, 4), i, y, b, pass;
    int x = x0;
    for (i = 0; i < n; i++) {
        int g = MIdx(f, s[i]);
        UWORD ow = MOw(f)[g];
        int l0, l1, gx;
        if (ow == 0xFFFF || MNoGlyph(f, s[i])) continue;
        /* A space the font marks as missing advances by the missing glyph's width but leaves no ink:
         * so the Mac shows Pirates! Gold's 24-point font, whose missing glyph is a solid bar */
        if ((s[i] == ' ' || s[i] == 0xCA) && g != s[i] - FW(f, 1)) { x += (ow & 0xFF) + ((face & 1) ? 1 : 0); continue; }
        l0 = MLoc(f)[g]; l1 = MLoc(f)[g + 1];
        gx = x + kmax + (ow >> 8);
        for (pass = 0; pass <= ((face & 1) ? 1 : 0); pass++)
            for (y = 0; y < fh; y++)
                for (b = l0; b < l1; b++)
                    if (img[y * srb + (b >> 3)] & (0x80 >> (b & 7))) {
                        int px = gx + pass + b - l0;
                        if (px >= 0 && px < rb * 8) plane[y * rb + (px >> 3)] |= 0x80 >> (px & 7);
                    }
        x += (ow & 0xFF) + ((face & 1) ? 1 : 0);
    }
}
static const UWORD *PortMacFont(ULONG port, UBYTE *face)
{
    if (!port) return 0;
    *face = RB(port + 70);
    return MacFont(PortFam(port), SW(port + 74) > 0 ? SW(port + 74) : 12);
}

static struct TextFont *PortFont(ULONG port, UBYTE *face)
{
    WORD fam = port ? PortFam(port) : 0;
    *face = port ? RB(port + 70) : 0;
    if (fam == 0) *face |= 1;                       /* Chicago, the system font, is a heavy font: bold helvetica */
    return GetTF(fam, port ? SW(port + 74) : 12);
}

static void Styled(struct TextFont *tf, UBYTE face)
{
    ULONG st = 0;
    SetFont(&RP, tf);
    if (face & 1) st |= FSF_BOLD;
    if (face & 2) st |= FSF_ITALIC;
    if (face & 4) st |= FSF_UNDERLINED;
    SetSoftStyle(&RP, st, FSF_BOLD | FSF_ITALIC | FSF_UNDERLINED);
}

/* QuickDraw text is Mac Roman, the Amiga fonts are Latin-1: map what Latin-1 has, the ellipsis
 * to three dots, curly quotes and dashes to plain ones, the rest to '?' */
static const UBYTE RomanHi[128] = {
    0xC4,0xC5,0xC7,0xC9,0xD1,0xD6,0xDC,0xE1,0xE0,0xE2,0xE4,0xE3,0xE5,0xE7,0xE9,0xE8,   /* 80 */
    0xEA,0xEB,0xED,0xEC,0xEE,0xEF,0xF1,0xF3,0xF2,0xF4,0xF6,0xF5,0xFA,0xF9,0xFB,0xFC,   /* 90 */
    '+', 0xB0,0xA2,0xA3,0xA7,0xB7,0xB6,0xDF,0xAE,0xA9,'T', 0xB4,0xA8,'?', 0xC6,0xD8,   /* A0 */
    '?', 0xB1,'?', '?', 0xA5,0xB5,'?', '?', '?', '?', '?', 0xAA,0xBA,'?', 0xE6,0xF8,   /* B0 */
    0xBF,0xA1,0xAC,'?', 'f', '?', '?', 0xAB,0xBB,'.', 0xA0,0xC0,0xC3,0xD5,'?', '?',    /* C0 (C9: ellipsis) */
    '-', '-', '"', '"', '\'','\'',0xF7,'?', 0xFF,'?', '/', '?', '<', '>', '?', '?',    /* D0 */
    '+', 0xB7,',', '"', '%', 0xC2,0xCA,0xC1,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0xD3,0xD4,   /* E0 */
    '?', 0xD2,0xDA,0xDB,0xD9,'i', '^', '~', 0xAF,'?', '.', 0xB0,0xB8,'"', '.', '?'     /* F0 */
};
int Roman(const UBYTE *s, int n, UBYTE *out, int max)
{
    int i, o = 0;
    for (i = 0; i < n && o < max - 3; i++) {
        UBYTE c = s[i];
        if (c == 0xC9) { out[o++] = '.'; out[o++] = '.'; out[o++] = '.'; continue; }
        if (c >= 0x11 && c <= 0x14) { out[o++] = 'M'; continue; }   /* command, check, diamond, apple:
                                                         * room for the glyph SpecialGlyphs puts there */
        out[o++] = c < 0x80 ? c : RomanHi[c - 0x80];
    }
    return o;
}
/* the Mac's command key, check mark, diamond and apple ($11-$14), which the Latin-1 Amiga fonts lack:
 * Roman put an 'M' in their place; here, after Text() drew the line into the 1-plane bitmap (baseline
 * at base), each such cell is cleared and the glyph drawn on the baseline. ClarisWorks' Define Fields
 * dialog showed boxes for its Command-key numbers. */
static const UWORD GCmd[9] = { 0x6300, 0x9480, 0x9480, 0x7F00, 0x1400, 0x7F00, 0x9480, 0x9480, 0x6300 };
static const UWORD GCheck[9] = { 0x0040, 0x0080, 0x0080, 0x0100, 0x8100, 0xC200, 0x6200, 0x3400, 0x1800 };
static const UWORD GDiamond[9] = { 0x0800, 0x1C00, 0x3E00, 0x7F00, 0xFF80, 0x7F00, 0x3E00, 0x1C00, 0x0800 };
static const UWORD GApple[11] = { 0x0200, 0x0400, 0x3B80, 0x7FC0, 0xFF00, 0xFF00, 0xFF00, 0xFF80, 0x7FC0, 0x7FC0, 0x3B80 };
static void SpecialGlyphs(const UBYTE *s0, int n0, struct RastPort *rp, UBYTE *plane, int bpr, int rows, int base)
{
    UBYTE s[512];
    int i, o = 0;
    for (i = 0; i < n0 && o < (int)sizeof s - 3; i++) {
        UBYTE c = s0[i];
        if (c >= 0x11 && c <= 0x14) {
            const UWORD *g = c == 0x11 ? GCmd : c == 0x12 ? GCheck : c == 0x13 ? GDiamond : GApple;
            int gh = c == 0x14 ? 11 : 9, x0 = o ? TextLength(rp, (STRPTR)s, o) : 0, cw = TextLength(rp, (STRPTR)"M", 1);
            int y0 = base - gh + 1, x, y;
            for (y = 0; y < rows; y++) for (x = x0; x < x0 + cw; x++)
                if (x >= 0 && x < bpr * 8) plane[y * bpr + (x >> 3)] &= ~(0x80 >> (x & 7));
            for (y = 0; y < gh; y++) for (x = 0; x < 16; x++)
                if ((g[y] & (0x8000 >> x)) && y0 + y >= 0 && y0 + y < rows && x0 + 1 + x < bpr * 8 && x < cw)
                    plane[(y0 + y) * bpr + ((x0 + 1 + x) >> 3)] |= 0x80 >> ((x0 + 1 + x) & 7);
            s[o++] = 'M';
            continue;
        }
        o += Roman(&c, 1, s + o, sizeof s - o);
    }
}
static int HasSpecial(const UBYTE *s, int n) { int i; for (i = 0; i < n; i++) if (s[i] >= 0x11 && s[i] <= 0x14) return 1; return 0; }

int TextWidthOf(const UBYTE *s0, int n0)
{
    UBYTE s[512];
    int n;
    UBYTE face;
    ULONG port = QDThePort();
    struct TextFont *tf;
    int w;
    const UWORD *mf = PortMacFont(port, &face);
    if (mf) return n0 > 0 ? MWidth(mf, s0, n0, face) : 0;
    {
        const UBYTE *tw = PortTTW(port);
        if (tw) return n0 > 0 ? TTWidth(tw, s0, n0, RB(port + 70)) : 0;
    }
    n = Roman(s0, n0, s, sizeof s);
    tf = PortFont(port, &face);
    if (!tf || n <= 0) return 0;
    if (!RP.Font) InitRastPort(&RP);
    Styled(tf, face);
    w = TextLength(&RP, (STRPTR)s, n);
    /* algorithmic bold (FSF_BOLD): TextLength already counts its pixel per character */
    if (port) w += n > 0 ? 0 : 0;
    return w;
}

/* the widths of all 256 characters in the current port's font, as Fixed (for the Font Manager's width
 * table, qd.c): the font is looked up and set once, not once per character as 256 TextWidthOf calls
 * would - those took long enough to move SimCity 2000's random seed (another city) */
void TextWidths(ULONG *w)
{
    UBYTE face, s[4];
    ULONG port = QDThePort();
    struct TextFont *tf;
    const UWORD *mf = PortMacFont(port, &face);
    const UBYTE *tw;
    int c, n;
    if (mf) { for (c = 0; c < 256; c++) { s[0] = c; w[c] = (ULONG)MWidth(mf, s, 1, face) << 16; } return; }
    if ((tw = PortTTW(port))) { for (c = 0; c < 256; c++) { s[0] = c; w[c] = (ULONG)TTWidth(tw, s, 1, RB(port + 70)) << 16; } return; }
    tf = PortFont(port, &face);
    if (!tf) { for (c = 0; c < 256; c++) w[c] = 0; return; }
    if (!RP.Font) InitRastPort(&RP);
    Styled(tf, face);
    for (c = 0; c < 256; c++) {
        UBYTE ch = c;
        n = Roman(&ch, 1, s, sizeof s);
        w[c] = n > 0 ? (ULONG)TextLength(&RP, (STRPTR)s, n) << 16 : 0;
    }
}

void TextFontInfo(ULONG fi)
{
    UBYTE face;
    struct TextFont *tf;
    const UWORD *mf = PortMacFont(QDThePort(), &face);
    if (mf) {
        WW(fi, FW(mf, 9)); WW(fi + 2, FW(mf, 10)); WW(fi + 4, FW(mf, 3) + ((face & 1) ? 1 : 0)); WW(fi + 6, FW(mf, 11));
        return;
    }
    tf = PortFont(QDThePort(), &face);
    if (!tf) { WW(fi, 9); WW(fi + 2, 3); WW(fi + 4, 8); WW(fi + 6, 0); return; }
    if (QDThePort() && SW(QDThePort() + 68) == 0 && SW(QDThePort() + 74) == 12) {
        /* Chicago 12's own metrics (ascent 12, descent 3, leading 1): programs lay out lines and
         * TextEdit fields by them; helvetica 12's 13-pixel line left SimCity's name field short */
        WW(fi, 12); WW(fi + 2, 3); WW(fi + 4, tf->tf_XSize + 1); WW(fi + 6, 1);
        return;
    }
    WW(fi, tf->tf_Baseline + 1);
    WW(fi + 2, tf->tf_YSize - tf->tf_Baseline - 1);
    WW(fi + 4, tf->tf_XSize + ((face & 1) ? 1 : 0));
    WW(fi + 6, 0);
}

/* draw n characters at the pen (baseline) of the current port; returns the width */
/* text drawn smaller than its font: TextScaleNum/TextScaleDen (0 = off). A picture played into a small
 * rectangle (Microsoft Word 5.1's Print Preview: a page at well under half size) has its text rendered
 * at the size it was recorded with and the bitmap shrunk - a 5-point bitmap font is a few stray pixels,
 * the shrunk 12-point one is a small picture of the line. A pixel is set when about a third of the
 * pixels it stands for are. */
int TextScaleNum, TextScaleDen;
static void TPlot(ULONG port, int v, int h, const UBYTE *plane, int w, int hh, int rb)
{
    int num = TextScaleNum, den = TextScaleDen, dw, dh, drb, x, y, pv, ph;
    if (num <= 0 || den <= 0 || num >= den) { QDTextPlot(port, v, h, plane, w, hh, rb); return; }
    dw = (w * num + den - 1) / den; dh = (hh * num + den - 1) / den;
    if (dw <= 0 || dh <= 0) return;
    drb = ((dw + 15) >> 4) << 1;
    if ((ULONG)drb * dh > SPSize) {
        if (SP) FreeVec(SP);
        SPSize = (ULONG)drb * dh + 512;
        if (!(SP = AllocVec(SPSize, MEMF_ANY))) { SPSize = 0; return; }
    }
    memset(SP, 0, (ULONG)drb * dh);
    for (y = 0; y < dh; y++) {
        int y0 = y * den / num, y1 = (y + 1) * den / num;
        if (y1 > hh) y1 = hh;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < dw; x++) {
            int x0 = x * den / num, x1 = (x + 1) * den / num, c = 0, xx, yy;
            if (x1 > w) x1 = w;
            if (x1 <= x0) x1 = x0 + 1;
            for (yy = y0; yy < y1 && yy < hh; yy++)
                for (xx = x0; xx < x1 && xx < w; xx++)
                    if (plane[yy * rb + (xx >> 3)] & (0x80 >> (xx & 7))) c++;
            if (c * 3 >= (x1 - x0) * (y1 - y0)) SP[y * drb + (x >> 3)] |= 0x80 >> (x & 7);
        }
    }
    pv = SW(port + 48); ph = SW(port + 50);
    QDTextPlot(port, pv - ((pv - v) * num + den / 2) / den, ph - ((ph - h) * num) / den, SP, dw, dh, drb);
}
static int TextDraw1(const UBYTE *s0, int n0)
{
    UBYTE s[512];
    int n;
    ULONG port = QDThePort();
    UBYTE face, *plane;
    struct TextFont *tf;
    int w, h, x, y;
    const UWORD *mf = PortMacFont(port, &face);
    if (mf && n0 > 0 && port) {
        /* rendered by the CPU into a buffer of its own: the shared BitMap is cleared and drawn by the
         * blitter, which runs on behind the CPU (half-erased glyphs, a previous button label left in) */
        int adv = MWidth(mf, s0, n0, face), fh = FW(mf, 7), asc = FW(mf, 9), rb;
        w = adv + 32 + FW(mf, 3);                       /* 16 pixels of room on the left for negative kerning */
        h = fh + 2;
        rb = ((w + 15) >> 4) << 1;
        if ((ULONG)rb * h > MPSize) {
            if (MP) FreeVec(MP);
            MPSize = (ULONG)rb * h + 1024;
            if (!(MP = AllocVec(MPSize, MEMF_ANY))) { MPSize = 0; return 0; }
        }
        plane = MP;
        memset(plane, 0, (ULONG)rb * h);
        MRender(mf, s0, n0, face, plane, rb, 16);
        if ((face & 4) && asc + 1 < h)                  /* underline: one row below the baseline */
            for (x = 16; x < 16 + adv; x++) plane[(asc + 1) * rb + (x >> 3)] |= 0x80 >> (x & 7);
        if ((SW(port + 72) & 7) == 0)                  /* srcCopy fills the box: no padding in it */
            TPlot(port, SW(port + 48) - asc, SW(port + 50), plane + 2, adv, fh, rb);
        else
            TPlot(port, SW(port + 48) - asc, SW(port + 50) - 16, plane, w, h, rb);
        return adv;
    }
    n = Roman(s0, n0, s, sizeof s);
    tf = PortFont(port, &face);
    if (!tf || n <= 0 || !port) return 0;
    if (!RP.Font) InitRastPort(&RP);
    Styled(tf, face);
    {
        const UBYTE *tw = PortTTW(port);
        if (tw) {                               /* each character at its Mac position */
            int adv = TTWidth(tw, s0, n0, RB(port + 70)), i, k, extra = (RB(port + 70) & 1) ? 1 : 0;
            w = adv + tf->tf_XSize + 8;
            h = tf->tf_YSize + 2;
            if (!BM || w > BMW || h > BMH) {
                if (BM) FreeBitMap(BM);
                BMW = w > 640 ? w : 640; BMH = h > 64 ? h : 64;
                BM = AllocBitMap(BMW, BMH, 1, BMF_CLEAR, 0);
                if (!BM) return 0;
            }
            RP.BitMap = BM;
            SetRast(&RP, 0);
            SetAPen(&RP, 1);
            SetDrMd(&RP, JAM1);
            for (i = 0, x = 0; i < n0; i++) {
                UBYTE c[4];
                k = Roman(s0 + i, 1, c, sizeof c);
                Move(&RP, x, tf->tf_Baseline);
                Text(&RP, (STRPTR)c, k);
                x += tw[s0[i]] + extra;
            }
            WaitBlit();
            TPlot(port, SW(port + 48) - tf->tf_Baseline, SW(port + 50), BM->Planes[0], w, tf->tf_YSize, BM->BytesPerRow);
            return adv;
        }
    }
    w = TextLength(&RP, (STRPTR)s, n) + ((face & 3) ? 8 : 0);
    h = tf->tf_YSize + 2;
    if (!BM || w > BMW || h > BMH) {
        if (BM) FreeBitMap(BM);
        BMW = w > 640 ? w : 640; BMH = h > 64 ? h : 64;
        BM = AllocBitMap(BMW, BMH, 1, BMF_CLEAR, 0);
        if (!BM) return 0;
    }
    RP.BitMap = BM;
    SetRast(&RP, 0);
    SetAPen(&RP, 1);
    SetDrMd(&RP, JAM1);
    Move(&RP, 0, tf->tf_Baseline);
    Text(&RP, (STRPTR)s, n);
    WaitBlit();                                 /* the CPU reads the plane next */
    plane = BM->Planes[0];
    if (HasSpecial(s0, n0)) SpecialGlyphs(s0, n0, &RP, plane, BM->BytesPerRow, tf->tf_YSize, tf->tf_Baseline);
    TPlot(port, SW(port + 48) - tf->tf_Baseline, SW(port + 50), plane, w, tf->tf_YSize, BM->BytesPerRow);
    x = TextLength(&RP, (STRPTR)s, n);         /* includes the bold smear */
    (void)y;
    return x;
}

int TextDraw(const UBYTE *s0, int n0)
{
    int w = TextDraw1(s0, n0);
    if (TextScaleNum > 0 && TextScaleDen > TextScaleNum) w = (w * TextScaleNum + TextScaleDen / 2) / TextScaleDen;
    return w;
}

/* menu text (menu bar, menus, window titles, Execintosh's own dialogs): n characters of Mac Roman
 * straight into the screen buffer in colour col, top-left at (x, y), clipped to the TextClip box;
 * returns the width. Font: Chicago 12, the Mac's menu font, from FONTS:Mac when there; otherwise
 * family 0's Amiga stand-in (helvetica) at size, bold if face & 1. */
#define Screen (*ScreenP())
int TextClipL = 0, TextClipT = 0, TextClipR = 640, TextClipB = 480;
/* size: 13 = the menu font; family * 256 + size = that Mac font (a control drawn in its window's font) */
#define RAWFAM(size) ((size) >= 256 ? (size) >> 8 : 0)
#define RAWSZ(size) ((size) >= 256 ? (size) & 255 : (size))
static const UWORD *RawMac(int size) { return size == 13 ? MacFont(0, 12) : size >= 256 ? MacFont(size >> 8, size & 255) : 0; }
int TextRawWidth(const UBYTE *s0, int n0, int size, int face)
{
    UBYTE s[512];
    int n;
    struct TextFont *tf;
    const UWORD *mf = RawMac(size);
    if (mf) return n0 > 0 ? MWidth(mf, s0, n0, 0) : 0;
    n = Roman(s0, n0, s, sizeof s);
    if (!(tf = GetTF(RAWFAM(size), RAWSZ(size))) || n <= 0) return 0;
    if (!RP.Font) InitRastPort(&RP);
    Styled(tf, face);
    return TextLength(&RP, (STRPTR)s, n);       /* TextLength includes the bold smear */
}
int TextRawHeight(int size)
{
    const UWORD *mf = RawMac(size);
    struct TextFont *tf;
    if (mf) return FW(mf, 7);
    tf = GetTF(RAWFAM(size), RAWSZ(size));
    return tf ? tf->tf_YSize : RAWSZ(size);
}
static void RawPlot(const UBYTE *plane, int rb, int w, int h, int x, int y, int col)
{
    int i, j;
    { void ScreenDirty(int l, int t, int r, int b); ScreenDirty(x, y, x + w, y + h); }
    for (j = 0; j < h; j++) {
        int yy = y + j;
        const UBYTE *row = plane + j * rb;
        if (yy < TextClipT || yy >= TextClipB) continue;
        for (i = 0; i < w; i++) {
            int xx = x + i;
            if (xx < TextClipL || xx >= TextClipR) continue;
            if (row[i >> 3] & (0x80 >> (i & 7))) Screen[yy * SCRW + xx] = col;
        }
    }
}
int TextRaw(const UBYTE *s0, int n0, int x, int y, int col, int size, int face)
{
    UBYTE s[512];
    int n, w, h;
    struct TextFont *tf;
    const UWORD *mf = RawMac(size);
    if (n0 <= 0 || !Screen) return 0;
    if (mf) {
        int adv = MWidth(mf, s0, n0, 0), rb;
        w = adv + 32 + FW(mf, 3); h = FW(mf, 7);
        rb = ((w + 15) >> 4) << 1;
        if ((ULONG)rb * h > RBSize) {
            if (RB0) FreeVec(RB0);
            RBSize = (ULONG)rb * h + 1024;
            if (!(RB0 = AllocVec(RBSize, MEMF_ANY))) { RBSize = 0; return 0; }
        }
        memset(RB0, 0, (ULONG)rb * h);
        MRender(mf, s0, n0, 0, RB0, rb, 16);
        RawPlot(RB0 + 2, rb, adv + FW(mf, 3), h, x, y, col);      /* (from the pen: kerning left of it is lost) */
        return adv;
    }
    n = Roman(s0, n0, s, sizeof s);
    if (!(tf = GetTF(RAWFAM(size), RAWSZ(size))) || n <= 0) return 0;
    if (!RP.Font) InitRastPort(&RP);
    Styled(tf, face);
    w = TextLength(&RP, (STRPTR)s, n) + ((face & 1) ? n + 1 : 0);
    h = tf->tf_YSize;
    if (!BM || w > BMW || h + 2 > BMH) {
        if (BM) FreeBitMap(BM);
        BMW = w > 640 ? w : 640; BMH = h + 2 > 64 ? h + 2 : 64;
        BM = AllocBitMap(BMW, BMH, 1, BMF_CLEAR, 0);
        if (!BM) return 0;
    }
    RP.BitMap = BM;
    SetRast(&RP, 0);
    SetAPen(&RP, 1);
    SetDrMd(&RP, JAM1);
    Move(&RP, 0, tf->tf_Baseline);
    Text(&RP, (STRPTR)s, n);
    WaitBlit();                                 /* the CPU reads the plane next */
    if (HasSpecial(s0, n0)) SpecialGlyphs(s0, n0, &RP, BM->Planes[0], BM->BytesPerRow, h, tf->tf_Baseline);
    RawPlot(BM->Planes[0], BM->BytesPerRow, w, h, x, y, col);
    return TextLength(&RP, (STRPTR)s, n);
}
void TextCleanup(void)
{
    int i;
    for (i = 0; i < NF; i++) if (FCache[i].tf) CloseFont(FCache[i].tf);
    NF = 0;
    for (i = 0; i < NMF; i++) if (MF[i].f) FreeVec(MF[i].f);
    NMF = 0;
    for (i = 0; i < NTW; i++) if (TW[i].w) FreeVec(TW[i].w);
    NTW = 0;
    if (SP) FreeVec(SP);
    if (MP) FreeVec(MP);
    if (RB0) FreeVec(RB0);
    SP = MP = RB0 = 0; SPSize = MPSize = RBSize = 0;
    for (i = 0; i < NXR; i++) FreeVec(XR[i].d);
    NXR = 0; XLoaded = 0;
    if (BM) FreeBitMap(BM);
    BM = 0;
    if (DiskfontBase) CloseLibrary(DiskfontBase);
    DiskfontBase = 0;
}
