/* res.c - Execintosh: Resource Manager. A Mac file's resource fork is kept as "<name>.rsrc" next to its
 * data fork in the program directory. Each open fork is read into memory whole; resources become
 * handles in the Mac heap when they are first asked for. The search order is the Mac one: from the
 * current file down to the first one opened (the application); there is no System file. */
#include <exec/exec.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdlib.h>
#include "mac.h"

typedef struct RRef {
    ResType type;
    WORD id;
    UBYTE attrs;
    UBYTE name[256];    /* Pascal string */
    ULONG off, len;     /* in the fork buffer; off = ~0 for added resources */
    MacHandle h;
} RRef;

typedef struct RFile {
    WORD refnum;
    char path[300];
    UBYTE *buf;
    ULONG bufsize;
    ULONG used, cap;    /* StoreRes: resources written since the fork was read lie after it in buf */
    RRef *refs;
    int nrefs, maxrefs;
    int changed;
    UWORD attrs;
    LONG mark;          /* for a program reading the fork itself (ResForkBuf) */
    MacHandle maph;     /* the file's resource map in the Mac heap (TopMapHndl) */
} RFile;

#define MAXFILES 32                     /* open at once; a closed file's slot is used again (CloseResFile) */
static RFile Files[MAXFILES];
static int NumFiles;
static int Cur;                 /* index of the current file */
static int Chain[MAXFILES];     /* the resource chain, newest (top) first; closed files are not in it */
static int NChain;

static void ChainRemove(int i)
{
    int p, q = 0;
    for (p = 0; p < NChain; p++) if (Chain[p] != i) Chain[q++] = Chain[p];
    NChain = q;
}
static void ChainTop(int i)
{
    int p;
    ChainRemove(i);
    for (p = NChain; p > 0; p--) Chain[p] = Chain[p - 1];
    Chain[0] = i;
    NChain++;
}
static int Below(int i)         /* next file down the chain from i, or -1 */
{
    int p;
    for (p = 0; p < NChain; p++) if (Chain[p] == i) return p + 1 < NChain ? Chain[p + 1] : -1;
    return -1;
}
static WORD NextRef = 0x7F00;

static void SetResErr(WORD e) { WW(LM_ResErr, e); }

static ULONG BE32(const UBYTE *p) { return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | (p[2] << 8) | p[3]; }
static UWORD BE16(const UBYTE *p) { return (p[0] << 8) | p[1]; }

static int ParseFork(RFile *f)
{
    UBYTE *b = f->buf, *map, *tl;
    ULONG doff, moff, ntypes, i, j;
    if (f->bufsize < 16) return 0;
    doff = BE32(b);
    moff = BE32(b + 4);
    if (moff + 30 > f->bufsize) return 0;
    map = b + moff;
    f->attrs = BE16(map + 22);
    tl = map + BE16(map + 24);
    ntypes = (UWORD)(BE16(tl) + 1);
    if (BE16(tl) == 0xFFFF) ntypes = 0;
    for (i = 0; i < ntypes; i++) {
        UBYTE *te = tl + 2 + i * 8;
        ULONG n = BE16(te + 4) + 1;
        UBYTE *rl = tl + BE16(te + 6);
        for (j = 0; j < n; j++) {
            UBYTE *re = rl + j * 12;
            RRef *r;
            WORD noff = (WORD)BE16(re + 2);
            if (f->nrefs == f->maxrefs) {
                f->maxrefs = f->maxrefs ? f->maxrefs * 2 : 256;
                f->refs = realloc(f->refs, f->maxrefs * sizeof(RRef));
                if (!f->refs) return 0;
            }
            r = &f->refs[f->nrefs++];
            r->type = BE32(te);
            r->id = (WORD)BE16(re);
            r->attrs = re[4];
            r->off = doff + (BE32(re + 4) & 0xFFFFFF);
            r->len = BE32(b + r->off);
            r->off += 4;
            r->h = 0;
            r->name[0] = 0;
            if (noff != -1) {
                UBYTE *np = map + BE16(map + 26) + (UWORD)noff;
                memcpy(r->name, np, np[0] + 1);
            }
        }
    }
    return 1;
}

/* open "<dir>/<macname>.rsrc"; returns the refnum or 0 */
int ResOpenFork(const char *path, const char *macname)
{
    RFile *f;
    BPTR fh;
    LONG n;
    int i;
    int slot = -1;
    for (i = 0; i < NumFiles; i++) {
        if (Files[i].refnum && !stricmp(Files[i].path, path)) { ChainTop(i); Cur = i; WW(LM_CurMap, Files[i].refnum); return Files[i].refnum; }
        if (!Files[i].refnum && slot < 0) slot = i;     /* closed: free */
    }
    if (slot < 0) {
        if (NumFiles == MAXFILES) { Log("OpenResFile %s: more than %d resource files open\n", macname, MAXFILES); return 0; }
        slot = NumFiles;
    }
    f = &Files[slot];
    memset(f, 0, sizeof *f);
    strncpy(f->path, path, sizeof f->path - 1);
    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (fh && Seek(fh, 0, OFFSET_END) >= 0 && Seek(fh, 0, OFFSET_BEGINNING) == 0) {
        /* an empty NAME.rsrc (left by an earlier run) is no resource fork: the AppleDouble file then */
        Close(fh); fh = 0;
    }
    if (!fh) {
        /* no "<name>.rsrc": try the AppleDouble file "._<name>" that MacBrowse/MacMount write when a Mac
         * file is copied on Workbench (entry 2 = the resource fork) */
        char ad[300];
        int pl = strlen(path);
        if (pl > 5 && pl < (int)sizeof ad - 2 && !stricmp(path + pl - 5, ".rsrc")) {
            char *base = (char *)FilePart((STRPTR)path);
            int dl = base - path;
            memcpy(ad, path, dl);
            strcpy(ad + dl, "._");
            strncat(ad + dl + 2, base, pl - dl - 5);
            fh = Open((STRPTR)ad, MODE_OLDFILE);
            if (fh) {
                UBYTE hd[26 + 12 * 16];
                LONG got = Read(fh, hd, sizeof hd), k, ne;
                ULONG off = 0, len = 0;
                if (got >= 26 && hd[0] == 0 && hd[1] == 5 && hd[2] == 0x16 && hd[3] == 7) {
                    ne = (hd[24] << 8) | hd[25];
                    for (k = 0; k < ne && 26 + k * 12 + 12 <= got; k++) {
                        UBYTE *e = hd + 26 + k * 12;
                        if (((e[0] << 24) | (e[1] << 16) | (e[2] << 8) | e[3]) == 2) {
                            off = (e[4] << 24) | (e[5] << 16) | (e[6] << 8) | e[7];
                            len = (e[8] << 24) | (e[9] << 16) | (e[10] << 8) | e[11];
                        }
                    }
                }
                if (len && Seek(fh, off, OFFSET_BEGINNING) >= 0 && (f->buf = AllocVec(len, MEMF_ANY))) {
                    if (Read(fh, f->buf, len) == (LONG)len) f->bufsize = len;
                    Log("OpenResFile %s: resource fork from AppleDouble %s\n", macname, ad);
                }
                Close(fh);
            }
        }
        if (!f->bufsize) { if (f->buf) FreeVec(f->buf); f->buf = 0; return 0; }
    } else {
        Seek(fh, 0, OFFSET_END);
        n = Seek(fh, 0, OFFSET_BEGINNING);
        if (n > 0) {
            f->buf = AllocVec(n, MEMF_ANY);
            if (f->buf && Read(fh, f->buf, n) == n) f->bufsize = n;
        }
        Close(fh);
        /* "<name>.rsrc" that is itself an AppleDouble file (what unar -k visible writes): keep entry 2,
         * the resource fork */
        if (f->bufsize >= 26 && BE32(f->buf) == 0x00051607) {
            UBYTE *b = f->buf;
            ULONG ne = (b[24] << 8) | b[25], k, off = 0, len = 0;
            for (k = 0; k < ne && 26 + k * 12 + 12 <= f->bufsize; k++)
                if (BE32(b + 26 + k * 12) == 2) { off = BE32(b + 26 + k * 12 + 4); len = BE32(b + 26 + k * 12 + 8); }
            f->bufsize = 0;
            if (len && off + len <= (ULONG)n && (f->buf = AllocVec(len, MEMF_ANY))) {
                memcpy(f->buf, b + off, len);
                f->bufsize = len;
                Log("OpenResFile %s: resource fork from AppleDouble %s\n", macname, path);
            } else f->buf = 0;
            FreeVec(b);
        }
    }
    if (!f->bufsize || !ParseFork(f)) {
        if (f->buf) FreeVec(f->buf);
        free(f->refs);
        return 0;
    }
    f->refnum = NextRef++;
    f->mark = 0; f->maph = 0;
    {   /* the map as the Resource Manager keeps it in memory: the fork's map with the header copied into
         * its first 16 bytes, then the next map's handle and the refnum. TopMapHndl leads to it. Microsoft
         * Word 5.1's loader finds its 'PCOD' resources by walking it and reads them from the fork itself
         * (PBRead on CurMap); without a map it said "Unable to find the PCOD resources" */
        ULONG moff = BE32(f->buf + 4), mlen = BE32(f->buf + 12);
        if (mlen >= 30 && moff + mlen <= f->bufsize && (f->maph = MMNewHandle(mlen, 0)) && RL(f->maph)) {
            ULONG m = RL(f->maph);
            memcpy((void *)m, f->buf + moff, mlen);
            memcpy((void *)m, f->buf, 16);
            WL(m + 16, RL(LM_TopMapHndl));
            WW(m + 20, f->refnum);
            WL(LM_TopMapHndl, f->maph);
        }
    }
    Cur = slot;
    if (slot == NumFiles) NumFiles++;
    ChainTop(Cur);
    WW(LM_CurMap, f->refnum);
    Log("OpenResFile %s: %ld resources, refnum %d\n", macname, (long)f->nrefs, f->refnum);
    return f->refnum;
}

static int FileIndex(WORD refnum);
/* the raw resource fork of an open resource file and its read mark (fileman.c: PBRead on a resource
 * file's refnum); 0 when refnum is not one */
UBYTE *ResForkBuf(WORD refnum, ULONG *size, LONG **mark)
{
    int i = FileIndex(refnum);
    if (i < 0 || !Files[i].buf) return 0;
    *size = Files[i].bufsize; *mark = &Files[i].mark;
    return Files[i].buf;
}
/* the Amiga file a resource file came from (PBGetFCBInfo) */
const char *ResForkPath(WORD refnum)
{
    int i = FileIndex(refnum);
    return i < 0 ? 0 : Files[i].path;
}
static int FileIndex(WORD refnum)
{
    int i;
    for (i = 0; i < NumFiles; i++)
        if (Files[i].refnum && Files[i].refnum == refnum) return i;   /* (0: a closed slot) */
    return -1;
}

static int StubPatch(RRef *r, RFile *f);
static int LoadRef(RRef *r, RFile *f);
static ULONG MapEntry(RFile *f, RRef *r);
/* the resource's handle in its entry of the map in memory, as the Resource Manager keeps it there: also an
 * empty one (ResLoad off). AutoDoubler's GetResourceSizeOnDisk patch finds a resource by its handle in the
 * map; not found, it gave size 0 and ClarisDraw called itself "modified by a virus" */
static void MapSetH(RFile *f, RRef *r) { ULONG e = MapEntry(f, r); if (e) WL(e + 8, r->h); }
/* a 'dcmp' (decompressor) resource: the open files from the current one down, then any other */
static ULONG FindDcmp(int id)
{
    int i, j, pass;
    for (pass = 0; pass < 2; pass++)
        for (i = pass ? 0 : Cur; i >= 0 && i < NumFiles; i = pass ? i + 1 : Below(i)) {
            if (!Files[i].refnum) continue;
            for (j = 0; j < Files[i].nrefs; j++) {
                RRef *d = &Files[i].refs[j];
                if (d->type == 0x64636D70 && d->id == id && LoadRef(d, &Files[i])) return d->h;
            }
        }
    return 0;
}
/* System 7 compressed resources (resource attribute bit 0, data starting with the extended header
 * $A89F6572): decompressed by the 'dcmp' the header names, as the System 7 Resource Manager does, in
 * the handle itself. Header (from the signature): +4 header length, +6 version, +7 attributes (bit 0
 * compressed), +8 decompressed size; version 8: +12 working buffer fraction, +13 expansion, +14 dcmp
 * ID (0 or 1), called at its start as (source, dest, working, working size); version 9: +12 dcmp ID
 * (2), +14 expansion, with a table of init/decompress/cleanup at its start, called as (header),
 * (source, dest, header), (header). The compressed bytes go to the end of the handle, as ResEdit
 * 2.1.3's own System 6 loader puts them (ResEdit's code is stored this way) */
extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);
static void Decompress(RRef *r)
{
    ULONG h = r->h, p = RL(h), len = MMGetHandleSize(h), dsize, total, clen, dh, dp, hdr, src;
    int ver, id, ok = 1;
    if (len < 18 || RL(p) != 0xA89F6572 || !(RB(p + 7) & 1)) return;
    ver = RB(p + 6); dsize = RL(p + 8);
    if (ver == 8) { id = RW(p + 14); total = dsize + RB(p + 13); }
    else if (ver == 9) { id = RW(p + 12); total = dsize + RW(p + 14); }
    else { Log("resource '%c%c%c%c' %d: compressed with header version %d, left as it is\n", (int)(r->type >> 24), (int)(r->type >> 16 & 255), (int)(r->type >> 8 & 255), (int)(r->type & 255), r->id, ver); return; }
    if (!(dh = FindDcmp(id)) || !(dp = RL(dh))) { Log("resource '%c%c%c%c' %d: no 'dcmp' %d to decompress it\n", (int)(r->type >> 24), (int)(r->type >> 16 & 255), (int)(r->type >> 8 & 255), (int)(r->type & 255), r->id, id); return; }
    clen = len - RW(p + 4);
    hdr = MMNewPtr(RW(p + 4), 0);
    if (!hdr) return;
    memcpy((void *)hdr, (void *)p, RW(p + 4));
    if (total < clen || MMSetHandleSize(h, total)) { MMDisposePtr(hdr); return; }
    p = RL(h);
    memmove((void *)(p + total - clen), (void *)(p + len - clen), clen);  /* (p + header length) */
    src = p + total - clen;
    MMSetFlags(h, MPF_LOCK, 0); MMSetFlags(dh, MPF_LOCK, 0);
    dp = RL(dh);
    if (ver == 8) {
        UBYTE frac = RB(hdr + 12);
        ULONG wsize = (frac ? ((ULONG)(frac + 1) * (total >> 8) + (((frac + 1) * (total & 255)) >> 8)) : 0) + 4;
        ULONG w = MMNewPtr(wsize, 0), a[4];
        if (!w) ok = 0;
        else {
            a[0] = wsize; a[1] = w; a[2] = p; a[3] = src;      /* lowest address = last pushed */
            Call68kStack(dp, (ULONG)a, 16);
            MMDisposePtr(w);
        }
    } else {
        ULONG a[3];
        a[0] = hdr; Call68kStack(dp + (WORD)RW(dp), (ULONG)a, 4);
        a[0] = hdr; a[1] = p; a[2] = src; Call68kStack(dp + (WORD)RW(dp + 2), (ULONG)a, 12);
        a[0] = hdr; Call68kStack(dp + (WORD)RW(dp + 4), (ULONG)a, 4);
    }
    MMSetFlags(h, 0, MPF_LOCK); MMSetFlags(dh, 0, MPF_LOCK);
    MMDisposePtr(hdr);
    if (ok) MMSetHandleSize(h, dsize);
    {
        static int n;
        if (n++ < 12) Log("resource '%c%c%c%c' %d: decompressed by 'dcmp' %d, %lu -> %lu bytes\n", (int)(r->type >> 24), (int)(r->type >> 16 & 255), (int)(r->type >> 8 & 255), (int)(r->type & 255), r->id, id, len, dsize);
    }
}
static int LoadRef(RRef *r, RFile *f)
{
    ULONG len;
    if (r->h && RL(r->h)) return 1;
    if (r->off == ~0UL) return r->h != 0;
    if (r->type == 0x57444546 || r->type == 0x4D424446 || r->type == 0x43444546 || r->type == 0x4D444546)
        Log("LoadRef '%c%c%c%c' %d: %s\n", (int)(r->type >> 24), (int)(r->type >> 16 & 255), (int)(r->type >> 8 & 255), (int)(r->type & 255), r->id, r->h ? "reloaded into its emptied handle" : "new handle");
    if (!r->h) {
        r->h = MMNewHandle(r->len, 0);
        if (!r->h) return 0;
        MapSetH(f, r);
    } else if (MMSetHandleSize(r->h, r->len)) return 0;
    memcpy((void *)RL(r->h), f->buf + r->off, r->len);
    if (r->attrs & 1) Decompress(r);
    len = MMGetHandleSize(r->h);
    if (r->type == 0x434F4445 && len > 16) {
        /* old run-time glue calls a trap whose number is in D1 by building "trap word; rts" on the stack
         * and jumping there: move.w #$4E75,-(sp); move.w d1,-(sp); jsr (sp); addq.l #4,sp. A 68040 or
         * 68060 may still have the stack's old contents in its instruction cache (Defender of the
         * Crown: illegal instruction on the A4000's 68060, fine on a 68030). In its place goes the
         * private trap $AFFE, "the trap in D1" (trap.c), and four nops. */
        static const UWORD pat[5] = { 0x3F3C, 0x4E75, 0x3F01, 0x4E97, 0x588F };
        UWORD *c = (UWORD *)RL(r->h);
        ULONG k, nw = len / 2, hits = 0;
        for (k = 0; k + 5 <= nw; k++)
            if (c[k] == pat[0] && c[k + 1] == pat[1] && c[k + 2] == pat[2] && c[k + 3] == pat[3] && c[k + 4] == pat[4]) {
                c[k] = 0xAFFE; c[k + 1] = c[k + 2] = c[k + 3] = c[k + 4] = 0x4E71;
                hits++; k += 4;
            }
        if (hits) Log("CODE %d: %lu trap calls built on the stack replaced (they fail with a 68040/68060 cache)\n", r->id, hits);
        /* a start-up routine of the 24-bit days takes CODE 1's address from its handle and cuts the
         * top byte off (the Mac kept flags there): GetResource; move.l (sp)+,a2; move.l (a2),d6;
         * and.l #$00FFFFFF,d6; addq.l #4,d6. Above 16 MB that address is then wrong (The King of
         * Chicago: illegal instruction). The mask goes; MEM24 is the other way, and slow where only
         * chip memory lies below 16 MB */
        for (k = 0, hits = 0; k + 7 <= nw; k++)
            if (c[k] == 0xA9A0 && c[k + 1] == 0x245F && c[k + 2] == 0x2C12 && c[k + 3] == 0xCCBC && c[k + 4] == 0x00FF && c[k + 5] == 0xFFFF && c[k + 6] == 0x5886) {
                c[k + 3] = c[k + 4] = c[k + 5] = 0x4E71;
                hits++; k += 6;
            }
        /* (and: move.l (An),-(sp); clr.b (sp); move.l (sp)+,Am - a master pointer with its flag byte
         * cleared, which The King of Chicago then calls: its CODE 2) */
        for (k = 0; k + 3 <= nw; k++)
            if ((c[k] & 0xFFF8) == 0x2F10 && c[k + 1] == 0x4217 && (c[k + 2] & 0xF1FF) == 0x205F) { c[k + 1] = 0x4E71; hits++; k += 2; }
        if (hits) Log("CODE %d: %lu places that cut an address down to 24 bits corrected\n", r->id, hits);
        /* code that decrypts itself (The King of Chicago's CODE 2, its copy protection): eor.b d1,(a0)+;
         * cmpa.l a2,a0; blt; movem.l (sp)+,..; rts. A 68040 or 68060 can still hold the bytes from
         * before in its instruction cache (illegal instruction on the A4000). The rts becomes the
         * private trap $AFFD, "clear the caches and rts" (trap.c) */
        for (k = 0, hits = 0; k + 6 <= nw; k++)
            if (c[k] == 0xB318 && c[k + 1] == 0xB1CA && (c[k + 2] & 0xFF00) == 0x6D00 && c[k + 3] == 0x4CDF && c[k + 5] == 0x4E75) { c[k + 5] = 0xAFFD; hits++; k += 5; }
        if (hits) Log("CODE %d: a routine that decrypts code now clears the caches\n", r->id);
    }
    CacheClearE((APTR)RL(r->h), len, CACRF_ClearI | CACRF_ClearD);   /* it may be code (CODE, MDEF, the game's own loader): 040/060 copyback */
    MMSetFlags(r->h, MPF_RSRC | ((r->attrs & 0x04) ? MPF_LOCK : 0) | ((r->attrs & 0x20) ? MPF_PURGE : 0), 0);
    return StubPatch(r, f);
}

/* the resource's entry (12 bytes: id, name offset, attributes + data offset, handle) in the file's map
 * in the Mac heap, or 0 */
static ULONG MapEntry(RFile *f, RRef *r)
{
    ULONG m, tl, rl;
    int nt, t, n, j;
    if (!f->maph || !(m = RL(f->maph))) return 0;
    tl = m + RW(m + 24);
    nt = (RW(tl) == 0xFFFF) ? 0 : RW(tl) + 1;
    for (t = 0; t < nt; t++) {
        ULONG te = tl + 2 + t * 8;
        if (RL(te) != r->type) continue;
        n = RW(te + 4) + 1;
        rl = tl + RW(te + 6);
        for (j = 0; j < n; j++)
            if ((WORD)RW(rl + j * 12) == r->id) return rl + j * 12;
    }
    return 0;
}

/* a program that patched _ResourceStub ($A0FC) sees every resource the Resource Manager loads, as on a
 * Mac: called with A4 = the map handle, A2 = the resource's map entry, D3 = type, D2 = ID and A0 = the
 * handle; the handle it returns in A0 is the resource from then on (0 = failed). Lemmings 1.4.2 is
 * compressed with AutoDoubler, whose stub patch expands its 'SALN' resources (CODE among them) here. */
static int StubPatch(RRef *r, RFile *f)
{
    extern ULONG OSPatch[256];
    extern void Call68kRegs(ULONG addr, ULONG *regs);
    static int depth;
    ULONG reg[15], e;
    if (!OSPatch[0xFC] || depth > 4 || !(e = MapEntry(f, r))) return 1;
    WL(e + 8, r->h);
    memset(reg, 0, sizeof reg);
    reg[2] = (UWORD)r->id; reg[3] = r->type;
    reg[8] = r->h; reg[10] = e; reg[12] = f->maph;
    depth++;
    Call68kRegs(OSPatch[0xFC], reg);
    depth--;
    if (reg[8] != r->h) {
        if (TraceOn) Log("  ResourceStub patch: %08lX %d -> handle %08lX\n", r->type, r->id, reg[8]);
        r->h = reg[8];
    }
    if (r->h && RL(r->h)) {
        ULONG n = MMGetHandleSize(r->h);
        CacheClearE((APTR)RL(r->h), n, CACRF_ClearI | CACRF_ClearD);
    }
    return r->h != 0;
}
/* _ResourceStub itself (what GetTrapAddress hands a program that patches it): the patch calls it with
 * A2 = the map entry and expects the loaded resource's handle in A0 (StubPatch has put it at entry+8) */
static void T_ResourceStub(Regs *r, UWORD t) { r->a[0] = r->a[2] ? RL(r->a[2] + 8) : 0; }

/* resource names compare without regard to case, as on the Mac (RelString): Caesar II asks for its
 * sounds as "fanfare.wav" and the file has "FANFARE.WAV" */
static int Up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
/* noinline, and no byte-sized temporaries: written with two UBYTE variables folded in place and inlined
 * into Find, gcc 6.5.0b -O2 compared nothing and took the first name of the same length (Caesar II's
 * click played DEATH.WAV) */
static int __attribute__((noinline)) NameSame(const UBYTE *a, const UBYTE *b)
{
    int i, n = a[0];
    if (b[0] != n) return 0;
    for (i = 1; i <= n; i++)
        if (Up(a[i]) != Up(b[i])) return 0;
    return 1;
}
static RRef *Find(ResType type, WORD id, const UBYTE *name, int one, RFile **ff)
{
    int i, j;
    for (i = Cur; i >= 0; i = Below(i)) {
        RFile *f = &Files[i];
        for (j = 0; j < f->nrefs; j++) {
            RRef *r = &f->refs[j];
            if (r->type != type) continue;
            if (name ? NameSame(r->name, name) : r->id == id) {
                *ff = f;
                return r;
            }
        }
        if (one) break;
    }
    return 0;
}

/* the ID of the resource of that type and name (a Pascal string) in the open files; 1 = found */
int ResNamedID(ResType type, const UBYTE *name, WORD *id)
{
    RFile *f;
    RRef *r = Find(type, 0, name, 0, &f);
    if (!r) return 0;
    *id = r->id;
    return 1;
}
static RRef *ByHandle(MacHandle h, RFile **ff)
{
    int i, j;
    if (!h) return 0;
    for (i = 0; i < NumFiles; i++)
        for (j = 0; j < Files[i].nrefs; j++)
            if (Files[i].refs[j].h == h) { *ff = &Files[i]; return &Files[i].refs[j]; }
    return 0;
}

/* the System-file stand-ins below (handles, type, ID), so SizeResource and GetResInfo know them */
static struct { MacHandle h; ULONG type; WORD id; } StandIn[24];
static int NStandIn;
static void AddStandIn(MacHandle h, ULONG type, WORD id)
{
    if (h && NStandIn < 24) { StandIn[NStandIn].h = h; StandIn[NStandIn].type = type; StandIn[NStandIn].id = id; NStandIn++; }
}
static int FindStandIn(MacHandle h)
{
    int i;
    for (i = 0; i < NStandIn; i++) if (StandIn[i].h == h) return i;
    return -1;
}

/* 'FOND' of a family Execintosh offers in its Font menu, as the System file has them: the one from
 * FONTS:Mac if there is one, else a minimal record (header + one association entry). Only for the
 * program's GetResource: ClarisImpact 2.0 checks the FOND of each font in its menu and lists every
 * font without one as bad at start. Execintosh's own font lookup (ProgFont) does not see these. */
static MacHandle SysFOND(WORD id)
{
    static const WORD fams[] = { 0, 2, 3, 4, 20, 21, 22 };
    static MacHandle fond[7];
    int k;
    for (k = 0; k < 7 && fams[k] != id; k++) ;
    if (k < 7) {
        if (!fond[k]) {
            ULONG len = 0;
            const UBYTE *sys = TextSysFOND(id, &len);
            if (sys && len >= 54 && (fond[k] = MMNewHandle(len, 1))) memcpy((void *)RL(fond[k]), sys, len);
            else if ((fond[k] = MMNewHandle(60, 1))) {
                ULONG p = RL(fond[k]);
                memset((void *)p, 0, 60);
                WW(p, id == 4 || id == 22 ? 0x8000 : 0);    /* ffFlags: Monaco and Courier fixed width */
                WW(p + 2, id);                              /* ffFamID */
                WW(p + 4, 0); WW(p + 6, 255);               /* first and last char */
                WW(p + 50, 2);                              /* ffVersion */
                WW(p + 52, 0);                              /* one association entry: */
                WW(p + 54, 12); WW(p + 56, 0); WW(p + 58, (WORD)(id * 128 + 12));   /* 12 point, plain */
            }
        }
        if (fond[k] && FindStandIn(fond[k]) < 0) AddStandIn(fond[k], 0x464F4E44, id);
        if (fond[k]) { SetResErr(noErr); return fond[k]; }
    }
    SetResErr(resNotFound);
    return 0;
}
/* the 'NFNT'/'FONT' a SysFOND names: from FONTS:Mac, or for the stand-in FONDs (ID family * 128 + 12)
 * a small valid bitmap font with only the space. ClarisImpact checks that each FOND's fonts exist;
 * Execintosh draws text with its own fonts either way */
static MacHandle SysFontRes(ULONG type, WORD id)
{
    static struct { ULONG type; WORD id; MacHandle h; } c[16];
    static int nc;
    static const WORD fams[] = { 0, 2, 3, 4, 20, 21, 22 };
    ULONG len = 0;
    const UBYTE *x = TextSysFontRes(type, id, &len);
    MacHandle h = 0;
    int i;
    for (i = 0; i < nc; i++) if (c[i].type == type && c[i].id == id) { SetResErr(noErr); return c[i].h; }
    if (nc == 16) return 0;
    if (x && len && (h = MMNewHandle(len, 1))) memcpy((void *)RL(h), x, len);
    else {
        for (i = 0; i < 7 && (WORD)(fams[i] * 128 + 12) != id; i++) ;
        if (i == 7 || !(h = MMNewHandle(62, 1))) return 0;
        {   ULONG p = RL(h);
            memset((void *)p, 0, 62);
            WW(p, 0x9000); WW(p + 2, 32); WW(p + 4, 32);     /* fontType, firstChar, lastChar: the space */
            WW(p + 6, 4); WW(p + 10, (UWORD)-3);              /* widMax, nDescent */
            WW(p + 12, 1); WW(p + 14, 12);                   /* fRectWidth, fRectHeight */
            WW(p + 16, 20);                                  /* owTLoc: words from here to the ow table */
            WW(p + 18, 9); WW(p + 20, 3); WW(p + 24, 1);     /* ascent, descent, rowWords (12 rows of image) */
            WW(p + 56, 4); WW(p + 58, 4); WW(p + 60, 0xFFFF); /* offset/width: space, missing char, end */
        }
    }
    c[nc].type = type; c[nc].id = id; c[nc].h = h; nc++;
    AddStandIn(h, type, id);
    SetResErr(noErr);
    return h;
}

static MacHandle Get(ResType type, WORD id, const UBYTE *name, int one)
{
    RFile *f;
    RRef *r = Find(type, id, name, one, &f);
    if (!r && type == 0x5041434B && !name && !one && id >= 0 && id < 16) {
        /* the System file's packages ('PACK' 0-15): Execintosh does their work in its own traps, but a
         * program may load one just to have it in memory - Microsoft Word 5.1 gets PACK 3 (Standard
         * File) at start and says "Not enough memory available to run Word" without it. A stand-in. */
        static MacHandle pack[16];
        if (!pack[id] && (pack[id] = MMNewHandle(4, 1))) WW(RL(pack[id]), 0x4E75);
        SetResErr(pack[id] ? noErr : memFullErr);
        return pack[id];
    }
    if (!r && type == 0x53545220 && id == -8192) {
        /* 'STR ' -8192 in the System file: the name of the printer picked in the Chooser. Microsoft Word
         * 5.1's Print Preview draws no page text without one (it then looks for the driver, does not
         * find it, and goes on with the page setup it has). A stand-in name. */
        static MacHandle pn;
        if (!pn && (pn = MMNewHandle(12, 1))) memcpy((void *)RL(pn), "\013ImageWriter", 12);
        SetResErr(pn ? noErr : memFullErr);
        return pn;
    }
    if (!r) { SetResErr(resNotFound); return 0; }
    if (RB(LM_ResLoad)) {
        if (!LoadRef(r, f)) { SetResErr(memFullErr); return r->h; }
    } else if (!r->h) {
        r->h = MMNewEmptyHandle();          /* ResLoad off: an empty handle (master pointer NULL) */
        if (r->h) { MMSetFlags(r->h, MPF_RSRC, 0); MapSetH(f, r); }
    }
    SetResErr(noErr);
    return r->h;
}

ULONG StdCDEFHandle(void);                  /* window.c: the built-in CDEF 0 */
MacHandle ResGet(ResType type, WORD id, int one)
{
    UBYTE save = RB(LM_ResLoad);
    MacHandle h;
    WB(LM_ResLoad, 1);
    h = Get(type, id, 0, one);
    WB(LM_ResLoad, save);
    return h;
}

static char *TypeStr(ResType t)
{
    static char s[5];
    s[0] = t >> 24; s[1] = t >> 16; s[2] = t >> 8; s[3] = t; s[4] = 0;
    return s;
}

/* ---- traps ---- */

/* 'scrn' 0 of the System file (with DEPTH= only): the screens and their video cards. One screen, in slot 0.
 * Oids finds its card this way and asks the Slot Manager (misc.c) for the board's id */
static MacHandle Scrn0(void)
{
    static MacHandle h;
    ULONG p;
    if (h || !(h = MMNewHandle(30, 1))) return h;
    p = RL(h);
    WW(p, 1);                                       /* one screen */
    WL(p + 6, RL(LM_ScrnBase));                     /* (hardware id and slot 0) its address */
    WW(p + 10, ScrBits == 1 ? 0x80 : 0x82);         /* mode */
    WW(p + 12, 0x77FE);                             /* which flags count */
    WW(p + 14, 0x8800 | (ScrBits != 1));            /* active, main, colour */
    WW(p + 24, SCRH); WW(p + 26, SCRW);             /* rectangle */
    AddStandIn(h, 0x7363726E, 0);
    return h;
}
static ULONG T_GetResource(Regs *r, ULONG sp)
{
    MacHandle h = Get(RL(sp + 2), SW(sp), 0, 0);
    if (!h && RL(sp + 2) == 0x43444546 && SW(sp) == 0) h = StdCDEFHandle();   /* 'CDEF' 0: the built-in standard controls */
    if (!h && RL(sp + 2) == 0x57444546 && (SW(sp) == 0 || SW(sp) == 1)) { extern ULONG StdWDEFHandle(void); h = StdWDEFHandle(); SetResErr(noErr); }
    if (!h && RL(sp + 2) == 0x43444546 && SW(sp) == 1) { extern ULONG StdSBarHandle(void); h = StdSBarHandle(); SetResErr(noErr); }
    if (!h && RL(sp + 2) == 0x4D444546 && SW(sp) == 0) { extern ULONG StdMDEFHandle(void); h = StdMDEFHandle(); SetResErr(h ? noErr : resNotFound); }   /* 'MDEF' 0 */
    if (!h && SW(sp) == 0 && (RL(sp + 2) == 0x77637462 || RL(sp + 2) == 0x63637462)) {   /* 'wctb' 0, 'cctb' 0: the system's defaults */
        extern ULONG WinDefWCTab(void), WinDefCCTab(void);
        h = RL(sp + 2) == 0x77637462 ? WinDefWCTab() : WinDefCCTab();
        if (h && FindStandIn(h) < 0) AddStandIn(h, RL(sp + 2), 0);
        SetResErr(h ? noErr : resNotFound);
    }   /* 'WDEF' 0/1: the system's, callable (Microsoft Excel 4.0 gets it and calls it itself) */
    if (!h && SW(sp) == 0 && RL(sp + 2) == 0x7363726E && ScrBits != 8) { h = Scrn0(); if (h) SetResErr(noErr); }
    if (!h && RL(sp + 2) == 0x464F4E44) h = SysFOND(SW(sp));               /* 'FOND' of a font in the Font menu */
    if (!h && (RL(sp + 2) == 0x4E464E54 || RL(sp + 2) == 0x464F4E54)) h = SysFontRes(RL(sp + 2), SW(sp));   /* its 'NFNT'/'FONT' */
    if (h && RL(h) && RL(sp + 2) == 0x434F4445 && SW(sp) > 0)    /* CODE: for the logs */
        SegRegister(SW(sp), RL(h) + 4, MMGetHandleSize(h) - 4);
    if (TraceOn) Log("  GetResource '%s' %d -> %08lX\n", TypeStr(RL(sp + 2)), SW(sp), h);
    WL(sp + 6, h);
    return sp + 6;
}
static ULONG T_Get1Resource(Regs *r, ULONG sp)
{
    MacHandle h = Get(RL(sp + 2), SW(sp), 0, 1);
    if (!h && RL(sp + 2) == 0x43444546 && SW(sp) == 0) h = StdCDEFHandle();   /* 'CDEF' 0 (see GetResource) */
    if (!h && RL(sp + 2) == 0x57444546 && (SW(sp) == 0 || SW(sp) == 1)) { extern ULONG StdWDEFHandle(void); h = StdWDEFHandle(); SetResErr(noErr); }
    if (!h && RL(sp + 2) == 0x43444546 && SW(sp) == 1) { extern ULONG StdSBarHandle(void); h = StdSBarHandle(); SetResErr(noErr); }
    if (!h && RL(sp + 2) == 0x4D444546 && SW(sp) == 0) { extern ULONG StdMDEFHandle(void); h = StdMDEFHandle(); SetResErr(h ? noErr : resNotFound); }   /* 'MDEF' 0 */
    if (!h && SW(sp) == 0 && (RL(sp + 2) == 0x77637462 || RL(sp + 2) == 0x63637462)) {   /* 'wctb' 0, 'cctb' 0: the system's defaults */
        extern ULONG WinDefWCTab(void), WinDefCCTab(void);
        h = RL(sp + 2) == 0x77637462 ? WinDefWCTab() : WinDefCCTab();
        if (h && FindStandIn(h) < 0) AddStandIn(h, RL(sp + 2), 0);
        SetResErr(h ? noErr : resNotFound);
    }
    WL(sp + 6, h);
    return sp + 6;
}
MacHandle ResGetNamed(ResType type, UBYTE *name) { return Get(type, 0, name, 0); }
static ULONG T_GetNamedResource(Regs *r, ULONG sp)
{
    MacHandle h = Get(RL(sp + 4), 0, (UBYTE *)RL(sp), 0);
    if (TraceOn) Log("  GetNamedResource '%s' \"%.*s\" -> %08lX\n", TypeStr(RL(sp + 4)), (int)RB(RL(sp)), (char *)RL(sp) + 1, h);
    WL(sp + 8, h);
    return sp + 8;
}
static ULONG T_Get1NamedResource(Regs *r, ULONG sp)
{
    WL(sp + 8, Get(RL(sp + 4), 0, (UBYTE *)RL(sp), 1));
    return sp + 8;
}
/* A new or changed resource's data goes from its handle into the fork in memory, as WriteResource puts it
 * on the disk; WriteFork writes the file later. ResEdit's AddResource, WriteResource, DetachResource left
 * its preferences with empty resources, and SuperPaint's too: "damaged" at the next start. 0 = no memory */
static int StoreRes(RFile *f, RRef *r)
{
    ULONG len, end;
    if (!r->h || !RL(r->h) || (r->off != ~0UL && !(r->attrs & 0x02))) return 1;
    len = MMGetHandleSize(r->h);
    if (r->off == ~0UL || len > r->len) {
        if (f->used < f->bufsize) f->used = f->bufsize;
        if (f->used < 16) f->used = 16;
        if (f->cap < f->bufsize) f->cap = f->bufsize;
        end = (f->used + 3) & ~3UL;
        if (end + len > f->cap || !f->buf) {
            ULONG cap = end + len + (end + len) / 4 + 1024;
            UBYTE *nb = AllocVec(cap, MEMF_ANY | MEMF_CLEAR);
            if (!nb) return 0;
            if (f->buf) { memcpy(nb, f->buf, f->used < f->cap ? f->used : f->cap); FreeVec(f->buf); }
            f->buf = nb; f->cap = cap;
        }
        r->off = end;
        f->used = end + len;
    }
    memcpy(f->buf + r->off, (void *)RL(r->h), len);
    r->len = len;
    r->attrs &= ~0x02;
    f->changed = 1;
    return 1;
}
static ULONG T_ReleaseResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (!rr) { SetResErr(resNotFound); return sp + 4; }
    StoreRes(f, rr);
    if (rr->off != ~0UL) {          /* keep added resources (no memory to store one) */
        MMDisposeHandle(rr->h);
        rr->h = 0;
        MapSetH(f, rr);
    }
    SetResErr(noErr);
    return sp + 4;
}
/* DisposeMenu of a menu from GetMenu: the handle is a resource - the map lets go of it, so the next
 * GetMenu reads the MENU afresh (Photoshop 4.0's popup CDEF disposes its menu; the Save dialog's 9
 * formats were still in MENU 10000 when the Open dialog added its 13). 0 = not a resource. */
int ResDisposeHandle(ULONG h)
{
    RFile *f;
    RRef *rr = h ? ByHandle(h, &f) : 0;
    if (!rr) return 0;
    StoreRes(f, rr);
    MMSetFlags(rr->h, 0, MPF_RSRC);
    MMDisposeHandle(rr->h);
    rr->h = 0;
    MapSetH(f, rr);
    return 1;
}
static ULONG T_DetachResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (!rr) {
        Log("DetachResource $%08lX: not a resource (-192)%s\n", RL(sp), FindStandIn(RL(sp)) >= 0 ? " - a system stand-in" : "");
        SetResErr(resNotFound); return sp + 4;
    }
    StoreRes(f, rr);
    MMSetFlags(rr->h, 0, MPF_RSRC);
    rr->h = 0;
    MapSetH(f, rr);
    SetResErr(noErr);
    return sp + 4;
}
static ULONG T_LoadResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (!rr) { SetResErr(resNotFound); return sp + 4; }
    SetResErr(LoadRef(rr, f) ? noErr : memFullErr);
    return sp + 4;
}
static ULONG T_HomeResFile(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    WW(sp + 4, rr ? f->refnum : -1);
    SetResErr(rr ? noErr : resNotFound);
    return sp + 4;
}
/* RsrcMapEntry(h): LONG - where the resource's entry lies in its file's map (from the map's start), 0 if
 * it is no resource. ClarisDraw's check of its own resources reads it; the stub's 0 called the program
 * "modified by a virus" and left it without its menus and documents */
static ULONG T_RsrcMapEntry(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    ULONG e = rr ? MapEntry(f, rr) : 0;
    WL(sp + 4, e && f->maph && RL(f->maph) ? e - RL(f->maph) : 0);
    SetResErr(e ? noErr : resNotFound);
    return sp + 4;
}
static ULONG T_CurResFile(Regs *r, ULONG sp)
{
    WW(sp, NumFiles ? Files[Cur].refnum : 0);
    return sp;
}
static int SysCur;                          /* UseResFile(0): the System file is the current one */
static ULONG T_UseResFile(Regs *r, ULONG sp)
{
    int i = FileIndex(SW(sp));
    SysCur = SW(sp) == 0;
    if (SW(sp) == 0) i = 0;                 /* the System file: use the bottom of the chain */
    if (i < 0) SetResErr(resFNotFound);
    else { Cur = i; WW(LM_CurMap, Files[i].refnum); SetResErr(noErr); }
    return sp + 2;
}
static ULONG T_ResError(Regs *r, ULONG sp) { WW(sp, RW(LM_ResErr)); return sp; }
static ULONG T_SetResLoad(Regs *r, ULONG sp) { WB(LM_ResLoad, RB(sp) ? 1 : 0); return sp + 2; }
static ULONG T_SizeResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (!rr && FindStandIn(RL(sp)) >= 0) { WL(sp + 4, MMGetHandleSize(RL(sp))); SetResErr(noErr); return sp + 4; }
    WL(sp + 4, rr ? (rr->off == ~0UL ? MMGetHandleSize(rr->h) : rr->len) : (ULONG)-1);
    SetResErr(rr ? noErr : resNotFound);
    return sp + 4;
}
static ULONG T_GetResInfo(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp + 12), &f);
    int si = rr ? -1 : FindStandIn(RL(sp + 12));
    if (si >= 0) {                              /* a System-file stand-in: no name */
        if (RL(sp)) WB(RL(sp), 0);
        if (RL(sp + 4)) WL(RL(sp + 4), StandIn[si].type);
        if (RL(sp + 8)) WW(RL(sp + 8), StandIn[si].id);
        SetResErr(noErr);
        return sp + 16;
    }
    if (!rr) { SetResErr(resNotFound); return sp + 16; }
    if (RL(sp)) memcpy((void *)RL(sp), rr->name, rr->name[0] + 1);
    if (RL(sp + 4)) WL(RL(sp + 4), rr->type);
    if (RL(sp + 8)) WW(RL(sp + 8), rr->id);
    SetResErr(noErr);
    return sp + 16;
}
static ULONG T_GetResAttrs(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    WW(sp + 4, rr ? rr->attrs : 0);
    SetResErr(rr ? noErr : resNotFound);
    return sp + 4;
}
/* the name of the idx'th (from 1) resource of type t down the chain, 0 past the end (InsertResMenu) */
const UBYTE *ResIndName(ResType t, int idx)
{
    int i, j, n = 0;
    for (i = Cur; i >= 0; i = Below(i))
        for (j = 0; j < Files[i].nrefs; j++)
            if (Files[i].refs[j].type == t && ++n == idx) return Files[i].refs[j].name;
    return 0;
}
static int Count(ResType t, int one);
/* how many resources of a type the program has (main.c: which build of a program this is) */
int ResCount1(ResType t) { return Count(t, 1); }
static int Count(ResType t, int one)
{
    int i, j, n = 0;
    for (i = Cur; i >= 0; i = Below(i)) {
        for (j = 0; j < Files[i].nrefs; j++)
            if (Files[i].refs[j].type == t) n++;
        if (one) break;
    }
    return n;
}
static ULONG T_CountResources(Regs *r, ULONG sp) { WW(sp + 4, Count(RL(sp), 0)); SetResErr(noErr); return sp + 4; }
static ULONG T_Count1Resources(Regs *r, ULONG sp) { WW(sp + 4, Count(RL(sp), 1)); SetResErr(noErr); return sp + 4; }
/* the distinct resource types of the current file (one) or of the chain from it down, in order */
static int TypeList(ResType *out, int max, int one)
{
    int i, j, k, n = 0;
    for (i = Cur; i >= 0; i = Below(i)) {
        for (j = 0; j < Files[i].nrefs; j++) {
            ResType t = Files[i].refs[j].type;
            for (k = 0; k < n && out[k] != t; k++) ;
            if (k == n && n < max) out[n++] = t;
        }
        if (one) break;
    }
    return n;
}
/* CountTypes / Count1Types: INTEGER; GetIndType / Get1IndType(VAR theType, index): four NULs past the
 * end (ResEdit lists a file's types with them) */
static ULONG T_CountTypes(Regs *r, ULONG sp) { ResType l[512]; WW(sp, TypeList(l, 512, 0)); SetResErr(noErr); return sp; }
static ULONG T_Count1Types(Regs *r, ULONG sp) { ResType l[512]; WW(sp, TypeList(l, 512, 1)); SetResErr(noErr); return sp; }
static ULONG IndType(ULONG sp, int one)
{
    ResType l[512];
    int n = TypeList(l, 512, one), idx = SW(sp);
    WL(RL(sp + 2), idx >= 1 && idx <= n ? l[idx - 1] : 0);
    SetResErr(idx >= 1 && idx <= n ? noErr : resNotFound);
    return sp + 6;
}
static ULONG T_GetIndType(Regs *r, ULONG sp) { return IndType(sp, 0); }
static ULONG T_Get1IndType(Regs *r, ULONG sp) { return IndType(sp, 1); }
static MacHandle GetInd(ResType t, int idx, int one)
{
    int i, j, n = 0;
    for (i = Cur; i >= 0; i = Below(i)) {
        for (j = 0; j < Files[i].nrefs; j++)
            if (Files[i].refs[j].type == t && ++n == idx) {
                RRef *rr = &Files[i].refs[j];
                if (RB(LM_ResLoad)) LoadRef(rr, &Files[i]);
                else if (!rr->h && (rr->h = MMNewEmptyHandle())) { MMSetFlags(rr->h, MPF_RSRC, 0); MapSetH(&Files[i], rr); }   /* ResLoad off: an empty handle, as GetResource
                                                                 * gives (ClarisWorks 2.1 sizes its CODE through
                                                                 * them; nil made it "modified by a virus") */
                SetResErr(noErr);
                return rr->h;
            }
        if (one) break;
    }
    SetResErr(resNotFound);
    return 0;
}
/* GetIndResource also finds the System file's resources, after the program's own. The system's definition
 * procedures exist here as stand-ins: Microsoft Excel 4.0 takes GetIndResource('MDEF', 1) as the menu
 * definition its own MDEF passes every message to (nil: a call through address 0 at the first
 * mouse-down in the menu bar). */
static ULONG T_GetIndResource(Regs *r, ULONG sp)
{
    extern int TraceOn;
    ULONG type = RL(sp + 2), h = GetInd(type, SW(sp), 0);
    if (!h && SW(sp) >= 1 && !GetInd(type, 1, 0) ? SW(sp) == 1 : 0) {
        extern ULONG StdMDEFHandle(void), StdWDEFHandle(void), StdSBarHandle(void);
        if (type == 0x4D444546) h = StdMDEFHandle();            /* 'MDEF' */
        else if (type == 0x57444546) h = StdWDEFHandle();       /* 'WDEF' */
        else if (type == 0x43444546) h = StdSBarHandle();       /* 'CDEF' */
        if (h) SetResErr(noErr);
    }
    if (TraceOn) Log("  GetIndResource '%c%c%c%c' %d -> %08lX\n", (int)(type >> 24), (int)(type >> 16 & 255), (int)(type >> 8 & 255), (int)(type & 255), SW(sp), h);
    WL(sp + 6, h);
    return sp + 6;
}
/* Get1IndResource with the System file current (UseResFile(0)): the system's definition procedures, as
 * above. Microsoft Excel 5.0 gets the system MDEF and MBDF this way; given the program's own 'MDEF'
 * (a JMP it never fills in) its menu definition jumped to address 0 at the first click in the menu bar */
static ULONG T_Get1IndResource(Regs *r, ULONG sp)
{
    ULONG type = RL(sp + 2), h = 0;
    if (SysCur && SW(sp) == 1) {
        extern ULONG StdMDEFHandle(void), StdWDEFHandle(void), StdCDEFHandle(void), StdMBDFHandle(void);
        if (type == 0x4D444546) h = StdMDEFHandle();            /* 'MDEF' */
        else if (type == 0x4D424446) h = StdMBDFHandle();       /* 'MBDF' */
        else if (type == 0x57444546) h = StdWDEFHandle();       /* 'WDEF' */
        else if (type == 0x43444546) h = StdCDEFHandle();       /* 'CDEF' */
        if (h) SetResErr(noErr);
    }
    if (!h) h = GetInd(type, SW(sp), 1);
    WL(sp + 6, h);
    return sp + 6;
}

static ULONG T_OpenResFile(Regs *r, ULONG sp)
{
    UBYTE *pn = (UBYTE *)RL(sp);
    char name[64], path[300];
    int n = pn[0] < 63 ? pn[0] : 63, ref;
    memcpy(name, pn + 1, n);
    name[n] = 0;
    if (memchr(pn + 1, ':', pn[0]))             /* a Mac path (X-Wing: ":X-Wing Data:X-Wing Patches") */
        FileMacPath((ULONG)pn, path, sizeof path - 6, name);
    else { strcpy(path, AppDir); AddPart(path, name, sizeof path - 6); }
    strcat(path, ".rsrc");
    ref = ResOpenFork(path, name);
    WW(sp + 4, ref ? ref : -1);
    SetResErr(ref ? noErr : fnfErr);
    return sp + 4;
}
/* write file i's resource fork back to "<name>.rsrc" if anything in it changed: the standard layout
 * (256-byte header area, data, map with type list, reference lists and names). Resource data comes
 * from the handle when it is loaded, otherwise from the fork as it was read. The application's own
 * fork (index 0) is never written: the original program stays as it was. */
static void PutBE32(UBYTE *p, ULONG v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void PutBE16(UBYTE *p, UWORD v) { p[0] = v >> 8; p[1] = v; }
static int WriteFork(int i)
{
    RFile *f = &Files[i];
    ULONG dlen = 0, nlen = 0, ntypes = 0, mlen, total, k, j, t;
    ResType types[256];
    UBYTE *nb, *map, *tl, *rl, *names, *d;
    BPTR fh;
    if (!f->changed) return 1;
    if (i == 0) { Log("UpdateResFile: the application's own resources are not written back\n"); f->changed = 0; return 1; }
    for (k = 0; k < (ULONG)f->nrefs; k++) {
        RRef *r = &f->refs[k];
        ULONG len = r->h && RL(r->h) ? MMGetHandleSize(r->h) : (r->off != ~0UL ? r->len : 0);
        dlen += 4 + len;
        if (r->name[0]) nlen += r->name[0] + 1;
        for (t = 0; t < ntypes && types[t] != r->type; t++) ;
        if (t == ntypes && ntypes < 256) types[ntypes++] = r->type;
    }
    mlen = 28 + 2 + ntypes * 8 + f->nrefs * 12 + nlen;
    total = 256 + dlen + mlen;
    nb = AllocVec(total, MEMF_ANY | MEMF_CLEAR);
    if (!nb) return 0;
    PutBE32(nb, 256); PutBE32(nb + 4, 256 + dlen); PutBE32(nb + 8, dlen); PutBE32(nb + 12, mlen);
    map = nb + 256 + dlen;
    memcpy(map, nb, 16);                                /* copy of the header */
    PutBE16(map + 22, f->attrs);
    PutBE16(map + 24, 28);                              /* type list offset */
    PutBE16(map + 26, 28 + 2 + ntypes * 8 + f->nrefs * 12);    /* name list offset (from map) */
    tl = map + 28;
    PutBE16(tl, ntypes ? ntypes - 1 : 0xFFFF);
    rl = tl + 2 + ntypes * 8;
    names = map + 28 + 2 + ntypes * 8 + f->nrefs * 12;
    d = nb + 256;
    nlen = 0;
    for (t = 0; t < ntypes; t++) {
        ULONG cnt = 0;
        UBYTE *te = tl + 2 + t * 8;
        PutBE32(te, types[t]);
        PutBE16(te + 6, rl - tl);
        for (k = 0; k < (ULONG)f->nrefs; k++) {
            RRef *r = &f->refs[k];
            ULONG len;
            const UBYTE *src;
            if (r->type != types[t]) continue;
            if (r->h && RL(r->h)) { len = MMGetHandleSize(r->h); src = (const UBYTE *)RL(r->h); }
            else if (r->off != ~0UL) { len = r->len; src = f->buf + r->off; }
            else { len = 0; src = 0; }
            PutBE16(rl, r->id);
            if (r->name[0]) {
                PutBE16(rl + 2, nlen);
                memcpy(names + nlen, r->name, r->name[0] + 1);
                nlen += r->name[0] + 1;
            } else PutBE16(rl + 2, 0xFFFF);
            rl[4] = r->attrs & ~0x02;                   /* (resChanged is not stored) */
            rl[5] = (d - (nb + 256)) >> 16; rl[6] = (d - (nb + 256)) >> 8; rl[7] = d - (nb + 256);
            PutBE32(d, len);
            if (len) memcpy(d + 4, src, len);
            d += 4 + len;
            rl += 12;
            cnt++;
        }
        PutBE16(te + 4, cnt - 1);
    }
    fh = Open((STRPTR)f->path, MODE_NEWFILE);
    if (!fh) { Log("UpdateResFile: cannot write %s\n", f->path); FreeVec(nb); return 0; }
    if (Write(fh, nb, total) != (LONG)total) { Close(fh); Log("UpdateResFile: write error on %s\n", f->path); FreeVec(nb); return 0; }
    Close(fh);
    /* the written fork is now the one in memory: unloaded resources point into it */
    {
        UBYTE *m2 = nb + 256 + dlen, *tl2 = m2 + 28;
        for (t = 0; t < ntypes; t++) {
            UBYTE *te = tl2 + 2 + t * 8, *re = tl2 + BE16(te + 6);
            ULONG n = BE16(te + 4) + 1;
            for (j = 0; j < n; j++, re += 12) {
                WORD id = (WORD)BE16(re);
                for (k = 0; k < (ULONG)f->nrefs; k++) {
                    RRef *r = &f->refs[k];
                    if (r->type == BE32(te) && r->id == id) {
                        r->off = 256 + (BE32(re + 4) & 0xFFFFFF) + 4;
                        r->len = BE32(nb + r->off - 4);
                        r->attrs &= ~0x02;
                        break;
                    }
                }
            }
        }
    }
    if (f->buf) FreeVec(f->buf);
    f->buf = nb;
    f->bufsize = f->used = f->cap = total;
    f->changed = 0;
    Log("UpdateResFile: wrote %s (%ld resources, %ld bytes)\n", f->path, (long)f->nrefs, (long)total);
    return 1;
}

static ULONG T_CloseResFile(Regs *r, ULONG sp)
{
    int i = FileIndex(SW(sp));
    if (i > 0) {                       /* (never the application) */
        int b = Below(i);
        WriteFork(i);                  /* the Mac writes a changed fork when it is closed */
        ChainRemove(i);
        if (Cur == i) Cur = b >= 0 ? b : Chain[0];
        WW(LM_CurMap, Files[Cur].refnum);
        /* the slot is free again (it never was: after 8 files no more opened - Photoshop 4.0 opens and
         * closes each of its plug-ins). The resource handles stay, as the program may still hold them. */
        if (Files[i].buf) FreeVec(Files[i].buf);
        free(Files[i].refs);
        Files[i].buf = 0; Files[i].refs = 0; Files[i].nrefs = Files[i].maxrefs = 0;
        Files[i].refnum = 0; Files[i].path[0] = 0; Files[i].changed = 0;
    }
    SetResErr(noErr);
    return sp + 2;
}

static ULONG T_ChangedResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (rr) { f->changed = 1; rr->attrs |= 0x02; }
    SetResErr(rr ? noErr : resNotFound);
    return sp + 4;
}
/* at most one write per file every 5 s: Warcraft writes its Temp file after every resource it adds
 * (65 times in 90 s, the whole file growing to 800 KB), through WriteResource and UpdateResFile.
 * A pending change goes out with the next call after that, with CloseResFile, and when Execintosh quits. */
static int SoonWrite(int i)
{
    static ULONG last[MAXFILES];
    if (!Files[i].changed || RL(LM_Ticks) - last[i] < 300) return 1;
    last[i] = RL(LM_Ticks);
    return WriteFork(i);
}
static ULONG T_WriteResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (rr && !StoreRes(f, rr)) { SetResErr(memFullErr); return sp + 4; }
    SetResErr(rr ? (SoonWrite(f - Files) ? noErr : ioErr) : resNotFound);
    return sp + 4;
}
static ULONG T_UpdateResFile(Regs *r, ULONG sp)
{
    int i = FileIndex(SW(sp));
    SetResErr(i < 0 ? resFNotFound : SoonWrite(i) ? noErr : ioErr);
    return sp + 2;
}

static ULONG T_AddResource(Regs *r, ULONG sp)
{
    RFile *f = &Files[Cur];
    RRef *rr;
    UBYTE *nm = (UBYTE *)RL(sp);
    if (!NumFiles || !RL(sp + 10)) { SetResErr(addResFailed); return sp + 14; }
    if (f->nrefs == f->maxrefs) {
        f->maxrefs = f->maxrefs ? f->maxrefs * 2 : 32;
        f->refs = realloc(f->refs, f->maxrefs * sizeof(RRef));
    }
    rr = &f->refs[f->nrefs++];
    rr->type = RL(sp + 6);
    rr->id = SW(sp + 4);
    rr->attrs = 0x02;
    rr->name[0] = 0;
    if (nm) memcpy(rr->name, nm, nm[0] + 1);
    rr->off = ~0UL;
    rr->len = 0;
    rr->h = RL(sp + 10);
    MMSetFlags(rr->h, MPF_RSRC, 0);
    f->changed = 1;
    SetResErr(noErr);
    return sp + 14;
}
static ULONG T_RmveResource(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp), &f);
    if (!rr) { SetResErr(rmvResFailed); return sp + 4; }
    MMSetFlags(rr->h, 0, MPF_RSRC);
    *rr = f->refs[--f->nrefs];
    f->changed = 1;
    SetResErr(noErr);
    return sp + 4;
}
static ULONG T_SetResAttrs(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp + 2), &f);
    if (rr) rr->attrs = RB(sp + 1);
    SetResErr(rr ? noErr : resNotFound);
    return sp + 6;
}
static ULONG T_SetResInfo(Regs *r, ULONG sp)
{
    RFile *f;
    RRef *rr = ByHandle(RL(sp + 6), &f);
    UBYTE *nm = (UBYTE *)RL(sp);
    if (rr) { rr->id = SW(sp + 4); if (nm) memcpy(rr->name, nm, nm[0] + 1); f->changed = 1; }
    SetResErr(rr ? noErr : resNotFound);
    return sp + 10;
}
static ULONG T_UniqueID(Regs *r, ULONG sp)
{
    RFile *f;
    WORD id = 128;
    while (Find(RL(sp), id, 0, 0, &f)) id++;
    WW(sp + 4, id);
    return sp + 4;
}

/* ResourceDispatch ($A822), selector in d0: 1 ReadPartialResource(h, offset, buffer, count),
 * 2 WritePartialResource(h, offset, buffer, count), 3 SetResourceSize(h, size). SimCity 2000 reads its
 * 989 KB tile set ('TSET' 1, ResLoad off) in 16 KB pieces. The fork is in memory, so these copy. */
static ULONG T_ResourceDispatch(Regs *r, ULONG sp)
{
    UWORD sel = r->d[0] & 0xFFFF;
    RFile *f;
    RRef *rr;
    if (sel == 1 || sel == 2) {
        ULONG count = RL(sp), buf = RL(sp + 4), off = RL(sp + 8);
        UBYTE *src = 0;
        ULONG len = 0;
        rr = ByHandle(RL(sp + 12), &f);
        if (!rr) { SetResErr(resNotFound); return sp + 16; }
        if (rr->off != ~0UL) { src = f->buf + rr->off; len = rr->len; }
        else if (rr->h && RL(rr->h)) { src = (UBYTE *)RL(rr->h); len = MMGetHandleSize(rr->h); }
        if (!src || off > len || count > len - off) { SetResErr(-188 /* inputOutOfBounds */); return sp + 16; }
        if (sel == 1) memcpy((void *)buf, src + off, count);
        else {
            memcpy(src + off, (void *)buf, count);
            if (rr->h && RL(rr->h) && (UBYTE *)RL(rr->h) != src && MMGetHandleSize(rr->h) >= off + count)
                memcpy((UBYTE *)RL(rr->h) + off, (void *)buf, count);   /* a loaded copy too */
            f->changed = 1;
        }
        SetResErr(noErr);
        return sp + 16;
    }
    if (sel == 3) {                                     /* SetResourceSize(h, size): with ChangedResource/Write */
        rr = ByHandle(RL(sp + 4), &f);
        if (rr && rr->h && RL(rr->h)) SetResErr(MMSetHandleSize(rr->h, RL(sp)) ? memFullErr : noErr);
        else SetResErr(rr ? noErr : resNotFound);
        return sp + 8;
    }
    Fatal("ResourceDispatch selector %d not implemented", sel);
    return sp;
}

void ResInstallTraps(void)
{
    SetTB(0xA822, T_ResourceDispatch);
    SetTB(0xA9AB, T_AddResource);
    SetTB(0xA9AD, T_RmveResource);
    SetTB(0xA9A7, T_SetResAttrs);
    SetTB(0xA9A9, T_SetResInfo);
    SetTB(0xA9C1, T_UniqueID);
    SetTB(0xA810, T_UniqueID);          /* Unique1ID */
    SetTB(0xA9A0, T_GetResource);
    SetTB(0xA81F, T_Get1Resource);
    SetOS(0xA0FC, T_ResourceStub);
    SetTB(0xA9A1, T_GetNamedResource);
    SetTB(0xA820, T_Get1NamedResource);
    SetTB(0xA9A3, T_ReleaseResource);
    SetTB(0xA992, T_DetachResource);
    SetTB(0xA9A2, T_LoadResource);
    SetTB(0xA9A4, T_HomeResFile);
    SetTB(0xA9C5, T_RsrcMapEntry);
    SetTB(0xA994, T_CurResFile);
    SetTB(0xA998, T_UseResFile);
    SetTB(0xA9AF, T_ResError);
    SetTB(0xA99B, T_SetResLoad);
    SetTB(0xA9A5, T_SizeResource);
    SetTB(0xA821, T_SizeResource);          /* MaxSizeRsrc */
    SetTB(0xA9A8, T_GetResInfo);
    SetTB(0xA9A6, T_GetResAttrs);
    SetTB(0xA99C, T_CountResources);
    SetTB(0xA80D, T_Count1Resources);
    SetTB(0xA99E, T_CountTypes);
    SetTB(0xA81C, T_Count1Types);
    SetTB(0xA99F, T_GetIndType);
    SetTB(0xA80F, T_Get1IndType);
    SetTB(0xA99D, T_GetIndResource);
    SetTB(0xA80E, T_Get1IndResource);
    SetTB(0xA997, T_OpenResFile);
    SetTB(0xA99A, T_CloseResFile);
    SetTB(0xA9AA, T_ChangedResource);
    SetTB(0xA9B0, T_WriteResource);
    SetTB(0xA999, T_UpdateResFile);
}

void ResCleanup(void)
{
    int i;
    for (i = 0; i < NumFiles; i++) {
        WriteFork(i);                  /* quitting closes every resource file, as on the Mac */
        if (Files[i].buf) FreeVec(Files[i].buf);
        free(Files[i].refs);
    }
    NumFiles = 0;
}
