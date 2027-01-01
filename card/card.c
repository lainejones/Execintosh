/* card.c - the 68k's side of kernel.S: takes the CyberStorm PPC's PowerPC, gives it contexts, leaves it stopped as it was */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <libraries/configvars.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include "card.h"
#include "kernel.h"                     /* const ULONG kernel[], made by build.sh from kernel.S */

#define RESET (*(volatile UBYTE *)0xF60000)     /* bit $10: the PowerPC may run; written with $80: set, without: clear */
#define INTS  (*(volatile UBYTE *)0xF60030)     /* bit $40: no interrupts for the 68k while the PowerPC runs */
#define HOME  ((UBYTE *)0xFFF00000)
enum { ROOM = 0x20000 };
const char *CardSays = "";
void (*CardStep)(const char *what);
#define STEP(s) do if (CardStep) CardStep(s); while (0)
ULONG CardClock;
volatile UBYTE CardBusy;
static volatile ULONG *Box, *Ans;       /* to the kernel: in the card's memory; from it: in the chip memory, which nobody caches */
static UBYTE *Was, *BoxMem;
static struct PpcMachine Card, Board;

/* Neither processor watches the other's cache (kernel.S has its half of this). The 68k's is written out and emptied before the PowerPC goes on,
 * and emptied again after: interrupts and other tasks have read and written meanwhile */
static void Push(void) { CacheClearE(0, 0xFFFFFFFF, CACRF_ClearD); }
static void Post(ULONG what)            /* on its own and last: the PowerPC may start the moment it is in memory */
{
    Ans[0] = 0;
    Push();
    Box[0] = what;
    CacheClearE((APTR)Box, 32, CACRF_ClearD);
}
static int Answer(ULONG secs)
{
    ULONG i; struct DateStamp a, b;
    for (i = 0; i < 2000; i++) if (Ans[0]) return Ans[0] == 1;
    DateStamp(&a);
    for (;;) {
        for (i = 0; i < 20000; i++) if (Ans[0]) return Ans[0] == 1;
        DateStamp(&b);
        if ((b.ds_Minute - a.ds_Minute) * 3000 + b.ds_Tick - a.ds_Tick > (LONG)secs * 50) return 0;
    }
}
static void CardRun(struct PpcCtx *c)
{
    if ((c->pc & 3) || c->slice - 1 >= 100000) { c->why = 0x400; c->address = c->pc; return; }
    if (CardBusy) { c->why = 0x100; c->address = 0; return; }
    CardBusy = 1;
    Post((ULONG)c);
    { int ok = Answer(3); Push(); if (!ok) { c->why = 0x100; c->address = Ans[2]; c->us = Ans[1]; } }     /* the kernel itself: nothing runs any more */
    CardBusy = 0;
}
static void CardNew(ULONG at, ULONG size)
{
    if (!size) return;
    Box[1] = at; Box[2] = size;
    Post(1);
    Answer(3);
}
static void CardClose(void)
{
    if (Was) { RESET = 0x10; Delay(1); INTS = 0xC0; CopyMem(Was, HOME, ROOM); CacheClearU(); FreeMem(Was, ROOM); Was = 0; }
    if (BoxMem) { FreeMem(BoxMem, 96); BoxMem = 0; }
    if (Ans) { FreeMem((APTR)Ans, 32); Ans = 0; }
}
static ULONG Div(ULONG up, ULONG down, int bits)        /* up * 2^bits / down */
{
    ULONG q = up / down, r = up % down;
    while (bits--) { q <<= 1; r <<= 1; if (r >= down) { r -= down; q |= 1; } }
    return q;
}
static void Start(void) { Ans[0] = Ans[1] = 0; Box[0] = 0; CacheClearU(); INTS = 0x40; RESET = 0x90; }

struct PpcMachine *CardOpen(void)
{
    struct MemHeader *h; ULONG at = (ULONG)&h, bits; volatile ULONG *k = (volatile ULONG *)HOME; struct Node *l;
    static const ULONG clock[] = { 0x3CA0FFF0, 0x80A50000, 0x7C8C42E6, 0x90850004, 0x4BFFFFF8 };        /* r5: the answer's place; its clock to Ans[1], over and over (caches are off after a reset) */
    int i;
    CardSays = "no CyberStorm PPC here";
    if (!FindResident("CyberstormPPC.IDTag")) return 0;
    Forbid(); l = FindName(&SysBase->LibList, "ppc.library"); if (!l) l = FindName(&SysBase->LibList, "powerpc.library"); Permit();
    CardSays = "other PowerPC software has the card";
    if (l || (RESET & 0x10)) return 0;
    CardSays = "no memory of the card's";
    if (!(Ans = AllocMem(32, MEMF_CHIP | MEMF_CLEAR))) return 0;
    if ((ULONG)Ans >= 0x200000 || !(BoxMem = AllocMem(96, MEMF_FAST | MEMF_CLEAR))) { CardClose(); return 0; }
    Box = (volatile ULONG *)(((ULONG)BoxMem + 31) & ~31UL); at = (ULONG)Box;
    Forbid();
    for (h = (struct MemHeader *)SysBase->MemList.lh_Head; h->mh_Node.ln_Succ; h = (struct MemHeader *)h->mh_Node.ln_Succ)
        if (at >= (ULONG)h->mh_Lower && at < (ULONG)h->mh_Upper) break;
    if (!h->mh_Node.ln_Succ) h = 0;
    Permit();
    if (!h || !(Was = AllocMem(ROOM, MEMF_FAST))) { CardClose(); return 0; }
    Card.from = (ULONG)h->mh_Lower & 0xFF000000; Card.size = (ULONG)h->mh_Upper - Card.from;
    for (bits = 0x20000; bits < Card.size; bits <<= 1) ;
    if (bits > 0x10000000 || (Card.from & (bits - 1))) { CardClose(); return 0; }
    STEP("reading the kernel's place, $FFF00000");
    CacheClearU(); CopyMem(HOME, Was, ROOM);
    STEP("writing a clock test there");
    /* how fast does its clock go? */
    k[0] = (ULONG)Ans;
    for (i = 0; i < 5; i++) k[64 + i] = clock[i];
    STEP("starting the PowerPC");
    Start();
    for (i = 0; i < 50 && !Ans[1]; i++) Delay(1);
    CardSays = "the PowerPC does not start";
    if (!Ans[1]) { CardClose(); return 0; }
    {
        struct DateStamp a, b; ULONG x, y; LONG t;
        DateStamp(&a); do DateStamp(&b); while (a.ds_Tick == b.ds_Tick); x = Ans[1];
        do { DateStamp(&a); t = (a.ds_Minute - b.ds_Minute) * 3000 + a.ds_Tick - b.ds_Tick; } while (t < 25); y = Ans[1];
        CardClock = (y - x) / t * 50;
    }
    STEP("stopping it, and starting the kernel");
    RESET = 0x10; Delay(1);
    CopyMem((APTR)kernel, HOME, sizeof kernel);
    k[0] = (ULONG)Box; k[1] = Div(CardClock, 256000000, 32); k[2] = Div(1000000, CardClock, 32);
    k[3] = Card.from | ((bits >> 17) - 1) << 2 | 3; k[4] = Card.from | 0x42; k[5] = (ULONG)Ans;     /* $40: written through */
    Start();
    CardSays = "the kernel does not start";
    if (!Answer(3)) { CardClose(); return 0; }
    CardSays = "";
    Card.name = "CyberStorm PPC"; Card.run = CardRun; Card.newcode = CardNew; Card.close = CardClose;
    return &Card;
}

/* ---- MiniKick's board ---- */
static volatile ULONG *Regs;
static void BoardRun(struct PpcCtx *c) { Regs[16] = (ULONG)c; }
static void BoardNew(ULONG at, ULONG size) { ULONG room[3], *p = (ULONG *)(((ULONG)room + 3) & ~3UL); p[0] = at; p[1] = size; Regs[9] = (ULONG)p; }
static void BoardClose(void) { }
struct PpcMachine *BoardOpen(void)
{
    struct Library *ExpansionBase = OpenLibrary("expansion.library", 0); struct ConfigDev *cd;
    if (!ExpansionBase) return 0;
    cd = FindConfigDev(0, 2011, 4);
    CloseLibrary(ExpansionBase);
    if (!cd || (Regs = (volatile ULONG *)cd->cd_BoardAddr)[0] != 0x4D4B5031 || Regs[16] != sizeof(struct PpcCtx)) return 0;
    Board.name = "MiniKick"; Board.from = Regs[3]; Board.size = Regs[4]; Board.run = BoardRun; Board.newcode = BoardNew; Board.close = BoardClose;
    return &Board;
}
