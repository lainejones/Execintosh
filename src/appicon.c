/* appicon.c - Execintosh: the Mac program's own icon, for SETICON (InstallGame).
 *
 * The icon the Finder shows for the program: BNDL -> FREF of type APPL -> its local icon ID ->
 * the ICN# resource ID, then the best image of that family: icl8 (standard Mac 8-bit palette),
 * else icl4 (standard 16 colours), else the ICN# itself (black and white). The ICN# mask makes
 * the rest transparent. Read straight from the fork file (NAME.rsrc or the AppleDouble ._NAME),
 * before any Mac memory is set up. tools/macicon.py does the same on the host. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>

#define OST(a,b,c,d) (((ULONG)(a) << 24) | ((ULONG)(b) << 16) | ((ULONG)(c) << 8) | (ULONG)(d))
#define GW(p) ((UWORD)(((p)[0] << 8) | (p)[1]))
#define GL(p) (((ULONG)(p)[0] << 24) | ((ULONG)(p)[1] << 16) | ((ULONG)(p)[2] << 8) | (ULONG)(p)[3])

static UBYTE *Fork;
static ULONG ForkLen;

/* the whole fork in Fork/ForkLen: DIR/NAME.rsrc, else entry 2 of DIR/._NAME */
static int LoadFork(const char *dir, const char *name)
{
    char p[300];
    BPTR fh;
    LONG n, off = 0;
    int ad = 0;
    strncpy(p, dir, sizeof p - 1); p[sizeof p - 1] = 0;
    AddPart((STRPTR)p, (STRPTR)name, sizeof p - 8);
    strcat(p, ".rsrc");
    if (!(fh = Open((STRPTR)p, MODE_OLDFILE))) {
        strncpy(p, dir, sizeof p - 1);
        AddPart((STRPTR)p, (STRPTR)"._", sizeof p - 64);
        strncat(p, name, sizeof p - strlen(p) - 1);
        if (!(fh = Open((STRPTR)p, MODE_OLDFILE))) return 0;
        ad = 1;
    }
    Seek(fh, 0, OFFSET_END);
    n = Seek(fh, 0, OFFSET_BEGINNING);
    if (ad) {                                   /* AppleDouble: find the resource fork entry */
        UBYTE hd[26 + 12 * 16];
        LONG got = Read(fh, hd, sizeof hd), k;
        if (got >= 26 && GL(hd) == 0x00051607) {
            n = 0;
            for (k = 0; k < GW(hd + 24) && 26 + k * 12 + 12 <= got; k++)
                if (GL(hd + 26 + k * 12) == 2) { off = GL(hd + 30 + k * 12); n = GL(hd + 34 + k * 12); }
        } else
            off = 0;                            /* a bare fork under the ._ name */
    }
    if (n > 16 && n < 0x1000000 && Seek(fh, off, OFFSET_BEGINNING) >= 0 && (Fork = AllocVec(n, MEMF_ANY))) {
        if (Read(fh, Fork, n) == n) ForkLen = n;
        else { FreeVec(Fork); Fork = 0; }
    }
    Close(fh);
    return ForkLen != 0;
}

/* resource TYPE/ID (or the lowest ID with first) - its data and length, or 0 */
static UBYTE *Res(ULONG type, WORD id, int first, ULONG *len)
{
    ULONG doff = GL(Fork), moff = GL(Fork + 4);
    UBYTE *m = Fork + moff, *tl;
    int nt, t, i;
    if (moff + 30 > ForkLen) return 0;
    tl = m + GW(m + 24);
    nt = GW(tl) + 1;
    for (t = 0; t < nt; t++) {
        UBYTE *e = tl + 2 + 8 * t;
        if ((ULONG)(e + 8 - Fork) > ForkLen) return 0;
        if (GL(e) != type) continue;
        {
            int cnt = GW(e + 4) + 1, best = -1;
            UBYTE *r = tl + GW(e + 6);
            for (i = 0; i < cnt; i++) {
                WORD rid = (WORD)GW(r + 12 * i);
                if (first ? (best < 0 || rid == 128 || (rid < (WORD)GW(r + 12 * best) && (WORD)GW(r + 12 * best) != 128)) : rid == id)
                    best = i;
            }
            if (best >= 0) {
                ULONG d = doff + (GL(r + 12 * best + 4) & 0xFFFFFF);
                if (d + 4 > ForkLen || d + 4 + GL(Fork + d) > ForkLen) return 0;
                *len = GL(Fork + d);
                return Fork + d + 4;
            }
        }
    }
    return 0;
}

/* the ICN# ID of the APPL icon, from the bundle; -32768 when there is no bundle */
static WORD BundleIcon(void)
{
    ULONG bl, fl;
    UBYTE *b = Res(OST('B','N','D','L'), 0, 1, &bl), *p;
    int nt, t, i;
    WORD fref[64][2], icn[64][2];
    int nf = 0, ni = 0;
    if (!b || bl < 8) return -32768;
    nt = GW(b + 6) + 1;
    p = b + 8;
    for (t = 0; t < nt && p + 6 <= b + bl; t++) {
        ULONG ty = GL(p);
        int c = GW(p + 4) + 1;
        p += 6;
        for (i = 0; i < c && p + 4 <= b + bl; i++, p += 4) {
            if (ty == OST('F','R','E','F') && nf < 64) { fref[nf][0] = GW(p); fref[nf++][1] = GW(p + 2); }
            if (ty == OST('I','C','N','#') && ni < 64) { icn[ni][0] = GW(p); icn[ni++][1] = GW(p + 2); }
        }
    }
    for (i = 0; i < nf; i++) {
        UBYTE *f = Res(OST('F','R','E','F'), fref[i][1], 0, &fl);
        if (f && fl >= 6 && GL(f) == OST('A','P','P','L')) {
            WORD li = GW(f + 4);
            for (t = 0; t < ni; t++)
                if (icn[t][0] == li) return icn[t][1];
        }
    }
    return -32768;
}

static const UBYTE Mac4[16][3] = {
    {0xFF,0xFF,0xFF}, {0xFC,0xF3,0x05}, {0xFF,0x64,0x02}, {0xDD,0x08,0x06}, {0xF2,0x08,0x84}, {0x46,0x00,0xA5},
    {0x00,0x00,0xD4}, {0x02,0xAB,0xEA}, {0x1F,0xB7,0x14}, {0x00,0x64,0x11}, {0x56,0x2C,0x05}, {0x90,0x71,0x3A},
    {0xC0,0xC0,0xC0}, {0x80,0x80,0x80}, {0x40,0x40,0x40}, {0x00,0x00,0x00}};

/* colour I of the standard Mac 8-bit table: a 6x6x6 cube, red/green/blue/grey ramps, black */
static void Mac8(int i, UBYTE *c)
{
    static const UBYTE ramp[10] = {0xEE,0xDD,0xBB,0xAA,0x88,0x77,0x55,0x44,0x22,0x11};
    if (i < 215) { c[0] = 0xFF - 0x33 * (i / 36); c[1] = 0xFF - 0x33 * (i / 6 % 6); c[2] = 0xFF - 0x33 * (i % 6); }
    else if (i == 255) c[0] = c[1] = c[2] = 0;
    else {
        int k = (i - 215) / 10, v = ramp[(i - 215) % 10];
        c[0] = c[1] = c[2] = 0;
        if (k == 3) c[0] = c[1] = c[2] = v; else c[k] = v;
    }
}

/* the 32x32 icon of program DIR/NAME: PIX colour indices (0 = transparent), PAL the colours (3
 * bytes each, PAL[0] the Workbench grey), PLANES a 2-plane image for the 4 Workbench pens. Returns
 * the number of colours with the transparent one, 0 when the program has no icon. */
int AppIcon(const char *dir, const char *name, UBYTE *pix, UBYTE *pal, UBYTE *planes)
{
    ULONG l1 = 0, l8 = 0, l4 = 0;
    UBYTE *icn, *i8, *i4, *mask, map[256], c[3];
    WORD id;
    int x, y, n = 1;
    Fork = 0; ForkLen = 0;
    if (!LoadFork(dir, name)) return 0;
    id = BundleIcon();
    if (id == -32768) {                         /* no bundle: the lowest icon (128 if there is one) */
        icn = Res(OST('I','C','N','#'), 0, 1, &l1);
        i8 = Res(OST('i','c','l','8'), 0, 1, &l8);
        i4 = Res(OST('i','c','l','4'), 0, 1, &l4);
    } else {
        icn = Res(OST('I','C','N','#'), id, 0, &l1);
        i8 = Res(OST('i','c','l','8'), id, 0, &l8);
        i4 = Res(OST('i','c','l','4'), id, 0, &l4);
    }
    if (l1 < 256) icn = 0;
    if (l8 < 1024) i8 = 0;
    if (l4 < 512) i4 = 0;
    mask = icn ? icn + 128 : 0;
    if (!icn && !i8 && !i4) { FreeVec(Fork); return 0; }
    memset(map, 0, sizeof map);
    pal[0] = 170; pal[1] = 170; pal[2] = 170;
    memset(planes, 0, 256);
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++) {
            int v, k, lum, pen, bit = 7 - (x & 7);
            if (mask && !((mask[y * 4 + x / 8] >> bit) & 1)) { pix[y * 32 + x] = 0; continue; }
            if (i8) { v = i8[y * 32 + x]; Mac8(v, c); }
            else if (i4) { v = i4[y * 16 + x / 2]; v = x & 1 ? v & 15 : v >> 4; memcpy(c, Mac4[v], 3); }
            else { v = (icn[y * 4 + x / 8] >> bit) & 1 ? 255 : 0; Mac8(v, c); }
            /* v: the colour's number in its own table (only one table per icon) */
            if (!map[v]) {
                if (n < 256) {
                    map[v] = n; memcpy(pal + 3 * n, c, 3); n++;
                } else {                        /* the 256th colour: the nearest one there is */
                    LONG bd = 0x7FFFFFFF;
                    for (k = 1; k < n; k++) {
                        LONG d = 0; int j;
                        for (j = 0; j < 3; j++) d += (pal[3 * k + j] - c[j]) * (pal[3 * k + j] - c[j]);
                        if (d < bd) { bd = d; map[v] = k; }
                    }
                }
            }
            pix[y * 32 + x] = map[v];
            /* the Workbench pen: black, white or blue - grey (0) is the background */
            lum = (c[0] * 30 + c[1] * 59 + c[2] * 11) / 100;
            if (lum < 70) pen = 1;
            else if (lum > 200) pen = 2;
            else {
                static const UBYTE wb[4][3] = {{170,170,170}, {0,0,0}, {255,255,255}, {102,136,187}};
                LONG bd = 0x7FFFFFFF; int j;
                pen = 1;
                for (k = 1; k < 4; k++) {
                    LONG d = 0;
                    for (j = 0; j < 3; j++) d += (wb[k][j] - c[j]) * (wb[k][j] - c[j]);
                    if (d < bd) { bd = d; pen = k; }
                }
            }
            if (pen & 1) planes[y * 4 + x / 8] |= 1 << bit;
            if (pen & 2) planes[128 + y * 4 + x / 8] |= 1 << bit;
        }
    FreeVec(Fork); Fork = 0;
    return n;
}
