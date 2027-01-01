/* mac.h - Execintosh: shared declarations for the Mac Toolbox layer.
 * Mac code runs natively on the 680x0; Mac and Amiga are both big-endian, so Mac data structures
 * are used as they are in memory. Mac low-memory globals live at their real addresses
 * ($100-$1FFF), which ReserveLow / RsrvWarm / PrepareEmul keep free at boot. */
#ifndef EXECINTOSH_MAC_H
#define EXECINTOSH_MAC_H

#include <exec/types.h>

typedef LONG OSErr32;
typedef ULONG MacPtr;           /* a Mac address (same as an Amiga address) */
typedef ULONG MacHandle;        /* address of a master pointer */
typedef ULONG ResType;

/* Registers as saved by ALineEntry (entry.s). sp of the caller = &pc + 4. */
typedef struct Regs {
    ULONG d[8];
    ULONG a[7];
    ULONG extra;    /* non-zero: pushed as a return address before going to pc */
    ULONG pc;       /* in: address of the trap word (bit 0 = called through a stub); out: where to go */
} Regs;

/* Big-endian access to Mac memory (native, the CPU is big-endian) */
#define RL(a)       (*(volatile ULONG *)(ULONG)(a))
#define RW(a)       (*(volatile UWORD *)(ULONG)(a))
#define RB(a)       (*(volatile UBYTE *)(ULONG)(a))
#define WL(a, v)    (*(volatile ULONG *)(ULONG)(a) = (ULONG)(v))
#define WW(a, v)    (*(volatile UWORD *)(ULONG)(a) = (UWORD)(v))
#define WB(a, v)    (*(volatile UBYTE *)(ULONG)(a) = (UBYTE)(v))
#define SW(a)       ((WORD)RW(a))

/* Low-memory globals (Inside Macintosh / Multiversal names) */
#define LM_MemTop       0x108
#define LM_BufPtr       0x10C
#define LM_HeapEnd      0x114
#define LM_TheZone      0x118
#define LM_CPUFlag      0x12F
#define LM_ApplLimit    0x130
#define LM_SysEvtMask   0x144
#define LM_SysVersion   0x15A
#define LM_Ticks        0x16A
#define LM_MBState      0x172
#define LM_KeyMap       0x174
#define LM_Time         0x20C
#define LM_BootDrive    0x210
#define LM_KbdType      0x21E
#define LM_MemErr       0x220
#define LM_ROM85        0x28E
#define LM_SysZone      0x2A6
#define LM_ApplZone     0x2AA
#define LM_ROMBase      0x2AE
#define LM_RAMBase      0x2B2
#define LM_DoubleTime   0x2F0
#define LM_CaretTime    0x2F4
#define LM_Lo3Bytes     0x31A
#define LM_MinStack     0x31E
#define LM_DefltStack   0x322
#define LM_FSFCBLen     0x3F6
#define LM_ScrnBase     0x824
#define LM_MTemp        0x828
#define LM_RawMouse     0x82C
#define LM_Mouse        0x830
#define LM_MainDevice   0x8A4
#define LM_DeviceList   0x8A8
#define LM_QDExist      0x8F3
#define LM_CurApRefNum  0x900
#define LM_CurrentA5    0x904
#define LM_CurStackBase 0x908
#define LM_CurApName    0x910
#define LM_CurJTOffset  0x934
#define LM_CurPageOption 0x936
#define LM_ApFontID     0x984
#define LM_WindowList   0x9D6
#define LM_GrayRgn      0x9EE
#define LM_MenuList     0xA1C
#define LM_MenuHook     0xA30
#define LM_TopMapHndl   0xA50
#define LM_SysMapHndl   0xA54
#define LM_SysMap       0xA58
#define LM_CurMap       0xA5A
#define LM_ResLoad      0xA5E
#define LM_ResErr       0xA60
#define LM_TmpResLoad   0xB9F
#define LM_SysFontFam   0xBA6
#define LM_SysFontSiz   0xBA8
/* profiling (PROF option): Prof[] in EClock ticks */
enum { PR_CMP, PR_WCP, PR_TIME, PR_TRAPS, PR_COPYBITS, PR_FILL, PR_TEXT, PR_ROWDIFF, PR_SHADOW, PR_START };
extern int ProfOn;
extern unsigned long long Prof[10];
unsigned long long ProfNow(void);
#define LM_MBarHeight   0xBAA
#define LM_MMU32Bit     0xCB2
#define LM_TheGDevice   0xCC8
#define LM_END          0x2000          /* we own $100 .. $1FFF */

/* Mac error codes */
#define noErr           0
#define paramErr        (-50)
#define memFullErr      (-108)
#define nilHandleErr    (-109)
#define memWZErr        (-111)
#define memPurErr       (-112)
#define memLockedErr    (-117)
#define resNotFound     (-192)
#define resFNotFound    (-193)
#define addResFailed    (-194)
#define rmvResFailed    (-196)
#define fnfErr          (-43)
#define eofErr          (-39)
#define ioErr           (-36)

/* Trap handler types. Toolbox: gets the caller's sp (first argument = the last one pushed), returns
 * the new sp after popping the arguments. OS: gets the trap word with its flag bits; result in d0. */
typedef ULONG (*TBProc)(Regs *r, ULONG sp);
typedef void (*OSProc)(Regs *r, UWORD trap);

/* trap.c */
void TrapInit(void);
void TrapCleanup(void);
/* the Mac screen: 640x480, or what WINDOW mode / SIZE= chose (display.c) before InitGraf */
extern int ScrW, ScrH;
#define SCRW ScrW
#define SCRH ScrH

/* depth.c: DEPTH=1 and 4, the program's own low-colour screen beside the 8-bit one (Screen) */
extern UBYTE *Screen, *MacScreen;
extern int ScrBits, DepthOn, DepthStale, MacRow;
int DepthInit(UBYTE *screen, const UBYTE *near);
void DepthFree(void);
void DepthMark(int l, int t, int r, int b);
void DepthIn(void);
void DepthOut(void);
static __inline UBYTE **ScreenP(void) { if (DepthStale) DepthIn(); return &Screen; }
#define SCRBASE ((ULONG)(DepthOn ? MacScreen : Screen))     /* the screen's address and row length as the program sees them */
#define SCRROW (DepthOn ? MacRow : SCRW)

void SetTB(UWORD trap, TBProc p);
void SetOS(UWORD trap, OSProc p);
ULONG TrapDispatch(Regs *r);
void Fatal(const char *fmt, ...) __attribute__((noreturn));
void Log(const char *fmt, ...);
const char *TrapName(UWORD trap);
const char *WhereIs(ULONG pc);
void SegRegister(int id, ULONG base, ULONG size);
void TrapReport(void);
extern int TraceOn;
extern ULONG OSPatch[256], TBPatch[1024];

/* mem.c */
int MemInit(ULONG heapsize);
void MemCleanup(void);
void MemInstallTraps(void);
MacHandle MMNewHandle(ULONG size, int clear);
MacHandle MMNewEmptyHandle(void);
void MMDisposeHandle(MacHandle h);
ULONG MMGetHandleSize(MacHandle h);
MacPtr MMNewPtr(ULONG size, int clear);
void MMDisposePtr(MacPtr p);
void MMSetFlags(MacHandle h, UBYTE set, UBYTE clr);
UBYTE MMGetFlags(MacHandle h);
int MMSetHandleSize(MacHandle h, ULONG size);
#define MPF_LOCK  0x80
#define MPF_PURGE 0x40
#define MPF_RSRC  0x20
extern ULONG HeapLo, HeapHi;

/* res.c */
int ResOpenFork(const char *path, const char *macname);
void FileMacPath(ULONG pname, char *out, int outsize, char *leaf);
const UBYTE *TextSysFOND(WORD fam, ULONG *len);
const UBYTE *TextSysFontRes(ULONG type, WORD id, ULONG *len);
void ResInstallTraps(void);
void ResCleanup(void);
MacHandle ResGet(ResType type, WORD id, int one);

/* seg (trap.c) */
void SegInstallTraps(void);
void MiscInstallTraps(void);

/* g4.c: the PowerPC of a MiniKick machine */
int G4There(void);
int G4InvTable(UBYTE *t, ULONG ct, int n, const UBYTE *skip);
int G4Copy(UBYTE *d, LONG drb, const UBYTE *s, LONG srb, int w, int h, const UBYTE *cm, int transp, int bk, int up);
int G4Stretch(const ULONG *q);
int G4Runs(const UBYTE *a, UBYTE *b, int stride, int w, int h, UWORD *out, int max);
int G4Sample(const UBYTE *a, const UBYTE *b, int stride, int w, int n, UBYTE *out);
void G4Cleanup(void);

/* main.c */
void MacExit(int code) __attribute__((noreturn));
extern ULONG MacA5;
extern char AppDir[256];

/* entry.s */
extern void TrapCode(void);
extern void ALineEntry(void);
extern LONG RunMac(ULONG entry, ULONG a5, ULONG sp);
extern void MacExitAsm(LONG code) __attribute__((noreturn));

#endif
