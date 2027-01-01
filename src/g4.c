/* g4.c - Execintosh: work for the PowerPC of a MiniKick machine (OpenKick on a G4 Mac mini). There the 68k
 * is an emulated 68020, and a Zorro II board (maker 2011, product 4) runs native code for it: the inverse
 * colour table (0.15-0.5 s for the 68020 at every change of the colours, 3-6 ms there), CopyBits of 8 bits
 * into a rectangle, and the search for what changed on the screen.
 * Without that board nothing here does anything, and the 68k does the work as before. */
#include <exec/exec.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <string.h>
#include "mac.h"
#include "g4code.h"

/* the board's registers */
enum { B_ID = 0, B_FROM = 3, B_SIZE = 4, B_CALL = 8, B_NEWCODE = 9 };
struct call { ULONG done, fn, arg[8], result, us; };
/* one piece of memory that both processors see: 32 bytes is a line of the G4's cache */
struct shared { volatile ULONG at[8]; ULONG code[(sizeof G4Code + 31) / 32 * 8]; UBYTE col[1024], out[4096]; };
static volatile ULONG *Board;
static struct shared *Sh;
static UBYTE *ShMem;
static ULONG From, Size;                /* the memory that the G4 sees */
static int Tried;
enum { SHMEM = sizeof(struct shared) + 32 };

static void Find(void)
{
    struct Library *ExpansionBase = OpenLibrary("expansion.library", 0);
    struct ConfigDev *cd;
    volatile ULONG *b;
    Tried = 1;
    if (!ExpansionBase) return;
    cd = FindConfigDev(0, 2011, 4);
    CloseLibrary(ExpansionBase);
    if (!cd || (b = (volatile ULONG *)cd->cd_BoardAddr)[B_ID] != 0x4D4B5031) return;      /* "MKP1": 2011 is anybody's number */
    if (!(ShMem = AllocMem(SHMEM, MEMF_FAST | MEMF_PUBLIC | MEMF_CLEAR))) return;
    if ((ULONG)ShMem < b[B_FROM] || (ULONG)ShMem - b[B_FROM] > b[B_SIZE] - SHMEM) { G4Cleanup(); return; }
    Sh = (struct shared *)(((ULONG)ShMem + 31) & ~31UL);
    CopyMem((APTR)G4Code, Sh->code, sizeof G4Code);
    Sh->at[0] = (ULONG)Sh->code; Sh->at[1] = sizeof Sh->code;
    b[B_NEWCODE] = (ULONG)Sh->at;
    From = b[B_FROM]; Size = b[B_SIZE];
    Board = b;
    Log("MiniKick: the PowerPC makes the colour tables and copies pictures\n");
}

static int Sees(const void *p, ULONG n) { return (ULONG)p >= From && n <= Size && (ULONG)p - From <= Size - n; }
/* The call is on the caller's stack: a Time Manager task that draws may come in between. 0: not done */
static ULONG Call(ULONG job, ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f, ULONG g)
{
    ULONG room[sizeof(struct call) / 4 + 1];    /* the board wants an address by 4, a Mac stack is by 2 */
    volatile struct call *k = (volatile struct call *)(((ULONG)room + 3) & ~3UL);
    if (!Sees((const void *)k, sizeof *k)) return 0;
    k->done = 0;
    k->fn = (ULONG)Sh->code;
    k->arg[0] = job; k->arg[1] = a; k->arg[2] = b; k->arg[3] = c; k->arg[4] = d; k->arg[5] = e; k->arg[6] = f; k->arg[7] = g;
    Board[B_CALL] = (ULONG)k;                  /* the 68k goes on when it is done */
    return k->done == 1 ? k->result : 0;
}

/* cells 1-4094 of the inverse table at t, for the n entries of colour table ct that skip leaves in; 0: not done */
int G4InvTable(UBYTE *t, ULONG ct, int n, const UBYTE *skip)
{
    int e;
    UBYTE *p;
    if (!Tried) Find();
    if (!Board) return 0;
    for (e = 0, p = Sh->col; e < n; e++, p += 4) {
        ULONG q = ct + 8 + e * 8;
        p[0] = RW(q + 2) >> 8; p[1] = RW(q + 4) >> 8; p[2] = RW(q + 6) >> 8; p[3] = !skip[e];
    }
    if (!Call(1, (ULONG)Sh->col, (ULONG)Sh->out, n, 0, 0, 0, 0)) return 0;
    CopyMem(Sh->out + 1, t + 1, 4094);
    return 1;
}
/* a rectangle of 8-bit pixels: cm a colour map or 0, transp without colour bk, up from the last row on */
int G4Copy(UBYTE *d, LONG drb, const UBYTE *s, LONG srb, int w, int h, const UBYTE *cm, int transp, int bk, int up)
{
    if (!Tried) Find();
    if (!Board) return 0;
    if (w <= 0 || h <= 0) return 1;
    if (drb < 0 || srb < 0 || !Sees(d, drb * (h - 1) + w) || !Sees(s, srb * (h - 1) + w) || (cm && !Sees(cm, 256))) return 0;
    return Call(2 | (transp ? 0x100 : 0) | (up ? 0x200 : 0) | (ULONG)(bk & 255) << 16, (ULONG)d, drb, (ULONG)s, srb, w, h, (ULONG)cm);
}
/* the same, scaled: q as stretch() in tools/g4/work.c has it; the source rectangle lies in its picture */
int G4Stretch(const ULONG *q)
{
    ULONG i, *p;
    if (!Tried) Find();
    if (!Board) return 0;
    if ((LONG)q[3] <= 0 || (LONG)q[4] <= 0) return 1;
    if ((LONG)q[2] < 0 || (LONG)q[6] < 0 || !q[10] || !q[11] || !q[12] || !q[13] || q[10] > 32767 || q[11] > 32767 || q[12] > 32767 || q[13] > 32767) return 0;
    if (!Sees((void *)q[1], q[2] * (q[4] - 1) + q[3]) || !Sees((void *)q[5], q[6] * (q[12] - 1) + q[10]) || (q[7] && !Sees((void *)q[7], 256))) return 0;
    for (i = 0, p = (ULONG *)Sh->col; i < 14; i++) p[i] = q[i];
    return Call(5, (ULONG)p, 0, 0, 0, 0, 0, 0);
}
/* what differs between a and its shadow b, which gets it: see runs() in tools/g4/work.c. 0: not done */
int G4Runs(const UBYTE *a, UBYTE *b, int stride, int w, int h, UWORD *out, int max)
{
    if (!Board || !Sees(a, stride * h) || !Sees(b, stride * h) || !Sees(out, 4 + 8 * max)) return 0;
    return Call(3, (ULONG)a, (ULONG)b, stride, w, h, (ULONG)out, max);
}
int G4Sample(const UBYTE *a, const UBYTE *b, int stride, int w, int n, UBYTE *out)
{
    if (!Board || !Sees(a, stride * 8 * n) || !Sees(b, stride * 8 * n) || !Sees(out, n)) return 0;
    return Call(4, (ULONG)a, (ULONG)b, stride, w, n, (ULONG)out, 0);
}
int G4There(void) { if (!Tried) Find(); return Board != 0; }
void G4Cleanup(void)
{
    if (ShMem) FreeMem(ShMem, SHMEM);
    ShMem = 0; Sh = 0; Board = 0;
}
