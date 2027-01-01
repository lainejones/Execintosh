/* card.h - PowerPC contexts on MiniKick's board or on a CyberStorm PPC (kernel.S) */
#ifndef CARD_H
#define CARD_H
#include <exec/types.h>
#ifndef PPCCTX_THERE
struct PpcCtx { ULONG why, pc, address, us, slice, flags, cr, lr, ctr, xer, vrsave, a, fpscr[2], b[2], vscr[4], r[32]; double f[32]; ULONG v[32][4], c[12]; };
#endif
struct PpcMachine { const char *name; ULONG from, size; void (*run)(struct PpcCtx *c); void (*newcode)(ULONG at, ULONG size); void (*close)(void); };
struct PpcMachine *BoardOpen(void);     /* 0: not there */
struct PpcMachine *CardOpen(void);      /* 0: not there or not free; CardSays why */
extern const char *CardSays;
extern void (*CardStep)(const char *what);     /* told before each step that could hang; 0: nobody */
extern volatile UBYTE CardBusy;          /* the card runs a context: no other may be given to it now */
extern ULONG CardClock;                 /* its clock counts in a second */
#endif
