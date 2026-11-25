# Warcraft: Orcs & Humans (Mac) — Toolbox trap census

2026-11-19. This counts the Mac OS calls ("traps") that the 68k version of Warcraft makes. It's step 1
towards a Execintosh engine: an AmigaOS loader that runs Warcraft's 68k code natively and provides those
calls itself, with no Mac OS or Mac ROM.

## The program

- `MacOS80:Warcraft:Warcraft` on `C:\Amiga\SS060_mac\MacOS80.hfv`: type `APPL`, creator `War1`,
  version from 1996-09-10, plus `War Data` (27.7 MB data fork, 352 KB resource fork).
  A copy of both forks is in `ref\Warcraft.data` / `ref\Warcraft.rsrc`.
- **It's a fat binary.** The data fork is a PowerPC PEF container; the 68k version is the 20 `CODE`
  resources (263 KB) plus `DATA 0` (34 KB, the initial globals). The engine only needs the 68k part.
- `CODE 1` looks like a compiler runtime with its own segment loader: it fetches `'CODE'`
  resources itself, and the other segments use absolute `jsr $xxxx.l` calls that get relocated at
  load time. So the engine only has to do a normal launch of CODE 1 (`CODE 0` has just one
  jump-table entry). CODE 1 handles the rest using ordinary Resource and Memory Manager calls.
- Extra 68k code in the resources: `MDEF 19999 "Mercutio"` (a third-party menu definition, 20 KB) and
  `CDEF 128/1028`.

## Method

1. **Static** (`tools\traps.py`): disassemble all 68k code with capstone and record every A-line
   word. The selectors of dispatched traps (Pack, QDExtensions, Gestalt, ...) are resolved from the
   instruction just before the trap. Output: `ref\traps-static.txt`, `ref\traps-static.csv`.
2. **Run-time** (`tools\census.py`): a Basilisk II built from source (kanjitalk755/macemu, JIT off)
   with a counter in the CPU core's A-line handler (`tools\b2patch.py`, `b2patch2.py`). It counts
   only while `CurApName` is Warcraft, keyed by trap word + D0 + top stack word. Each call is
   attributed to **app** (calling PC inside the application heap) or **sys** (ROM/System calling
   traps on the game's behalf). Session: startup dialog → attract-mode demo → main menu → Human
   campaign briefing → about 2 minutes of mission 1 (selecting units, Game menu, side panels).
   Scripts: `C:\projects\tools\basilisk\wcrun.sh` / `wcrest.sh`.
   Full table: `ref\census-run2.md`.

Names come from Retro68's Multiversal interface definitions (`ext\multiversal`).

## Results

| | count |
|---|---:|
| Distinct traps referenced in the code (static, excluding probable data) | 454 |
| Distinct traps actually called by Warcraft's code in the session | **302** |
| of which Gestalt / Display Manager selectors (answer from a table) | 31 |
| Calls from Warcraft's code | 117.7 M |
| Further calls made by the ROM/System on its behalf | 25.0 M |

### By manager (traps called at run time)

| Manager | traps | notes |
|---|---:|---|
| QuickDraw | 57 | ports, rects, points, text attributes, regions, CopyBits, DrawString, pictures |
| Color QuickDraw | 43 | GDevices, colour cursors, RGB colours, **GWorlds** (QDExtensions), palette entries |
| Memory Manager | 28 | handles, zones, BlockMove, MoveHHi, MoreMasters |
| Window Manager | 21 | one full-screen colour window; update events |
| Gestalt | 21 | selectors only, answered from a table |
| Resource Manager | 17 | also **writes** resources (Add/Write/UpdateResFile: preferences or saved games) |
| File Manager | 16 | PB calls + FSSpec calls; `War Data` is read with PBRead/SetFPos |
| Menu Manager | 14 | real menu bar during play (via "Show Menu"), drawn by Mercutio |
| Display Manager | 10 | switching to 640x480 (the "Switch to 640x480" startup option) |
| Dialog / Control Manager | 18 | startup-options dialog, a few controls |
| Events (Toolbox + OS) | 9 | GetMouse, Button, GetKeys, WaitNextEvent, GetOSEvent ... |
| Time Manager | 2 | InsTime / PrimeTime: a timer task (130 K PrimeTime calls) |
| Sound Manager | 3 | **not really measured**: the emulator ran with `nosound` |
| other (OSUtil, ToolboxUtil, AppleEvents, Alias, Scrap, TE, SANE, ...) | ~40 | mostly one-off startup calls |

### What it means for the engine

- **About 85 % of all calls are polling:** TickCount, GetMouse, PtInRect, Button, EqualPt,
  OSEventAvail/GetOSEvent, InsetRect, ObscureCursor, GlobalToLocal. They're trivial to implement,
  but they have to be cheap, because each one is a trap exception. The raw counts are inflated: the
  emulator ran unthrottled, so busy-wait loops spun much faster than they would on an 030.
- **The game doesn't draw its picture through CopyBits:** only 269 CopyBits calls in two minutes of
  play, and 9,496 in the whole session. So it writes pixels itself, probably straight into the screen
  or GWorld pixmap whose address it asks for (GetMainDevice, QDExtensions/GetPixBaseAddr). The engine
  has to give it a real **8-bit chunky 640x480 buffer**. On RTG (ZZ9000) that's the screen itself.
  On AGA it means a shadow buffer plus chunky-to-planar conversion, which is the main performance
  question for an 030.
- **Palette effects:** AnimatePalette, SetEntryUsage, GetEntryColor and Palette Manager calls,
  presumably for the fades. These map well onto LoadRGB32 / an RTG palette.
- **Menus:** the game uses the real Menu Manager with the Mercutio MDEF, and that MDEF reads many
  Menu Manager low-memory globals. Plan: implement our own simple menu bar and never run Mercutio.
- **Dialogs:** practically only the startup-options dialog, which the engine can skip (always "OK").
- **Low memory** accessed directly by the game: CurrentA5, MBarHeight, MenuHook, GrayRgn,
  WindowList, MemErr, ApplLimit/ApplZone, Time, SysEvtMask, KeyMap and others (see
  `ref\traps-static.txt`). Mercutio uses even more of them. A low-memory page at address 0 is
  needed, which means moving the 680x0 vector table (VBR) off page 0: 68010 or later, which in
  practice means an 030+.

## Sound (run 3, sound on)

Same session with `nosound false` (prefs `b2wcs.prefs`, SDL dummy audio driver; started with
`RUN=run3 B2PREFS=b2wcs.prefs bash wcrun.sh`). Table: `ref\census-run3-sound.md`; 307 traps called by
the game this time.
Warcraft uses the classic **Sound Manager with channels**: `SndNewChannel`, `SndPlay` (~200, the
`snd ` effects), `SndDoCommand`, `SndDoImmediate` (~660), `SndDisposeChannel`, and `SoundDispatch`
with low selector word $0008, which was **polled 1.2 million times during the mission briefing**. That
is presumably `SndChannelStatus`, waiting for the narration to end. (The census logs only the low word
of d0; Execintosh's own trace will show the full selector.) Also `SoundDispatch` $xxxx0018 about 200 times,
probably volume calls. No `SndPlayDoubleBuffer` or Sound Input was seen. That maps to AHI channels (or
Paula) playing 8-bit `snd ` samples.

## Not covered by these runs

- The **CD** (no CD image, so no CD audio and no QuickTime
  movies; only `EnterMovies` was called, but the code references about 20 QuickTime calls),
  **loading/saving**, **two-player** games (CommToolbox), and the end of a mission. The 147 traps
  that are referenced but weren't called are listed in `ref\census-run2.md`.
- Unit orders hardly worked from the script (one-button Mac: you click Move, then the target).
  Gameplay beyond selecting units was only partly exercised.
- Three run-time trap words have no name in Multiversal (`A094`, `AAA3`, `ABF2`; one call each).
