/* main.c - Execintosh: run the 68k Macintosh Warcraft natively on AmigaOS.
 *
 *   Execintosh [DIR] [HEAP=kbytes] [PEER=host[:port]] [NETPORT=n] [LOG=file] [TRACE] ...
 *   Execintosh DIR APP=name [CD=...] [HEAP=kbytes] SETICON   (writes the icon's tool types, see SetIcon)
 *
 * Started from the Shell or from its Workbench icon (tool types HEAP, PEER, NETPORT, LOG, DIR, ...).
 * DIR (default: Execintosh's own drawer) holds Warcraft's files: "Warcraft" with its resource fork as
 * "Warcraft.rsrc", and "War Data" with "War Data.rsrc". A resource fork may also be an AppleDouble
 * file "._<name>", as MacBrowse/MacMount write it when the Mac files are dragged over on Workbench.
 * Needs a 68020 or better and the low 8 KB of memory kept free at boot (ReserveLow, RsrvWarm or
 * PrepareEmul, as for ShapeShifter): the Mac globals live there. TRACE writes every trap to
 * DIR/Execintosh.trace. */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <dos/dostags.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>
#include <proto/intuition.h>
#include <proto/icon.h>
#include <workbench/startup.h>
#include <workbench/workbench.h>
#include <workbench/icon.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "mac.h"
#include "ppc.h"
static int WantPpc;                     /* PPC: the PowerPC half of a program that has both */

extern struct ExecBase *SysBase;
static const char Version[] __attribute__((used)) = "$VER: Execintosh 0.11.12 (1.1.2027)";

ULONG MacA5, MacStackLo, MacStackHi;
ULONG PollLo, PollHi;           /* the running stack, for the VBlank poll (entry.s, thread.c) */
char AppDir[256];
char AppName[64] = "Warcraft";         /* APP=: the Mac program whose resource fork is loaded */
int FromWB;                             /* started from Workbench: messages as requesters */
extern struct WBStartup *_WBenchMsg;

/* a message for the user: the Shell window, or a requester when started from Workbench */
void Say(const char *text)
{
    if (FromWB) {
        struct EasyStruct es = { sizeof(struct EasyStruct), 0, (UBYTE *)"Execintosh", (UBYTE *)"%s", (UBYTE *)"OK" };
        EasyRequestArgs(0, &es, 0, (APTR)&text);
    } else {
        PutStr((STRPTR)text);
        PutStr((STRPTR)"\n");
    }
}
APTR OldTrapCode;

static UBYTE *SavedLow;

/* The exception vectors move out of the Mac program's way. A Mac program runs in supervisor mode on a
 * Mac and a write through a NULL pointer into the vectors goes unnoticed there; here it broke the
 * Amiga at the next exception. Prince of Persia 2 writes a long at address $20 (the privilege
 * violation vector, which exec uses for every Supervisor() call) when its intro ends. With the vector
 * base register pointing at a copy of the table, what is written at 0..$3FF is harmless. Only where
 * the table is still at address 0 (nothing else has moved it); it goes back at exit. */
extern ULONG GetVBRSup(void), SetVBRSup(void);
extern ULONG NewVBR;
static APTR OurVectors;
static void VectorsAway(void)
{
    if (!(SysBase->AttnFlags & AFF_68010)) return;
    if (!(OurVectors = AllocMem(1024, MEMF_PUBLIC))) return;
    Disable();
    if (Supervisor((APTR)GetVBRSup) == 0) {
        CopyMem((APTR)0, OurVectors, 1024);
        NewVBR = (ULONG)OurVectors;
        Supervisor((APTR)SetVBRSup);
        Enable();
    } else {
        Enable();
        FreeMem(OurVectors, 1024); OurVectors = NULL;
    }
}
/* back to address 0, with the vectors as they are now (called with the old contents of 0..$FF not yet
 * restored: the table's own copy is the good one) */
static void VectorsBack(void)
{
    if (!OurVectors) return;
    Disable();
    if (Supervisor((APTR)GetVBRSup) == (ULONG)OurVectors) {
        CopyMem((UBYTE *)OurVectors + 8, (APTR)8, 0x100 - 8);
        NewVBR = 0;
        Supervisor((APTR)SetVBRSup);
        Enable();
        FreeMem(OurVectors, 1024);
    } else Enable();                        /* someone else has taken the register since: the table stays */
    OurVectors = NULL;
}
static APTR A5Block, StackBlock;
static ULONG A5Size, StackSize = 256 * 1024;
static struct Task *Me;
static int TrapsOn;

struct Device *TimerBase;
static struct timerequest TimeReq;
static struct EClockVal Start;
static ULONG EFreq;

static ULONG ExitTicks, ShotEvery, TraceAt;
static int TimedOut;        /* ended by TIME=, not by the program */
static char QuitNote[420];  /* what to tell the user after the screen is closed (the program quit at once) */
int ProfOn;
unsigned long long Prof[10];         /* see PR_ in mac.h */
unsigned long long ProfNow(void);
void TrapProfReport(ULONG efreq);

void TraceStart(void);
int ScrW = 640, ScrH = 480;            /* the Mac screen (mac.h) */
static int Exiting;
void QDDumpScreen(const char *path);
void QDCleanup(void);
void QDInstallTraps(void);
void WinInstallTraps(void);
void PalInstallTraps(void);
void FileInstallTraps(void);
void FileCleanup(void);
void TimeInstallTraps(void);
void TimeCleanup(void);
void SoundInstallTraps(void);
void AEInstallTraps(void);
extern BPTR LogFH;
void InputScript(const char *s);
int DisplayOpen(void);
void DisplayClose(void);
void DisplayRefresh(int force);
extern int AutoStub;
static ULONG Ticks(void);
ULONG Mem24;                            /* MEMF_24BITDMA with the MEM24 option, else 0 */

void MacExit(int code)
{
    if (!Exiting) {
        char path[300];
        Exiting = 1;
        if (ProfOn) {
            unsigned long long tot = ProfNow() - Prof[PR_START];
            static const char *nm[9] = { "screen compare (sampling)", "display refresh (all)", "Time Manager (incl. screen)", "all traps", "CopyBits", "fills", "text", "row compare (Convert)", "shadow copies" };
            int i;
            Log("profile: %ld ms in all\n", (long)(tot * 1000 / EFreq));
            for (i = 0; i < 9; i++) Log("  %-28s %7ld ms  %3ld%%\n", nm[i], (long)(Prof[i] * 1000 / EFreq), (long)(Prof[i] * 100 / tot));
            TrapProfReport(EFreq);
        }
        strcpy(path, AppDir);
        AddPart(path, "Execintosh.shot", sizeof path);
        QDDumpScreen(path);
        { extern void PalDump(const char *); extern int TraceOn; if (TraceOn) { strcpy(path, AppDir); AddPart(path, "Execintosh.pal", sizeof path); PalDump(path); } }
    }
    MacExitAsm(code);
}

/* SCRIPT "shot": a screenshot now, named by the Mac's TickCount in seconds */
void ScriptShot(void)
{
    char path[300], name[16];
    sprintf(name, "shot%03ld", (long)(RL(LM_Ticks) / 60));
    strcpy(path, AppDir);
    AddPart(path, name, sizeof path);
    QDDumpScreen(path);
}

void TimeCheck(void)
{
    ULONG t = Ticks();
    static ULONG nextshot;
    if (ShotEvery && t >= nextshot) {
        char path[300], name[16];
        if (nextshot) {
            sprintf(name, "shot%03ld", t / 60);
            strcpy(path, AppDir);
            AddPart(path, name, sizeof path);
            QDDumpScreen(path);
            { extern void DisplayCheck(void); DisplayCheck(); }
        }
        nextshot = t + ShotEvery * 60;
    }
    if (TraceAt && t >= TraceAt) { TraceAt = 0; TraceStart(); }
    if (ExitTicks && t >= ExitTicks) {
        TimedOut = 1;
        Log("TIME is up (%ld s; Mac TickCount %ld s)\n", ExitTicks / 60, (long)(RL(LM_Ticks) / 60));
        { extern void DumpMenus(void); DumpMenus(); }
        MacExit(0);
    }
}

/* Ticks: 60 per second since start */
/* The program ended by itself within 20 seconds, before a key or a mouse click reached it: from
 * Workbench that is a screen that flashes and nothing else, and nobody knows why (a missing file or
 * CD, a loader that wants to start the real program, something Execintosh lacks). Say so. */
unsigned long long RunT0;
unsigned long long ProfNow(void);
ULONG EClockFreq(void);
static char ChainName[64];      /* the program that takes over when this one ends (ChainTo) */
static void QuitCheck(void)
{
    extern int InputSeen, LastMissVol; extern char LaunchWanted[], LastMiss[];
    ULONG secs = (ULONG)((ProfNow() - RunT0) / EClockFreq());
    if (TimedOut || InputSeen || secs >= 20 || ChainName[0]) return;   /* (a starter program's end is as it should be) */
    Log("the program ended by itself after %lu s without any input\n", secs);
    if (LaunchWanted[0])
        sprintf(QuitNote, "The Mac program ended by itself within %lu seconds.\n\n"
                          "It tried to start another program, \"%s\",\nwhich Execintosh cannot do. "
                          "If that program is in the\ndrawer, start it instead (APP=name or its own icon).", secs + 1, LaunchWanted);
    else if (LastMiss[0] && LastMissVol)
        sprintf(QuitNote, "The Mac program ended by itself within %lu seconds.\n\n"
                          "It looked for a disk named \"%s\" and did not find it.\nIf that is its CD, give it to Execintosh: add the game\n"
                          "again with its CD, or use CD= (see the README).", secs + 1, LastMiss);
    else if (LastMiss[0])
        sprintf(QuitNote, "The Mac program ended by itself within %lu seconds.\n\n"
                          "The last file it looked for and did not find was\n\"%s\".\n"
                          "If that file belongs to the program, copy it into the\ndrawer; LOG=RAM:Execintosh.log shows more.", secs + 1, LastMiss);
    else
        sprintf(QuitNote, "The Mac program ended by itself within %lu seconds,\nbefore any key or mouse click.\n\n"
                          "A file or its CD may be missing, or it needs something\nExecintosh does not have yet. "
                          "To find out, start it with\nLOG=RAM:Execintosh.log and look at the end of that file.", secs + 1);
}
/* a starter program: the program it launches takes its place. Execintosh cleans up, ends, and runs itself
 * again with APP= the new one, the other options and the screen of the first */
static LONG WantDepth;
static char OrigLine[2048];
int ChainTo(const char *name)
{
    char p[400];
    BPTR l;
    if (!stricmp(name, AppName) || strlen(name) > 31) return 0;
    strcpy(p, AppDir); AddPart((STRPTR)p, (STRPTR)name, sizeof p - 8); strcat(p, ".rsrc");
    if (!(l = Lock((STRPTR)p, ACCESS_READ))) {
        char a[40];
        sprintf(a, "._%s", name);
        strcpy(p, AppDir); AddPart((STRPTR)p, (STRPTR)a, sizeof p);
        if (!(l = Lock((STRPTR)p, ACCESS_READ))) return 0;
    }
    UnLock(l);
    strcpy(ChainName, name);
    return 1;
}
static void ChainRun(void)
{
    extern int WantW, WantH;
    static char cmd[2600];
    char me[300], *s = OrigLine, *d;
    const char *nm;
    char cli[108];
    BPTR in, out;
    if (!NameFromLock(GetProgramDir(), (STRPTR)me, sizeof me)) return;
    if (FromWB) nm = (const char *)_WBenchMsg->sm_ArgList->wa_Name;
    else { if (!GetProgramName((STRPTR)cli, sizeof cli)) strcpy(cli, "Execintosh"); nm = (const char *)FilePart((STRPTR)cli); }
    AddPart((STRPTR)me, (STRPTR)nm, sizeof me);
    sprintf(cmd, "\"%s\" ", me);
    d = cmd + strlen(cmd);
    while (*s && *s != '\n') {          /* the options again, without APP= */
        char *e = s;
        int q = 0;
        while (*e == ' ') e++;
        s = e;
        while (*e && *e != '\n' && (q || *e != ' ')) { if (*e == '"') q = !q; e++; }
        if (e > s && strnicmp(s, "APP=", 4) && strnicmp(s, "\"APP=", 5)) { memcpy(d, s, e - s); d += e - s; *d++ = ' '; }
        s = e;
    }
    sprintf(d, "APP=\"%s\"", ChainName);
    if (!WantDepth && ScrBits != 8) sprintf(d + strlen(d), " DEPTH=%d", ScrBits);
    if (WantW > 0 && !strstr(cmd, "SIZE=")) sprintf(d + strlen(d), " SIZE=%dx%d", WantW, WantH);
    if (!FromWB) { SystemTags((STRPTR)cmd, NP_StackSize, 65536, TAG_DONE); return; }
    in = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"CON:20/30/600/120/Execintosh/AUTO/CLOSE/WAIT", MODE_NEWFILE);
    if (SystemTags((STRPTR)cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out, SYS_Asynch, TRUE, NP_StackSize, 65536, TAG_DONE) == -1) {
        if (in) Close(in);
        if (out) Close(out);
    }
}

/* the Mac screen a program needs, when no SIZE= or DEPTH= says otherwise: known by its creator code (the
 * first long of its 'BNDL') */
/* the program's creator (its 'BNDL' owner): GetProcessInformation's processSignature */
ULONG AppCreator = 0x3F3F3F3F;
static void ScreenFor(void)
{
    static const struct { ULONG creator; UWORD bits, w, h; } known[] = {
        { 0x4F696473, 4, 0, 0 },            /* 'Oids': 2 or 16 colours */
        { 0x6463326A, 1, 512, 342 },        /* 'dc2j' Beyond Dark Castle: 2 colours, rows of 64 bytes */
        { 0x44464452, 0, 512, 342 },        /* 'DFDR' Defender of the Crown */
        { 0x4B494E47, 0, 512, 342 },        /* 'KING' The King of Chicago */
        { 0x4D435250, 4, 0, 0 },            /* 'MCRP' SimCity 1.4c: quits on more than 16 colours */
        { 0x53414E54, 4, 0, 0 },            /* 'SANT' SimAnt Color: asks to switch to 16 colours; the
                                             * black and white build (no 'clut') draws in 1 bit */
        { 0x534D4C53, 4, 0, 0 },            /* 'SMLS' SimLife: the same */
        { 0x57494C44, 0, 0, 0 },            /* 'WILD' HyperCard: plain GrafPort windows (below) */
    };
    extern int WantW, WantH;
    static const WORD ids[] = { 128, 132, 0 };
    int i, k;
    ScrBits = WantDepth == 1 || WantDepth == 4 ? WantDepth : 8;
    if (WantDepth && ScrBits != WantDepth && WantDepth != 8) Log("DEPTH=%ld: only 1, 4 and 8 are there\n", WantDepth);
    {   /* HyperCard 1.x under another creator: a stack made into a program of its own (MacGhost) */
        extern MacHandle ResGetNamed(ULONG type, UBYTE *name);
        extern int PlainWindows;
        if (ResGetNamed(0x434F4445, (UBYTE *)"\011HyperTalk")) { PlainWindows = 1; Log("this program is HyperCard: old GrafPort windows\n"); }
    }
    for (i = 0; i < 3; i++) {
        MacHandle h = ResGet(0x424E444C, ids[i], 1);
        ULONG c;
        if (!h || !RL(h) || MMGetHandleSize(h) < 4) continue;
        c = RL(RL(h));
        AppCreator = c;
        for (k = 0; k < (int)(sizeof known / sizeof known[0]); k++) if (known[k].creator == c) {
            if (known[k].bits && !WantDepth) ScrBits = known[k].bits;
            if (c == 0x57494C44) {             /* 'WILD' HyperCard 1.x: its windows are old GrafPorts (window.c) */
                extern int PlainWindows;
                PlainWindows = 1;
            }
            if (c == 0x53414E54 && !WantDepth) {
                extern int ResCount1(ULONG type);
                if (!ResCount1(0x636C7574)) ScrBits = 1;
            }
            if (known[k].w && !WantW && !WantH) { WantW = known[k].w; WantH = known[k].h; }
            Log("this program is known: screen %dx%d, %d bits\n", WantW ? WantW : 640, WantH ? WantH : 480, ScrBits);
        }
        return;
    }
}
unsigned long long ProfNow(void)
{
    struct EClockVal v;
    ReadEClock(&v);
    return (unsigned long long)v.ev_hi << 32 | v.ev_lo;
}
ULONG EClockFreq(void) { struct EClockVal v; return ReadEClock(&v); }
static ULONG Ticks(void)
{
    struct EClockVal now;
    unsigned long long d;
    ReadEClock(&now);
    d = ((unsigned long long)now.ev_hi << 32 | now.ev_lo) - ((unsigned long long)Start.ev_hi << 32 | Start.ev_lo);
    return (ULONG)(d * 60 / EFreq);
}
static ULONG T_TickCount(Regs *r, ULONG sp)
{
    WL(sp, RL(LM_Ticks));                   /* counted by the VBlank server (timeman.c) */
    return sp;
}

/* The FPU's control register belongs to the task and can arrive with any rounding mode: a Shell on a
 * 68060 machine handed over $10 (toward zero), the math libraries then gave 10^-1 just under 0.1, and
 * Dark Forces' 3D object reader (SANE decimal conversion) rejected its own files. Mac programs start
 * with 0: to nearest, extended precision. The old value goes back at exit. */
static ULONG OldFPCR;
static int HaveFPCR;
static ULONG GetFPCR(void) { register ULONG d0 __asm("d0"); __asm volatile(".word 0xF200,0xB000" : "=r"(d0)); return d0; }
static void SetFPCR(ULONG v) { register ULONG d0 __asm("d0") = v; __asm volatile(".word 0xF200,0x9000" : : "r"(d0)); }
static void RestoreFPCR(void) { if (HaveFPCR) { SetFPCR(OldFPCR); HaveFPCR = 0; } }

/* The low memory is not kept free. With ReserveLow next to Execintosh (it is in the package), offer to
 * reserve it now: ReserveLow puts its small module into memory and restarts the Amiga, and from then on
 * the memory is free at every reset until the Amiga is switched off. If ReserveLow comes back, it did
 * not restart: its own words say why. */
static void ReserveAndRestart(void)
{
    static const char *how = "Put ReserveLow (or PrepareEmul) at the start of S:Startup-Sequence.";
    struct EasyStruct es = { sizeof(struct EasyStruct), 0, (UBYTE *)"Execintosh",
        (UBYTE *)"Execintosh needs the lowest memory of the Amiga kept free from the start,\n"
                 "as ShapeShifter does: the Mac's own variables go there.\n\n"
                 "Execintosh can reserve it now with ReserveLow and restart the Amiga.\n"
                 "It then stays reserved until the Amiga is switched off. To have it\n"
                 "every time, put ReserveLow at the start of S:Startup-Sequence.",
        (UBYTE *)"Reserve and restart|Cancel" };
    BPTR l = Lock((STRPTR)"PROGDIR:ReserveLow", ACCESS_READ), in, out;
    char msg[400], txt[300], cmd[300];
    LONG n;
    /* (by its full name: the Shell that SystemTags starts has no PROGDIR: of its own) */
    if (l && !NameFromLock(l, (STRPTR)cmd + 1, sizeof cmd - 2)) { UnLock(l); l = 0; }
    if (!l) {
        sprintf(msg, "Execintosh needs the low 8 KB of memory reserved at boot.\n%s", how);
        Say(msg);
        return;
    }
    UnLock(l);
    if (!EasyRequestArgs(0, &es, 0, 0)) return;
    in = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"T:ExecintoshRL.txt", MODE_NEWFILE);
    cmd[0] = '"'; strcat(cmd, "\"");
    SystemTags((STRPTR)cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
    txt[0] = 0;                                 /* still here: it did not restart */
    if ((out = Open((STRPTR)"T:ExecintoshRL.txt", MODE_OLDFILE))) {
        n = Read(out, txt, sizeof txt - 1);
        txt[n > 0 ? n : 0] = 0;
        Close(out);
    }
    DeleteFile((STRPTR)"T:ExecintoshRL.txt");
    sprintf(msg, "The low memory could not be reserved:\n\n%s\n%s", txt[0] ? txt : "(ReserveLow said nothing)\n", how);
    Say(msg);
}

static int CheckMachine(void)
{
    struct MemHeader *chip;
    if (!(SysBase->AttnFlags & AFF_68020)) {
        Say("Execintosh needs a 68020 or better.");
        return 0;
    }
    if (SysBase->AttnFlags & (AFF_68881 | AFF_68882 | AFF_FPU40)) {
        OldFPCR = GetFPCR();
        HaveFPCR = 1;
        atexit(RestoreFPCR);
        SetFPCR(0);
    }
    Forbid();
    chip = (struct MemHeader *)FindName(&SysBase->MemList, "chip memory");
    Permit();
    if (!chip || (ULONG)chip < LM_END) {
        ReserveAndRestart();
        return 0;
    }
    return 1;
}

/* the clock as the Mac has it in Time ($20C): seconds since 1 January 1904, local time, from the Amiga's.
 * It stayed 0: every program saw 1904, and Warlords, which seeds its dice from it, threw a 1 every time
 * and never got past setting up a new game. TimeRun (timeman.c) moves it on */
static ULONG TimeBase;
void MacClock(void) { WL(LM_Time, TimeBase + RL(LM_Ticks) / 60); }
static void MacClockInit(void)
{
    struct DateStamp ds;
    DateStamp(&ds);
    TimeBase = (ULONG)(ds.ds_Days + 27029) * 86400UL + (ULONG)ds.ds_Minute * 60UL + (ULONG)ds.ds_Tick / TICKS_PER_SECOND;
    TimeBase -= RL(LM_Ticks) / 60;
    MacClock();
}
static void SetupLowMem(void)
{
    char app[64];
    app[0] = strlen(AppName) > 31 ? 31 : strlen(AppName);
    memcpy(app + 1, AppName, app[0]);
    memset((void *)0x100, 0, LM_END - 0x100);
    MacClockInit();
    /* the address bits of a master pointer: every one an Amiga address can have, our heap is above 16 MB. ($00FFFFFF
     * as on a 24-bit Mac: MacinTalk wrote its phonemes into chip memory.) Positive: HyperBasic code takes it as a
     * length that means "all of it" */
    WL(LM_Lo3Bytes, 0x7FFFFFFF);
    /* RndSeed, another one at every start as on a Mac: HyperCard takes its random numbers' seed from here, and from 0
     * Random gives 0 for ever (MacGhost's ghost knew one word) */
    WL(0x156, ((TimeBase * 69069UL + RL(LM_Ticks)) & 0x3FFFFFFF) | 1);
    WW(LM_ROM85, 0x3FFF);                   /* Color QuickDraw, 128K ROMs or later */
    WB(LM_CPUFlag, (SysBase->AttnFlags & AFF_68040) ? 4 : (SysBase->AttnFlags & AFF_68030) ? 3 : 2);
    WW(LM_SysVersion, 0x0755);              /* (a PowerPC program: 7.6.1, set once it is open) */
    WB(LM_MMU32Bit, 1);
    WB(LM_ResLoad, 1);
    WW(LM_MBarHeight, 20);
    WW(LM_SysFontFam, 0);
    WW(LM_SysFontSiz, 12);
    WW(LM_ApFontID, 3);                     /* the application font: Geneva */
    WL(LM_DoubleTime, 30);
    WL(LM_CaretTime, 32);
    WB(LM_KbdType, 2);
    WW(LM_SysEvtMask, 0xFFEF);
    WW(LM_FSFCBLen, 94);                    /* HFS */
    {   /* ROMBase: a ROM header with only the version word at +8 ($067C, the 32-bit clean Color QuickDraw
         * ROMs of the IIci/Quadra days); there is no ROM at the Mac's $40800000 here. HyperCard 1.2.1 reads
         * the version there and said it "requires more recent ROMs" */
        static ULONG rom[64];
        memset(rom, 0, sizeof rom);
        WW((ULONG)rom + 8, 0x067C);
        WL(LM_ROMBase, (ULONG)rom);
    }
    {   /* jCacheFlush ($6F4): the routine a program calls to flush the caches after making code, here
         * move.l d0,-(sp); moveq #1,d0; _HWPriv; move.l (sp)+,d0; rts. ResEdit 2.1.3 calls it on a 68020
         * and up; with 0 there it ran through low memory into an illegal instruction */
        static UWORD flush[6] = { 0x2F00, 0x7001, 0xA198, 0x201F, 0x4E75, 0 };
        WL(0x6F4, (ULONG)flush);
        CacheClearU();
    }
    {   /* JSwapFont ($8E0): the Font Manager's FMSwapFont, which HyperCard 1.x calls directly with the trap's
         * Pascal arguments (result space, inRec) and a return address on top. The stub takes the return
         * address off, makes the trap, and puts it back:
         * move.l (sp)+,ret; _FMSwapFont; move.l ret,-(sp); rts */
        static UWORD swap[10];
        static ULONG ret;
        ULONG a = (ULONG)&ret;
        swap[0] = 0x23DF; swap[1] = a >> 16; swap[2] = a;           /* move.l (a7)+,ret.l */
        swap[3] = 0xA901;                                           /* _FMSwapFont */
        swap[4] = 0x2F39; swap[5] = a >> 16; swap[6] = a;           /* move.l ret.l,-(a7) */
        swap[7] = 0x4E75;                                           /* rts */
        WL(0x8E0, (ULONG)swap);
        CacheClearU();
    }
    {   /* the Mac's hardware pointers (VIA $1D4, SoundBase $266, ASCBase $CC0) lead to dummy memory: a
         * program that drives the sound hardware itself writes there instead of at address 0 and the
         * low vectors. Lemmings' music driver (MDRV 11, a VBL task) fills the Mac Plus sound buffer at
         * SoundBase+$40 and clears a VIA bit; with NULL pointers that crashed the Amiga ("memory freed
         * twice" alert). Nothing is heard from it. */
        static UBYTE via[0x2000], snd[0x400], asc[0x1000];
        WL(0x1D4, (ULONG)via);
        WL(0x266, (ULONG)snd);
        WL(0xCC0, (ULONG)asc);
        /* SdVolume ($260): the speaker volume, 0-7. Marathon plays no sound effect at all while it
         * is 0 (a Mac with the volume turned down); a Mac with the volume up has 7 */
        WB(0x260, 7);
    }
    {   /* Address 0: on a Mac it holds a junk pointer, so a NIL handle dereferenced by mistake reads and
         * writes somewhere harmless. Here it held 0, and such a handle led to the Amiga's own exception
         * vectors: Pirates! Gold fades its first screen through a colour table it only makes later
         * (a NIL handle) and cleared $8-$800, the line-A vector included; the next trap reset the
         * Amiga. It points at a zeroed scratch block while a program runs (put back at exit). */
        static UBYTE nilsink[0x10000];
        ULONG p = (ULONG)nilsink;
        CopyMem(&p, (APTR)0, 4);            /* (CopyMem: a plain store to address 0 is undefined C) */
    }
    WL(LM_MinStack, 0x2000);
    WL(LM_DefltStack, StackSize);
    WW(LM_CurJTOffset, 32);
    memcpy((void *)LM_CurApName, app, app[0] + 1);
}

/* SETICON: write APP=, CD=, HEAP= (and DIR= when the game is not in Execintosh's own drawer) into
 * the tool types of the icon of this Execintosh program, so that a double-click on it starts this
 * game; give Execintosh's drawer and the one above it a drawer icon where they have none
 * (InstallGame's new drawer), so Workbench shows them. Other tool types stay. */
static int SetIcon(const char *cd, LONG *heap)
{
    struct Library *IconBase = OpenLibrary("icon.library", 36);
    struct DiskObject *dob;
    static char p[300], v[4][300], nm[108];
    STRPTR tt[40], *old;
    int n = 0, k, rc = 20, dir = 0;
    BPTR pd = GetProgramDir(), gl;
    if (!IconBase) { Say("Execintosh SETICON: no icon.library"); return 20; }
    if (!GetProgramName((STRPTR)nm, sizeof nm)) strcpy(nm, "Execintosh");
    if (!NameFromLock(pd, (STRPTR)p, sizeof p)) p[0] = 0;
    AddPart((STRPTR)p, FilePart((STRPTR)nm), sizeof p);
    if (!(dob = GetDiskObject((STRPTR)p))) {
        Say("Execintosh SETICON: there is no Execintosh.info next to Execintosh");
        CloseLibrary(IconBase);
        return 20;
    }
    sprintf(v[0], "APP=%s", AppName);
    tt[n++] = (STRPTR)v[0];
    if (cd && *cd) { sprintf(v[1], "CD=%.290s", cd); tt[n++] = (STRPTR)v[1]; }
    sprintf(v[2], "HEAP=%ld", heap ? (long)*heap : 16384L);
    tt[n++] = (STRPTR)v[2];
    if ((gl = Lock((STRPTR)AppDir, ACCESS_READ))) {  /* the game elsewhere: DIR=, as a full path */
        if (SameLock(gl, pd) != LOCK_SAME) {
            strcpy(v[3], "DIR=");
            if (NameFromLock(gl, (STRPTR)v[3] + 4, sizeof v[3] - 4)) tt[n++] = (STRPTR)v[3], dir = 1;
        }
        UnLock(gl);
    }
    old = dob->do_ToolTypes;
    for (k = 0; old && old[k] && n < 39; k++) {     /* keep the others, drop the old APP/CD/HEAP/DIR */
        const char *s = (const char *)old[k];
        if (!strnicmp(s, "APP=", 4) || !strnicmp(s, "CD=", 3) || !strnicmp(s, "HEAP=", 5) || !strnicmp(s, "DIR=", 4)) continue;
        tt[n++] = old[k];
    }
    tt[n] = 0;
    dob->do_ToolTypes = tt;
    {   /* the Mac program's own icon (appicon.c) instead of Execintosh's: a 4-colour planar image,
         * and with icon.library 44+ (OS 3.5) the colour image with its own palette */
        extern int AppIcon(const char *, const char *, UBYTE *, UBYTE *, UBYTE *);
        static UBYTE pix[1024], pal[768], planes[256];
        static struct Image img;
        int nc = AppIcon(AppDir, AppName, pix, pal, planes);
        if (nc) {
            img.LeftEdge = img.TopEdge = 0; img.Width = img.Height = 32; img.Depth = 2;
            img.ImageData = (UWORD *)planes; img.PlanePick = 3; img.PlaneOnOff = 0; img.NextImage = 0;
            dob->do_Gadget.GadgetRender = &img;
            dob->do_Gadget.SelectRender = 0;
            dob->do_Gadget.Flags = (dob->do_Gadget.Flags & ~GFLG_GADGHIGHBITS) | GFLG_GADGHCOMP | GFLG_GADGIMAGE;
            dob->do_Gadget.Width = 32; dob->do_Gadget.Height = 32;
            if (IconBase->lib_Version >= 44) {
                struct TagItem t[] = {
                    {ICONCTRLA_SetWidth, 32}, {ICONCTRLA_SetHeight, 32},
                    {ICONCTRLA_SetPaletteSize1, nc}, {ICONCTRLA_SetPalette1, (ULONG)pal},
                    {ICONCTRLA_SetTransparentColor1, 0}, {ICONCTRLA_SetImageData1, (ULONG)pix},
                    {ICONCTRLA_SetPaletteSize2, 0}, {ICONCTRLA_SetPalette2, 0},
                    {ICONCTRLA_SetImageData2, 0}, {TAG_DONE, 0}};
                IconControlA(dob, t);
            }
        }
    }
    if (PutDiskObject((STRPTR)p, dob)) rc = 0;
    dob->do_ToolTypes = old;
    FreeDiskObject(dob);
    if (rc) Say("Execintosh SETICON: could not write Execintosh.info");
    else {
        BPTR l = DupLock(pd);
        for (k = 0; l && k < 2; k++) {              /* Execintosh's drawer, then the one above it */
            BPTR up = ParentDir(l);
            struct DiskObject *d;
            if (!up) break;                          /* a volume's root: it has its own disk icon */
            if (NameFromLock(l, (STRPTR)p, sizeof p)) {
                if ((d = GetDiskObject((STRPTR)p))) FreeDiskObject(d);
                else if ((d = GetDefDiskObject(WBDRAWER))) {
                    d->do_CurrentX = d->do_CurrentY = NO_ICON_POSITION;
                    if (d->do_DrawerData) {                  /* the default window is too small for a label */
                        d->do_DrawerData->dd_NewWindow.LeftEdge = 100 - 40 * k;  /* below/right of the one above */
                        d->do_DrawerData->dd_NewWindow.TopEdge = 70 - 30 * k;
                        d->do_DrawerData->dd_NewWindow.Width = 300;
                        d->do_DrawerData->dd_NewWindow.Height = 120;
                    }
                    PutDiskObject((STRPTR)p, d);
                    FreeDiskObject(d);
                }
            }
            UnLock(l);
            l = up;
        }
        if (l) UnLock(l);
        printf("Execintosh icon set: %s%s%s%s%s\n", v[0], cd && *cd ? " " : "", cd && *cd ? v[1] : "",
               dir ? " " : "", dir ? v[3] : "");
    }
    CloseLibrary(IconBase);
    return rc;
}
int main(void)
{
    static LONG args[30];
    struct RDArgs *rda;
    ULONG heap = 16 * 1024, above, below, jtsize, jtoff, code0;
    MacHandle h0;
    char path[300];
    LONG rc = 20;

    {   /* parse the command line from GetArgStr(): libnix's startup has already read Input() */
        static char line[2048];
        struct RDArgs *src = AllocDosObject(DOS_RDARGS, 0);
        STRPTR a = GetArgStr();
        int n;
        static char tt[512];
        if (_WBenchMsg) {               /* Workbench: Execintosh's own tool types make the argument line */
            static const char *keys[] = { "DIR", "HEAP", "PEER", "NETPORT", "LOG", "TIME", "SCRIPT", "SHOTS", "TRACEAT", "APP", "CD", "CUE", "SIZE", "MODEID", "DEPTH", "MUSIC", "RMB", 0 };
            static const char *sw[] = { "TRACE", "STRICT", "PROF", "WINDOW", "VRAM", "VRAMLOCK", "MEM24", "PPC", 0 };
            struct Library *IconBase = OpenLibrary("icon.library", 36);
            struct WBArg *wa = _WBenchMsg->sm_ArgList;
            FromWB = 1;
            tt[0] = 0;
            if (IconBase && wa) {
                BPTR old = CurrentDir(wa->wa_Lock);
                struct DiskObject *dob = GetDiskObject(wa->wa_Name);
                CurrentDir(old);
                if (dob) {
                    int k;
                    STRPTR v;
                    for (k = 0; keys[k]; k++)
                        if ((v = FindToolType(dob->do_ToolTypes, (STRPTR)keys[k])) && *v && strlen(tt) + strlen(v) < 480) {
                            strcat(tt, keys[k]); strcat(tt, "=\""); strcat(tt, (char *)v); strcat(tt, "\" ");
                        }
                    for (k = 0; sw[k]; k++)
                        if (FindToolType(dob->do_ToolTypes, (STRPTR)sw[k])) { strcat(tt, sw[k]); strcat(tt, " "); }
                    FreeDiskObject(dob);
                }
            }
            if (IconBase) CloseLibrary(IconBase);
            a = (STRPTR)tt;
        }
        n = a ? strlen(a) : 0;
        if (n > (int)sizeof line - 2) n = sizeof line - 2;
        memcpy(line, a ? (char *)a : "", n);
        if (!n || line[n - 1] != '\n') line[n++] = '\n';
        line[n] = 0;
        strcpy(OrigLine, line);
        if (!src) return 20;
        src->RDA_Source.CS_Buffer = line;
        src->RDA_Source.CS_Length = n;
        src->RDA_Source.CS_CurChr = 0;
        rda = ReadArgs("DIR,HEAP/K/N,TRACE/S,TIME/K/N,STRICT/S,LOG/K,SCRIPT/K,SHOTS/K/N,TRACEAT/K/N,PROF/S,PEER/K,NETPORT/K/N,APP/K,CD/K,CUE/K,SETICON/S,DRAWERNAME/S,LAUNCHER/S,GAMENAME/S,WINDOW/S,SIZE/K,VRAM/S,MODEID/K,VRAMLOCK/S,MEM24/S,DEPTH/K/N,MUSIC/K,RMB/K,PPC/S,SLOWCALLS/S", args, src);
        if (!rda) {
            char m[200];
            Fault(IoErr(), (STRPTR)"Execintosh", (STRPTR)m, sizeof m);
            Say(m);
            FreeDosObject(DOS_RDARGS, src);
            return 20;
        }
    }
    if (args[18] && !FromWB && args[0]) {          /* GAMENAME: the name for a game's drawer: DIR's last part without a trailing " Folder" (for InstallGame) */
        static char nm[108];
        size_t n;
        strncpy(nm, (char *)FilePart((STRPTR)args[0]), sizeof nm - 1);
        n = strlen(nm);
        if (n && nm[n - 1] == '/') nm[--n] = 0;
        if (n > 7 && !stricmp(nm + n - 7, " Folder")) nm[n - 7] = 0;
        printf("%s\n", nm);
        FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);
        return 0;
    }
    if (args[16] && !FromWB) {                      /* DRAWERNAME: print DIR's own name if it is a drawer, else WARN (for InstallGame) */
        /* a drive ("CD0:", the Mac CD in the CD drive) is never locked: it is read as a Mac disk */
        extern int FileIsDrive(const char *);
        BPTR l = args[0] && !FileIsDrive((char *)args[0]) ? Lock((STRPTR)args[0], ACCESS_READ) : 0;
        struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
        int e = 5;
        if (l && fib && Examine(l, fib) && fib->fib_DirEntryType > 0 && fib->fib_FileName[0]) {
            printf("%s\n", (char *)fib->fib_FileName);
            e = 0;
        }
        if (fib) FreeDosObject(DOS_FIB, fib);
        if (l) UnLock(l);
        FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);
        return e;
    }    {   /* no game given (no DIR, no APP, no Warcraft beside Execintosh) or LAUNCHER: the game list */
        BPTR w = 0;
        if (args[17] || (!(args[0] && *(char *)args[0]) && !(args[12] && *(char *)args[12])
                         && !(w = Lock((STRPTR)"PROGDIR:Warcraft", ACCESS_READ)))) {
            extern int Launcher(void);
            FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);
            return Launcher();
        }
        if (w) UnLock(w);
    }
    if (args[0] && *(char *)args[0]) strncpy(AppDir, (char *)args[0], sizeof AppDir - 1);
    else if (!NameFromLock(GetProgramDir(), (STRPTR)AppDir, sizeof AppDir)) strcpy(AppDir, "PROGDIR:");
    if (args[12] && *(char *)args[12]) { strncpy(AppName, (char *)args[12], sizeof AppName - 1); AppName[31] = 0; }
    {   /* APP= may be an AmigaDOS pattern ("SimCity 2000#?Edition": the (R) sign is hard to type):
         * the first file in DIR that matches, not counting forks and Execintosh's own files */
        char pat[80];
        if (ParsePatternNoCase((STRPTR)AppName, (STRPTR)pat, sizeof pat) == 1) {
            struct AnchorPath *ap = AllocVec(sizeof(struct AnchorPath) + 256, MEMF_CLEAR);
            char look[300];
            if (ap) {
                LONG e;
                ap->ap_Strlen = 256;
                strcpy(look, AppDir); AddPart((STRPTR)look, (STRPTR)AppName, sizeof look);
                for (e = MatchFirst((STRPTR)look, ap); !e; e = MatchNext(ap)) {
                    const char *n = (const char *)ap->ap_Info.fib_FileName;
                    size_t ln = strlen(n);
                    if (ap->ap_Info.fib_DirEntryType > 0 || n[0] == '.' || (ln > 5 && !stricmp(n + ln - 5, ".rsrc")) || (ln > 5 && !stricmp(n + ln - 5, ".info"))) continue;
                    strncpy(AppName, n, 31); AppName[31] = 0;
                    break;
                }
                MatchEnd(ap);
                FreeVec(ap);
            }
        }
    }
    if (args[5] && !args[15] && !LogFH) LogFH = Open((STRPTR)args[5], MODE_NEWFILE);   /* (now: CD= logs what it mounts) */
    if (args[13] && *(char *)args[13] && !args[15]) { extern void FileSetCD(const char *); FileSetCD((char *)args[13]); }  /* CD="Volume=drawer" */
    if (args[14] && *(char *)args[14] && !args[15]) { extern void FileSetCue(const char *); FileSetCue((char *)args[14]); }  /* CUE=file.cue: the CD's track list */
    {   /* the program's files must be there: say which ones are missing and where they go
         * (War Data only for Warcraft itself; another program finds its own data) */
        const char *need[3];
        char miss[300], fp[300];
        int k;
        need[0] = AppName; need[1] = stricmp(AppName, "Warcraft") ? 0 : "War Data"; need[2] = 0;
        miss[0] = 0;
        for (k = 0; need[k]; k++) {
            BPTR l;
            int rs = 0;
            strcpy(fp, AppDir); AddPart((STRPTR)fp, (STRPTR)need[k], sizeof fp - 8);
            if (k == 1 && !(l = Lock((STRPTR)fp, ACCESS_READ))) { strcat(miss, "  War Data\n"); }
            else if (k == 1) UnLock(l);
            strcat(fp, ".rsrc");
            if ((l = Lock((STRPTR)fp, ACCESS_READ))) { UnLock(l); rs = 1; }
            else {
                char ad[300];
                strcpy(ad, AppDir); strcat(ad, ""); AddPart((STRPTR)ad, (STRPTR)"._", sizeof ad - 64);
                strcat(ad, need[k]);
                if ((l = Lock((STRPTR)ad, ACCESS_READ))) { UnLock(l); rs = 1; }
            }
            if (!rs) { strcat(miss, "  "); strcat(miss, need[k]); strcat(miss, ".rsrc  (or ._"); strcat(miss, need[k]); strcat(miss, ")\n"); }
        }
        if (miss[0]) {
            char m[900];
            if (need[1])
                sprintf(m, "Execintosh needs the Mac Warcraft files in\n%s\n\nMissing:\n%s\n"
                        "Copy \"Warcraft\" and \"War Data\" from the Warcraft CD or a Mac disk\n"
                        "into this drawer with MacBrowse/MacMount (drag them on Workbench:\n"
                        "the resource forks come along as ._Warcraft and ._War Data).", AppDir, miss);
            else
                sprintf(m, "Execintosh needs the Mac program \"%s\" in\n%s\n\nMissing:\n%s\n"
                        "Copy it (and the files it uses) into this drawer with MacBrowse/MacMount:\n"
                        "the resource fork comes along as ._%s.", AppName, AppDir, miss, AppName);
            Say(m);
            FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);   /* (our own RDArgs: FreeArgs leaves it) */
            FileCleanup();                          /* (a CD= image or drive is mounted already) */
            if (LogFH) { Close(LogFH); LogFH = 0; }
            return 20;
        }
    }
    if (args[15] && !FromWB) {                      /* SETICON: only write the icon, do not start */
        int e = SetIcon((char *)args[13], (LONG *)args[1]);
        FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);
        return e;
    }
    if (args[1]) heap = *(LONG *)args[1];
    /* MEM24: heap, stack and globals below 16 MB, for programs of the 24-bit days that keep flags in
     * the top byte of an address or mask it off (The King of Chicago's loader does) */
    if (args[24]) { Mem24 = MEMF_24BITDMA; Log("MEM24: the Mac's memory is taken from below 16 MB\n"); }
    if (args[2]) SetVar("ExecintoshTrace", "1", 1, GVF_LOCAL_ONLY);
    if (args[3]) ExitTicks = *(LONG *)args[3] * 60;
    if (args[4]) AutoStub = 0;
    if (args[5] && !LogFH) LogFH = Open((STRPTR)args[5], MODE_NEWFILE);
    if (args[6]) InputScript((char *)args[6]);
    if (args[7]) ShotEvery = *(LONG *)args[7];
    if (args[8]) TraceAt = *(LONG *)args[8] * 60;
    ProfOn = args[9] != 0;
    { extern void NetSetup(const char *, LONG); NetSetup((char *)args[10], args[11] ? *(LONG *)args[11] : 0); }
    {   /* WINDOW: the Mac screen in a Workbench window, 640x480; SIZE=WxH: another size there;
         * SIZE=MAX: as big as the Workbench screen allows. (Read here, before FreeArgs: SIZE's string
         * lives in the RDArgs buffer, and read after it, SIZE=MAX was lost now and then - a 640x480 window.) */
        extern int WindowMode, WantW, WantH;
        WindowMode = args[19] != 0;
        { extern int WantVram; WantVram = args[23] ? 2 : args[21] != 0; }
        if (args[22]) {                     /* MODEID: a screen mode (hex, as ScreenMode prefs or a mode list shows it) */
            extern ULONG WantModeID;
            const char *m = (const char *)args[22];
            if (*m == '$') m++;
            WantModeID = strtoul(m, 0, 16);
        }   /* VRAM: the Mac screen in the card's video memory (display.c) */
        if (args[20]) {
            const char *z = (const char *)args[20];
            int w = 0, h = 0;
            if (*z == 'm' || *z == 'M' || *z == 'f' || *z == 'F') { w = -1; h = -1; z = ""; }     /* MAX (or FULL) */
            while (*z >= '0' && *z <= '9') w = w * 10 + (*z++ - '0');
            if (*z == 'x' || *z == 'X') z++;
            while (*z >= '0' && *z <= '9') h = h * 10 + (*z++ - '0');
            WantW = w; WantH = h;
        }
    }
    WantPpc = args[28] != 0;
    { extern int SlowCalls; SlowCalls = args[29] != 0 ? 2 : args[2] != 0; }
    WantDepth = args[25] ? *(LONG *)args[25] : 0;
    if (args[26]) {                         /* MUSIC=OFF, LOW, HIGH (music.c) */
        extern int WantMusic;
        const char *z = (const char *)args[26];
        WantMusic = !stricmp(z, "OFF") ? 0 : !stricmp(z, "LOW") ? 1 : !stricmp(z, "HIGH") ? 2 : -1;
    }
    {   /* RMB=OPTION or COMMAND: what the right button is (input.c). Settlers II scrolls the map with
         * Option-drag, so there it is Option unless RMB= says otherwise */
        extern int RmbOption;
        if (args[27]) RmbOption = !strnicmp((const char *)args[27], "OPT", 3);
        else RmbOption = !strnicmp(AppName, "Settlers II", 11);
    }
    FreeArgs(rda); FreeDosObject(DOS_RDARGS, rda);   /* (our own RDArgs: FreeArgs leaves it) */

    if (!CheckMachine()) { FileCleanup(); if (LogFH) Close(LogFH); return 20; }
    if (OpenDevice("timer.device", UNIT_ECLOCK, (struct IORequest *)&TimeReq, 0)) { FileCleanup(); if (LogFH) Close(LogFH); return 20; }
    TimerBase = TimeReq.tr_node.io_Device;
    EFreq = ReadEClock(&Start);
    Prof[PR_START] = ProfNow();

    SavedLow = AllocMem(LM_END, MEMF_ANY);
    if (!SavedLow) goto out;
    CopyMem((APTR)0, SavedLow, LM_END);     /* (put back at exit) */
    VectorsAway();

    SetupLowMem();                          /* first: it clears low memory, MemInit sets the zone globals */
    if (!MemInit(heap * 1024)) { Say(Mem24 ? "Not enough memory below 16 MB for the Mac heap (MEM24; try a smaller HEAP=, in KB)." : "Not enough memory for the Mac heap (HEAP= in KB, default 16384)."); goto out_low; }
    TrapInit();
    { extern void WatchdogStart(void); WatchdogStart(); }
    MemInstallTraps();
    ResInstallTraps();
    MiscInstallTraps();
    { extern void PrintInstallTraps(void); PrintInstallTraps(); }
    QDInstallTraps();
    WinInstallTraps();
    PalInstallTraps();
    FileInstallTraps();
    TimeInstallTraps();
    SoundInstallTraps();
    AEInstallTraps();
    { extern void ThreadInstallTraps(void); ThreadInstallTraps(); }
    { extern void SaneInstallTraps(void); SaneInstallTraps(); }
    { extern void IconInstallTraps(void); IconInstallTraps(); }
    { extern void TEInstallTraps(void); TEInstallTraps(); }     /* after WinInstallTraps: replaces its TEInit stub */
    { extern void NetInstallTraps(void); NetInstallTraps(); }   /* after MiscInstallTraps: replaces its CommToolbox stub */
    SetTB(0xA975, T_TickCount);

    strcpy(path, AppDir);
    AddPart(path, AppName, sizeof path - 8);
    strcat(path, ".rsrc");
    if (!ResOpenFork(path, AppName)) { char m[340]; sprintf(m, "Cannot read %s's resource fork:\n%s", AppName, path); Say(m); goto out_heap; }
    WW(LM_CurApRefNum, RW(LM_CurMap));

    /* A5 world from CODE 0: [globals (below)] A5 [32 bytes application parameters][jump table] */
    h0 = ResGet(0x434F4445, 0, 1);
    {   /* a PowerPC program (ppcmac.c)? With both halves: PPC on the command line takes that one */
        char dp[300]; int k = 0;
        strcpy(dp, path); dp[strlen(dp) - 5] = 0;                       /* without .rsrc: the data fork */
        if (!h0 || WantPpc) k = PpcOpen(dp, 1);
        if (k < 0) { char m[300]; sprintf(m, "%s is a program for PowerPC Macs.\nIt runs on a Mac mini G4 with MiniKick 0.12\nor in WinUAE with a CyberStorm PPC.%s%s", AppName, *PpcSays ? "\nHere: " : "", PpcSays); Say(m); goto out_heap; }
        if (k > 0) { h0 = 0; PpcInstallTraps(); WW(LM_SysVersion, 0x0761); }     /* as Gestalt says (ppcmac.c) */
    }
    if (!h0 && !PpcOn) { char m[200]; sprintf(m, "%s's resource fork has no CODE 0: not a 68k Mac program?", AppName); Say(m); goto out_heap; }
    if (PpcOn) { code0 = 0; above = 64; below = 1024; jtsize = 0; jtoff = 32; }       /* (the Toolbox wants an A5 all the same) */
    else { code0 = RL(h0); above = RL(code0); below = RL(code0 + 4); jtsize = RL(code0 + 8); jtoff = RL(code0 + 12); }
    A5Size = below + above;
    /* one block, as on the Mac: [stack] [globals] A5 [above]. CurStackBase is both the top of the
     * stack and the start of the globals: MPW's data initialisation (Civilization) unpacks DATA 0
     * from CurStackBase up to A5 and never stops if that is not where the globals begin */
    StackBlock = AllocMem(StackSize + A5Size, MEMF_ANY | MEMF_CLEAR | Mem24);
    if (!StackBlock) { Say("Not enough memory."); goto out_heap; }
    A5Block = (UBYTE *)StackBlock + StackSize;
    MacA5 = (ULONG)A5Block + below;
    memcpy((void *)(MacA5 + jtoff), (void *)(code0 + 16), jtsize);
    WW(LM_CurJTOffset, jtoff);
    WL(LM_CurrentA5, MacA5);
    MacStackLo = (ULONG)StackBlock;
    MacStackHi = MacStackLo + StackSize;
    PollLo = MacStackLo; PollHi = MacStackHi;
    WL(LM_CurStackBase, MacStackLo + StackSize);
    WL(LM_BufPtr, MacA5 + above);
    if (!FromWB) Printf("Execintosh: heap %ld KB at $%08lX, A5 = $%08lX (%ld below, %ld above), stack %ld KB\n",
           heap, HeapLo, MacA5, below, above, StackSize / 1024);
    CacheClearU();

    ScreenFor();
    DisplayOpen();
    Me = FindTask(0);
    OldTrapCode = Me->tc_TrapCode;
    Me->tc_TrapCode = (APTR)TrapCode;
    TrapsOn = 1;
    { extern volatile UWORD MacOn; MacOn = 0xFF00; }   /* (byte test in entry.s: high byte) */
    { extern unsigned long long RunT0; RunT0 = ProfNow(); }
    rc = RunMac(PpcOn ? PpcEntry() : MacA5 + jtoff + 2, MacA5, MacStackLo + StackSize - 64);
    QuitCheck();
    { extern volatile UWORD MacOn; MacOn = 0; }
    Me->tc_TrapCode = OldTrapCode;
    TrapsOn = 0;
    DisplayRefresh(1);
    TrapReport();
    PpcCleanup();
    if (!FromWB) Printf("Execintosh: Mac code ended, return code %ld\n", rc);

out_heap:
    TimeCleanup();
    PpcCleanup();
    { extern void ThreadCleanup(void); ThreadCleanup(); }   /* (after TimeCleanup: no poll runs on a thread stack any more) */
    { extern void PrintCleanup(void); PrintCleanup(); }
    { extern void MusicCleanup(void); MusicCleanup(); }
    { extern void SoundCleanup(void); SoundCleanup(); }
    { extern void NetCleanup(void); NetCleanup(); }
    { void TextCleanup(void); TextCleanup(); }   /* before DisplayClose: it closes graphics.library */
    DisplayClose();
    if (QuitNote[0]) Say(QuitNote);
    FileCleanup();
    { extern void WindowCleanup(void); WindowCleanup(); }
    QDCleanup();
    ResCleanup();
    { extern void WatchdogStop(void); WatchdogStop(); }
    TrapCleanup();
    MemCleanup();
    if (StackBlock) FreeMem(StackBlock, StackSize + A5Size);   /* (A5Block is inside it) */
out_low:
    Disable();
    VectorsBack();
    CopyMem(SavedLow + 0x100, (APTR)0x100, LM_END - 0x100);
    CopyMem(SavedLow, (APTR)0, 4);          /* address 0 (the NIL handle sink) */
    Enable();
    FreeMem(SavedLow, LM_END);
out:
    FileCleanup();                          /* (again after out_heap: it does nothing the second time) */
    CloseDevice((struct IORequest *)&TimeReq);
    if (LogFH) Close(LogFH);
    LogFH = 0;
    if (ChainName[0]) ChainRun();
    return rc;
}
