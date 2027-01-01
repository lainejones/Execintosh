/* mem.c - Execintosh: Memory Manager. One application zone in a block of Amiga memory, laid out like a
 * Mac 32-bit zone: blocks with a 12-byte header, relocatable blocks reached through master
 * pointers. Blocks never move except when SetHandleSize grows an unlocked handle that cannot grow
 * in place (the Mac would move it too). There is no compaction; purgeable handles are purged when
 * memory runs out. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

#define HDR        12
#define TAG_FREE   0x00
#define TAG_NONREL 0x40
#define TAG_REL    0x80
#define MINSPLIT   32
#define ZONEHDR    64          /* Zone record (52 bytes) + a little */
#define MPBLOCK    64          /* master pointers per MoreMasters */
#define MPLINK(h)  RL((h) + MPBLOCK * 4)   /* a free master pointer's link: in the second half of its block */
#define GRAVESIZE  8192        /* what a disposed handle points at (see MoreMasters) */

ULONG HeapLo, HeapHi;
static ULONG HeapAlloc;        /* size of the Amiga allocation */
static ULONG FreeList;         /* first free block (header address), sorted by address */
static ULONG FreeMPs;          /* free master pointers, chained through MPLINK */
static ULONG Grave;            /* the zone's block for disposed handles to point at */
static ULONG FirstBlock;
static ULONG Zone, ZoneHi;     /* the zone being worked on (see Use) */

/* zones: the application zone plus any the program makes with InitZone (often inside a block of
 * the application zone); the working state above is loaded from here by Use() */
typedef struct { ULONG base, hi, first, freelist, freemps, grave; } ZoneSt;
static ZoneSt Zs[8];
static int NZ, CurZ = -1;
static void Use(int i)
{
    if (i == CurZ) return;
    if (CurZ >= 0) { Zs[CurZ].freelist = FreeList; Zs[CurZ].freemps = FreeMPs; Zs[CurZ].grave = Grave; }
    CurZ = i;
    Zone = Zs[i].base; ZoneHi = Zs[i].hi; FirstBlock = Zs[i].first;
    FreeList = Zs[i].freelist; FreeMPs = Zs[i].freemps; Grave = Zs[i].grave;
}
static int ZoneIdx(ULONG a)                   /* innermost zone containing a, or -1 */
{
    int i, best = -1;
    for (i = 0; i < NZ; i++)
        if (a >= Zs[i].base && a < Zs[i].hi && (best < 0 || Zs[i].hi - Zs[i].base < Zs[best].hi - Zs[best].base))
            best = i;
    return best;
}
static int UseFor(ULONG a) { int i = ZoneIdx(a); if (i < 0) return 0; Use(i); return 1; }
static void UseCur(void) { int i = ZoneIdx(RL(LM_TheZone)); Use(i < 0 ? 0 : i); }

#define B_TAG(b)    RB(b)
#define B_FLAGS(b)  RB((b) + 1)
#define B_SIZEC(b)  RB((b) + 3)
#define B_SIZE(b)   RL((b) + 4)
#define B_LINK(b)   RL((b) + 8)       /* rel: handle - zone; nonrel: zone; free: next free */

static void SetMemErr(WORD e) { WW(LM_MemErr, e); }

static ULONG RoundUp(ULONG n) { return (n + 3) & ~3UL; }
/* PowerPC programs: a little room after each pointer block. The Memory Manager of their Macs left some, and Command & Conquer
 * writes one long word past the end of its movie record ($A4 bytes): here that was the next block's header */
extern int PpcOn;
#define SLACK(tag) (PpcOn && (tag) == TAG_NONREL ? 16 : 0)

static void FreeInsert(ULONG b)
{
    ULONG prev = 0, cur = FreeList;
    B_TAG(b) = TAG_FREE;
    while (cur && cur < b) { prev = cur; cur = B_LINK(cur); }
    /* merge with the next block */
    if (cur && b + B_SIZE(b) == cur) {
        B_SIZE(b) += B_SIZE(cur);
        cur = B_LINK(cur);
    }
    B_LINK(b) = cur;
    if (prev) {
        if (prev + B_SIZE(prev) == b) {             /* merge with the previous block */
            B_SIZE(prev) += B_SIZE(b);
            B_LINK(prev) = B_LINK(b);
        } else
            B_LINK(prev) = b;
    } else
        FreeList = b;
}

static ULONG Largest(ULONG *total)
{
    ULONG b, big = 0, sum = 0;
    for (b = FreeList; b; b = B_LINK(b)) {
        sum += B_SIZE(b);
        if (B_SIZE(b) > big) big = B_SIZE(b);
    }
    if (total) *total = sum > HDR ? sum - HDR : 0;
    return big > HDR ? big - HDR : 0;
}

static int PurgeSome(void)
{
    ULONG b = FirstBlock, n = 0;
    while (b < ZoneHi) {
        ULONG sz = B_SIZE(b);
        if (B_TAG(b) == TAG_REL && (B_FLAGS(b) & (MPF_PURGE | MPF_LOCK)) == MPF_PURGE) {
            ULONG h = Zone + B_LINK(b);
            WL(h, 0);
            FreeInsert(b);
            n++;
            b = FirstBlock;                          /* list changed; start again */
            continue;
        }
        b += sz;
    }
    return n;
}

/* returns the block header */
static ULONG BlockAlloc(ULONG logical, UBYTE tag)
{
    ULONG need = RoundUp(logical) + SLACK(tag) + HDR, prev, b;
    int tries;
    if (need < 16) need = 16;
    for (tries = 0; tries < 2; tries++) {
        prev = 0;
        for (b = FreeList; b; prev = b, b = B_LINK(b)) {
            ULONG sz = B_SIZE(b), next = B_LINK(b);
            if (sz < need) continue;
            if (sz - need >= MINSPLIT) {
                ULONG rest = b + need;
                B_TAG(rest) = TAG_FREE;
                B_SIZE(rest) = sz - need;
                B_LINK(rest) = next;
                next = rest;
                sz = need;
            }
            if (prev) B_LINK(prev) = next; else FreeList = next;
            B_TAG(b) = tag;
            B_FLAGS(b) = 0;
            RB(b + 2) = 0;
            B_SIZE(b) = sz;
            B_SIZEC(b) = sz - HDR - logical;
            B_LINK(b) = Zone;
            return b;
        }
        if (!PurgeSome()) break;
    }
    return 0;
}

/* A free master pointer does not hold the free list: a program that still uses a handle it disposed
 * (reads through it, or has the Toolbox write through it - a region, a TextEdit record) would follow
 * the list link into the other free master pointers and wreck the list. The links are in the second
 * half of each block of master pointers, and a free master pointer points at the "grave": a block of
 * the zone that is nobody's, so such reads and writes land there (up to GRAVESIZE bytes). On a Mac
 * they land in the freed block. */
static void MPFree(ULONG h) { MPLINK(h) = FreeMPs; FreeMPs = h; WL(h, Grave); }
static int MoreMasters(void)
{
    ULONG b, p;
    int i;
    if (!Grave) {
        ULONG gs = ZoneHi - Zone >= 64 * GRAVESIZE ? GRAVESIZE : 256;   /* (a small zone the program made itself) */
        b = BlockAlloc(gs, TAG_NONREL);
        if (!b) return 0;
        Grave = b + HDR;
        memset((void *)Grave, 0, gs);
    }
    b = BlockAlloc(MPBLOCK * 8, TAG_NONREL);
    if (!b) return 0;
    p = b + HDR;
    for (i = 0; i < MPBLOCK; i++) MPFree(p + i * 4);
    return 1;
}

static ULONG NewMP(void)
{
    ULONG h;
    if (!FreeMPs && !MoreMasters()) return 0;
    h = FreeMPs;
    FreeMPs = MPLINK(h);
    WL(h, 0);
    return h;
}

MacHandle MMNewEmptyHandle(void) { ULONG h; UseCur(); h = NewMP(); SetMemErr(h ? noErr : memFullErr); return h; }

static int ValidPtr(ULONG p) { return UseFor(p) && p >= FirstBlock + HDR && p < ZoneHi; }
static int ValidH(ULONG h) { return UseFor(h) && h >= FirstBlock && h < ZoneHi && !(h & 1); }
#define HBLOCK(h) (RL(h) - HDR)

/* the last heap events (new/dispose of handles and pointers, a handle moved by SetHandleSize) with
 * the trap and caller: a crash dump lists those touching an address (use-after-free hunting) */
#define MEVN 4096
static struct { ULONG addr, size, pc; UWORD trap; char what; } MEv[MEVN];
static int MEvPos;
static void MemEvent(char what, ULONG addr, ULONG size)
{
    extern void CurTrapInfo(UWORD *trap, ULONG *pc);
    int i = MEvPos++ % MEVN;
    MEv[i].what = what; MEv[i].addr = addr; MEv[i].size = size;
    CurTrapInfo(&MEv[i].trap, &MEv[i].pc);
}
void MemEventsAt(ULONG a)
{
    extern const char *TrapName(UWORD); extern const char *WhereIs(ULONG pc);
    int k, n = MEvPos < MEVN ? MEvPos : MEVN, shown = 0;
    for (k = 0; k < n; k++) {
        int i = (MEvPos - n + k) % MEVN;
        if (a >= MEv[i].addr && a < MEv[i].addr + (MEv[i].size ? MEv[i].size : 1)) {
            if (shown++ < 24) Log("  heap #%d %c $%08lX size %lu in %s at %s\n", MEvPos - n + k, MEv[i].what, MEv[i].addr, MEv[i].size, TrapName(MEv[i].trap), WhereIs(MEv[i].pc));
        }
    }
    Log("  (%d heap events touch $%08lX, of the last %d)\n", shown, a, n);
}

MacHandle MMNewHandle(ULONG size, int clear)
{
    ULONG h, b;
    UseCur();
    h = NewMP();
    if (!h) { SetMemErr(memFullErr); return 0; }
    b = BlockAlloc(size, TAG_REL);
    if (!b) { MPFree(h); SetMemErr(memFullErr); return 0; }
    B_LINK(b) = h - Zone;
    WL(h, b + HDR);
    if (clear) memset((void *)(b + HDR), 0, size);
    MemEvent('H', b + HDR, size);
    SetMemErr(noErr);
    return h;
}

/* is h a live handle? (its block is a relocatable block linking back to h, or it is empty and not
 * on the free master pointer list) - a second DisposeHandle must not corrupt the heap */
static int LiveH(ULONG h)
{
    ULONG p = RL(h);
    if (p) {
        ULONG b = p - HDR;
        return b >= FirstBlock && b < ZoneHi && B_TAG(b) == TAG_REL && B_LINK(b) == h - Zone;
    }
    return 1;                                       /* empty (a free one points at the grave) */
}
/* does h (valid, not empty) point at its own block? A disposed handle holds the link to the next free
 * master pointer instead: taking that for a block made HLock, HUnlock, DetachResource and the like change
 * a byte 11 below it - in another free master pointer, so the free list led into foreign memory
 * (Settlers II does this; the crash came later, in NewHandle) */
static int OwnBlock(ULONG h)
{
    ULONG b = RL(h) - HDR;
    return b >= FirstBlock && b < ZoneHi && B_TAG(b) == TAG_REL && B_LINK(b) == h - Zone;
}
static int DeadH(ULONG h, const char *what)
{
    static int n;
    if (RL(h) ? OwnBlock(h) : LiveH(h)) return 0;    /* (empty: not on the free master pointer list) */
    if (n++ < 10) { extern void CurTrapLog(const char *); Log("%s $%08lX: not a live handle (already disposed?), ignored\n", what, h); CurTrapLog("  by"); }
    SetMemErr(nilHandleErr);
    return 1;
}
/* the screen's colour table, PixMap and GDevice (qd.c): shared by every port and GWorld, so a
 * program that disposes a PixMap's pmTable and puts in its own (Photoshop 4.0 does it to the PixMaps
 * of its patterns) must not free them - a safeguard */
MacHandle MMNoDispose[3];
void MMDisposeHandle(MacHandle h)
{
    if (!ValidH(h)) { SetMemErr(nilHandleErr); return; }
    if (h == MMNoDispose[0] || h == MMNoDispose[1] || h == MMNoDispose[2]) {
        static int nd;
        if (nd++ < 4) Log("DisposeHandle $%08lX: the screen's own colour table/PixMap/GDevice, kept\n", h);
        SetMemErr(noErr);
        return;
    }
    if (!LiveH(h)) {
        static int nl;
        if (nl++ < 10) { extern void CurTrapLog(const char *); Log("DisposeHandle $%08lX: not a live handle (disposed twice?), ignored\n", h); CurTrapLog("  by"); }
        SetMemErr(nilHandleErr);
        return;
    }
    if (RL(h)) { MemEvent('h', RL(h), MMGetHandleSize(h)); FreeInsert(HBLOCK(h)); }
    MPFree(h);
    SetMemErr(noErr);
}

ULONG MMGetHandleSize(MacHandle h)
{
    ULONG b;
    if (!ValidH(h)) { SetMemErr(nilHandleErr); return 0; }
    if (!RL(h)) { SetMemErr(noErr); return 0; }
    if (DeadH(h, "GetHandleSize")) return 0;
    b = HBLOCK(h);
    SetMemErr(noErr);
    return B_SIZE(b) - HDR - B_SIZEC(b);
}

/* change the logical size of block b in place if possible */
static int Resize(ULONG b, ULONG size)
{
    ULONG need = RoundUp(size) + SLACK(B_TAG(b)) + HDR, sz = B_SIZE(b);
    if (need < 16) need = 16;
    if (need <= sz) {
        if (sz - need >= MINSPLIT) {
            ULONG rest = b + need;
            B_SIZE(rest) = sz - need;
            B_SIZE(b) = need;
            FreeInsert(rest);
            sz = need;
        }
        B_SIZEC(b) = sz - HDR - size;
        return 1;
    } else {
        /* grow into a free block right behind */
        ULONG nb = b + sz, prev = 0, f;
        for (f = FreeList; f && f != nb; prev = f, f = B_LINK(f)) ;
        if (f && sz + B_SIZE(f) >= need) {
            ULONG total = sz + B_SIZE(f), next = B_LINK(f);
            if (total - need >= MINSPLIT) {
                ULONG rest = b + need;
                B_TAG(rest) = TAG_FREE;
                B_SIZE(rest) = total - need;
                B_LINK(rest) = next;
                next = rest;
                total = need;
            }
            if (prev) B_LINK(prev) = next; else FreeList = next;
            B_SIZE(b) = total;
            B_SIZEC(b) = total - HDR - size;
            return 1;
        }
    }
    return 0;
}
/* what was copied may be code, and a 68040 or 68060 would run what its caches held for that place before. The Mac's
 * BlockMove, which all these calls use there, clears them. HyperCard runs XCMDs from a HandToHand copy (MacGhost on the
 * A4000: illegal instruction) */
static void CodeCopied(ULONG p, ULONG n) { if ((LONG)n > 0) CacheClearE((APTR)p, n, CACRF_ClearI | CACRF_ClearD); }

int MMSetHandleSize(MacHandle h, ULONG size)
{
    ULONG b, nb, old;
    if (!ValidH(h)) { SetMemErr(nilHandleErr); return nilHandleErr; }
    if (DeadH(h, "SetHandleSize")) return nilHandleErr;
    if (!RL(h)) {                                   /* empty handle: like ReallocateHandle */
        nb = BlockAlloc(size, TAG_REL);
        if (!nb) { SetMemErr(memFullErr); return memFullErr; }
        B_LINK(nb) = h - Zone;
        WL(h, nb + HDR);
        SetMemErr(noErr);
        return noErr;
    }
    b = HBLOCK(h);
    if (Resize(b, size)) { SetMemErr(noErr); return noErr; }
    if (B_FLAGS(b) & MPF_LOCK) { SetMemErr(memFullErr); return memFullErr; }
    nb = BlockAlloc(size, TAG_REL);
    if (!nb) { SetMemErr(memFullErr); return memFullErr; }
    old = B_SIZE(b) - HDR - B_SIZEC(b);
    memcpy((void *)(nb + HDR), (void *)(b + HDR), old); CodeCopied(nb + HDR, old);
    B_FLAGS(nb) = B_FLAGS(b);
    B_LINK(nb) = h - Zone;
    WL(h, nb + HDR);
    MemEvent('m', b + HDR, old); MemEvent('M', nb + HDR, size);
    FreeInsert(b);
    SetMemErr(noErr);
    return noErr;
}

MacPtr MMNewPtr(ULONG size, int clear)
{
    ULONG b;
    UseCur();
    b = BlockAlloc(size, TAG_NONREL);
    if (!b) { SetMemErr(memFullErr); return 0; }
    if (clear) memset((void *)(b + HDR), 0, size);
    MemEvent('P', b + HDR, size);
    SetMemErr(noErr);
    return b + HDR;
}

/* Small disposed pointers are kept out of the free list for a while (the last QUAR of them): Dark
 * Castle copies its data file's name into an 8-byte NewPtr, disposes it, and copies the name out of
 * it after the next call - which loaded a code segment. First fit put the 5 KB segment at exactly the
 * freed address (it had merged with the free space after it), the name was code, and the game quit
 * with "file not found". On the Mac small pointers sit low in the heap, away from where code goes, so
 * the bytes stay as they were for a while. */
#define QUAR 8
#define QUARMAX 64
static ULONG Quar[QUAR];
static int QuarN;
static void QuarRelease(ULONG b)
{
    int z = CurZ;
    if (B_TAG(b) != (TAG_FREE | 0x20)) return;       /* (its zone was reused meanwhile) */
    if (UseFor(b)) { FreeInsert(b); if (z >= 0) Use(z); }
}
void MMDisposePtr(MacPtr p)
{
    ULONG b;
    if (!ValidPtr(p) || B_TAG(p - HDR) != TAG_NONREL) { SetMemErr(memWZErr); return; }
    b = p - HDR;
    MemEvent('p', p, B_SIZE(b) - HDR);
    if (B_SIZE(b) - HDR <= QUARMAX) {
        int k = QuarN++ % QUAR;
        B_TAG(b) = TAG_FREE | 0x20;            /* not free yet, and no longer a valid pointer */
        if (Quar[k]) QuarRelease(Quar[k]);
        Quar[k] = b;
    } else
        FreeInsert(b);
    SetMemErr(noErr);
}

void MMSetFlags(MacHandle h, UBYTE set, UBYTE clr)
{
    if (!ValidH(h) || !RL(h)) { SetMemErr(nilHandleErr); return; }
    if (DeadH(h, "handle flags")) return;
    B_FLAGS(HBLOCK(h)) = (B_FLAGS(HBLOCK(h)) & ~clr) | set;
    SetMemErr(noErr);
}

UBYTE MMGetFlags(MacHandle h)
{
    if (!ValidH(h) || !RL(h)) { SetMemErr(nilHandleErr); return 0; }
    if (DeadH(h, "HGetState")) return 0;
    SetMemErr(noErr);
    return B_FLAGS(HBLOCK(h));
}

/* ---- traps ---- */

#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))

static void T_NewHandle(Regs *r, UWORD t) { r->a[0] = MMNewHandle(r->d[0], (t & 0x200) != 0); RES(r, SW(LM_MemErr)); }
static void T_DisposeHandle(Regs *r, UWORD t) { MMDisposeHandle(r->a[0]); RES(r, SW(LM_MemErr)); }
static void T_SetHandleSize(Regs *r, UWORD t) { RES(r, MMSetHandleSize(r->a[0], r->d[0])); }
static void T_GetHandleSize(Regs *r, UWORD t)
{
    ULONG n;
    if (ValidH(r->a[0]) && !RL(r->a[0])) {
        /* an empty handle (a resource got with ResLoad off, a purged block): the trap answers nilHandleErr
         * in D0, as on the Mac (AutoDoubler's GetResourceSizeOnDisk patch tests it) */
        SetMemErr(nilHandleErr);
        RES(r, nilHandleErr);
        return;
    }
    n = MMGetHandleSize(r->a[0]);
    RES(r, SW(LM_MemErr) ? SW(LM_MemErr) : (LONG)n);
}
static void T_NewPtr(Regs *r, UWORD t) { r->a[0] = MMNewPtr(r->d[0], (t & 0x200) != 0); RES(r, SW(LM_MemErr)); }
static void T_DisposePtr(Regs *r, UWORD t) { MMDisposePtr(r->a[0]); RES(r, SW(LM_MemErr)); }
static void T_GetPtrSize(Regs *r, UWORD t)
{
    ULONG p = r->a[0];
    if (!ValidPtr(p) || B_TAG(p - HDR) == TAG_FREE) { SetMemErr(memWZErr); RES(r, memWZErr); return; }
    SetMemErr(noErr);
    RES(r, B_SIZE(p - HDR) - HDR - B_SIZEC(p - HDR));
}
static void T_SetPtrSize(Regs *r, UWORD t)
{
    ULONG p = r->a[0];
    if (!ValidPtr(p) || B_TAG(p - HDR) != TAG_NONREL) { SetMemErr(memWZErr); RES(r, memWZErr); return; }   /* (a disposed pointer: Resize split a free block) */
    if (Resize(p - HDR, r->d[0])) { SetMemErr(noErr); RES(r, noErr); }
    else { SetMemErr(memFullErr); RES(r, memFullErr); }
}
static void T_HLock(Regs *r, UWORD t) { MMSetFlags(r->a[0], MPF_LOCK, 0); RES(r, SW(LM_MemErr)); }
static void T_HUnlock(Regs *r, UWORD t) { MMSetFlags(r->a[0], 0, MPF_LOCK); RES(r, SW(LM_MemErr)); }
static void T_HPurge(Regs *r, UWORD t) { MMSetFlags(r->a[0], MPF_PURGE, 0); RES(r, SW(LM_MemErr)); }
static void T_HNoPurge(Regs *r, UWORD t) { MMSetFlags(r->a[0], 0, MPF_PURGE); RES(r, SW(LM_MemErr)); }
static void T_HSetRBit(Regs *r, UWORD t) { MMSetFlags(r->a[0], MPF_RSRC, 0); RES(r, SW(LM_MemErr)); }
static void T_HClrRBit(Regs *r, UWORD t) { MMSetFlags(r->a[0], 0, MPF_RSRC); RES(r, SW(LM_MemErr)); }
static void T_HGetState(Regs *r, UWORD t)
{
    UBYTE f = MMGetFlags(r->a[0]);
    RES(r, SW(LM_MemErr) ? SW(LM_MemErr) : f);
}
static void T_HSetState(Regs *r, UWORD t) { MMSetFlags(r->a[0], r->d[0] & 0xE0, 0xE0); RES(r, SW(LM_MemErr)); }
static void T_Nop(Regs *r, UWORD t) { SetMemErr(noErr); RES(r, noErr); }
static void T_MoreMasters(Regs *r, UWORD t) { UseCur(); RES(r, MoreMasters() ? noErr : memFullErr); SetMemErr(r->d[0]); }
static void T_MaxMem(Regs *r, UWORD t) { UseCur(); r->a[0] = 0; RES(r, Largest(0)); SetMemErr(noErr); }
static void T_FreeMem(Regs *r, UWORD t) { UseCur(); ULONG tot; Largest(&tot); RES(r, tot); SetMemErr(noErr); }
static void T_CompactMem(Regs *r, UWORD t) { UseCur(); RES(r, Largest(0)); SetMemErr(noErr); }
static void T_PurgeMem(Regs *r, UWORD t) { UseCur(); PurgeSome(); SetMemErr(Largest(0) >= r->d[0] ? noErr : memFullErr); RES(r, SW(LM_MemErr)); }
static void T_ReserveMem(Regs *r, UWORD t) { UseCur(); SetMemErr(Largest(0) >= r->d[0] ? noErr : memFullErr); RES(r, SW(LM_MemErr)); }
static void T_PurgeSpace(Regs *r, UWORD t)
{
    UseCur();
    ULONG tot, big = Largest(&tot);
    r->a[0] = big;            /* contiguous */
    r->d[0] = tot;            /* total */
    SetMemErr(noErr);
}
static void T_GetZone(Regs *r, UWORD t) { r->a[0] = RL(LM_TheZone); RES(r, noErr); SetMemErr(noErr); }
static void T_SetZone(Regs *r, UWORD t) { WL(LM_TheZone, r->a[0] ? r->a[0] : RL(LM_ApplZone)); RES(r, noErr); SetMemErr(noErr); }
static void T_HandleZone(Regs *r, UWORD t)
{
    int i = ZoneIdx(r->a[0]);
    r->a[0] = Zs[i < 0 ? 0 : i].base;
    RES(r, noErr);
    SetMemErr(noErr);
}
/* InitZone(a0 = {startPtr, limitPtr, cMoreMasters.w, pGrowZone}): a new zone, made current */
static void T_InitZone(Regs *r, UWORD t)
{
    ULONG pb = r->a[0], start = (RL(pb) + 3) & ~3UL, lim = RL(pb + 4) & ~3UL, b;
    int i;
    if (NZ == 8 || lim < start + ZONEHDR + 64) { RES(r, memFullErr); SetMemErr(memFullErr); return; }
    i = NZ++;
    Zs[i].base = start; Zs[i].hi = lim; Zs[i].first = start + ZONEHDR; Zs[i].freelist = Zs[i].first; Zs[i].freemps = 0; Zs[i].grave = 0;
    memset((void *)start, 0, ZONEHDR);
    WL(start, lim);
    WW(start + 0x16, RW(pb + 8) ? RW(pb + 8) : MPBLOCK);
    b = Zs[i].first;
    B_TAG(b) = TAG_FREE; B_SIZE(b) = lim - b; B_LINK(b) = 0;
    WL(LM_TheZone, start);
    Use(i);
    MoreMasters();
    Log("InitZone: zone %d at $%08lX, %ld KB\n", i, start, (lim - start) / 1024);
    RES(r, noErr);
    SetMemErr(noErr);
}
static void T_RecoverHandle(Regs *r, UWORD t)
{
    ULONG p = r->a[0];
    if (ValidPtr(p) && B_TAG(p - HDR) == TAG_REL) { r->a[0] = Zone + B_LINK(p - HDR); SetMemErr(noErr); }
    else { r->a[0] = 0; SetMemErr(memWZErr); }
    RES(r, SW(LM_MemErr));
}
static void T_NewEmptyHandle(Regs *r, UWORD t)
{
    r->a[0] = NewMP();
    SetMemErr(r->a[0] ? noErr : memFullErr);
    RES(r, SW(LM_MemErr));
}
static void T_EmptyHandle(Regs *r, UWORD t)
{
    ULONG h = r->a[0];
    if (!ValidH(h)) { SetMemErr(nilHandleErr); RES(r, nilHandleErr); return; }
    if (DeadH(h, "EmptyHandle")) { RES(r, nilHandleErr); return; }   /* (freed a "block" at the free-list link) */
    if (RL(h)) {
        if (B_FLAGS(HBLOCK(h)) & MPF_LOCK) { SetMemErr(memLockedErr); RES(r, memLockedErr); return; }
        FreeInsert(HBLOCK(h));
        WL(h, 0);
    }
    SetMemErr(noErr);
    RES(r, noErr);
}
static void T_ReallocateHandle(Regs *r, UWORD t)
{
    ULONG h = r->a[0];
    if (ValidH(h) && DeadH(h, "ReallocateHandle")) { RES(r, nilHandleErr); return; }
    if (ValidH(h) && RL(h)) { FreeInsert(HBLOCK(h)); WL(h, 0); }
    RES(r, MMSetHandleSize(h, r->d[0]));
}
static void T_BlockMove(Regs *r, UWORD t)
{
    memmove((void *)r->a[1], (void *)r->a[0], r->d[0]);
    if (!(t & 0x200) && r->d[0] > 0) CacheClearE((APTR)r->a[1], r->d[0], CACRF_ClearI | CACRF_ClearD);   /* 040/060: push the data cache too */
    RES(r, noErr);
}
extern ULONG MacStackLo;
static void T_StackSpace(Regs *r, UWORD t) { RES(r, (ULONG)&r->pc + 4 - MacStackLo); }

/* register-based Toolbox Utilities */
static ULONG T_HandToHand(Regs *r, ULONG sp)
{
    ULONG h = r->a[0], n = MMGetHandleSize(h), nh;
    if (SW(LM_MemErr)) { RES(r, SW(LM_MemErr)); return sp; }
    nh = MMNewHandle(n, 0);
    if (nh) { memcpy((void *)RL(nh), (void *)RL(h), n); CodeCopied(RL(nh), n); }
    r->a[0] = nh;
    RES(r, SW(LM_MemErr));
    return sp;
}
static ULONG T_PtrToHand(Regs *r, ULONG sp)
{
    ULONG nh = MMNewHandle(r->d[0], 0);
    if (nh) { memcpy((void *)RL(nh), (void *)r->a[0], r->d[0]); CodeCopied(RL(nh), r->d[0]); }
    r->a[0] = nh;
    RES(r, SW(LM_MemErr));
    return sp;
}
static ULONG T_PtrToXHand(Regs *r, ULONG sp)
{
    ULONG h = r->a[1];
    if (MMSetHandleSize(h, r->d[0]) == noErr) { memcpy((void *)RL(h), (void *)r->a[0], r->d[0]); CodeCopied(RL(h), r->d[0]); }
    r->a[0] = h;
    RES(r, SW(LM_MemErr));
    return sp;
}
static ULONG T_HandAndHand(Regs *r, ULONG sp)
{
    ULONG s = r->a[0], d = r->a[1], ns = MMGetHandleSize(s), nd = MMGetHandleSize(d);
    if (MMSetHandleSize(d, nd + ns) == noErr) { memcpy((void *)(RL(d) + nd), (void *)RL(s), ns); CodeCopied(RL(d) + nd, ns); }
    r->a[0] = d;
    RES(r, SW(LM_MemErr));
    return sp;
}
static ULONG T_PtrAndHand(Regs *r, ULONG sp)
{
    ULONG d = r->a[1], nd = MMGetHandleSize(d);
    if (MMSetHandleSize(d, nd + r->d[0]) == noErr) { memcpy((void *)(RL(d) + nd), (void *)r->a[0], r->d[0]); CodeCopied(RL(d) + nd, r->d[0]); }
    r->a[0] = d;
    RES(r, SW(LM_MemErr));
    return sp;
}

void MemInstallTraps(void)
{
    SetOS(0xA022, T_NewHandle);
    SetOS(0xA023, T_DisposeHandle);
    SetOS(0xA024, T_SetHandleSize);
    SetOS(0xA025, T_GetHandleSize);
    SetOS(0xA027, T_ReallocateHandle);
    SetOS(0xA028, T_RecoverHandle);
    SetOS(0xA029, T_HLock);
    SetOS(0xA02A, T_HUnlock);
    SetOS(0xA02B, T_EmptyHandle);
    SetOS(0xA02D, T_Nop);               /* SetApplLimit */
    SetOS(0xA02E, T_BlockMove);
    SetOS(0xA01E, T_NewPtr);
    SetOS(0xA01F, T_DisposePtr);
    SetOS(0xA020, T_SetPtrSize);
    SetOS(0xA021, T_GetPtrSize);
    SetOS(0xA01A, T_GetZone);
    SetOS(0xA01B, T_SetZone);
    SetOS(0xA01C, T_FreeMem);
    SetOS(0xA01D, T_MaxMem);
    SetOS(0xA026, T_HandleZone);
    SetOS(0xA019, T_InitZone);
    SetOS(0xA036, T_MoreMasters);
    SetOS(0xA040, T_ReserveMem);
    SetOS(0xA048, T_HandleZone);        /* PtrZone */
    SetOS(0xA049, T_HPurge);
    SetOS(0xA04A, T_HNoPurge);
    SetOS(0xA04B, T_Nop);               /* SetGrowZone */
    SetOS(0xA04C, T_CompactMem);
    SetOS(0xA04D, T_PurgeMem);
    SetOS(0xA061, T_CompactMem);        /* MaxBlock */
    SetOS(0xA062, T_PurgeSpace);
    SetOS(0xA063, T_Nop);               /* MaxApplZone */
    SetOS(0xA064, T_Nop);               /* MoveHHi */
    SetOS(0xA065, T_StackSpace);
    SetOS(0xA066, T_NewEmptyHandle);
    SetOS(0xA067, T_HSetRBit);
    SetOS(0xA068, T_HClrRBit);
    SetOS(0xA069, T_HGetState);
    SetOS(0xA06A, T_HSetState);
    SetTB(0xA9E1, T_HandToHand);
    SetTB(0xA9E2, T_PtrToXHand);
    SetTB(0xA9E3, T_PtrToHand);
    SetTB(0xA9E4, T_HandAndHand);
    SetTB(0xA9EF, T_PtrAndHand);
}

int MemInit(ULONG size)
{
    ULONG b;
    /* 64 KB more than the heap, past its end: ApplLimit goes there, above HeapEnd, as on a Mac whose
     * application heap can still grow. Microsoft Excel 4.0's loader sets its limit, then requires
     * ApplLimit > HeapEnd and said "not enough memory" with the two equal (MaxApplZone is a no-op
     * here, so the room is never used) */
    HeapAlloc = size + 0x10000;
    { extern ULONG Mem24; HeapLo = (ULONG)AllocMem(HeapAlloc, MEMF_ANY | MEMF_CLEAR | Mem24); }
    if (!HeapLo) {
        /* not in one piece: the largest piece there is, when it is not much smaller. A program started by
         * a starter program (Beyond Dark Castle) comes second, and AmigaOS keeps small blocks of its own
         * where the first heap was */
        extern ULONG Mem24;
        ULONG big = AvailMem(MEMF_ANY | MEMF_LARGEST | Mem24), want = size;
        size = big > 0x90000 ? (big - 0x90000) & ~0xFFFFUL : 0;        /* (the 64 KB above, and half a MB for the rest) */
        if (size > want || size < want / 4 * 3) return 0;
        HeapAlloc = size + 0x10000;
        HeapLo = (ULONG)AllocMem(HeapAlloc, MEMF_ANY | MEMF_CLEAR | Mem24);
        if (!HeapLo) return 0;
        Log("the Mac heap is %lu KB, not %lu: that is the largest piece of free memory\n", size / 1024, want / 1024);
    }
    HeapHi = HeapLo + size;
    WL(HeapLo, HeapHi);                 /* bkLim */
    WW(HeapLo + 0x16, MPBLOCK);         /* moreMast */
    b = HeapLo + ZONEHDR;
    B_SIZE(b) = HeapHi - b;
    B_LINK(b) = 0;
    B_TAG(b) = TAG_FREE;
    Zs[0].base = HeapLo; Zs[0].hi = HeapHi; Zs[0].first = b; Zs[0].freelist = b; Zs[0].freemps = 0; Zs[0].grave = 0;
    NZ = 1;
    CurZ = -1;
    Use(0);
    WL(LM_ApplZone, HeapLo);
    WL(LM_SysZone, HeapLo);
    WL(LM_TheZone, HeapLo);
    WL(LM_HeapEnd, HeapHi);
    WL(LM_ApplLimit, HeapHi + 0x10000 - 16);
    MoreMasters();
    return 1;
}

void MemCleanup(void)
{
    if (HeapLo) FreeMem((APTR)HeapLo, HeapAlloc);
    HeapLo = 0;
}

/* free bytes in the application heap (zone 0), for the memory log */
ULONG MMAppFree(void)
{
    int i = ZoneIdx(RL(LM_TheZone));
    ULONG tot = 0;
    Use(0);
    Largest(&tot);
    Use(i < 0 ? 0 : i);
    return tot;
}
