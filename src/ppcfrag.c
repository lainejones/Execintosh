/* ppcfrag.c - Execintosh: PEF containers, the files that PowerPC code comes in (the Mac's Code Fragment Manager). The program is one; a library
 * that it imports from, or asks for while it runs (GetSharedLibrary, GetDiskFragment, GetMemFragment, FindSymbol), is another. What they import from
 * Apple's libraries becomes a transition vector that leads to "sc; blr", with the import's struct where the callee's TOC would be: see Serve in ppcmac.c.
 * What they import from each other is the other one's address, by name.
 * A library is looked for in the program's own file ('cfrg' names it), then in the program's drawer: the file of that name, then any of the type 'shlb'. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"
#include "ppcfast.h"

enum { MAXFRAG = 32, LATE = 256, JOY = 0x4A6F7921, PWPC = 0x70777063, CFRG = 0x63667267 };
enum { noConnection = -2801, noSymbol = -2802, noLibrary = -2804, badFormat = -2806, unresolved = -2807, noMemory = -2809, tooMany = -2811, initFailed = -2821 };
enum { MAPPED = 1, LINKED, READY, FAILED };
static struct PpcFrag *Frag[MAXFRAG];   /* [0]: the program */
static struct PpcFrag *Order[MAXFRAG];  /* linked and not initialised yet, the ones that others need first */
static int NOrder;
static char Why[256];                   /* what was not found */
static ULONG *LateVec; static int NLate; static struct PpcImport Late[LATE]; static const char *LateLib[LATE];      /* found by FindSymbol */
struct PpcFrag *PpcProgram(void) { return Frag[0]; }

static ULONG PefArg(const UBYTE **p) { ULONG v = 0; UBYTE b; do { b = *(*p)++; v = v << 7 | (b & 127); } while (b & 128); return v; }
/* kind 2: the data as a little program. 0: it does not fit */
static int Unpack(const UBYTE *p, ULONG n, UBYTE *d, ULONG room)
{
    const UBYTE *e = p + n; UBYTE *de = d + room;
    while (p < e) {
        int op = *p >> 5; ULONG k = *p++ & 31, m, rep;
        const UBYTE *common;
        if (!k) k = PefArg(&p);
        switch (op) {
        case 0: if (k > de - d) return 0; d += k; break;                         /* zeros: they are there */
        case 1: if (k > de - d || k > e - p) return 0; memcpy(d, p, k); d += k; p += k; break;
        case 2:
            rep = PefArg(&p) + 1;
            if (k > e - p) return 0;
            while (rep--) { if (k > de - d) return 0; memcpy(d, p, k); d += k; }
            p += k; break;
        case 3: case 4:
            m = PefArg(&p); rep = PefArg(&p); common = 0;
            if (op == 3) { common = p; p += k; }
            if (p > e || k > de - d) return 0;
            if (common) memcpy(d, common, k);
            d += k;
            while (rep--) {
                if (m + k > de - d || m > e - p) return 0;
                memcpy(d, p, m); d += m; p += m;
                if (common) memcpy(d, common, k);
                d += k;
            }
            break;
        default: return 0;
        }
    }
    return 1;
}
static ULONG ImpAddr(struct PpcFrag *f, ULONG i) { return i < f->nimp ? f->vec[2 * f->nimp + 8 + i] : 0; }   /* 0 = a weak one that is not there */
static int Relocate(struct PpcFrag *f, int s, const UBYTE *p, ULONG count)
{
    ULONG at = 0, max = f->sect[s].size, base = f->sect[s].at, c = f->sect[0].at, d = f->nsect > 1 ? f->sect[1].at : 0, imp = 0, i, n, v;
    ULONG pc = 0, back = 0; LONG left = -1;                                       /* a repeat that is under way */
#define ADD(x) do { if (at + 4 > max) return 0; WL(base + at, RL(base + at) + (x)); at += 4; } while (0)
#define SECT(x) ((x) < (ULONG)f->nsect ? f->sect[x].at : 0)
    while (pc < count) {
        ULONG here = pc; UWORD o = RW((ULONG)p + 2 * pc++);
        if (o < 0x4000) { at += (o >> 6) * 4; for (n = o & 63; n; n--) ADD(d); }
        else if (o < 0x6000) {
            for (n = (o & 511) + 1; n; n--) switch (o >> 9 & 15) {
            case 0: ADD(c); break;
            case 1: ADD(d); break;
            case 2: ADD(c); ADD(d); at += 4; break;
            case 3: ADD(c); ADD(d); break;
            case 4: ADD(d); at += 4; break;
            case 5: ADD(ImpAddr(f, imp)); imp++; break;
            default: return 0;
            }
        } else if (o < 0x8000) {
            i = o & 511;
            switch (o >> 9 & 15) {
            case 0: ADD(ImpAddr(f, i)); imp = i + 1; break;
            case 1: c = SECT(i); break;
            case 2: d = SECT(i); break;
            case 3: ADD(SECT(i)); break;
            default: return 0;
            }
        } else if (o < 0x9000) at += (o & 4095) + 1;
        else if (o < 0xA000 || (o & 0xFC00) == 0xB000) {
            if (o < 0xA000) { n = (o >> 8 & 15) + 1; v = (o & 255) + 1; } else { n = (o >> 6 & 15) + 1; v = (ULONG)(o & 63) << 16 | RW((ULONG)p + 2 * pc++); }
            if (left < 0) { left = v; back = here; }
            else if (back != here) return 0;
            if (left-- > 0) { if (n > here) return 0; pc = here - n; } else left = -1;
        } else {
            i = (ULONG)(o & 1023) << 16 | RW((ULONG)p + 2 * pc++);
            switch (o >> 10) {
            case 0x28: at = i; break;
            case 0x29: ADD(ImpAddr(f, i)); imp = i + 1; break;
            case 0x2D:
                n = o >> 6 & 15; i &= 0x3FFFFF;
                if (n == 0) ADD(SECT(i)); else if (n == 1) c = SECT(i); else if (n == 2) d = SECT(i); else return 0;
                break;
            default: return 0;
            }
        }
    }
    return 1;
}
const struct PpcCall *PpcFindCall(const char *n)
{
    int lo = 0, hi = PpcNumCalls - 1;
    while (lo <= hi) { int m = (lo + hi) / 2, d = strcmp(PpcCalls[m].name, n); if (!d) return &PpcCalls[m]; if (d < 0) lo = m + 1; else hi = m - 1; }
    return 0;
}
PpcGlue PpcFindGlue(const char *lib, const char *n, int *known)
{
    int i; PpcGlue f = 0;
    *known = !strcmp(lib, "InterfaceLib");
    for (i = 0; i < PpcNumGlues; i++) if (!strcmp(PpcGlues[i].lib, lib)) { *known = 1; if (!strcmp(PpcGlues[i].name, n)) f = PpcGlues[i].fn; }
    for (i = 0; i < PpcNumMore; i++) if (!strcmp(PpcMore[i].lib, lib)) { *known = 1; if (!strcmp(PpcMore[i].name, n)) f = PpcMore[i].fn; }
    for (i = 0; i < PpcNumDsp; i++) if (!strcmp(PpcDsp[i].lib, lib)) { *known = 1; if (!strcmp(PpcDsp[i].name, n)) f = PpcDsp[i].fn; }
    if (!f && !strcmp(lib, "InterfaceLib")) for (i = 0; i < PpcNumFrag; i++) if (!strcmp(PpcFragCalls[i].name, n)) f = PpcFragCalls[i].fn;
    return f;
}
/* is pc in one of the vectors' code? */
int PpcIsVector(ULONG pc)
{
    static int last; int i;
    if (Frag[last] && pc - (ULONG)Frag[last]->vec < Frag[last]->nvec) return 1;
    for (i = 0; i < MAXFRAG; i++) if (Frag[i] && Frag[i]->vec && pc - (ULONG)Frag[i]->vec < Frag[i]->nvec) { last = i; return 1; }
    return 0;
}

/* ---- what a container exports ---- */

static int Exports(struct PpcFrag *f) { return RL(f->loader + 52); }
/* export k: its address and class, name and length */
static ULONG Export(struct PpcFrag *f, ULONG k, int *class, const char **name, int *len)
{
    ULONG L = f->loader, keys = L + RL(L + 44) + (4UL << RL(L + 48)), s = keys + 4 * Exports(f) + 10 * k, v = RL(s + 4); WORD sect = RW(s + 8);
    *name = (const char *)(L + RL(L + 40) + (RL(s) & 0xFFFFFF)); *len = RW(keys + 4 * k); *class = RB(s) & 15;
    if (sect == -2) return v;                                                   /* a plain number */
    if (sect == -3) return ImpAddr(f, v);                                       /* passed on from another library */
    return (UWORD)sect < f->nsect && f->sect[sect].at ? f->sect[sect].at + v : 0;
}
static ULONG FindExport(struct PpcFrag *f, const char *name, int len, int *class)
{
    ULONG k, n = Exports(f), keys = f->loader + RL(f->loader + 44) + (4UL << RL(f->loader + 48));
    for (k = 0; k < n; k++) if (RW(keys + 4 * k) == len) {
        const char *s; int l; ULONG a = Export(f, k, class, &s, &l);
        if (!memcmp(s, name, len)) return a;
    }
    return 0;
}

/* ---- files ---- */

static ULONG Pb[27];
static LONG Os(UWORD trap, ULONG sel) { ULONG g[16]; memset(g, 0, sizeof g); g[8] = (ULONG)Pb; g[0] = sel; return (WORD)PpcTrap(trap, g); }
/* n bytes at at of the data fork, all from there on if n is 0; its size in *got */
static UBYTE *ReadFork(const UBYTE *spec, ULONG at, ULONG n, ULONG *got)
{
    WORD ref = 0; ULONG size; UBYTE *p = 0;
    if ((WORD)PpcMac("FSpOpenDF", 3, (ULONG)spec, 1, (ULONG)&ref)) return 0;
    memset(Pb, 0, sizeof Pb); WW((ULONG)Pb + 24, ref);
    size = Os(0xA011, 0) ? 0 : RL((ULONG)Pb + 28);                              /* GetEOF */
    if (at < size) {
        if (!n || n > size - at) n = size - at;
        if ((p = AllocMem(n, MEMF_ANY))) {
            memset(Pb, 0, sizeof Pb); WW((ULONG)Pb + 24, ref); WL((ULONG)Pb + 32, (ULONG)p); WL((ULONG)Pb + 36, n); WW((ULONG)Pb + 44, 1); WL((ULONG)Pb + 46, at);
            if (Os(0xA002, 0) || RL((ULONG)Pb + 40) != n) { FreeMem(p, n); p = 0; }
        }
    }
    memset(Pb, 0, sizeof Pb); WW((ULONG)Pb + 24, ref); Os(0xA001, 0);
    *got = n;
    return p;
}
/* a library in a 'cfrg' resource, by name (Pascal): where it is in the data fork */
static int InCfrg(ULONG h, const UBYTE *name, ULONG *at, ULONG *len)
{
    ULONG q, e, n;
    if (!h || !RL(h) || (n = MMGetHandleSize(h)) < 32) return 0;
    e = RL(h) + n; q = RL(h) + 32;
    for (n = RL(RL(h) + 28); n && q + 43 <= e && RW(q + 40) >= 43; n--, q += RW(q + 40))
        if (RL(q) == PWPC && !RB(q + 22) && RB(q + 23) == 1 && q + 43 + RB(q + 42) <= e && !memcmp((void *)(q + 42), name, name[0] + 1)) { *at = RL(q + 24); *len = RL(q + 28); return 1; }
    return 0;
}
static int FileHas(const UBYTE *spec, const UBYTE *name, ULONG *at, ULONG *len)
{
    int old = (WORD)PpcMac("CurResFile", 0), ref = (WORD)PpcMac("FSpOpenResFile", 2, (ULONG)spec, 1), ok;
    if (ref == -1) return 0;
    ok = InCfrg(PpcMac("Get1Resource", 2, CFRG, 0), name, at, len);
    if (ref != old) PpcMac("CloseResFile", 1, ref);
    PpcMac("UseResFile", 1, old);
    return ok;
}
static UBYTE *FindLibrary(const UBYTE *name, UBYTE *spec, ULONG *at, ULONG *size)
{
    struct PpcFrag *p = Frag[0]; ULONG len = 0; int i;
    if (InCfrg(p->cfrg, name, at, &len)) { memcpy(spec, p->spec, 70); return ReadFork(spec, *at, len, size); }
    if (name[0] > 31) return 0;
    memcpy(spec, p->spec, 6); memset(spec + 6, 0, 64); memcpy(spec + 6, name, name[0] + 1);
    if (FileHas(spec, name, at, &len)) return ReadFork(spec, *at, len, size);
    *at = 0;
    { UBYTE *d = ReadFork(spec, 0, 0, size); if (d && *size > 40 && RL((ULONG)d) == JOY) return d; if (d) FreeMem(d, *size); }
    for (i = 1; i < 1000; i++) {
        memset(Pb, 0, sizeof Pb); spec[6] = 0;
        WL((ULONG)Pb + 18, (ULONG)(spec + 6)); WW((ULONG)Pb + 22, RW((ULONG)spec)); WW((ULONG)Pb + 28, i); WL((ULONG)Pb + 48, RL((ULONG)spec + 2));
        if (Os(0xA260, 9)) break;                                               /* PBGetCatInfo */
        if (!(RB((ULONG)Pb + 30) & 16) && RL((ULONG)Pb + 32) == 0x73686C62 && FileHas(spec, name, at, &len)) return ReadFork(spec, *at, len, size);
    }
    return 0;
}

/* ---- loading ---- */

static void Free(struct PpcFrag *f)
{
    int i;
    if (f->imp) free(f->imp);
    if (f->vec) FreeMem(f->vec, f->nvec);
    for (i = 0; i < f->nsect; i++) if (f->sect[i].mem) { FreeMem(f->sect[i].mem, f->sect[i].size); SegRegister(100 + MAXFRAG * i + f->no, 0, 0); }
    if (f->pef) FreeMem(f->pef, f->pefsize);
    Frag[f->no] = 0;
    FreeMem(f, sizeof *f);
}
static LONG Release(struct PpcFrag *f)
{
    int i;
    if (--f->refs > 0) return 0;
    if (f->state == READY && f->term) PpcRun(f->term, 0, 0);
    for (i = 0; i < NOrder; i++) if (Order[i] == f) Order[i] = 0;
    for (i = 1; i < MAXFRAG; i++) if (f->uses >> i & 1 && Frag[i] && Frag[i] != f) Release(Frag[i]);
    Log("PowerPC library %s: closed\n", f->name + 1);
    Free(f);
    return 0;
}
/* the sections into memory */
static LONG Map(struct PpcFrag *f)
{
    ULONG P = (ULONG)f->pef, i, n, q;
    if (f->pefsize < 40 || RL(P) != JOY || RL(P + 8) != PWPC) return badFormat;
    n = RW(P + 32);
    if (n > PPCSECT || 40 + 28 * n > f->pefsize) return badFormat;
    f->nsect = n;
    for (i = 0; i < n; i++) {
        ULONG total, unpacked, packed, at; int kind;
        q = P + 40 + 28 * i; total = RL(q + 8); unpacked = RL(q + 12); packed = RL(q + 16); at = RL(q + 20); kind = RB(q + 24);
        if (at > f->pefsize || packed > f->pefsize - at) return badFormat;
        if (kind == 4) { f->loader = P + at; continue; }
        if (kind == 5 || kind == 7 || kind == 8 || !total) continue;
        if (!(f->sect[i].mem = PpcGet(total + 32))) return noMemory;
        f->sect[i].size = total + 32;
        if (kind == 2 ? unpacked > total || !Unpack((UBYTE *)P + at, packed, f->sect[i].mem, unpacked) : packed > total) return badFormat;
        if (kind != 2) CopyMem((APTR)(P + at), f->sect[i].mem, packed);
        f->sect[i].at = (ULONG)f->sect[i].mem;
        SegRegister(100 + MAXFRAG * i + f->no, f->sect[i].at, total);
        Log("PowerPC section %ld of %s: %ld bytes at $%08lX (CODE %ld)\n", i, f->name + 1, total, f->sect[i].at, 100 + MAXFRAG * i + f->no);
    }
    if (!f->loader) return badFormat;
#define VECTOR(o) ((LONG)RL(f->loader + (o)) >= 0 && RL(f->loader + (o)) < n && f->sect[RL(f->loader + (o))].at ? f->sect[RL(f->loader + (o))].at + RL(f->loader + (o) + 4) : 0)
    f->main = VECTOR(0); f->init = VECTOR(8); f->term = VECTOR(16);
    f->state = MAPPED;
    return 0;
}
static LONG Library(const UBYTE *name, int look, int flags, struct PpcFrag **to);
/* the imports: a vector for each that is there, or the address in another container */
static LONG Imports(struct PpcFrag *f)
{
    ULONG L = f->loader, libs = RL(L + 24), syms = RL(L + 28), strs = RL(L + 40), i, k, *next, *fast, *Vec; int t, n1;
    struct PpcImport *Imp;
    f->nvec = (syms * 5 + 16) * 4 + sizeof FastCode; f->nimp = syms;
    if (!(f->imp = Imp = calloc(syms + 1, sizeof *Imp)) || !(f->vec = Vec = PpcGet(f->nvec))) return noMemory;
    Vec[2 * syms] = 0x44000002; Vec[2 * syms + 1] = 0x4E800020;     /* sc; blr */
    next = &Vec[3 * syms + 8]; fast = &Vec[5 * syms + 16];
    memcpy(fast, FastCode, sizeof FastCode);
    for (i = 0; i < libs; i++) {
        ULONG q = L + 56 + 24 * i, first = RL(q + 16), n = RL(q + 12), missing = 0;
        const char *lib = (const char *)(L + strs + RL(q));
        int weak = RB(q + 20) & 0x40, known;
        struct PpcFrag *from = 0;
        PpcFindGlue(lib, "", &known);
        if (!known) {
            UBYTE p[64]; LONG err;
            p[0] = strlen(lib) > 63 ? 63 : strlen(lib); memcpy(p + 1, lib, p[0]);
            err = Library(p, 1, 1, &from);
            if (err && !weak) { if (!Why[0]) strncpy(Why, lib, 255); return err; }  /* (Why may name what that library needs itself) */
            if (err) Why[0] = 0;
            if (from) { if (from != f && !(f->uses >> from->no & 1)) f->uses |= 1UL << from->no; else from->refs--; }
        }
        Log("  library %s: %ld names%s\n", lib, n, known || from ? "" : ", not here (the program can do without)");
        for (k = first; k < first + n && k < syms; k++) {
            ULONG s = RL(L + 56 + 24 * libs + 4 * k);
            int there, class;
            Imp[k].name = (const char *)(L + strs + (s & 0xFFFFFF));
            if (from) {
                ULONG a = FindExport(from, Imp[k].name, strlen(Imp[k].name), &class);
                if (!a && !(s >> 31)) { strncpy(Why, Imp[k].name, 255); Log("  %s has no %s\n", lib, Imp[k].name); return unresolved; }
                Vec[2 * syms + 8 + k] = a;
                continue;
            }
            if (!known) continue;
            Imp[k].glue = PpcFindGlue(lib, Imp[k].name, &there);
            if (!Imp[k].glue && !strcmp(lib, "InterfaceLib")) Imp[k].call = PpcFindCall(Imp[k].name);
            if (!Imp[k].glue && !Imp[k].call) { if (s >> 31) continue; Log("%s%s", missing++ ? " " : "    not here: ", Imp[k].name); }
            Vec[2 * k] = (ULONG)&Vec[2 * syms]; Vec[2 * k + 1] = (ULONG)&Imp[k];
            if (!SlowCalls && (!strcmp(lib, "InterfaceLib") || !strcmp(lib, "ThreadsLib") || !strcmp(lib, "DrawSprocketLib"))) {                   /* the simplest ones never leave the PowerPC (tools/g4/calls.c) */
                const struct PpcCall *q = Imp[k].call;
                for (t = 0, n1 = sizeof FastCalls / sizeof *FastCalls; t < n1; t++) if (!strcmp(FastCalls[t].name, Imp[k].name)) { Vec[2 * k] = (ULONG)&fast[FastCalls[t].at]; Vec[2 * k + 1] = (ULONG)PpcShared; break; }
                if (t == n1 && q && q->where == 5 && q->sel < 0x2000) {         /* LMGet...: lwz, lha, lhz or lbz r3,address(0); blr */
                    Vec[2 * k] = (ULONG)next;
                    *next++ = (q->result == 'l' ? 0x80600000 : q->result == 'w' ? 0xA8600000 : q->result == 'u' ? 0xA0600000 : 0x88600000) | q->sel; *next++ = 0x4E800020;
                }
            }
            Vec[2 * syms + 8 + k] = (ULONG)&Vec[2 * k];
        }
        if (missing) Log("\n");
    }
    return 0;
}
ULONG PpcFastCall(const char *name)                                             /* the address of one of calls.c, or 0 */
{
    int x;
    for (x = 0; x < sizeof FastCalls / sizeof *FastCalls; x++) if (!strcmp(FastCalls[x].name, name)) return (ULONG)&Frag[0]->vec[5 * Frag[0]->nimp + 16 + FastCalls[x].at];
    return 0;
}
static LONG Link(struct PpcFrag *f)
{
    ULONG L, i, r; LONG err = Map(f);
    if (err) return err;
    if ((err = Imports(f))) return err;
    L = f->loader;
    r = L + 56 + 24 * RL(L + 24) + 4 * RL(L + 28);
    for (i = 0; i < RL(L + 32); i++, r += 12)
        if (RW(r) >= f->nsect || !Relocate(f, RW(r), (UBYTE *)L + RL(L + 36) + RL(r + 8), RL(r + 4))) { Log("section %d of %s cannot be relocated\n", RW(r), f->name + 1); return badFormat; }
    for (i = 0; i < f->nsect; i++) if (f->sect[i].mem) PpcNewCode((ULONG)f->sect[i].mem, f->sect[i].size);
    PpcNewCode((ULONG)f->vec, f->nvec);
    CacheClearU();                                                              /* descriptors in the data start with a 68k trap */
    f->state = LINKED;
    Order[NOrder++] = f;
    return 0;
}
static struct PpcFrag *New(const UBYTE *name, UBYTE *pef, ULONG size)
{
    int i; struct PpcFrag *f = 0;
    for (i = 0; i < MAXFRAG && Frag[i]; i++) ;
    if (i < MAXFRAG) f = PpcGet(sizeof *f);                                     /* (PowerPC code gets to see it) */
    if (!f) { FreeMem(pef, size); return 0; }
    memcpy(f->name, name, name[0] > 62 ? 63 : name[0] + 1); if (name[0] > 62) f->name[0] = 62;
    f->pef = pef; f->pefsize = size; f->no = i; f->refs = 1;
    return Frag[i] = f;
}
/* the initialisation routines of all that is new */
static LONG Start(void)
{
    int i, n = NOrder; LONG bad = 0;
    struct PpcFrag *todo[MAXFRAG];
    memcpy(todo, Order, sizeof todo); NOrder = 0;                               /* (such a routine can load a library itself) */
    for (i = 0; i < n && !bad; i++) if (todo[i]) {
        struct PpcFrag *f = todo[i]; ULONG *b = f->block, a = (ULONG)b, v;
        b[0] = 1; b[1] = b[2] = (ULONG)f; b[3] = f->indisk; b[4] = f->indisk ? (ULONG)f->spec : (ULONG)f->pef; b[5] = f->indisk ? f->offset : f->pefsize; b[6] = f->indisk ? f->pefsize : 0; b[7] = (ULONG)f->name;
        f->state = READY;
        if (!f->init) continue;
        v = PpcRun(f->init, &a, 1);
        Log("PowerPC: the initialisation of %s says %ld\n", f->name + 1, (LONG)(WORD)v);
        if ((WORD)v && f->no) { f->state = FAILED; strncpy(Why, f->name + 1, 255); bad = initFailed; }
    }
    return bad;
}
static LONG Add(const UBYTE *name, UBYTE *pef, ULONG size, const UBYTE *spec, ULONG at, struct PpcFrag **to)
{
    struct PpcFrag *f = New(name, pef, size); LONG err;
    if (!f) return tooMany;
    if (spec) { memcpy(f->spec, spec, 70); f->indisk = 1; f->offset = at; }
    if ((err = Link(f))) { Release(f); return err; }
    *to = f;
    return 0;
}
/* a library by name: one that is loaded, or from the disk. flags as in GetSharedLibrary: 1 load it, 2 only if it is there, 4 a new copy */
static LONG Library(const UBYTE *name, int look, int flags, struct PpcFrag **to)
{
    int i; ULONG at, size; UBYTE *d, spec[70];
    if (!(flags & 4)) for (i = 0; i < MAXFRAG; i++) if (Frag[i] && Frag[i]->state != FAILED && !memcmp(Frag[i]->name, name, name[0] + 1)) { Frag[i]->refs++; *to = Frag[i]; return 0; }
    if (!look) return noLibrary;
    if (!(d = FindLibrary(name, spec, &at, &size))) return noLibrary;
    return Add(name, d, size, spec, at, to);
}

/* the program: d is the container at at in its file */
void PpcLoad(UBYTE *d, ULONG size, ULONG at)
{
    struct PpcFrag *f; LONG err;
    if (!(f = New((UBYTE *)LM_CurApName, d, size))) Fatal("no memory for the PowerPC program");
    f->indisk = 1; f->offset = at; f->cfrg = ResGet(CFRG, 0, 1);
    err = (WORD)PpcMac("FSMakeFSSpec", 4, 0, 0, LM_CurApName, (ULONG)f->spec);
    if (err) Log("the program's own file is not found (%ld); libraries are looked for beside it all the same\n", err);
    if ((err = Link(f)) || (err = Start())) {
        if (err == noLibrary) Fatal("the program needs the library %s, which is not here", Why);
        if (err == unresolved) Fatal("a library is not the right version: it has no %s", Why);
        if (err == initFailed) Fatal("the library %s did not start", Why);
        Fatal(err == noMemory ? "no memory for the PowerPC program" : "the PowerPC program is damaged (%ld)", err);
    }
    if (!f->main) Fatal("the PowerPC program has no beginning");
}
void PpcUnload(void)
{
    int i;
    for (i = MAXFRAG - 1; i >= 0; i--) if (Frag[i]) Free(Frag[i]);
    if (LateVec) FreeMem(LateVec, LATE * 8);
    LateVec = 0; NLate = 0; NOrder = 0;
}
void PpcEachImport(void (*fn)(struct PpcImport *))
{
    int i; ULONG k;
    for (i = 0; i < MAXFRAG; i++) if (Frag[i] && Frag[i]->imp) for (k = 0; k < Frag[i]->nimp; k++) fn(&Frag[i]->imp[k]);
    for (i = 0; i < NLate; i++) fn(&Late[i]);
}

/* ---- the calls: libraries while the program runs. A connection is the PpcFrag's address; one of Apple's libraries, which are not
 * containers here, the address of its name in the tables ---- */

#define G(name) static void G_##name(struct PpcCtx *c)
#define A(n) PpcArg(c, n)
#define R (c->r[3])
#define OSERR(x) ((ULONG)(LONG)(x))
static const char *Apple(ULONG id)
{
    int i;
    if (!id) return 0;
    for (i = 0; i < PpcNumGlues; i++) if ((ULONG)PpcGlues[i].lib == id) return PpcGlues[i].lib;
    for (i = 0; i < PpcNumMore; i++) if ((ULONG)PpcMore[i].lib == id) return PpcMore[i].lib;
    for (i = 0; i < PpcNumDsp; i++) if ((ULONG)PpcDsp[i].lib == id) return PpcDsp[i].lib;
    return 0;
}
static const char *AppleNamed(const UBYTE *p)
{
    char n[64]; int i;
    if (p[0] > 63) return 0;
    memcpy(n, p + 1, p[0]); n[p[0]] = 0;
    for (i = 0; i < PpcNumGlues; i++) if (!strcmp(PpcGlues[i].lib, n)) return PpcGlues[i].lib;
    for (i = 0; i < PpcNumMore; i++) if (!strcmp(PpcMore[i].lib, n)) return PpcMore[i].lib;
    for (i = 0; i < PpcNumDsp; i++) if (!strcmp(PpcDsp[i].lib, n)) return PpcDsp[i].lib;
    return 0;
}
static struct PpcFrag *Conn(ULONG id) { int i; for (i = 0; i < MAXFRAG; i++) if (Frag[i] && (ULONG)Frag[i] == id) return Frag[i]; return 0; }
/* a vector for one of Apple's functions, or 0 */
static ULONG LateImport(const char *lib, const UBYTE *p)
{
    static char names[LATE][64]; char n[64]; int i, there; PpcGlue g; const struct PpcCall *q = 0;
    if (!p[0] || p[0] > 63) return 0;
    memcpy(n, p + 1, p[0]); n[p[0]] = 0;
    for (i = 0; i < NLate; i++) if (!strcmp(names[i], n) && LateLib[i] == lib) return (ULONG)&LateVec[2 * i];
    g = PpcFindGlue(lib, n, &there);
    if (!g && !strcmp(lib, "InterfaceLib")) q = PpcFindCall(n);
    if ((!g && !q) || NLate == LATE || (!LateVec && !(LateVec = PpcGet(LATE * 8)))) return 0;
    strcpy(names[NLate], n); LateLib[NLate] = lib;
    Late[NLate].name = names[NLate]; Late[NLate].glue = g; Late[NLate].call = q; Late[NLate].n = 0;
    LateVec[2 * NLate] = (ULONG)&Frag[0]->vec[2 * Frag[0]->nimp]; LateVec[2 * NLate + 1] = (ULONG)&Late[NLate];
    return (ULONG)&LateVec[2 * NLate++];
}
/* the end of the three that load: start it, and tell the program */
static ULONG Tell(struct PpcFrag *f, LONG err, ULONG id, ULONG main, ULONG msg)
{
    if (!err) err = Start();
    else while (NOrder) if (Order[--NOrder]) Order[NOrder] = 0;
    if (err && f) { Release(f); f = 0; }
    if (id) WL(id, f ? (ULONG)f : 0);
    if (main) WL(main, f ? f->main : 0);
    if (msg) { int n = err ? strlen(Why) : 0; if (n > 254) n = 254; WB(msg, n); memcpy((void *)(msg + 1), Why, n); }
    if (err) Log("a PowerPC library was not loaded: %ld %s\n", err, Why);
    return OSERR(err);
}
G(GetSharedLibrary)
{
    const UBYTE *name = (UBYTE *)A(0); struct PpcFrag *f = 0; LONG err; const char *a = AppleNamed(name);
    Why[0] = 0;
    if (a) { if (A(3)) WL(A(3), (ULONG)a); if (A(4)) WL(A(4), 0); if (A(5)) WB(A(5), 0); R = 0; return; }
    err = name[0] > 62 ? noLibrary : Library(name, (A(2) & 3) != 2, A(2), &f);
    if (err == noLibrary && !Why[0]) { memcpy(Why, name + 1, name[0]); Why[name[0]] = 0; }
    R = Tell(f, err, A(3), A(4), A(5));
}
G(GetDiskFragment)
{
    ULONG spec = A(0), at = A(1), size, i; UBYTE *d; struct PpcFrag *f = 0; LONG err = noLibrary;
    const UBYTE *name = A(3) && RB(A(3)) ? (UBYTE *)A(3) : (UBYTE *)spec + 6;
    Why[0] = 0;
    if (!(A(4) & 4)) for (i = 1; i < MAXFRAG; i++)
        if (Frag[i] && Frag[i]->state == READY && Frag[i]->indisk && Frag[i]->offset == at && !memcmp(Frag[i]->spec, (void *)spec, 7 + RB(spec + 6))) { f = Frag[i]; f->refs++; err = 0; break; }
    if (!f && (A(4) & 3) != 2) {
        if (!(d = ReadFork((UBYTE *)spec, at, A(2), &size))) err = -43;
        else err = Add(name, d, size, (UBYTE *)spec, at, &f);
    }
    R = Tell(f, err, A(5), A(6), A(7));
}
G(GetMemFragment)
{
    ULONG size = A(1); UBYTE *d; struct PpcFrag *f = 0; LONG err = noMemory; static const UBYTE none[] = "\6memory";
    Why[0] = 0;
    if (size && (d = AllocMem(size, MEMF_ANY))) { memcpy(d, (void *)A(0), size); err = Add(A(2) && RB(A(2)) ? (UBYTE *)A(2) : none, d, size, 0, 0, &f); }
    R = Tell(f, err, A(4), A(5), A(6));
}
G(CloseConnection)
{
    struct PpcFrag *f = Conn(RL(A(0)));
    if (f && f->no) Release(f);
    else if (!f && !Apple(RL(A(0)))) { R = OSERR(noConnection); return; }
    WL(A(0), 0); R = 0;
}
G(FindSymbol)
{
    ULONG id = A(0), v = 0; const UBYTE *n = (UBYTE *)A(1); struct PpcFrag *f = Conn(id); const char *a = f ? 0 : Apple(id); int class = 2;
    if (!f && !a) { R = OSERR(noConnection); return; }
    v = f ? FindExport(f, (char *)n + 1, n[0], &class) : LateImport(a, n);
    if (A(2)) WL(A(2), v);
    if (A(3)) WB(A(3), class);
    R = v ? 0 : OSERR(noSymbol);
}
G(CountSymbols) { struct PpcFrag *f = Conn(A(0)); if (f) WL(A(1), Exports(f)); R = f ? 0 : OSERR(noConnection); }
G(GetIndSymbol)
{
    struct PpcFrag *f = Conn(A(0)); ULONG k = A(1), v, to = A(2); const char *s; int n, class;
    if (!f) { R = OSERR(noConnection); return; }
    if (k >= Exports(f)) { R = OSERR(noSymbol); return; }
    v = Export(f, k, &class, &s, &n); if (n > 255) n = 255;
    if (to) { WB(to, n); memcpy((void *)(to + 1), s, n); }
    if (A(3)) WL(A(3), v);
    if (A(4)) WB(A(4), class);
    R = 0;
}
#define I(n) { "InterfaceLib", #n, G_##n }
const struct PpcGlueEnt PpcFragCalls[] = { I(GetSharedLibrary), I(GetDiskFragment), I(GetMemFragment), I(CloseConnection), I(FindSymbol), I(CountSymbols), I(GetIndSymbol) };
const int PpcNumFrag = sizeof PpcFragCalls / sizeof *PpcFragCalls;
