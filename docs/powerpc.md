# PowerPC programs (on MiniKick, and in WinUAE with a CyberStorm PPC)

Mac programs whose code is PowerPC code (a PEF file in the data fork, 'cfrg' 0) run where MiniKick's PowerPC board is, a G4 Mac mini, or on the CyberStorm PPC that
WinUAE 6.1 emulates with its PowerPC plugin. Not on a real card yet: nothing keeps the two processors' caches in step. Anywhere else Execintosh
says that the program needs a PowerPC. The Mac OS stays the 68k one Execintosh has; only the program's own code runs natively.

- A program with no 68k code starts by itself. `PPC` (also a tool type) takes the PowerPC half of a "fat" program.
- `SLOWCALLS` sends every Mac OS call by way of the 68k, and first compares the native ones (below) with the 68k's answers, 2520 calls both ways and half a second of the clock; the log says how many differ. The program has to open its graphics for that (Heretic does).

| file | what |
|---|---|
| `src/ppcfrag.c` | the PEF loader (sections, relocations, imports, exports) for the program and its libraries |
| `src/ppcmac.c` | the service of the program's calls, slices of 4 ms, callbacks both ways (routine descriptors, trap $AAFE), crash reports |
| `card/` | the two machines (`card.c`), the small PowerPC kernel for the card (`kernel.S`; `kernel.h` is made from it by `card/build.sh`), and its test. See [the plan](ppc-card-plan.md) |
| `src/ppccalls.c` | table: which trap a Mac OS function is and how its arguments go to the 68k. Made by `tools/genppc.py` from Multiversal |
| `src/ppcglue.c` | functions that have no trap: File Manager glue, strings, low memory, MathLib. Serial, modem and AppleTalk answer with errors |
| `src/ppcdsp.c` | DrawSprocketLib: one context, the screen in 8 bits |
| `src/ppcfast.h` | the simplest calls (TickCount, PtInRect, GetPort, ...) as native code, made by `tools/g4/mkcalls.sh` from `tools/g4/calls.c`. A few need a page that both processors use (`PpcShared` in `ppcmac.c`): the running thread, DrawSprocket's state, and for `Microseconds` the 68k's last answer, from which it goes on by the PowerPC's own clock for up to 10 ms |

How a call goes: each import is a small routine with `sc`. That pauses the PowerPC code; its registers lie in a block of memory. `Serve` looks the import up, builds the 68k's stack
or registers from the table, runs the trap as for any 68k program, puts the answer in r3 and lets the code go on. About 2 microseconds and the trap's own time.

With `PROF` the log has each function's first use with its arguments and answer, and each call after which MemErr or ResErr changed. That is the quickest way to see what a new program trips over.

Libraries: a program can import from PowerPC libraries and load some while it runs (GetSharedLibrary, GetDiskFragment, GetMemFragment, FindSymbol, CountSymbols, GetIndSymbol, CloseConnection;
Apple's own libraries answer by name too). One is looked for in the program's own file, then in its drawer: the file of that name, then any file of the type `shlb` whose 'cfrg' names it.
The Extensions folder is not searched. A library's initialisation gets the Mac's CFragInitBlock with its file; its termination runs when it is closed, not when the program ends.
Versions are not compared. `tools/libtest/mk.sh` makes a program with seven libraries that tries all of this; `tools/mkpef.py` makes the files.

Threads (ThreadsLib): `src/thread.c` runs them, as for 68k programs, and switches only when the program yields. Each one has a 68k stack for the Mac OS calls it makes,
and a PowerPC stack of the size it asks for (128 KB if it doesn't say, 32 KB at least) and its own saved registers (`PpcThread...` in `src/ppcmac.c`).
The thread's own routines are called as PowerPC code. Preemptive ones are refused, as on a Power Mac. SetThreadScheduler and critical sections do nothing. `tools/libtest/thread.c` tries it.
For every program, 68k ones too, a thread keeps its own list of 68k stacks to return to; 68k programs also keep their floating-point registers (`tools/libtest/thread68.c`).

The small calls that StarCraft and its installer need are in `src/ppcmore.c`: the Display Manager (one mode, 640x480 in 8 bits), the mouse driver's calls, queues, cut and paste in dialogs,
64 bit arithmetic, and "there is none" for components and slots. A PowerPC program is told Mac OS 7.6.1 and Sound Manager 3.1; 68k programs still get what they got before.
A drawer given with `CD=` has a CD's size (637 MB) for a PowerPC program, and its driver says it is a CD-ROM drive: StarCraft's installer checks both. Give it the CD's real name: `CD="Starcraft CD=Games:PPC/StarCraft-CD"`.

Two things the Mac forgives and the Amiga doesn't. A program that writes through an empty pointer changes the 68k's vectors: MiniKick puts back what is below $100 after each slice, the card's
kernel doesn't let it happen, and both say so (flag 4), and the log has where it was. A program that writes a little past the end of a block gets 16 spare bytes behind each one (`SLACK` in `src/mem.c`).

StarCraft 1.05 starts with `PPC HEAP=65536` and `CD="Starcraft CD=..."`, from its drawer `Starcraft Files`. It asks DrawSprocket for one page: then the "back buffer" is the screen itself. Its DSpContext_SetVBLProc
routine is called once a tick between two slices of the program (`PpcVBLRun`). It calls the mouse driver by trap (CursorDeviceDispatch, AADB).
Storm finds its network modules (single player needs one, `Standard`) by their file type `.SNP`; `PBSetCatInfo` keeps the types the installer sets.

Sound of PowerPC programs: a buffer that follows another of the same form in a channel's queue is given to AHI while the first still plays, so there is no gap, and the callback behind a sound
comes 30 ms before its end, as a Mac's does about (`Chain`, `Follow` in `src/sound.c`). At the end the log says how many sounds were played, how loud, and how well they followed each other.

`SCRIPT=@file` reads the scripted input from a file: a command line holds only some 500 characters.
