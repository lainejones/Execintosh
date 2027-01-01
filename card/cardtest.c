/* cardtest.c - checks and times PowerPC contexts, on a CyberStorm PPC (card.c, kernel.S) or on MiniKick's board: the same work on both.
 * The native pieces are those of MiniKick's PPCPause and PPCTest */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "card.h"
#define native pausework
#include "ppcpausework.h"
#undef native
#define native speedwork
#include "ppcwork.h"
#undef native
#include "work.h"

enum { CALLS = 0, SPIN = 4, PEEK = 8, DEEP = 12, POKE = 16, END = 0xFFFFFFF0, ROOM = 65536, BIG = 1 << 20 };
struct Device *TimerBase; static struct timerequest Req;
static struct PpcMachine *M;
static struct PpcCtx *C, *D;
static ULONG Stack, Rate; static int Wrong;
static ULONG Us(void)                   /* wraps */
{
    struct EClockVal e; ULONG hi, lo; Rate = ReadEClock(&e); hi = e.ev_lo / Rate; lo = e.ev_lo % Rate;
    return hi * 1000000 + (ULONG)((double)lo * 1e6 / Rate);
}
static void Say(int ok, const char *f, ...) { va_list v; va_start(v, f); vprintf(f, v); va_end(v); printf("  %s\n", ok ? "ok" : "WRONG"); if (!ok) Wrong++; fflush(stdout); }
static void Ready(struct PpcCtx *c, ULONG code, ULONG a, ULONG b)
{
    memset(c, 0, sizeof *c);
    c->pc = code; c->lr = END; c->slice = 4000; c->r[1] = Stack; c->r[3] = a; c->r[4] = b;
}
/* for the caches: r3 where, r4 how many longs */
static const ULONG fill[] = { 0x7C8903A6, 0x90A30000, 0x38630004, 0x38A50001, 0x4200FFF4, 0x4E800020 };                         /* r5, r5 + 1, ... */
static const ULONG sum[] = { 0x7C8903A6, 0x38A00000, 0x80C30000, 0x7CA53214, 0x38630004, 0x4200FFF4, 0x7CA32B78, 0x4E800020 };
static const ULONG atomic[] = { 0x7C8903A6, 0x7CA01828, 0x38A50001, 0x7CA0192D, 0x4082FFF4, 0x4200FFF0, 0x7CA32B78, 0x4E800020 };   /* lwarx, stwcx. */
static void Step(const char *s) { printf("- %s\n", s); fflush(stdout); }
/* what is there; changes nothing */
static void Look(void)
{
    static const char *const libs[] = { "68060.library", "68040.library", "mmu.library", "ppc.library", "powerpc.library", "warp.library", 0 };
    struct MemHeader *h; struct Library *l; struct Resident *r; int i, n = 0; struct { ULONG a, b; int p; UWORD f; } m[16];
    printf("Kickstart %d.%d, processor flags $%04X\n", SysBase->LibNode.lib_Version, SysBase->SoftVer, SysBase->AttnFlags);
    for (i = 0; libs[i]; i++) {
        ULONG v = 0; Forbid(); if ((l = (struct Library *)FindName(&SysBase->LibList, libs[i]))) v = l->lib_Version << 16 | l->lib_Revision; Permit();
        if (v) printf("%s %ld.%ld is there\n", libs[i], v >> 16, v & 0xFFFF);
    }
    Forbid();
    for (h = (struct MemHeader *)SysBase->MemList.lh_Head; h->mh_Node.ln_Succ && n < 16; h = (struct MemHeader *)h->mh_Node.ln_Succ, n++) {
        m[n].a = (ULONG)h->mh_Lower; m[n].b = (ULONG)h->mh_Upper; m[n].p = h->mh_Node.ln_Pri; m[n].f = h->mh_Attributes;
    }
    Permit();
    for (i = 0; i < n; i++) printf("memory $%08lX to $%08lX, priority %d, attributes $%04X\n", m[i].a, m[i].b, m[i].p, m[i].f);
    if (!(r = FindResident("CyberstormPPC.IDTag"))) printf("no CyberStorm PPC's ROM found\n");
    else {
        volatile UBYTE *p = (volatile UBYTE *)0xF60000;
        printf("CyberStorm PPC, ROM tag at $%08lX; registers", (ULONG)r);
        for (i = 0; i < 8; i++) printf(" %02X", p[i * 8]);
        printf("\n");
    }
    fflush(stdout);
}
static ULONG Go(struct PpcCtx *c) { do M->run(c); while (c->why == 0x900); return c->why; }

int main(int argc, char **argv)
{
    UBYTE *mem = 0, *big = 0; ULONG *area, code, speed, many, t, us, n, bad, k, i; int part;
    double one[2] = { 1.0, 0.0 };
    if (OpenDevice("timer.device", UNIT_ECLOCK, (struct IORequest *)&Req, 0)) return 20;
    TimerBase = Req.tr_node.io_Device;
    printf("cardtest 1\n"); Look();
    if (argc > 1 && (argv[1][0] | 32) == 'i') { CloseDevice((struct IORequest *)&Req); return 0; }
    CardStep = Step;
    if (!(M = BoardOpen()) && !(M = CardOpen())) { printf("No PowerPC: %s\n", CardSays); return 20; }
    printf("%s, memory $%08lX, %lu KB", M->name, M->from, M->size >> 10); if (CardClock) printf(", clock %lu a second", CardClock); printf("\n");
    mem = AllocMem(ROOM * 2, MEMF_FAST | MEMF_CLEAR); big = AllocMem(BIG, MEMF_FAST | MEMF_CLEAR);
    if (!mem || !big) goto out;
    C = (struct PpcCtx *)(((ULONG)mem + 31) & ~31); D = C + 1; area = (ULONG *)(C + 2); code = (ULONG)(C + 4); speed = code + 4096;
    Stack = (ULONG)mem + ROOM;
    CopyMem((APTR)pausework, (APTR)code, sizeof pausework); CopyMem((APTR)speedwork, (APTR)speed, sizeof speedwork);
    M->newcode(code, 8192);

    Step("the caches");
    {
        ULONG *p = (ULONG *)(((ULONG)big + 31) & ~31), at = code + 3072, x, y, all = 0; volatile ULONG v = 0; ULONG *f = (ULONG *)at;
        CopyMem((APTR)fill, f, sizeof fill); CopyMem((APTR)sum, f + 16, sizeof sum); CopyMem((APTR)atomic, f + 32, sizeof atomic);
        M->newcode(at, 192);
        for (bad = i = 0; i < 400; i++) {       /* 4 KB stay in both caches: old ones show */
            for (x = k = 0; k < 1024; k++) x += p[k] = i * 0x01010101 + k * 0x9E3779B1;
            Ready(C, at + 64, (ULONG)p, 1024); if (Go(C) || C->r[3] != x) bad++;
        }
        Say(!bad, "the 68k writes, the PowerPC reads: %lu of 400 wrong", bad); all += bad;
        for (bad = i = 0; i < 400; i++) {
            for (k = 0; k < 1024; k++) v += p[k];
            Ready(C, at, (ULONG)p, 1024); C->r[5] = y = i * 0x10001; n = Go(C) != 0;
            for (k = 0; k < 1024; k++) if (p[k] != y + k) n++;
            if (n) bad++;
        }
        Say(!bad, "the PowerPC writes, the 68k reads: %lu of 400 wrong", bad); all += bad;
        for (bad = i = 0; i < 400; i++) {       /* neighbours in one cache line, written by one and the other */
            p[0] = p[2] = p[5] = p[7] = i; Ready(C, at, (ULONG)(p + 3), 2); C->r[5] = ~i; n = Go(C) != 0;
            p[1] = p[6] = i;
            if (n || p[0] != i || p[1] != i || p[2] != i || p[3] != ~i || p[4] != ~i + 1 || p[5] != i || p[6] != i || p[7] != i) bad++;
        }
        Say(!bad, "both write to one line: %lu of 400 wrong", bad); all += bad;
        for (bad = i = 0; i < 20; i++) {        /* more than any cache holds */
            for (k = 0; k < BIG / 4 - 8; k++) p[k] = k ^ i;
            Ready(C, at, (ULONG)p, BIG / 4 - 8); C->r[5] = i * 77; n = Go(C) != 0;
            for (k = 0; k < BIG / 4 - 8; k++) if (p[k] != i * 77 + k) n++;
            if (n) bad++;
        }
        Say(!bad, "1 MB by the 68k, then by the PowerPC: %lu of 20 wrong", bad); all += bad;
        p[0] = 5; Ready(C, at + 128, (ULONG)p, 1000); n = Go(C);
        Say(!n && C->r[3] == 1005 && p[0] == 1005, "lwarx and stwcx.: why $%lX, %lu", n, p[0]);
        if (all) printf("The two processors do not see the same memory: the rest can't be right.\n");
        fflush(stdout);
    }
    Step("calls to the 68k");
    many = 20000;
    for (part = 0; part < 2; part++) {  /* a short one, then one of five seconds */
        for (i = 0; i < 512; i++) area[i] = i < 256 ? (i + 1) * 0x9E3779B1 : 0;
        Ready(C, code + CALLS, many, (ULONG)area);
        n = bad = 0; t = Us();
        while (Go(C) == 0xC00) { if (C->r[3] != n) bad++; n++; C->r[3] = C->r[3] * 3 + 1; }
        us = Us() - t;
        for (i = 0; i < 213; i++) if ((i < 64 || i >= 192) && area[i] != area[256 + i]) bad++;
        Say(!C->why && n == many && !C->r[3] && !bad, "%lu calls to the 68k and back: %.2f us each, %lu wrong", n, (double)us / many, bad + C->r[3]);
        if (C->why) { printf("why $%lX at $%lX, address $%lX\n", C->why, C->pc, C->address); goto out; }
        k = us / many + 1; many = 10000000 / k; if (many > 1000000) many = 1000000;
    }
    Ready(C, code + CALLS, 50, (ULONG)area); n = bad = 0;
    while (Go(C) == 0xC00) {
        ULONG s = Stack; Stack -= ROOM / 2; Ready(D, code + DEEP, 100 + n, 0); Stack = s;
        if (Go(D) || D->r[3] != (100 + n) * (101 + n) / 2) bad++;
        C->r[3] = C->r[3] * 3 + 1; n++;
    }
    Say(!C->why && n == 50 && !bad && !C->r[3], "PowerPC code while PowerPC code waits");

    Step("time slices");
    CopyMem(one, area, 16); Ready(C, code + SPIN, 0x7FFFFFFF, (ULONG)area); C->slice = 100000; M->run(C); k = C->r[6];
    Say(C->why == 0x900 && C->us >= 99000 && C->us < 115000 && k, "stopped after %lu us; it counted to %lu", C->us, k);
    for (part = 0; part < 2; part++) {
        ULONG slices = 0, longest = 0; struct DateStamp a, b; LONG ticks; double was;
        n = k * 20; CopyMem(one, area, 16); Ready(C, code + SPIN, n, (ULONG)area); C->slice = part ? 500 : 5000;
        DateStamp(&a); t = Us();
        do { M->run(C); slices++; if (C->us > longest) longest = C->us; } while (C->why == 0x900);
        us = Us() - t; DateStamp(&b); ticks = (b.ds_Minute - a.ds_Minute) * 3000 + b.ds_Tick - a.ds_Tick;
        CopyMem(area + 2, &was, 8);
        Say(!C->why && C->r[3] == n && was == (double)n && ticks * 20 + 120 >= us / 1000 && ticks * 20 <= us / 1000 + 120,
            "%lu ms in %lu slices, the longest %lu us; the Amiga's clock: %ld ms", us / 1000, slices, longest, ticks * 20);
    }

    Step("address 0 and faults");
    Ready(C, code + PEEK, 4, 0); n = Go(C);
    Say(n == 0x300 && C->address == 4, "address 4 is not there: $%lX at $%lX", n, C->address);
    C->r[3] = (ULONG)area; area[0] = 4711; n = Go(C);
    Say(!n && C->r[3] == 4711, "mended and gone on with");
    Ready(C, code + PEEK, 4, 0); C->flags = 2; n = Go(C);
    Say(!n && C->r[3] == (ULONG)SysBase, "address 4 is there when asked for");
    {
        ULONG was[128], *low = 0; __asm__ volatile("" : "+r"(low));
        for (k = 0; k < 128; k++) was[k] = low[k];
        for (n = bad = i = 0; i < 2000; i++) {      /* long enough for many interrupts of the 68k's */
            Ready(C, code + POKE, 0, 0); C->flags = 2; n |= Go(C); if (!(C->flags & 4)) bad++;
            for (k = 0; k < 64; k++) if (low[k] != was[k]) bad++;
        }
        Say(!n && !bad, "written over the vectors 2000 times: nothing happened to them (%lu wrong)", bad);
        Ready(C, code + PEEK, 4, 0); C->flags = 6; n = Go(C);
        Say(!n && !(C->flags & 4), "and said only then");
        Forbid();
        Ready(C, code + POKE, 0x100, 0); C->flags = 2; n = Go(C);
        for (k = bad = 0; k < 64; k++) { if (low[64 + k] != ~0UL) bad++; low[64 + k] = was[64 + k]; }
        Permit();
        Say(!n && !bad && !(C->flags & 4), "$100 to $1FF, a Mac's variables, can be written (%lu wrong)", bad);
    }
    Ready(C, code + DEEP, 700, 0); Say(!Go(C) && C->r[3] == 245350, "a stack of its own");
    Ready(C, code + 2, 0, 0); n = Go(C); Say(n == 0x400, "a crooked beginning is refused");
    area[0] = 0; M->newcode((ULONG)area, 4); Ready(C, (ULONG)area, 0, 0); n = Go(C); Say(n == 0x700 && C->pc == (ULONG)area, "an instruction that does not exist: $%lX", n);
    Ready(C, 0x60000000, 0, 0); n = Go(C); Say(n == 0x400 && C->pc == 0x60000000, "a jump to nowhere: $%lX", n);

    Step("new code");
    area[1] = 0x4E800020; t = Us();     /* li r3,i; blr: another function at the same place each time */
    for (bad = i = 0; i < 10000; i++) { area[0] = 0x38600000 | i; M->newcode((ULONG)area, 8); Ready(C, (ULONG)area, 0, 0); if (Go(C) || C->r[3] != i) bad++; }
    us = Us() - t; Say(!bad, "10000 times new code at one place: %.1f us each, %lu wrong", us / 10000.0, bad);
    t = Us(); for (i = 0; i < 200; i++) M->newcode(code, 8192); us = Us() - t; printf("new code, 8 KB: %.1f us\n", us / 200.0);

    Step("speed");
    for (part = 1; part < WORKS; part++) {
        static const char *const name[] = { 0, "CRC-32 of 1 MB", "Mandelbrot 640 x 512", "primes below 1048576" };
        ULONG a = part == MANDEL ? 640 : BIG, b = 512, c = 200, rounds = part == MANDEL ? 10 : 40, own = 0, mine, sum, check;
        for (i = 0; i < BIG; i++) big[i] = i * 7 + (i >> 8);
        t = Us(); mine = work(part, big, a, b, c); n = Us() - t; check = work(CHECKSUM, big, 65536, 0, 0);
        for (i = 0; i < BIG; i++) big[i] = i * 7 + (i >> 8);
        t = Us();
        for (bad = i = 0; i < rounds; i++) { Ready(C, speed, part, (ULONG)big); C->r[5] = a; C->r[6] = b; C->r[7] = c; do { M->run(C); own += C->us; } while (C->why == 0x900); if (C->why || C->r[3] != mine) bad++; }
        us = Us() - t; sum = work(CHECKSUM, big, 65536, 0, 0);
        Say(!bad && sum == check, "%-21s %3lu times: PowerPC %7lu us each, by its own clock %7lu; 68k %8lu", name[part], rounds, us / rounds, own / rounds, n);
    }
    printf("%d wrong\n", Wrong);
out:
    Step("stopping the PowerPC");
    M->close();
    if (mem) FreeMem(mem, ROOM * 2);
    if (big) FreeMem(big, BIG);
    CloseDevice((struct IORequest *)&Req);
    return Wrong ? 10 : 0;
}
