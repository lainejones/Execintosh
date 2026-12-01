/* rgn.h - Execintosh: QuickDraw regions as bands of x intervals (rgn.c) */
#ifndef EXECINTOSH_RGN_H
#define EXECINTOSH_RGN_H
#include <exec/types.h>

#define MAXX 64                 /* x boundaries per band (32 intervals) */
typedef struct { WORD t, b; int n; WORD x[MAXX]; } Band;
typedef struct { int n; Band *b; } RgnB;

enum { RGN_UNION, RGN_SECT, RGN_DIFF, RGN_XOR };

int RgnDecode(ULONG h, RgnB *out);
void RgnEncode(const RgnB *r, ULONG h);
void RgnOp(const RgnB *a, const RgnB *b, RgnB *out, int op);
void RgnFree(RgnB *r);
int RgnIsRect(ULONG h);
int RgnRow(const RgnB *r, WORD y, const WORD **xs);
int RgnContains(const RgnB *r, WORD v, WORD h);
void RgnOffset(RgnB *r, WORD dv, WORD dh);
void RgnFromRect(RgnB *r, WORD t, WORD l, WORD bo, WORD rt);
int RgnFromBits(RgnB *r, const UBYTE *base, LONG rb, WORD t, WORD l, WORD bo, WORD rt);

#endif
