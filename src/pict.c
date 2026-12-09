/* pict.c - Execintosh: DrawPicture for version 2 PICTs. Draws the 8-bit PackBitsRect/PackBitsRgn
 * pixmaps (with their colours mapped to the device colour table) and 1-bit BitsRect/PackBits; text,
 * lines and shapes inside pictures are skipped. Anything it cannot parse ends the picture (logged). */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

void QDCopyBits(ULONG srcbm, ULONG dstbm, ULONG srcr, ULONG dstr, int mode, ULONG mask);
int QDPortColor(UWORD r, UWORD g, UWORD b);
ULONG QDThePort(void);
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);

static UWORD G16(const UBYTE *p) { return (p[0] << 8) | p[1]; }
static ULONG G32(const UBYTE *p) { return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | (p[2] << 8) | p[3]; }

/* unpack one PackBits row into out (n bytes); returns bytes consumed */
static ULONG Unpack(const UBYTE *in, ULONG inlen, UBYTE *out, ULONG n)
{
    ULONG i = 0, o = 0;
    while (i < inlen && o < n) {
        signed char c = in[i++];
        if (c >= 0) {
            ULONG k = c + 1;
            while (k-- && o < n && i < inlen) out[o++] = in[i++];
        } else if (c != -128) {
            ULONG k = 1 - c;
            UBYTE v = in[i++];
            while (k-- && o < n) out[o++] = v;
        }
    }
    return i;
}

/* map a rect from picture frame coordinates to the destination rectangle */
static void MapRect(const WORD *fr, ULONG dst, const UBYTE *src, UBYTE *out)
{
    LONG fw = fr[3] - fr[1], fh = fr[2] - fr[0];
    LONG dw = SW(dst + 6) - SW(dst + 2), dh = SW(dst + 4) - SW(dst);
    WORD t = G16(src), l = G16(src + 2), b = G16(src + 4), r = G16(src + 6);
    if (fw <= 0) fw = 1;
    if (fh <= 0) fh = 1;
    WW(out, SW(dst) + ((LONG)(t - fr[0]) * dh) / fh);
    WW(out + 2, SW(dst + 2) + ((LONG)(l - fr[1]) * dw) / fw);
    WW(out + 4, SW(dst) + ((LONG)(b - fr[0]) * dh) / fh);
    WW(out + 6, SW(dst + 2) + ((LONG)(r - fr[1]) * dw) / fw);
}

/* a PackBitsRect/BitsRect: p points just after the opcode; returns the length used or 0 */
static ULONG Bits(const UBYTE *p, ULONG avail, const WORD *frame, ULONG dst, int packed, int rgn)
{
    const UBYTE *s = p;
    UWORD rb = G16(p);
    int pixmap = rb & 0x8000, depth = 1, y, h, rowlen;
    UBYTE map[256], *buf;
    ULONG pm, n;
    WORD bt, bl, bb, br;
    UBYTE dr[8];
    rb &= 0x3FFF;
    bt = G16(p + 2); bl = G16(p + 4); bb = G16(p + 6); br = G16(p + 8);
    p += 10;
    ULONG ctp = 0, ctmp, bproc = 0;
    for (n = 0; n < 256; n++) map[n] = n;
    {   /* the port's own bitsProc (grafProcs, CQDProcs offset 32): it gets the picture's pixels as they
         * are, with the picture's colour table. Civilization II installs one that copies them raw - its
         * PICTs hold its own palette's indices; mapping them to the GWorld's table gave red/green noise */
        extern ULONG TrapStub(UWORD);
        ULONG port = QDThePort(), gp = port ? RL(port + 104) : 0;
        if (gp && RL(gp + 32) && RL(gp + 32) != TrapStub(0xA8EB)) bproc = RL(gp + 32);
    }
    if (pixmap) {
        int ctsize, i;
        depth = G16(p + 18);                /* pixelSize: after pmVersion,packType,packSize,hRes,vRes,pixelType */
        p += 36;
        ctp = (ULONG)p;
        ctsize = G16(p + 6) + 1;
        if (depth != 8 && depth != 4 && depth != 2 && depth != 1) Log("DrawPicture: %d-bit pixmap skipped\n", depth);
        for (i = 0; i < ctsize && i < 256; i++) {
            const UBYTE *e = p + 8 + i * 8;
            int idx = (G16(p + 4) & 0x8000) ? i : (G16(e) & 255);
            map[idx] = QDPortColor(G16(e + 2), G16(e + 4), G16(e + 6));
        }
        p += 8 + ctsize * 8;
    }
    {
        const UBYTE *srcr = p, *dstr = p + 8;
        int mode = G16(p + 16);
        p += 18;
        const UBYTE *rgnp = rgn ? p : 0;         /* BitsRgn/PackBitsRgn: the mask region, in the picture's coordinates */
        if (rgn) p += G16(p);
        h = bb - bt;
        rowlen = pixmap ? rb : rb;
        buf = AllocVec((ULONG)rowlen * (h > 0 ? h : 1) + 16, MEMF_ANY | MEMF_CLEAR);
        if (!buf) return 0;
        for (y = 0; y < h; y++) {
            if (!packed || rb < 8) { memcpy(buf + y * rowlen, p, rb); p += rb; }
            else {
                ULONG cnt = rb > 250 ? G16(p) : p[0];
                p += rb > 250 ? 2 : 1;
                Unpack(p, cnt, buf + y * rowlen, rb);
                p += cnt;
            }
            if ((ULONG)(p - s) > avail) { FreeVec(buf); Log("DrawPicture: pixel data overruns the picture\n"); return 0; }
        }
        if (pixmap && depth < 8) {                  /* 1/2/4-bit pixmap: expand to 8 bits */
            int w = br - bl, x;
            UBYTE *b8 = AllocVec((ULONG)(w + 3) * (h > 0 ? h : 1) + 16, MEMF_ANY | MEMF_CLEAR);
            if (!b8) { FreeVec(buf); return 0; }
            for (y = 0; y < h; y++) {
                const UBYTE *row = buf + y * rowlen;
                UBYTE *o = b8 + y * ((w + 3) & ~3);
                for (x = 0; x < w; x++) {
                    int bit = x * depth, v = (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
                    o[x] = map[v];
                }
            }
            FreeVec(buf);
            buf = b8;
            rowlen = (w + 3) & ~3;
            depth = 8;
        } else if (pixmap && depth == 8 && bproc) {
            UBYTE pm[50];                       /* a PixMap of the raw pixels, the picture's colour table */
            UWORD a[9];
            memset(pm, 0, sizeof pm);
            WL(pm, (ULONG)buf); WW(pm + 4, rowlen | 0x8000);
            WW(pm + 6, bt); WW(pm + 8, bl); WW(pm + 10, bb); WW(pm + 12, br);
            WW(pm + 32, 8); WW(pm + 34, 1); WW(pm + 36, 8);
            /* pmTable: a real handle (Civilization II keeps a copy of it with HandToHand) */
            {
                ULONG cn = 8 + (ULONG)(G16((const UBYTE *)ctp + 6) + 1) * 8;
                ctmp = MMNewHandle(cn, 0);
                if (ctmp) memcpy((void *)RL(ctmp), (void *)ctp, cn);
                WL(pm + 42, ctmp);
            }
            MapRect(frame, dst, dstr, dr);
            /* StdBits(VAR srcBits; VAR srcRect, dstRect: Rect; mode: INTEGER; maskRgn): Pascal order,
             * the last argument at the lowest address */
            a[0] = 0; a[1] = 0; a[2] = mode & ~64;
            a[3] = (ULONG)dr >> 16; a[4] = (ULONG)dr; a[5] = (ULONG)srcr >> 16; a[6] = (ULONG)srcr;
            a[7] = (ULONG)pm >> 16; a[8] = (ULONG)pm;
            { static int nl; if (!nl++) Log("DrawPicture: the port's own bitsProc $%08lX draws the pixels\n", bproc); }
            Call68kStack(bproc, (ULONG)a, 18);
            if (ctmp) MMDisposeHandle(ctmp);
            FreeVec(buf);
            return p - s;
        } else if (pixmap && depth == 8) {
            ULONG i, total = (ULONG)rowlen * h;
            for (i = 0; i < total; i++) buf[i] = map[buf[i]];
        }
        if (depth == 8 || depth == 1) {
            UBYTE bm[50];
            memset(bm, 0, sizeof bm);
            WL(bm, (ULONG)buf);
            WW(bm + 4, rowlen | (pixmap ? 0x8000 : 0));
            WW(bm + 6, bt); WW(bm + 8, bl); WW(bm + 10, bb); WW(bm + 12, br);
            WW(bm + 32, depth); WW(bm + 34, 1); WW(bm + 36, depth);
            MapRect(frame, dst, dstr, dr);
            pm = QDThePort();
            if (pm) {
                /* only the pixels inside the mask region are the picture's: Microsoft Excel 4.0's toolbar
                 * glyphs (PICT 301) have noise around them, and the buttons came out as noise */
                extern ULONG QDRgnFromData(const UBYTE *data, ULONG size, int dv, int dh);
                ULONG mk = rgnp && G16(rgnp) >= 10 ? QDRgnFromData(rgnp, G16(rgnp), SW((ULONG)dr) - (WORD)G16(dstr), SW((ULONG)dr + 2) - (WORD)G16(dstr + 2)) : 0;
                QDCopyBits((ULONG)bm, pm + 2, (ULONG)srcr, (ULONG)dr, mode & ~64, mk);
                if (mk) MMDisposeHandle(mk);
            }
        }
        FreeVec(buf);
    }
    return p - s;                                   /* (the opcode loop pads version 2 to even offsets) */
}

/* PackBits of 16-bit units (DirectBits packType 3): n words into out */
static ULONG Unpack16(const UBYTE *in, ULONG inlen, UBYTE *out, ULONG n)
{
    ULONG i = 0, o = 0;
    while (i < inlen && o < n) {
        signed char c = in[i++];
        if (c >= 0) {
            ULONG k = (c + 1) * 2;
            while (k-- && o < n * 2 && i < inlen) out[o++] = in[i++];
        } else if (c != -128) {
            ULONG k = 1 - c;
            UBYTE a = in[i], b = in[i + 1];
            i += 2;
            while (k-- && o < n * 2) { out[o++] = a; out[o++] = b; }
        }
    }
    return i;
}
/* a DirectBitsRect/DirectBitsRgn ($009A/$009B): 16- or 32-bit pixels, mapped to the screen's colours.
 * p points just after the opcode; returns the length used or 0. (Photoshop 4.0's filter dialogs: the
 * preview's +/- buttons) */
static ULONG DirectBits(const UBYTE *p, ULONG avail, const WORD *frame, ULONG dst, int rgn)
{
    const UBYTE *s = p;
    UWORD rb = G16(p + 4) & 0x3FFF;
    WORD bt = G16(p + 6), bl = G16(p + 8), bb = G16(p + 10), br = G16(p + 12);
    int packType = G16(p + 16), depth = G16(p + 32), cmp = G16(p + 34);   /* (pixelType at +30) */
    int w = br - bl, h = bb - bt, y, x, rowlen = (w + 3) & ~3;
    UBYTE *b8, *row, dr[8];
    const UBYTE *srcr, *dstr;
    int mode;
    ULONG lastc = 0xFFFFFFFF;
    int lasti = 0;
    p += 50;                                        /* baseAddr (4), the PixMap without it (46) */
    srcr = p; dstr = p + 8; mode = G16(p + 16);
    p += 18;
    if (rgn) p += G16(p);
    if (w <= 0 || h <= 0 || (depth != 16 && depth != 32)) { Log("DrawPicture: %d-bit direct pixmap skipped\n", depth); return 0; }
    b8 = AllocVec((ULONG)rowlen * h + 16, MEMF_ANY | MEMF_CLEAR);
    row = AllocVec((ULONG)(rb > (ULONG)w * 4 ? rb : (ULONG)w * 4) + 16, MEMF_ANY | MEMF_CLEAR);
    if (!b8 || !row) { if (b8) FreeVec(b8); if (row) FreeVec(row); return 0; }
    for (y = 0; y < h; y++) {
        int planar = 0;
        if (rb < 8 || packType == 1) { memcpy(row, p, rb); p += rb; }
        else if (packType == 2) { memcpy(row, p, w * 3); p += w * 3; planar = 0; }
        else {
            ULONG cnt = rb > 250 ? G16(p) : p[0];
            p += rb > 250 ? 2 : 1;
            if (depth == 16) Unpack16(p, cnt, row, w);
            else { Unpack(p, cnt, row, (ULONG)w * cmp); planar = 1; }
            p += cnt;
        }
        if ((ULONG)(p - s) > avail) { FreeVec(b8); FreeVec(row); Log("DrawPicture: direct pixel data overruns the picture\n"); return 0; }
        for (x = 0; x < w; x++) {
            UWORD r, g, b;
            ULONG c;
            if (depth == 16) {
                UWORD v = (row[x * 2] << 8) | row[x * 2 + 1];
                r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31;
                r = (r << 11) | (r << 6) | (r << 1); g = (g << 11) | (g << 6) | (g << 1); b = (b << 11) | (b << 6) | (b << 1);
            } else if (planar) {                    /* (alpha,) red, green, blue planes */
                int o = cmp == 4 ? w : 0;
                r = row[o + x] * 0x101; g = row[o + w + x] * 0x101; b = row[o + 2 * w + x] * 0x101;
            } else if (packType == 2) { r = row[x * 3] * 0x101; g = row[x * 3 + 1] * 0x101; b = row[x * 3 + 2] * 0x101; }
            else { r = row[x * 4 + 1] * 0x101; g = row[x * 4 + 2] * 0x101; b = row[x * 4 + 3] * 0x101; }
            c = ((ULONG)(r >> 8) << 16) | ((g >> 8) << 8) | (b >> 8);
            if (c != lastc) { lastc = c; lasti = QDPortColor(r, g, b); }
            b8[y * rowlen + x] = lasti;
        }
    }
    FreeVec(row);
    {
        UBYTE bm[50];
        ULONG pm;
        memset(bm, 0, sizeof bm);
        WL(bm, (ULONG)b8);
        WW(bm + 4, rowlen | 0x8000);
        WW(bm + 6, bt); WW(bm + 8, bl); WW(bm + 10, bb); WW(bm + 12, br);
        WW(bm + 32, 8); WW(bm + 34, 1); WW(bm + 36, 8);
        MapRect(frame, dst, dstr, dr);
        pm = QDThePort();
        if (pm) QDCopyBits((ULONG)bm, pm + 2, (ULONG)srcr, (ULONG)dr, mode & ~64, 0);
    }
    FreeVec(b8);
    return p - s;
}

void QDDrawPicture(ULONG pich, ULONG dst)
{
    const UBYTE *pic, *p, *end;
    WORD frame[4];
    ULONG size;
    int v1, mine = 0;
    if (!pich || !RL(pich)) return;
    pic = (const UBYTE *)RL(pich);
    size = MMGetHandleSize(pich);
    end = pic + size;
    frame[0] = G16(pic + 2); frame[1] = G16(pic + 4); frame[2] = G16(pic + 6); frame[3] = G16(pic + 8);
    p = pic + 10;
    /* version 2: $0011 $02FF, 2-byte opcodes at even offsets. Version 1: $11 $01, 1-byte opcodes, no
     * padding, the same operands (Ms. MacPerson's 1-bit sprite mask sheets) */
    v1 = p[0] == 0x11 && p[1] == 0x01;
    if (!v1 && (G16(p) != 0x0011 || G16(p + 2) != 0x02FF)) { Log("DrawPicture: unknown picture version, not drawn\n"); return; }
    p += v1 ? 2 : 4;
    {   /* the drawing commands (text, lines, rectangles) are qd.c's; the port's settings come back at the end */
        extern void QDPicPlayBegin(const WORD *frame, ULONG dst);
        QDPicPlayBegin(frame, dst);
    }
    while (p + (v1 ? 1 : 2) <= end) {
        extern int QDPicPlay(UWORD op, const UBYTE *d);
        UWORD op = v1 ? p[0] : G16(p);
        ULONG len;
        p += v1 ? 1 : 2;
        /* (only in a picture recorded here, marked 'Exec' in its header: the text and rectangle commands in
         * the games' own pictures stay skipped as before - played, Civilization lost a dialog's text and
         * Colonization got a black box) */
        if (mine && op != 0x00FF && op < 0x0040) QDPicPlay(op, p);
        switch (op) {
        case 0x0000: case 0x001C: case 0x001E: len = 0; break;
        case 0x00FF: goto done;
        case 0x0C00: len = 24; mine = G32(p + 20) == 0x45786563; break;
        case 0x0001: case 0x0070: case 0x0071: case 0x0072: case 0x0073: case 0x0074:
        case 0x0080: case 0x0081: case 0x0082: case 0x0083: case 0x0084:
            len = G16(p); break;
        case 0x0002: case 0x0009: case 0x000A: case 0x0010: case 0x0020: len = 8; break;
        case 0x0003: case 0x0005: case 0x0008: case 0x000D: case 0x0015: case 0x0016: case 0x0023: case 0x00A0: len = 2; break;
        case 0x0004: len = 1; break;
        case 0x0006: case 0x0007: case 0x000B: case 0x000C: case 0x000E: case 0x000F: case 0x0021: len = 4; break;
        case 0x001A: case 0x001B: case 0x001D: case 0x001F: case 0x0022: len = 6; break;
        case 0x0028: len = 5 + p[4]; break;
        case 0x0029: case 0x002A: len = 2 + p[1]; break;
        case 0x002B: len = 3 + p[2]; break;
        case 0x002C: case 0x002E: len = 2 + G16(p); break;
        case 0x00A1: len = 4 + G16(p + 2); break;
        case 0x8200: case 0x8201: len = 4 + G32(p); break;
        case 0x0090: case 0x0091: case 0x0098: case 0x0099:
            { extern int TraceOn; if (TraceOn) Log("DrawPicture %d bytes frame (%d,%d)-(%d,%d): op %04X rb %04X (%d,%d)-(%d,%d) mode %d\n",
                (int)size, frame[1], frame[0], frame[3], frame[2], op, G16(p), G16(p + 4), G16(p + 2), G16(p + 8), G16(p + 6),
                (G16(p) & 0x8000) ? -1 : G16(p + 10 + 16)); }
            len = Bits(p, end - p, frame, dst, op & 8, op & 1);
            if (!len) goto done;
            break;
        case 0x009A: case 0x009B:
            len = DirectBits(p, end - p, frame, dst, op & 1);
            if (!len) goto done;
            break;
        default:
            if (op >= 0x0030 && op <= 0x0034) len = 8;
            else if (op >= 0x0038 && op <= 0x003C) len = 0;
            else if (op >= 0x0040 && op <= 0x0044) len = 8;
            else if (op >= 0x0048 && op <= 0x004C) len = 0;
            else if (op >= 0x0050 && op <= 0x0054) len = 8;
            else if (op >= 0x0058 && op <= 0x005C) len = 0;
            else if (op >= 0x0060 && op <= 0x0064) len = 12;
            else if (op >= 0x0068 && op <= 0x006C) len = 4;
            else { Log("DrawPicture: opcode $%04X not handled, rest of the picture skipped\n", op); goto done; }
        }
        p += len;
        if (!v1 && ((p - pic) & 1)) p++;
    }
done:
    { extern void QDPicPlayEnd(void); QDPicPlayEnd(); }
}
