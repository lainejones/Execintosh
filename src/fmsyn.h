/* fmsyn.h - a software FM synthesizer with the two-operator voices of the OPL2 chip, and a player for
 * QuickTime's music events. No Mac or Amiga calls in it: it also builds on a PC for tests. */
#ifndef FMSYN_H
#define FMSYN_H
#ifdef FMSYN_HOST
#include <stdint.h>
typedef uint8_t UBYTE; typedef int16_t WORD; typedef uint16_t UWORD; typedef int32_t LONG; typedef uint32_t ULONG;
#else
#include <exec/types.h>
#endif

#define FM_BANK 11908           /* a GENMIDI table: "#OPL_II#", 175 instruments of 36 bytes, their names */

int FmInit(int rate, int voices);               /* 0: no memory. voices: 1 to 18 */
void FmFree(void);
void FmBank(const UBYTE *genmidi);              /* instruments from a GENMIDI table (kept by the caller), 0 = the built-in ones */
/* a song: the tune header (instruments) and the events, both as longs; tpq = event time units a second.
 * The events are used in place. */
void FmSong(const ULONG *head, LONG nhead, const ULONG *ev, LONG nev, ULONG units);
void FmRewind(void);                            /* to the start, silent */
void FmVolume(int v);                           /* 256 = 1, up to 512 */
int FmRender(WORD *out, int n);                 /* n samples (a multiple of 32); 0 = the song is over and all is silent */
#endif
