/* kernel.S - a very small PowerPC kernel for the CyberStorm PPC: runs one context of ppc.h at a time until it wants the 68k (sc), its time is
 * over or it fails, as MiniKick's board does. It lies where the PowerPC starts, $FFF00000: the last 512 KB of the card's memory.
 * It works with translation off. A program runs in user mode and sees the card's memory, and the first 128 KB of the chip memory if it wants
 * (flag 2). Page 0 is write-protected there: the 68k runs at the same time and needs its vectors at every moment. A write below $100 goes to
 * a page nobody reads (flag 4), one to the rest of page 0 is let through, both by stepping over that one instruction.
 * The letter box, in the card's memory: $00 the 68k writes a context's address (go on with it) or 1 (there is new code: $04 from, $08 bytes).
 * The kernel's answer is in the chip memory: $00 1 done, 2 it failed itself ($04 the exception, $08 where).
 * Neither processor watches the other's cache. So:
 * - a program's memory is written through: what it wrote is in memory when it stops. Its data cache is thrown away before it goes on, for the
 *   68k may have written since. That is allowed only while nothing in it is newer than memory, so
 * - whatever the kernel itself writes (with translation off: not written through) it pushes out: PUSH
 * - the 68k can't read the answer from memory that it caches, hence the chip memory. The kernel sees that only in ANSWER, not cached */
#define K       0xFFF0                  /* upper half of the kernel's address; what the 68k puts into its first bytes: */
#define BOX     0x00
#define TICKS   0x04                    /* clock counts in 1/256 microsecond, times 2^32 */
#define MICROS  0x08                    /* microseconds in a clock count, times 2^32 */
#define UPPER   0x0C                    /* the card's memory as a block */
#define LOWER   0x10
#define ANS     0x14                    /* where the answer goes */
#define CTX     0x20                    /* the kernel's own */
#define BEGAN   0x24
#define UNTIL   0x28
#define STEP    0x2C
#define SAVE5   0x30
#define DUMMY   0x40
#define TABLE   0xFFF1                  /* 64 KB page table; page n is the first entry of group n */
#define PAGE0RW 0x01AA                  /* its second word: used, changed, not cached, guarded, may be written */
#define PAGE0RO 0x01AB
#define NOWHERE 0x4192                  /* the page at $FFF04000, cached, may be written */
#define C_WHY 0
#define C_PC 4
#define C_ADDRESS 8
#define C_US 12
#define C_SLICE 16
#define C_FLAGS 20
#define C_CR 24
#define C_LR 28
#define C_CTR 32
#define C_XER 36
#define C_FPSCR 48
#define C_GPR 80
#define C_FPR 208
#define ALL32 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31

    .macro  VECTOR at, to
    .org    \at
    mtspr   273,3
    mtspr   274,4
    mfcr    3
    mtspr   275,3
    li      3,\at
    b       \to
    .endm
    .macro  DISCARD                     /* the data cache's contents; r4 and r5 are lost */
    sync
    mfspr   4,1008
    ori     5,4,0x0400
    mtspr   1008,5
    isync
    mtspr   1008,4                      /* the 603e wants it taken back */
    sync
    isync
    .endm
    .macro  PAGE0 v                     /* page 0's entry; r3 is lost */
    lis     3,TABLE
    stw     \v,4(3)
    dcbf    0,3
    sync
    li      3,0
    tlbie   3
    sync
    isync
    .endm

    .section .text.kernel,"ax"
    .globl  kernel
kernel:
    .org    0x100
    b       begin
    VECTOR  0x200,caught
    VECTOR  0x300,data
    VECTOR  0x400,caught
    VECTOR  0x500,caught
    VECTOR  0x600,caught
    VECTOR  0x700,caught
    VECTOR  0x800,caught
    VECTOR  0x900,timer
    VECTOR  0xC00,caught
    VECTOR  0xD00,stepped
    VECTOR  0xF00,caught
    VECTOR  0x1300,caught
    VECTOR  0x1400,caught

    .org    0x2000
begin:
    lis     30,K
    li      0,0
    li      4,0x0C00                    /* caches: throw away what is in them, then on */
    ori     5,4,0xC000
    sync
    mtspr   1008,5
    isync
    li      5,0
    ori     5,5,0xC084
    sync
    mtspr   1008,5
    isync
    stw     0,CTX(30)
    stw     0,STEP(30)
    .irp    n,528,530,532,534,536,538,540,542
    mtspr   \n,0
    .endr
    isync
    lwz     4,LOWER(30)
    mtspr   529,4
    mtspr   537,4
    lwz     4,UPPER(30)
    mtspr   528,4
    mtspr   536,4
    li      4,0x2A                      /* 2 MB of chip memory, not cached, guarded, for the kernel only */
    mtspr   539,4
    li      4,0x3E
    mtspr   538,4
    lis     3,TABLE
    mtspr   25,3
    li      4,0x4000
    mtctr   4
    addi    3,3,-4
1:  stwu    0,4(3)
    bdnz    1b
    lis     3,TABLE                     /* the first 128 KB in address space 0 */
    li      4,32
    mtctr   4
    lis     4,0x8000
    li      5,PAGE0RW
2:  stw     5,4(3)
    stw     4,0(3)
    addi    3,3,64
    addi    5,5,0x1000
    bdnz    2b
    lis     3,TABLE
    li      5,PAGE0RO
    stw     5,4(3)
    li      4,2048                      /* the processor may look for it in memory */
    mtctr   4
4:  dcbf    0,3
    addi    3,3,32
    bdnz    4b
    sync
    lis     4,0x1000                    /* address space 1: nothing is there */
    ori     4,4,1
    .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    mtsr    \n,4
    .endr
    li      3,64
    mtctr   3
    li      3,0
3:  tlbie   3
    addi    3,3,0x1000
    bdnz    3b
    sync
    isync
    mfmsr   4
    ori     4,4,0x3000                  /* floating point; machine checks are exceptions */
    mtmsr   4
    isync
    li      4,1                         /* here we are */
    bl      say

idle:
    lwz     29,BOX(30)
1:  li      4,16                        /* the 68k works meanwhile, and needs the same memory */
    mtctr   4
6:  bdnz    6b
    dcbf    0,29
    lwz     31,0(29)
    cmpwi   31,0
    beq     1b
    isync
    stw     0,0(29)
    dcbf    0,29
    li      4,CTX                       /* the kernel's own lines */
    dcbf    4,30
    li      4,DUMMY
    dcbf    4,30
    DISCARD
    andi.   4,31,1
    bne     newcode

    stw     31,CTX(30)
    lwz     4,C_FLAGS(31)
    rlwinm  4,4,0,30,28                 /* 4 is about this time only */
    stw     4,C_FLAGS(31)
    andi.   4,4,2
    lis     5,0x1000                    /* no code from there */
    bne     2f
    ori     5,5,1
2:  mtsr    0,5
    isync
    lwz     4,C_PC(31)
    mtspr   26,4
    li      4,0
    ori     4,4,0xF072                  /* interrupts, user mode, floating point, translation, exceptions at $FFF00000 */
    mtspr   27,4
    lfd     0,C_FPSCR(31)
    mtfsf   255,0
    .irp    n,ALL32
    lfd     \n,(C_FPR+8*\n)(31)
    .endr
    lwz     4,C_CR(31)
    mtcr    4
    lwz     4,C_LR(31)
    mtlr    4
    lwz     4,C_CTR(31)
    mtctr   4
    lwz     4,C_XER(31)
    mtspr   1,4
    lwz     4,C_SLICE(31)
    lwz     5,TICKS(30)
    slwi    4,4,8
    mulhwu  4,4,5
    mftb    5
    stw     5,BEGAN(30)
    add     5,5,4
    stw     5,UNTIL(30)
    mtspr   22,4
    .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    lwz     \n,(C_GPR+4*\n)(31)
    .endr
    lwz     31,(C_GPR+124)(31)
    rfi

/* an exception: r3 which one, its old value in SPRG1, r4's in SPRG2, the condition register in SPRG3 */
caught:
    lis     4,K
    lwz     4,CTX(4)
    cmpwi   4,0
    beq     dead
    stw     0,C_GPR(4)
    stw     1,(C_GPR+4)(4)
    stw     2,(C_GPR+8)(4)
    stmw    5,(C_GPR+20)(4)
    mr      31,4
    lis     30,K
    lwz     29,BOX(30)
    mfspr   5,273
    mfspr   6,274
    mfspr   7,275
    mflr    8
    mfctr   9
    mfspr   10,1
    mfspr   11,26
    stw     5,(C_GPR+12)(31)
    stw     6,(C_GPR+16)(31)
    stw     7,C_CR(31)
    stw     8,C_LR(31)
    stw     9,C_CTR(31)
    stw     10,C_XER(31)
    stw     11,C_PC(31)
    mfmsr   6
    ori     6,6,0x3000
    mtmsr   6
    isync
    .irp    n,ALL32
    stfd    \n,(C_FPR+8*\n)(31)
    .endr
    mffs    0
    stfd    0,C_FPSCR(31)
    addi    5,30,DUMMY                  /* a lwarx of this program is not the next one's */
    stwcx.  5,0,5
    li      0,0
    mr      12,3
    lwz     5,STEP(30)
    cmpwi   5,0
    beq     1f
    stw     0,STEP(30)
    li      5,PAGE0RO
    PAGE0   5
1:  mfspr   6,19                        /* the address of a fault: DAR, or where it was */
    cmpwi   12,0x300
    beq     2f
    cmpwi   12,0x600
    beq     2f
    mr      6,11
2:  cmpwi   12,0x400
    bne     3f
    cmpwi   11,-16                      /* $FFFFFFF0: the end */
    bne     3f
    li      12,0
3:  cmpwi   12,0x500                    /* nobody here to serve one: a pause */
    bne     4f
    li      12,0x900
4:  mftb    5
    lwz     7,BEGAN(30)
    subf    5,7,5
    lwz     7,MICROS(30)
    mulhwu  5,5,7
    stw     5,C_US(31)
    stw     6,C_ADDRESS(31)
    stw     12,C_WHY(31)
    stw     0,CTX(30)
    li      4,15                        /* 480 bytes: as far as it was written */
    mtctr   4
    mr      5,31
5:  dcbf    0,5
    addi    5,5,32
    bdnz    5b
answer:
    li      4,1
    bl      say
    b       idle

say:                                    /* r4, r3 and r6 to the 68k, r4 last; r5 and r7 are lost */
    sync                                /* all that was written comes before */
    lwz     7,ANS(30)
    mfmsr   5
    ori     5,5,0x0010
    mtmsr   5
    isync
    stw     3,4(7)
    stw     6,8(7)
    eieio
    stw     4,0(7)
    sync
    rlwinm  5,5,0,28,26
    mtmsr   5
    isync
    blr

newcode:                                /* the PowerPC writes it once more itself: that is how WinUAE's PowerPC finds out that its translation is old */
    lwz     4,4(29)
    lwz     5,8(29)
    add     5,5,4
    rlwinm  4,4,0,0,29
    mr      6,4
1:  lwz     7,0(4)
    stw     7,0(4)
    addi    4,4,4
    cmplw   4,5
    blt     1b
    rlwinm  6,6,0,0,26
    mr      4,6
2:  dcbst   0,4
    addi    4,4,32
    cmplw   4,5
    blt     2b
    sync
3:  icbi    0,6
    addi    6,6,32
    cmplw   6,5
    blt     3b
    sync
    isync
    b       answer

dead:                                   /* an exception in the kernel itself */
    lis     30,K
    mfspr   6,26
    li      4,2
    bl      say
1:  b       1b

data:                                   /* a write to page 0? */
    mfspr   3,18
    xoris   3,3,0x0A00
    cmpwi   3,0
    bne     1f
    mfspr   3,19
    cmplwi  3,0x1000
    bge     1f
    lis     4,K
    stw     5,SAVE5(4)
    cmplwi  3,0x100
    li      5,PAGE0RW
    bge     2f
    lwz     3,CTX(4)
    lwz     5,C_FLAGS(3)
    ori     5,5,4
    stw     5,C_FLAGS(3)
    lis     5,K
    ori     5,5,NOWHERE
2:  PAGE0   5
    li      5,1
    stw     5,STEP(4)
    mfspr   3,27
    ori     3,3,0x0400                  /* one instruction, no interrupts */
    rlwinm  3,3,0,17,15
    mtspr   27,3
    b       resume
1:  li      3,0x300
    b       caught

stepped:
    lis     4,K
    stw     5,SAVE5(4)
    li      5,PAGE0RO
    PAGE0   5
    li      5,0
    stw     5,STEP(4)
    mfspr   3,27
    rlwinm  3,3,0,22,20
    ori     3,3,0x8000
    mtspr   27,3
    b       resume

timer:                                  /* one may have been waiting from before: is it really time? */
    lis     4,K
    stw     5,SAVE5(4)
    lwz     5,UNTIL(4)
    mftb    3
    subf.   3,3,5
    ble     1f
    mtspr   22,3
resume:
    lwz     5,SAVE5(4)
    mfspr   3,275
    mtcr    3
    mfspr   3,273
    mfspr   4,274
    rfi
1:  lwz     5,SAVE5(4)
    li      3,0x900
    b       caught
kernel_end:
