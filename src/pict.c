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
    for (n = 0; n < 256; n++) map[n] = n;
    if (pixmap) {
        int ctsize, i;
        depth = G16(p + 18);                /* pixelSize: after pmVersion,packType,packSize,hRes,vRes,pixelType */
        p += 36;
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
            if (pm) QDCopyBits((ULONG)bm, pm + 2, (ULONG)srcr, (ULONG)dr, mode & ~64, 0);
        }
        FreeVec(buf);
    }
    if ((p - s) & 1) p++;
    return p - s;
}

void QDDrawPicture(ULONG pich, ULONG dst)
{
    const UBYTE *pic, *p, *end;
    WORD frame[4];
    ULONG size;
    if (!pich || !RL(pich)) return;
    pic = (const UBYTE *)RL(pich);
    size = MMGetHandleSize(pich);
    end = pic + size;
    frame[0] = G16(pic + 2); frame[1] = G16(pic + 4); frame[2] = G16(pic + 6); frame[3] = G16(pic + 8);
    p = pic + 10;
    if (G16(p) != 0x0011 || G16(p + 2) != 0x02FF) { Log("DrawPicture: version 1 picture not drawn\n"); return; }
    p += 4;
    while (p + 2 <= end) {
        UWORD op = G16(p);
        ULONG len;
        p += 2;
        switch (op) {
        case 0x0000: case 0x001C: case 0x001E: len = 0; break;
        case 0x00FF: return;
        case 0x0C00: len = 24; break;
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
            len = Bits(p, end - p, frame, dst, op & 8, op & 1);
            if (!len) return;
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
            else { Log("DrawPicture: opcode $%04X not handled, rest of the picture skipped\n", op); return; }
        }
        p += len;
        if ((p - pic) & 1) p++;
    }
}
