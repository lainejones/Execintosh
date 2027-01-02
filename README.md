# Execintosh

Execintosh runs 68k Macintosh games and other programs directly on AmigaOS. There is no Mac
emulation and no Mac ROM: the program's own 68k code runs on the Amiga's CPU, and Execintosh
supplies the Mac Toolbox it calls (QuickDraw, windows, menus, dialogs, sound, files and more) on
top of AmigaOS.

It is made for particular programs and grows program by program: more than forty games (Warcraft,
The Settlers II, SimCity 2000, Marathon, Lemmings, Dark Forces and others) and applications such as
Word, Excel, ClarisWorks, Photoshop and HyperCard.

The full list, and how far each one gets, is [at the end of this page](#programs).

**Download:** [the newest version](https://github.com/lainejones/Execintosh/releases/latest) (an `.lha` archive).

## What you need

* AmigaOS 3.1 or newer (tested mostly on 3.2) with a 68020 or better. A 68030 or 68060 is
  recommended.
* The lowest 8 KB of memory kept free from boot: the Mac's global variables live there, as
  for ShapeShifter. Put `ReserveLow` (in the Execintosh drawer), `PrepareEmul`, `RsrvWarm` or
  `RsrvCold` at the start of `S:Startup-Sequence`; with the MMU libraries, `MuMove4K PREPAREEMUL`
  does it. Without one of them Execintosh offers to reserve it with ReserveLow and restart the Amiga.
* An 8-bit 640x480 screen: RTG or AGA. For RTG we suggest PrismRTG, the RTG system Execintosh is
  tested with on real Amigas; Picasso96 and CyberGraphX work too. On AGA, Execintosh does its own
  chunky-to-planar conversion. Or, with `WINDOW`, a window on the Workbench screen (see [Start options](docs/options.md)).
* About 20 MB of Fast RAM free: 16 MB for the Mac heap (`HEAP=16384`), the rest for
  Execintosh and the game's program and resources (Warcraft uses about 20 MB in all).
* AHI for sound (optional; without it programs run silently).
* The fonts `helvetica.font`, `times.font` and `courier.font` in `FONTS:` (they come with
  AmigaOS).
* Optional: your own Mac's System file in `FONTS:Mac`, for the Mac's Chicago, Geneva and Monaco
  (see [Mac fonts](docs/fonts.md)).
* For two-player games: a TCP/IP stack (bsdsocket.library). We suggest PrismNet, the stack
  two-player Warcraft was tested with on real Amigas; other stacks with a bsdsocket.library
  should work as well.
* The game itself, from its Mac CD or disk, as a disk image or as files.

Tested on real Amigas: an A4000 (68060, ZZ9000), an A2000 (68030, Picasso II) and an A1200 (AGA).
Most programs are tried in emulation first, and not every one of them on every machine.

## Quick start

1. Unpack [the archive](https://github.com/lainejones/Execintosh/releases/latest) where you want it, for example to `Work:`. This gives a drawer
   `Work:Execintosh`.
2. Open that drawer on Workbench and double-click **Execintosh**: the game list.
3. Click **Add from CD...** (the game's Mac CD in the Amiga's CD drive), **Add from image...** (an
   image of its CD or disk) or **Add from folder...** (its Mac folder already on the Amiga) and
   answer the questions.
4. Click the game in the list and click **Play**.

## More

* [Notes on the programs](docs/game-notes.md): the install commands that were tested, keys, set-up steps
* [Getting a game onto the Amiga, with pictures](docs/getting-games.md)
* [Adding a game](docs/adding-games.md): every way to bring Mac files over, the Shell installer, MacBrowse
* [Start options](docs/options.md): `WINDOW`, `VRAM`, `HEAP`, screen mode, two players, tool types
* [Mac fonts](docs/fonts.md): Chicago, Geneva and others from your own Mac System file
* [Saving and loading](docs/save-load.md), game by game

## Known limits

* No CD audio (music tracks): games that play their music from the CD are silent.
* No QuickTime films: they are skipped. QuickTime music (DOOM, Marathon) is played, on a synthesizer of
  Execintosh's own, so it does not sound like QuickTime's instruments.
* Printing is in black and white at 72 dots per inch, as sharp as the screen (see [Printing](#printing)).
* Without `WINDOW`, the Mac screen is 640x480 or smaller (`SIZE`), in 2, 16 or 256 colours (`DEPTH`).
* `.dmg` (UDIF) images cannot be read on the Amiga (copy the files over instead, see [Adding a game](docs/adding-games.md)).
* PowerPC programs run only on a G4 Mac mini with MiniKick, or in WinUAE with its CyberStorm PPC (see
  [PowerPC programs](docs/powerpc.md)). Everywhere else only 68K code runs.
* Text uses a Mac bitmap font when there is one at the asked size (the game's own, then
  `FONTS:Mac`); otherwise, and for TrueType-only fonts such as Charcoal, an Amiga font of a similar
  size. Italic, outline and shadow are not drawn in Mac fonts.

## Reporting a problem

Please open an issue at https://github.com/lainejones/Execintosh/issues with the program and its
version, your machine (CPU, graphics card or AGA, AmigaOS version) and a log. To make a log, start
the program with `LOG=RAM:Execintosh.log`, or add `LOG=RAM:Execintosh.log` as a tool type of the
program's Execintosh icon, and attach the file. If something is slow or stutters, add `PROF` as
well: the log then lists where the time went.

## Building

Execintosh is built with amiga-gcc (bebbo) in WSL: `./build.sh` gives `out/Execintosh`.
`docs/loader.md` has the details and the test tools.

## Programs

Other 68k Mac programs may run, but expect missing pieces.

### Games

| Game | State |
|---|---|
| Warcraft: Orcs & Humans | plays, including two players over TCP/IP |
| Warcraft II: Tides of Darkness (1.22, 1.23) | plays, two players over TCP/IP |
| The Settlers II (1.1) | plays; hold the right mouse button to scroll the map |
| SimCity 2000 Special Edition | plays: building, scrolling, windows, graphs, with music |
| Sid Meier's Colonization | runs to the game map, with music and sound |
| Sid Meier's Civilization (1.1) | runs to the map and the city screen |
| Sid Meier's Civilization II (the CD's 68K build) | runs through a new game to the map and founding the first city |
| Railroad Tycoon | runs to its game map; laying track works |
| Sid Meier's Pirates! Gold | a new career: era, nationality, the sword duel, towns and taverns, sailing the Caribbean |
| Lemmings (1.4.2) | plays, with music |
| Xmas Lemmings (1.4.4), Holiday Lemmings 1993 (1.5.3) | play |
| Oh No! More Lemmings (1.0) | starts and asks for a number from its manual; its demo plays |
| Lode Runner: The Legend Returns (1.0, 1.1.4) | the first level plays; 1.1.4 from its own Mac installer, run in Execintosh |
| Lode Runner (the 1984 original) | plays |
| Oids (1.3) | plays, in 16 colours |
| Time Pilot (2024) | plays, with sound; slow on a 68030 |
| MacSkate | plays, with sound |
| Beyond Dark Castle | the Ante Room and the Computer Room play |
| Pirates! (1988) | a new career through the story and the opening duel |
| The Secret of Monkey Island | intro, and walking about Mêlée Island's harbour |
| Gauntlet | runs its first level, with sound and speech; the controls are not worked out yet |
| Defender of the Crown | runs with music to the map and its menus |
| The King of Chicago | plays |
| Goblins 3 (1.00) | the first level plays, with music; saves and loads |
| Marathon (1.2) | plays, with music and sound |
| Marathon 2: Durandal | plays, with music and sound |
| Marathon Infinity | plays |
| The Ultimate DOOM | plays, with music and sound |
| Dark Castle (3.0.2) | plays, with sound |
| Maelstrom (1.0) | plays, with sound |
| Ms. MacPerson | plays |
| Prince of Persia | plays, in colour and in black and white |
| Prince of Persia 2: The Shadow and the Flame | the intro and the first level play, with music and speech |
| Caesar II | a new city: map, toolbar, messages, the calendar running |
| Day of the Tentacle | the intro plays through to the first room, with music and speech |
| Star Wars: Dark Forces (Special Edition CD) | intro, agent menu, briefing, walking in the first mission, with music |
| Star Wars: X-Wing (CD) | intro, concourse, flying in the Proving Ground |
| SimCity 2000 (1.1, 1.2) | a new city: the newspaper, the map, the months going by |
| SimCity (1.4c) | its start screen with the scenarios, in 16 colours (it picks them itself) |
| SimAnt (colour, black and white) | a quick game: the nest and the map (colour in 16 colours, black and white in 2) |
| SimEarth, SimLife (colour and black and white) | start: SimEarth's world map, SimLife's experiment window |
| SimFarm | to choosing a region |
| The (Even More) Incredible Machine, The Incredible Machine 3 | the title and demo; TIM 3 to signing in a player |
| Monkey Island 2: LeChuck's Revenge | to its Mix'n'Mojo question (the code wheel from the box) |
| Warlords | a new game, to its first turn on the map |

Saving and loading, game by game: [docs/save-load.md](docs/save-load.md).

### Applications

| Application | State |
|---|---|
| Microsoft Word 5.1 | typing, formatting dialogs, tables, Find/Replace, Save/Open, Print Preview, Page Setup and Print |
| Microsoft Excel 4.0 | worksheets, formulas, menus and dialogs, Save/Open |
| Microsoft Excel 5.0 (68k) | workbooks with sheet tabs, toolbars, formulas, Format Cells, Save ([setup note](docs/game-notes.md#microsoft-excel-50)) |
| ClarisWorks 2.1 | word processing, spreadsheet, drawing, painting, database |
| ClarisWorks 5.0 | word processing, spreadsheet, drawing, painting, database, assistants; save, close and reopen |
| ClarisImpact 2.0 | starts, opens a drawing and draws |
| ClarisDraw 1.0 | starts with a new drawing and its tools |
| Adobe Photoshop 4.0 | painting, selections, layers, filters with plug-ins, Save/Open in its own dialogs |
| Adobe Photoshop 2.0.1 and 3.0.4 | start, make and paint an image; 2.0.1 saves and reopens |
| SuperPaint 2.0 | starts with a new document, tools and patterns |
| MacPaint 1.4 and 1.5 | start with a new document |
| MacDraw 0.9, MacDraw II 1.0 | MacDraw opens a drawing; MacDraw II takes its owner's name and shows its menus |
| Painter 1.2 and 2.0 | start with their palettes |
| MacDraw Pro 1.5 | opens a new drawing with its tools, pen and fill bars |
| HyperCard 1.01 and 1.2.1 | the Home card and its stacks |
| Mac Ghost (2020) | a HyperCard stack made into a program; it speaks with MacinTalk |
| ResEdit 2.1.3 | starts, to its box for opening a file |

### Printing

A Mac program's Print goes to the Amiga's printer through printer.device: the printer driver and port
set in Printer prefs. Execintosh has its own Page Setup box (US Letter or A4, portrait or landscape)
and Print box (copies, pages); a program adds its own options to them, as on a Mac. Pages are printed
in black and white at 72 dots per inch. With the PostScript printer driver, pages came out black
until its shading was set to grey scale in Printer prefs. So far only Microsoft Word 5.1 has been
tried.

## Licence

GPL-3.0, see `LICENSE`. The bundled MacBrowse, MacMount and MacHFS-Handler are GPL-3.0 as well (https://github.com/lainejones/MacBrowse).
