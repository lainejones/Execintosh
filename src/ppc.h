/* ppc.h - Execintosh: PowerPC programs on a MiniKick machine or a PowerPC card (ppcmac.c, ppcfrag.c, ppcglue.c, ppccalls.c) */
#ifndef PPC_H
#define PPC_H
#include "mac.h"
/* one Mac OS function as a 68k trap: see tools/genppc.py */
struct PpcCall { const char *name; UWORD trap; ULONG sel; UBYTE where; char result; const char *args; };
extern const struct PpcCall PpcCalls[];
extern const int PpcNumCalls;

/* the state of PowerPC code that was stopped, as MiniKick's board $40 has it; at a multiple of 32 */
#define PPCCTX_THERE
struct PpcCtx { ULONG why, pc, address, us, slice, flags, cr, lr, ctr, xer, vrsave, a, fpscr[2], b[2], vscr[4], r[32]; double f[32]; ULONG v[32][4], c[12]; };

/* functions that are no trap: r = the registers (arguments from r[3] on, the answer in r[3]) */
typedef void (*PpcGlue)(struct PpcCtx *c);
struct PpcGlueEnt { const char *lib, *name; PpcGlue fn; };
extern const struct PpcGlueEnt PpcGlues[];
extern const int PpcNumGlues;
extern const struct PpcGlueEnt PpcDsp[];                       /* ppcdsp.c */
extern const int PpcNumDsp;
extern const struct PpcGlueEnt PpcMore[];                      /* ppcmore.c */
extern const int PpcNumMore;
ULONG PpcMac(const char *name, int n, ...);                     /* a Mac OS function by name, as a PowerPC program calls it */
ULONG T_CrsrDispatch(Regs *r, ULONG sp);                        /* ppcmore.c */
ULONG PpcDspState(void); extern ULONG PpcVBL; void PpcVBLRun(void);                      /* ppcdsp.c */
void PpcPoll(void);                                             /* while waiting: what the Mac's interrupts would do */

ULONG PpcArg(struct PpcCtx *c, int n);                          /* argument n (from 0), a register or in the caller's frame */
ULONG PpcRun(ULONG tvector, const ULONG *arg, int n);           /* call PowerPC code */
ULONG PpcCallNative(ULONG proc, const ULONG *arg, int n);       /* the same, or by a routine descriptor */
enum { PPCTHREADS = 512, PPCSTACK = 128 * 1024 };               /* as many as thread.c has; a thread's stack, if it doesn't say */
int PpcThreadNew(int n, ULONG size);
void PpcThreadEnd(int n);
void PpcThreadSwitch(int n);
ULONG PpcThreadSpace(int n);
ULONG T_ThreadDispatch(Regs *r, ULONG sp); int ThreadSlot(ULONG id);   /* thread.c */
void PpcNewCode(ULONG at, ULONG size);
ULONG PpcTrap(UWORD trap, ULONG *regs);                         /* an OS trap with d0-d7/a0-a4 in regs[0..12]; its d0 */
ULONG PpcCallProc(ULONG proc, ULONG info, const ULONG *arg);    /* call what a UniversalProcPtr points at */
extern int PpcOn, SlowCalls;
/* one page for both processors, for the calls of tools/g4/calls.c that need more than low memory */
enum { SH_CUR, SH_STATE, SH_IMPORT, SH_SCALE, SH_LIMIT, SH_POLL, SH_TBU, SH_LONGS = 32 };
extern volatile ULONG *PpcShared;                               /* always there: SH_CUR the running thread's ID, SH_STATE DrawSprocket's */
extern const char *PpcSays;
void *PpcGet(ULONG n);                                          /* memory that both processors see, cleared */

/* PEF containers: the program and its libraries (ppcfrag.c) */
enum { PPCSECT = 16 };
struct PpcImport { const char *name; const struct PpcCall *call; PpcGlue glue; ULONG n; };
struct PpcFrag {
    UBYTE name[64], spec[72];                                   /* Pascal's; the FSSpec of its file */
    ULONG block[10];                                            /* what its initialisation is given: CFragInitBlock */
    UBYTE *pef; ULONG pefsize, loader, offset;                  /* the container, its loader section, where it is in the file */
    struct { UBYTE *mem; ULONG size, at; } sect[PPCSECT]; int nsect;
    ULONG main, init, term;                                     /* transition vectors, or 0 */
    struct PpcImport *imp; ULONG *vec, nimp, nvec;              /* the vectors: 2 longs each, then the code */
    MacHandle cfrg; ULONG uses; int no, refs, state, indisk;    /* uses: a bit for each other one that it imports from */
};
struct PpcFrag *PpcProgram(void);
void PpcLoad(UBYTE *pef, ULONG size, ULONG at);
void PpcUnload(void);
int PpcIsVector(ULONG pc);
ULONG PpcFastCall(const char *name);
void PpcEachImport(void (*fn)(struct PpcImport *));
const struct PpcCall *PpcFindCall(const char *n);
PpcGlue PpcFindGlue(const char *lib, const char *n, int *known);
extern const struct PpcGlueEnt PpcFragCalls[];
extern const int PpcNumFrag;
int PpcOpen(const char *path, int want);                        /* is it a PowerPC program that can run here? */
void PpcStart(void);
void PpcCleanup(void);
int PpcGestalt(ULONG sel, ULONG *v);
ULONG PpcEntry(void);
void PpcInstallTraps(void);
#endif
