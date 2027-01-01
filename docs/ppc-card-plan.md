# PowerPC programs on a CyberStorm PPC, first in WinUAE

A study. Steps 0 to 4 are done: Execintosh runs PowerPC programs in WinUAE, StarCraft too. Step 5, a real card, is prepared and waits for somebody who has one. What was read in source code or manuals says so; the rest is marked as a guess.

## In short

It looks possible, and most of Execintosh stays as it is. The way to do it is a small PowerPC kernel of our own that takes over the card's processor while a Mac program runs.
WarpOS and PowerUP are the wrong tools for it. Two numbers decided whether it is worth it: how long a call from PowerPC code to the 68k and back takes,
and how fast WinUAE runs PowerPC code on a PC. Step 1 measured them, and both are good enough to go on.

## What Execintosh asks of the PowerPC today

`src/ppcmac.c` touches MiniKick's board in three places: it looks for it (`FindBoard`), tells it about new code (`PpcNewCode`) and starts or goes on with a program (`PpcRun`).
The board promises this:

| need | MiniKick | a card would |
|---|---|---|
| all registers in a block of memory, load them and go | register `$40` | do the same in our kernel |
| `sc` stops the program: a Mac OS call | yes, 1.9 microseconds there and back | `sc` exception, then a message to the 68k |
| a slice ends after 4 ms | yes | the PowerPC's own decrementer |
| a fault stops the program and says where | yes | the exceptions $200 to $800 |
| 68k and PowerPC see the same memory at the same addresses | yes | yes, the card's memory |
| the Mac's variables at address 0 | the first 128 KB of chip memory | chip memory, as it is |
| writes below address $100 are undone | yes | the first page is write-protected: the 68k runs at the same time, so not even for a moment |

The big difference: on the Mini the 68k is emulated by the same processor, so one waits for the other by nature. On a card there are two processors that run at once.

## What the card offers

Read in WinUAE's source (`cpuboard.cpp`, `ppc/ppc.cpp`) and in Linux 2.6's port to these cards (`amigappc.h`):

- The registers are at `$F60000`. Bit `$10` of the first one (reset) stops and starts the PowerPC, and the 68k may write it. **Before that the 68k has to clear bit `$40` of `$F60030`**, or it gets no interrupts while the PowerPC runs and the Amiga stands still (seen in WinUAE).
- The PowerPC starts at `$FFF00100`. For the CyberStorm that is memory: the last 512 KB of the card's own, so the 68k can put a kernel there first. The exception vectors stay there too,
  away from address 0, where the Mac's variables are.
- It sees the Amiga's memory at the 68k's addresses.
- The processor is a 604e; the Blizzard PPC has a 603e. Neither has AltiVec. StarCraft, Command & Conquer, Heretic and Hexen are from before AltiVec.
- The new plugin counts PowerPC time at 16.6 MHz. A real card may differ, so the kernel measures its clock against the Amiga's.

## Three ways

| | our own kernel | WarpOS (`powerpc.library`) | PowerUP (`ppc.library`) |
|---|---|---|---|
| stop a program anywhere, go on later | yes | nothing in its manual says how | not read |
| Mac variables at address 0 | yes | its manual: the first page is guarded, $400 to $1000 emulated | not read |
| a call to the 68k | as short as we make it | `Run68K`; its manual says each switch flushes the caches | not read |
| shares the card with other PowerPC programs | no | yes | yes |
| more software to install | none | WarpUP, whose licence is unclear to me | `ppc.library`; not in this ROM |

Our own kernel wins on the first two rows; without them threads, time slices and callbacks would have to be built again in another way.
Its price: while a Mac program runs, no other PowerPC software can, and after it the Amiga probably has to be restarted before PowerUP or WarpOS programs work again.
Execintosh would refuse to start if WarpOS is running.

## How it would work

1. The 68k holds the PowerPC in reset, copies the kernel to `$FFF00000` and lets go.
2. The kernel maps the card's memory (cached) with the processor's block registers, and the first 128 KB of chip memory (not cached) with a page table. Page 0 is write-protected there:
   a write below $100 goes to a page nobody reads, one to the rest of the page is let through, each by stepping over that one instruction.
3. A letter box of a few long words in the card's memory. The 68k writes the context's address and "go"; the kernel loads the registers and runs the program.
4. At `sc`, at the end of a slice or at a fault the kernel saves the registers and writes "stopped". The 68k reads the letter box in a loop; interrupts, sound and network go on meanwhile.
5. The simple calls stay native, as now (`src/ppcfast.h`).

In Execintosh the three places get one small table of functions, with MiniKick's board behind it or the card. The context keeps its layout. `src/g4.c` is not needed: without the board the 68k does that work.

### How much a call may cost

StarCraft made 1,628,672 calls in the 92 seconds of the battle test, 17,700 a second. 77 % of them were `Microseconds`, `GetCurrentThread` and `YieldToThread`, mostly while it waits.
The rest is about 4,000 a second. At the 4.9 microseconds measured in step 1 those cost 2 % of the time, and all of them 9 %, without what the 68k does for them.
`Microseconds` and `GetCurrentThread` are answered on the PowerPC's side since step 4. `YieldToThread` can't be: it nearly always changes threads.

## Known traps

- **WinUAE keeps translated PowerPC code** and does not notice when the 68k writes new code. The kernel writes such code once more itself, which WinUAE does notice: 10,000 times other code at one place,
  none wrong, 48 microseconds each with the call. For StarCraft's 11,613 times that is about half a second.
- **WinUAE has no caches to go wrong.** On a real card, as far as I know, neither processor watches the other's cache. What works in WinUAE can fail there. The kernel
  handles that since step 5, but only a real card can show whether it is right.
- **phase5's own kernel** is not in this ROM (44.71): with Workbench 3.1 the PowerPC stands still after the start and is free for us. On an Amiga with `ppc.library` installed that is different.
- **Memory:** everything the program uses has to be in the card's memory. StarCraft asks for 64 MB, so the card gets 128 MB and the Amiga no other fast memory.
- WinUAE keeps at least two of the PC's cores busy with this.

## What is needed

- WinUAE **6.1.0** or newer: the PowerPC plugin wants it.
- The plugin `qemu-uae` 11.2.0-2. Its zip has `qemu-uae_x64.dll`, for the 64-bit WinUAE.
- The card's ROM (`cyberstormppc_44.71.rom`), an A4000 Kickstart 3.1 and a Workbench 3.1. None of them is part of Execintosh.
- The settings: CyberStormPPC, 128 MB on the card, a 68060, no JIT.

## Steps

Each ends with something that runs, and can be the last one.

0. **The test machine in WinUAE: done.** Workbench 3.1 is up in 10 seconds. A small probe puts nine instructions at `$FFF00100`, starts the PowerPC,
   reads its answer and stops it: a 604e (version `$00090204`), 16.63 million clock counts a second, three runs out of three, one of them with the 68k's JIT on.
1. **The kernel, by itself: done** (`card/`: `kernel.S`, 2 KB of code; `card.c`, the 68k's side; `cardtest.c`, 20 checks; `build.sh`). All 20 pass in WinUAE, with and without the 68k's JIT, and on the Mini's board.

   | | WinUAE | the Mini |
   |---|---|---|
   | a call to the 68k and back, a million times | 4.9 us (5.4 with the JIT) | 2.25 us |
   | CRC-32 of 1 MB | 6.4 ms | 15.5 ms |
   | Mandelbrot in whole numbers | 49 ms | 84 ms |
   | primes below 1048576 | 13 ms | 147 ms |
   | adding floating-point numbers, in 0.1 s | 15.6 million | 28.3 million |

   So whole-number work is 1.7 to 11 times as fast as on the Mini, floating point about half as fast. A slice of 5 ms can take 7.5 ms, because Windows wakes WinUAE late.
2. **The layer in Execintosh: done.** `src/ppcmac.c` takes MiniKick's board, or else the card (`card/card.c`), but only in WinUAE. LibTest (53 checks) and ThrTest (34) pass in WinUAE, with and without the JIT,
   and on the Mini; 20,000 thread switches take 0.36 s in WinUAE, 0.84 s on the Mini. The native calls give the 68k's answers (2,100 compared, none differs). A second PowerPC program at the same time is turned away.
   Warcraft's PowerPC half comes to its title screen. 68k programs are as before (Thr68, seven pictures of Warcraft).
3. **Heretic, Hexen, Command & Conquer: done** in WinUAE, with a 16 MB graphics card (PrismRTG's `UAEGFX.driver`, 640x480 in 256 colours) and AHI's Paula driver. In each a game was started and played for
   15 to 30 seconds: walking and shooting in Heretic and Hexen, giving a soldier orders in the first Nod mission of Command & Conquer. Longer play, saving, and listening to it are still to do.
   Two sound faults came up, both from Execintosh and both only audible with the card:
   - `Delay` let nothing else run, so Hexen's music had four gaps while its title fades in. Sound and timers now go on meanwhile.
   - The next piece of a sound came after AHI had mixed the silence behind the last one, and was queued behind that silence, where AHI never starts it: the channel stayed silent for good. Such a piece now
     starts at once, and the program is asked for the next one earlier when AHI mixes far ahead (50 ms here). Command & Conquer: 143 pieces without a gap, 4 late.

   On the Mini the same build passes LibTest and ThrTest and runs all three, and StarCraft's first mission; its sound counts are like the old build's. Warcraft's seven pictures on a 68030 are the same as before.
4. **StarCraft,** with the frequent calls answered on the PowerPC's side. *Done, in WinUAE.* It started at the first attempt; the first mission takes orders, with music and speech, and a late one starts.
   These no longer go to the 68k, on the card and on MiniKick: `Microseconds`, `GetCurrentThread`, `EnableItem`, `DisableItem`, `WideMultiply`, `WideDivide`, `DSpGetMouse`, `DSpContext_GetState`,
   `DSpContext_GlobalToLocal` and `DSpContext_LocalToGlobal` (`tools/g4/calls.c`; how `Microseconds` does it is in `powerpc.md`). The same 72 seconds of the first mission on the card, before and after:

   | | before | after |
   |---|---|---|
   | calls to the 68k, without `YieldToThread` | 2,698,723 | 542,764 |
   | `YieldToThread` (it waits in a loop, now a faster one) | 546,589 | 1,748,791 |
   | `Microseconds` done by the 68k | 1,389,251 | 36,509 |
   | the 68k's time in Mac OS calls that are traps | 15.1 s | 5.5 s |

   `YieldToThread` stays with the 68k: each of the 546,589 really changed threads. `Button` too, since it does more than look.
   `SLOWCALLS` finds none of 2,520 calls wrong, on the card with and without the 68k's JIT and on the Mini. The clock never went back; on the Mini it was never outside the 68k's readings around it, in WinUAE up to 3.3 ms.
   The comparison also found a fault in the 68k's `EnableItem` and `DisableItem`: a negative item number changed memory outside the menu's flags. It does nothing now.
   LibTest, ThrTest, Heretic, Hexen, Command & Conquer and StarCraft run with this build on the card and on the Mini; 68k threads and Warcraft's seven pictures are as before.
   Not measured: how fast a battle runs on the card. Not done: playing longer, saving, listening to it.
5. **A real card.** *Prepared, not tried:* it needs somebody with a CyberStorm PPC. Nothing I found says that either processor watches the other's cache, so the kernel and `card.c` take it that they don't:
   - The card's memory is written through for the PowerPC, so what a program wrote is in memory when it stops. Before it goes on its data cache is thrown away; what the kernel itself wrote is pushed out before.
   - The 68k writes its data cache out and empties it before each run, and again after it. The "go" follows on its own, last, so the PowerPC can't start before the rest is in memory.
   - The answer comes through the chip memory, which neither side caches. Before, a real 68k would have looked at its own old copy for ever.

   In WinUAE a call and back now costs 5.7 microseconds (4.9 before; up to 7.7 with the 68k's JIT). There are no caches there, so this only shows that nothing broke: cardtest, LibTest, ThrTest and the four games run as before.
   On a real card more is lost, because the cache is empty after every call; how much is not known.

   For a tester: `out/CardTest.zip`, `cardtest` with `card/README`. `cardtest INFO` only looks; the test says each step before it does it and starts with the caches.
   Execintosh refuses a real card until `SetEnv ExecintoshCard 1`.

   What may go wrong there, as far as I can think of it: the 68060's MMU tables may not have `$FFF00000`; `lwarx`/`stwcx.` may not be allowed in written-through memory; phase5's software may already have the PowerPC;
   the 68k may write a cache line (16 bytes) back from an interrupt while the PowerPC writes next to it, which the "one line" test does not cover. After that the Blizzard PPC, whose start is not the same.

## Sources

WinUAE: <https://github.com/tonioni/WinUAE> (`cpuboard.cpp`, `ppc/ppc.cpp`, `newcpu.cpp`). Plugin: <https://github.com/reinauer/uae-ppc-plugin> (release 11.2.0-2). WinUAE downloads: <https://www.winuae.net/download/>.
Linux: `include/asm-ppc/amigappc.h`, version 2.6.12. WarpOS: its manual, history and `powerpc.doc` of 1998, on CU Amiga's CD 27 (discmaster.textfiles.com); only parts of them were read word for word.
