/* ppcmac.c - Execintosh: PowerPC programs, on a MiniKick machine (OpenKick on a G4 Mac mini, 0.12 and up) or on a
 * CyberStorm PPC in WinUAE (card/). Either runs native code until it wants the 68k (the instruction sc), its time slice is over or it fails, and
 * then goes on with it. The program is a PEF container in the data fork ('cfrg' says where): ppcfrag.c loads it. What it
 * imports from Apple's libraries becomes "sc; blr", with the import's struct where the callee's TOC would be; the 68k side then calls the same trap that a 68k program would (ppccalls.c), or a function of ppcglue.c. Program routines that the
 * Mac OS calls are routine descriptors: they start with the trap $AAFE, so 68k code can call them like its own (T_MixedMode). */
#include <exec/exec.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"
#include "../card/card.h"

enum { END = 0xFFFFFFF0, STACK = 1024 * 1024, DEEP = 24, SLICE = 4000 };
#define ENTRYTRAP 0xABFC                /* private: start the PowerPC program */
int PpcOn;
int SlowCalls;                          /* tests: every call by way of the 68k */
static struct PpcMachine *Machine;      /* MiniKick's board or a CyberStorm PPC (card/card.c) */
static ULONG From, Size;                /* the memory that both processors see */
static UBYTE *Pef;                      /* the program's container, as in the file, until PpcLoad has it */
static ULONG PefSize, PefAt;
/* what each thread (thread.c) has of its own; the program's first one is number 0 */
struct side { UBYTE *stack, *mem; ULONG size; struct PpcCtx *ctx; int depth, deep; };
static struct side *Side[PPCTHREADS], *P;       /* P: the one that runs */
extern volatile UBYTE TimePoll;
void TimeCheck(void); void TimeRun(void); int PollAllowed(void);
ULONG TrapStub(UWORD trap); ULONG TrapPatchTB(UWORD trap);
ULONG CallRS(ULONG addr, ULONG *regs, const void *args, ULONG nbytes);

static ULONG NoShare[SH_LONGS]; volatile ULONG *PpcShared = NoShare;
static struct PpcImport Micro = { "Microseconds" };

static int Sees(ULONG p, ULONG n) { return p >= From && n <= Size && p - From <= Size - n; }
void *PpcGet(ULONG n)
{
    void *p = AllocMem(n, MEMF_FAST | MEMF_PUBLIC | MEMF_CLEAR);
    if (p && !Sees((ULONG)p, n)) { FreeMem(p, n); p = 0; }
    return p;
}
const char *PpcSays = "";               /* why there is no PowerPC here */
static int FindMachine(void)
{
    if (Machine) return 1;
    PpcSays = "";
    if (!(Machine = BoardOpen())) {
        /* outside WinUAE nobody has tried the card yet: only when asked for with "SetEnv ExecintoshCard 1" (card/README) */
        UBYTE v[4];
        if (!OpenResource("uae.resource") && GetVar("ExecintoshCard", v, sizeof v, 0) < 1) {
            if (FindResident("CyberstormPPC.IDTag")) PpcSays = "a real CyberStorm PPC is untested, see card/README";
            return 0;
        }
        if (!(Machine = CardOpen())) { PpcSays = CardSays; return 0; }
    }
    From = Machine->from; Size = Machine->size;
    Log("PowerPC: %s, memory $%08lX, %ld KB\n", Machine->name, From, Size >> 10);
    return 1;
}
void PpcNewCode(ULONG at, ULONG size) { if (Machine && Sees(at, size)) Machine->newcode(at, size); }

/* a program for this processor? The resource fork is open. want: take the PowerPC half of a program that has both */
int PpcOpen(const char *path, int want)
{
    MacHandle h = ResGet(0x63667267, 0, 1);                                     /* 'cfrg' */
    ULONG q, n, at = 0, len = 0; int found = 0;
    BPTR f; LONG size;
    if (!h || !RL(h) || MMGetHandleSize(h) < 32) return 0;
    for (q = RL(h) + 32, n = RL(RL(h) + 28); n && q + 42 <= RL(h) + MMGetHandleSize(h); n--, q += RW(q + 40))
        if (RL(q) == 0x70777063 && RB(q + 22) == 1 && RB(q + 23) == 1) { at = RL(q + 24); len = RL(q + 28); found = 1; break; }    /* 'pwpc', application, data fork */
    if (!found) return 0;
    if (!FindMachine()) { if (!want) Log("the program has a PowerPC half; no PowerPC here to run it\n"); return -1; }
    if (!(f = Open((STRPTR)path, MODE_OLDFILE))) return 0;
    Seek(f, 0, OFFSET_END); size = Seek(f, 0, OFFSET_BEGINNING);
    if (at >= size) { Close(f); return 0; }
    if (!len || len > size - at) len = size - at;
    Seek(f, at, OFFSET_BEGINNING);
    if (!(Pef = AllocMem(PefSize = len, MEMF_ANY)) || Read(f, Pef, len) != len || RL((ULONG)Pef) != 0x4A6F7921 || RL((ULONG)Pef + 8) != 0x70777063) {
        Close(f); PpcCleanup(); return 0;
    }
    Close(f);
    PefAt = at;
    PpcOn = 1;
    return 1;
}
static struct PpcImport *Most; static ULONG Total;
static void Count(struct PpcImport *m) { Total += m->n; if (!Most || m->n > Most->n) Most = m; }
static void Report(void)
{
    int k; ULONG all;
    for (k = 0, all = 0; k < 16; k++) {
        Most = 0; Total = 0; PpcEachImport(Count);
        if (!k) { all = Total; Log("%ld calls from PowerPC code; most called:", all); }
        if (!Most || !Most->n) break;
        Log(" %s %ld", Most->name, Most->n); Most->n = 0;
    }
    if (Micro.n) Log(" (%ld times Microseconds asked the 68k)", Micro.n);
    Log("\n");
}
void PpcCleanup(void)
{
    if (PpcProgram()) { Report(); PpcUnload(); }
    if (PpcShared != NoShare) { FreeMem((APTR)PpcShared, SH_LONGS * 4); PpcShared = NoShare; }
    if (Pef) FreeMem(Pef, PefSize);
    { int i; for (i = 0; i < PPCTHREADS; i++) PpcThreadEnd(i); }
    Pef = 0; P = 0; PpcOn = 0;
    if (Machine) Machine->close();                                              /* the card's PowerPC stops, before its memory is anybody's again */
    Machine = 0;
}

/* ---- threads: thread.c switches the 68k stack, with it goes this ---- */

int PpcThreadNew(int n, ULONG size)
{
    struct side *t = calloc(1, sizeof *t);
    if (!t) return 0;
    if (!size) size = PPCSTACK;
    if (size < 32768) size = 32768;
    t->size = (size + 15) & ~15UL; t->deep = n ? DEEP / 2 : DEEP;
    t->stack = PpcGet(t->size); t->mem = PpcGet(t->deep * sizeof *t->ctx + 32);
    t->ctx = (struct PpcCtx *)(((ULONG)t->mem + 31) & ~31UL);
    Side[n] = t;
    if (!t->stack || !t->mem) { PpcThreadEnd(n); return 0; }
    return 1;
}
void PpcThreadEnd(int n)
{
    struct side *t = Side[n];
    if (!t) return;
    Side[n] = 0;
    if (t->stack) FreeMem(t->stack, t->size);
    if (t->mem) FreeMem(t->mem, t->deep * sizeof *t->ctx + 32);
    free(t);
}
void PpcThreadSwitch(int n) { P = Side[n]; }                                     /* right before the stacks change */
ULONG PpcThreadSpace(int n)                                                     /* bytes left on its stack */
{
    struct side *t = Side[n];
    if (!t) return 0;
    return (t->depth ? t->ctx[t->depth - 1].r[1] : (ULONG)t->stack + t->size) - (ULONG)t->stack;
}

/* ---- calls from PowerPC code ---- */

ULONG PpcArg(struct PpcCtx *c, int n) { return n < 8 ? c->r[3 + n] : RL(c->r[1] + 24 + 4 * n); }
ULONG PpcTrap(UWORD trap, ULONG *regs) { regs[1] = (regs[1] & 0xFFFF0000) | trap; CallRS(TrapStub(trap), regs, 0, 0); return regs[0]; }

static void Answer(struct PpcCtx *c, char kind, ULONG v, const ULONG *g)
{
    switch (kind) {
    case 'b': v >>= 24; break;
    case 'w': v = (LONG)v >> 16; break;
    case 'u': v >>= 16; break;
    case 'l': break;
    case 'B': v = g[0] & 255; break;
    case 'W': v = (LONG)(WORD)g[0]; break;
    case 'U': v = g[0] & 0xFFFF; break;
    case 'L': v = g[0]; break;
    case 'P': v = g[8]; break;
    default: return;
    }
    c->r[3] = v;
}
static void CallTrap(struct PpcCtx *c, const struct PpcCall *k)
{
    UBYTE st[80]; ULONG g[16], addr; UBYTE *p = st + sizeof st; UWORD trap = k->trap;
    const char *a = k->args; ULONG outs[4]; char oreg[4]; int n = 0, no = 0;
    if (k->where == 5) { ULONG v = k->sel; c->r[3] = k->result == 'l' ? RL(v) : k->result == 'w' ? (LONG)SW(v) : k->result == 'u' ? RW(v) : RB(v); return; }
    if (k->where == 6) { if (k->result == 'l') WL(k->sel, c->r[3]); else if (k->result == 'b') WB(k->sel, c->r[3]); else WW(k->sel, c->r[3]); return; }
    memset(g, 0, sizeof g);
    if (k->result == 'S') n = 1;                                               /* r3: where the structure goes */
    if (k->result == 'l' || k->result == 'S') { p -= 4; *(ULONG *)p = 0; } else if (k->result == 'b' || k->result == 'w' || k->result == 'u') { p -= 2; *(UWORD *)p = 0; }
    for (; *a; a++) {
        ULONG v = PpcArg(c, n++);
        switch (*a) {
        case 'b': p -= 2; *(UWORD *)p = v << 8; break;
        case 'w': p -= 2; *(UWORD *)p = v; break;
        case 'l': p -= 4; *(ULONG *)p = v; break;
        case 'p': case 'q': case 'r': case 's': if (v && no < 4) { oreg[no] = *a; outs[no++] = v; } break;
        case 't': if (v & 255) trap |= 0x400; break;
        default: g[*a >= 'A' ? 8 + *a - 'A' : *a - '0'] = v;
        }
    }
    if (k->where == 1) g[0] = k->sel;
    else if (k->where == 2) { p -= 2; *(UWORD *)p = k->sel; }
    else if (k->where == 3) { p -= 4; *(ULONG *)p = k->sel; }
    addr = TrapStub(trap);
    if (trap & 0x800) { ULONG patch = TrapPatchTB(trap); if (patch) addr = patch; }
    else g[1] = trap;
    n = CallRS(addr, g, p, st + sizeof st - p);
    while (no--) { ULONG o = outs[no]; if (oreg[no] == 'p') WL(o, g[8]); else if (oreg[no] == 'q') WL(o, g[0]); else if (oreg[no] == 'r') WW(o, g[0]); else WB(o, g[0]); }
    if (k->result == 'S') WL(c->r[3], n); else Answer(c, k->result, n, g);
}
ULONG PpcMac(const char *name, int n, ...)
{
    struct PpcCtx c; ULONG st[20]; const struct PpcCall *k = PpcFindCall(name); va_list v; int i;
    if (!k) Fatal("PpcMac: no %s", name);
    memset(&c, 0, sizeof c); c.r[1] = (ULONG)st - 24;
    va_start(v, n); for (i = 0; i < n; i++) { ULONG x = va_arg(v, ULONG); if (i < 8) c.r[3 + i] = x; else st[i] = x; } va_end(v);
    CallTrap(&c, k);
    return c.r[3];
}
void PpcPoll(void) { TimeCheck(); if (TimePoll && PollAllowed()) TimeRun(); if (PpcVBL && PollAllowed()) PpcVBLRun(); }
static void CheckFast(void);
static void Serve(struct PpcCtx *c)
{
    struct PpcImport *m = (struct PpcImport *)c->r[2];
    ULONG a = c->r[3], b = c->r[4], d = c->r[5];
    if (!PpcIsVector(c->pc - 4) && !PpcIsVector(c->pc)) Fatal("PowerPC code at %s used sc", WhereIs(c->pc));
    if ((ULONG)P->stack - c->r[1] < 65536) Fatal("a PowerPC stack of %ld bytes is full, at %s", P->size, WhereIs(c->lr));
    if (SlowCalls == 2 && RL(MacA5)) { SlowCalls = 1; CheckFast(); }            /* (after InitGraf) */
    if (TraceOn) Log("ppc %s from %s (%08lX %08lX %08lX %08lX)\n", m->name, WhereIs(c->lr), c->r[3], c->r[4], c->r[5], c->r[6]);
    if (m->glue) m->glue(c);
    else if (m->call) CallTrap(c, m->call);
    else { if (!m->n) Log("PowerPC: %s is not here, called from %s; answer 0\n", m->name, WhereIs(c->lr)); c->r[3] = 0; }
    if (TraceOn) Log("  = %08lX\n", c->r[3]);
    if (ProfOn) {                                                               /* PROF: what went wrong for the program */
        static WORD me, re; static int said;
        WORD x = SW(LM_MemErr), y = SW(LM_ResErr);
        if (((x && x != me) || (y && y != re)) && said++ < 60) Log("ppc %s($%lX, $%lX, $%lX) from %s: MemErr %d ResErr %d, answer $%lX\n", m->name, a, b, d, WhereIs(c->lr), x, y, c->r[3]);
        me = x; re = y;
        if (!m->n) Log("ppc first %s($%lX, $%lX, $%lX) from %s = $%lX\n", m->name, a, b, d, WhereIs(c->lr), c->r[3]);
    }
    m->n++;
}
static void Crash(struct PpcCtx *c)
{
    static const char *const nm[] = { 0, "the PowerPC kernel failed", "machine check", "no memory there (data)", "no memory there (code)", 0, "alignment", "illegal instruction", "floating point" };
    ULONG i, sp, k = c->why >> 8;
    Log("Execintosh: PowerPC: %s ($%lX) at %s, address $%08lX, lr %s, ctr %08lX, cr %08lX\n", k < 9 && nm[k] ? nm[k] : "exception", c->why, WhereIs(c->pc), c->address, WhereIs(c->lr), c->ctr, c->cr);
    for (i = 0; i < 32; i += 4) Log("  r%-2ld %08lX %08lX %08lX %08lX\n", i, c->r[i], c->r[i + 1], c->r[i + 2], c->r[i + 3]);
    Log("  called from:");
    for (sp = c->r[1], i = 0; i < 20 && Sees(sp, 16) && !(sp & 3); i++) { sp = RL(sp); if (!Sees(sp, 16)) break; Log(" %s", WhereIs(RL(sp + 8))); }
    Log("\n");
    Fatal("the PowerPC program stopped: %s at %s", k < 9 && nm[k] ? nm[k] : "exception", WhereIs(c->pc));
}
ULONG PpcRun(ULONG tv, const ULONG *arg, int n)
{
    struct PpcCtx *c; ULONG sp; int i;
    static ULONG polls, calls;
    if (P->depth == P->deep) Fatal("PowerPC code and 68k code call each other too deeply");
    if ((tv & 3) || !Sees(tv, 8)) Fatal("PowerPC routine at $%08lX?", tv);
    sp = P->depth ? P->ctx[P->depth - 1].r[1] - 288 : (ULONG)P->stack + P->size - 64;          /* 224 bytes under the stack are the caller's too */
    sp = (sp - 24 - 4 * (n > 8 ? n : 8)) & ~15UL;
    if (sp < (ULONG)P->stack + 4096) Fatal("the PowerPC stack is full");
    c = &P->ctx[P->depth++];
    memset(c, 0, sizeof *c);
    c->slice = SLICE; c->flags = 2; c->lr = END;
    c->pc = RL(tv); c->r[2] = RL(tv + 4); c->r[12] = tv; c->r[1] = sp;
    WL(sp, 0);
    for (i = 0; i < n; i++) if (i < 8) c->r[3 + i] = arg[i]; else WL(sp + 24 + 4 * i, arg[i]);
    for (;;) {
        Machine->run(c);
        if (c->flags & 4) { static int n; if (n++ < 8) Log("PowerPC: wrote through an empty pointer (below $100; undone) before %s, last call from %s\n", c->why == 0xC00 ? ((struct PpcImport *)c->r[2])->name : "its slice ended", WhereIs(c->lr)); }
        if (c->why == 0xC00) { Serve(c); if (!(++calls & 255)) TimeCheck(); }
        else if (!c->why) break;
        else if (c->why != 0x900) Crash(c);
        else if (!(++polls & 63)) TimeCheck();
        if (TimePoll && PollAllowed()) TimeRun();
        if (PpcVBL && PollAllowed()) PpcVBLRun();
    }
    P->depth--;                                                                 /* (P is this thread's again) */
    return c->r[3];
}
/* call a routine of the program's by its transition vector, or by a routine descriptor */
static ULONG Record(ULONG d);
ULONG PpcCallNative(ULONG proc, const ULONG *arg, int n)
{
    if (RW(proc) == 0xAAFE) { ULONG rec = Record(proc); proc = RL(rec + 8) + (RW(rec + 6) & 1 ? proc : 0); }
    return PpcRun(proc, arg, n);
}

/* ---- routine descriptors ---- */

/* the routine record of descriptor d for this processor, or the first */
static ULONG Record(ULONG d)
{
    int i, n = RW(d + 10) + 1;
    for (i = 0; i < n; i++) if (RB(d + 12 + 20 * i + 5) == 1) return d + 12 + 20 * i;
    return d + 12;
}
enum { PASCAL = 0, CSTACK = 1, REGS = 2 };
static ULONG Fetch(ULONG at, int size) { return size == 1 ? RB(at) : size == 2 ? (ULONG)(LONG)SW(at) : RL(at); }
static ULONG Cut(ULONG v, int size) { return size == 1 ? v & 255 : size == 2 ? (ULONG)(LONG)(WORD)v : v; }
static ULONG *RegOf(ULONG *d, ULONG *a, int w) { return w < 4 ? d + w : w < 8 ? a + w - 4 : w < 12 ? d + w - 4 : w < 15 ? a + w - 8 : d; }
static ULONG T_MixedMode(Regs *r, ULONG sp)
{
    ULONG desc = r->pc - 2, rec = Record(desc), info = RL(rec), proc = RL(rec + 8), arg[13], v, at, ret = RL(sp), i;
    int kind = info & 15, res = info >> 4 & 3, n = 0, bytes = 0;
    if (RW(rec + 6) & 1) proc += desc;                                          /* its address counts from the descriptor */
    if (RB(rec + 5) == 0) { r->pc = proc; return sp; }                          /* 68k code */
    if (kind == PASCAL) {
        for (i = info >> 6; i & 3; i >>= 2) bytes += (i & 3) == 3 ? 4 : 2;
        for (i = info >> 6, at = sp + 4 + bytes; i & 3; i >>= 2) { at -= (i & 3) == 3 ? 4 : 2; arg[n++] = Fetch(at, i & 3); }
    } else if (kind == CSTACK || kind == 5) {
        for (i = info >> 6, at = sp + 4; i & 3; i >>= 2, at += 4) arg[n++] = kind == 1 ? Cut(RL(at), i & 3) : Fetch(at, i & 3);
    } else if (kind == REGS) {
        for (i = info >> 11; i & 3; i >>= 5) arg[n++] = Cut(*RegOf(r->d, r->a, i >> 2 & 7), i & 3);
    } else Fatal("a PowerPC routine at %s with the calling convention %d (procInfo $%lX)", WhereIs(RL(proc)), kind, info);
    if (TraceOn) Log("mixed mode: %s, procInfo $%lX\n", WhereIs(RL(proc)), info);
    v = PpcRun(proc, arg, n);
    r->pc = ret;
    if (kind == PASCAL) {
        at = sp + 4 + bytes;
        if (res == 1) WB(at, v); else if (res == 2) WW(at, v); else if (res == 3) WL(at, v);
        return at;
    }
    if (kind == REGS) { if (res) { ULONG *g = RegOf(r->d, r->a, info >> 6 & 31); *g = res == 3 ? v : res == 2 ? (*g & 0xFFFF0000) | (v & 0xFFFF) : (*g & 0xFFFFFF00) | (v & 255); } }
    else if (res) r->d[0] = Cut(v, res);
    return sp + 4;
}
ULONG PpcCallProc(ULONG proc, ULONG info, const ULONG *arg)
{
    ULONG g[16], i, v; UBYTE st[80], *p = st + sizeof st; int kind = info & 15, res = info >> 4 & 3, n = 0, k;
    if (!proc) return 0;
    if (RW(proc) == 0xAAFE) {
        ULONG rec = Record(proc);
        if (RB(rec + 5) == 1) {
            ULONG a[13], tv = RL(rec + 8) + (RW(rec + 6) & 1 ? proc : 0);
            if (kind == REGS) for (i = info >> 11; i & 3; i >>= 5) { a[n] = Cut(arg[n], i & 3); n++; }
            else for (i = info >> 6; i & 3; i >>= 2) { a[n] = Cut(arg[n], i & 3); n++; }
            v = PpcRun(tv, a, n);
            return res ? Cut(v, res) : v;
        }
        proc = RL(rec + 8);
    }
    memset(g, 0, sizeof g);
    if (kind == REGS) {
        for (i = info >> 11; i & 3; i >>= 5) *RegOf(g, g + 8, i >> 2 & 7) = Cut(arg[n++], i & 3);
        CallRS(proc, g, 0, 0);
        v = res ? *RegOf(g, g + 8, info >> 6 & 31) : 0;
    } else if (kind == PASCAL) {
        if (res) { p -= res == 3 ? 4 : 2; memset(p, 0, 4 - 2 * (res != 3)); }
        for (i = info >> 6; i & 3; i >>= 2, n++) { k = i & 3; p -= k == 3 ? 4 : 2; if (k == 3) *(ULONG *)p = arg[n]; else *(UWORD *)p = k == 1 ? arg[n] << 8 : arg[n]; }
        v = CallRS(proc, g, p, st + sizeof st - p);
        v = res == 1 ? v >> 24 : res == 2 ? v >> 16 : v;
    } else {
        for (i = info >> 6; i & 3; i >>= 2) n++;
        while (n--) { p -= 4; *(ULONG *)p = arg[n]; }
        CallRS(proc, g, p, st + sizeof st - p);
        v = g[0];
    }
    return res ? Cut(v, res) : 0;
}

/* SLOWCALLS: each call of tools/g4/calls.c with the same made-up arguments both ways */
static void CheckFast(void)
{
    static const struct { const char *name, *args, *lib; } t[] = {      /* p, q, r: places with 4 small words each; w a word, l a long, n a count, m a place 0-40 on, e a point, h a menu, z 0, -1 or a place */
        { "GetWRefCon", "p" }, { "SetWRefCon", "pl" }, { "HiWord", "l" }, { "LoWord", "l" }, { "BitAnd", "ll" }, { "BitOr", "ll" }, { "BitXor", "ll" }, { "BitNot", "l" }, { "BitTst", "pn" }, { "BitSet", "pn" },
        { "BitClr", "pn" }, { "FixMul", "ll" }, { "SetPt", "pww" }, { "EqualPt", "ee" }, { "AddPt", "ep" }, { "SubPt", "ep" }, { "PtInRect", "ep" }, { "SetRect", "pwwww" }, { "OffsetRect", "pww" }, { "InsetRect", "pww" },
        { "EmptyRect", "p" }, { "EqualRect", "pq" }, { "SectRect", "pqr" }, { "BlockMoveData", "mmn" }, { "LocalToGlobal", "p" }, { "GlobalToLocal", "p" }, { "GetPort", "p" }, { "MemError", "" }, { "TickCount", "" },
        { "WideMultiply", "llr" }, { "WideDivide", "plz" }, { "EnableItem", "hw" }, { "DisableItem", "hw" }, { "GetCurrentThread", "p", "ThreadsLib" },
        { "DSpContext_GetState", "lp", "DrawSprocketLib" }, { "DSpGetMouse", "p", "DrawSprocketLib" }, { "GetGrayRgn", "" }, { "GetMBarHeight", "" }, { "GetCaretTime", "" }, { "GetDblTime", "" }, { "FrontWindow", "" }, { "GetKeys", "p" } };
    ULONG *m = PpcGet(4096), i, k, n, seed = 1, a[8], bad = 0, all = 0; int f, there;
#define RND() (seed = seed * 1103515245 + 12345, seed >> 16)
    ULONG port = MMNewPtr(108, 1), *gp = (ULONG *)RL(MacA5), old = *gp;
    if (!m) return;
    *gp = port; WW(port + 8, 11); WW(port + 10, -7);                                      /* a black-and-white port */
    for (f = 0; f < sizeof t / sizeof *t; f++) for (n = 0; n < 60; n++) {
        const struct PpcCall *q = PpcFindCall(t[f].name); PpcGlue g = PpcFindGlue(t[f].lib ? t[f].lib : "InterfaceLib", t[f].name, &there);
        struct PpcCtx c; ULONG r1, tv = (ULONG)(m + 1000);
        ULONG at = PpcFastCall(t[f].name);
        if (!at || (!q && !g)) { Log("check: no %s\n", t[f].name); bad++; break; }
        for (i = 0; i < 128; i++) m[i] = (ULONG)(WORD)(RND() % 40 - 15) << 16 | (UWORD)(RND() % 40 - 15);
        if (!(RND() & 3)) { m[2] = m[0]; m[3] = m[1]; }
        for (k = 0; t[f].args[k]; k++) switch (t[f].args[k]) {
            case 'p': a[k] = (ULONG)m; break; case 'q': a[k] = (ULONG)(m + 2); break; case 'r': a[k] = (ULONG)(m + 4); break;
            case 'h': m[30] = (ULONG)(m + 5); a[k] = (ULONG)(m + 30); break; case 'z': i = RND() % 3; a[k] = i ? i == 1 ? 0xFFFFFFFF : (ULONG)(m + 6) : 0; break;
            case 'm': a[k] = (ULONG)(m + 4) + RND() % 41; break; case 'n': a[k] = RND() % 90; break;
            case 'w': a[k] = (ULONG)(LONG)(WORD)(RND() % 40 - 15); break; case 'e': a[k] = RND() & 3 ? (ULONG)(WORD)(RND() % 40 - 15) << 16 | (UWORD)(RND() % 40 - 15) : m[0]; break;
            default: a[k] = RND() << 16 ^ RND() << 8 ^ RND(); }
        memcpy(m + 256, m, 512);
        WL(tv, at); WL(tv + 4, (ULONG)PpcShared);
        r1 = PpcRun(tv, a, k);
        memcpy(m + 512, m, 512); memcpy(m, m + 256, 512);
        memset(&c, 0, sizeof c); for (i = 0; i < k; i++) c.r[3 + i] = a[i];
        if (g) g(&c); else CallTrap(&c, q);
        all++;
        if (memcmp(m, m + 512, 512) || ((g || q->result != 'v') && r1 != c.r[3])) { if (bad++ < 12) Log("check: %s($%lX, $%lX, $%lX): $%lX, the 68k says $%lX%s\n", t[f].name, a[0], a[1], a[2], r1, c.r[3], memcmp(m, m + 512, 512) ? "; memory differs" : ""); }
    }
    *gp = old; MMDisposePtr(port); FreeMem(m, 4096);
    Log("check: %ld calls both ways, %ld wrong\n", all, bad);
    {   /* its clock and the 68k's: how far apart, does it ever go back? */
        extern unsigned long long ProfNow(void); extern ULONG EClockFreq(void);
        ULONG tv[2], r[2], early = 0, late = 0, back = 0, k = 0, was = Micro.n; unsigned long long a, b, us, last = 0, end = ProfNow() + EClockFreq() / 2;
        ULONG *q = PpcGet(16); PpcGlue g = Micro.glue; struct PpcCtx c;
        if (!q) return;
        tv[0] = PpcFastCall("Microseconds"); tv[1] = (ULONG)PpcShared; WL((ULONG)(q + 2), tv[0]); WL((ULONG)(q + 3), tv[1]);
        while (ProfNow() < end) {
            memset(&c, 0, sizeof c); c.r[3] = (ULONG)r; g(&c); a = (unsigned long long)r[0] << 32 | r[1];
            r[0] = (ULONG)q; PpcRun((ULONG)(q + 2), r, 1); us = (unsigned long long)q[0] << 32 | q[1];
            c.r[3] = (ULONG)r; g(&c); b = (unsigned long long)r[0] << 32 | r[1];
            if (us < a && a - us > early) early = a - us;
            if (us > b && us - b > late) late = us - b;
            if (us < last) back++;
            last = us; k++;
        }
        FreeMem(q, 16);
        Log("check: Microseconds %ld times, %ld of them by the 68k; at most %ld us behind, %ld ahead, %ld times back\n", k, Micro.n - was, early, late, back);
    }
}

/* ---- start ---- */

/* the shared page, and how long a count of the PowerPC's clock is */
static void Share(void)
{
    extern unsigned long long ProfNow(void); extern ULONG EClockFreq(void);
    ULONG *p = PpcGet(SH_LONGS * 4), t0, t1; unsigned long long e0, e1; int there; double us;
    if (!p) Fatal("no memory that the PowerPC sees");
    p[SH_CUR] = PpcShared[SH_CUR]; p[SH_STATE] = PpcDspState();
    p[24] = (ULONG)&p[26]; p[26] = 0x7C6C42E6; p[27] = 0x4E800020;             /* mftb r3; blr */
    PpcNewCode((ULONG)&p[26], 8);
    PpcRun((ULONG)&p[24], 0, 0);
    e0 = ProfNow(); t0 = PpcRun((ULONG)&p[24], 0, 0);
    do e1 = ProfNow(); while (e1 - e0 < EClockFreq() / 10);
    t1 = PpcRun((ULONG)&p[24], 0, 0);
    us = (double)(e1 - e0) * 1000000.0 / EClockFreq() / (t1 - t0);
    Micro.glue = PpcFindGlue("InterfaceLib", "Microseconds", &there); Micro.n = 0;
    p[SH_IMPORT] = (ULONG)&Micro;
    p[SH_SCALE] = us < 1 ? (ULONG)(us * 4294967296.0) : 0; p[SH_LIMIT] = us < 1 ? (ULONG)(10000 / us) : 0;
    p[SH_POLL] = Sees((ULONG)&TimePoll, 1) ? (ULONG)&TimePoll : (ULONG)&p[SH_LONGS - 1];
    p[SH_TBU] = 0xFFFFFFFF;
    PpcShared = p;
}

static ULONG T_Entry(Regs *r, ULONG sp)
{
    UBYTE *d = Pef;
    if (!PpcThreadNew(0, STACK)) Fatal("no memory for the PowerPC's stack");
    P = Side[0];
    Share();
    Pef = 0; PpcLoad(d, PefSize, PefAt);
    Log("PowerPC program starts at %s\n", WhereIs(RL(PpcProgram()->main)));
    PpcRun(PpcProgram()->main, 0, 0);
    Log("the PowerPC program is done\n");
    MacExit(0);
    return sp;
}
ULONG PpcEntry(void)
{
    ULONG t = MMNewPtr(4, 0);
    WW(t, ENTRYTRAP); WW(t + 2, 0x4E75);
    CacheClearU();
    return t;
}
void PpcInstallTraps(void) { SetTB(0xAAFE, T_MixedMode); SetTB(ENTRYTRAP, T_Entry); SetTB(0xAADB, T_CrsrDispatch); }
int PpcGestalt(ULONG sel, ULONG *v)
{
    if (!PpcOn) return 0;
    switch (sel) {
    case 0x73797376: *v = 0x0761; return 1;             /* 'sysv': 7.6.1; StarCraft wants 7.6 */
    case 0x73797361: *v = 2; return 1;                  /* 'sysa': PowerPC */
    case 0x63707574: *v = 0x108; return 1;              /* 'cput': a 750 (G3) */
    case 0x6D616368: *v = 510; return 1;                /* 'mach': Power Macintosh G3 */
    case 0x63667267: *v = 1; return 1;                  /* 'cfrg': there */
    case 0x6D697864: *v = 1; return 1;                  /* 'mixd': Mixed Mode */
    case 0x74686473: *v = 7; return 1;                  /* 'thds': threads, and ThreadsLib */
    case 0x70636C6B: *v = 400000000; return 1;          /* 'pclk' */
    case 0x64706C79: *v = 1; return 1;                  /* 'dply': the Display Manager is there (ppcmore.c) */
    case 0x64706C76: *v = 0x20000; return 1;            /* 'dplv': Display Manager 2.0 (ppcdsp.c) */
    }
    return 0;
}
