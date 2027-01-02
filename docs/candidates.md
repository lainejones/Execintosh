# 68k candidates from the Mac game collection

Scanned 2026-11-22 with `tools/cpuscan.py` (and `tools/cpuscan2.py` for disk images packed in
archives). The collection is "MacPPC-Mac68k-software-collection/DownloadFTPMACSoft/Mac OS Games"
on the NAS: 811 files, 13 GB. Each archive was unpacked with unar and each disk image read with
MacBrowse. Every application's resource fork was then classified:

* **68k**: CODE resources only.
* **fat**: CODE and a `cfrg`. It has 68k code, and Execintosh runs that part.
* **ppc**: a `cfrg` and no CODE. This is PowerPC only and is out of reach.

The scan found 1217 68k applications, 91 fat ones and 73 PowerPC-only ones. The full list is in
`ref/mac-collection-cpu.tsv`, with one line per application: folder, file, application, class
and the number of CODE resources.

## Status in 0.11.14 (2027-01-01)

Run with Execintosh by now, from this collection or its sources:

| Game | State |
|---|---|
| Civilization, Colonization, Railroad Tycoon | run to their maps; Civilization to the city screen |
| Civilization II (68K build on its CD) | a new game to the map and the first city |
| Lemmings 1.4.2, Xmas Lemmings, Holiday Lemmings 1993 | play |
| Oh No! More Lemmings | asks for a number from its manual; the demo plays |
| Lode Runner: The Legend Returns 1.0 and 1.1.4, and the 1984 Lode Runner | play |
| Oids 1.3, Beyond Dark Castle (neither in this collection) | play |
| Pirates! (the original) | a new career through the story and the opening duel |
| The Secret of Monkey Island | intro, walking about the harbour |
| Gauntlet | runs its first level, with sound and speech; the controls are not worked out yet |
| Defender of the Crown | runs with music to the map and its menus |
| The King of Chicago | plays |
| Goblins 3 (1.00) | the first level plays, with music; saves and loads |
| Marathon 1.2, Marathon 2, Marathon Infinity | play (Marathon 1.2 and 2 with music) |
| The Ultimate DOOM | plays, with music and sound effects |
| Dark Castle 3.0.2, Maelstrom 1.0 | play, with sound |
| Pirates! Gold (not in this collection: six installer floppies, installed on an emulated Mac first) | a new career, the duel, towns, sailing |
| Prince of Persia | plays, colour and black and white |
| Prince of Persia 2 | intro and first level play |
| Caesar II | a new city-only game runs (the archive has no intro pictures) |
| Day of the Tentacle (from the CD image, no installer needed) | intro to the first room |
| Dark Forces Special Edition (CD image; needs `HEAP=8192`) | intro, menus, first mission |
| X-Wing (CD) | intro, concourse, Proving Ground flight |
| SimCity 2000 1.1 and 1.2 (the original, not the SE) | a new city, the map running |
| SimCity 1.4c, SimAnt, SimEarth, SimLife, SimFarm | start; SimAnt plays a quick game, SimFarm to choosing a region |
| The (Even More) Incredible Machine, TIM 3 (68k part of the fat program) | title and demo; TIM 3 to its player sign-in |
| Monkey Island 2 (from its disk image) | to the Mix'n'Mojo copy protection |
| Warlords | a new game to its first turn (its dice are seeded from the Mac clock) |

Since 2027-01-01 also Time Pilot, MacSkate (games) and Mac Ghost (HyperCard with MacinTalk speech).

Since 2026-12-21 also HyperCard 1.01 and 1.2.1 (Home card), ResEdit
2.1.3, MacDraw Pro 1.5, ClarisDraw 1.0 (an AutoDoubler-compressed copy; opens its untitled drawing).

HyperCard 2.3 and Painter 3.0 are PowerPC only. Photoshop 2.5.1 and HyperCard 2.4.1 are installers, not tried.

Next candidates: Comanche (fat, its image reads since
MacBrowse 1.4).

"Fits" says how close a game is to what already runs. Warcraft I and II, The Settlers II and
SimCity 2000 are 2D games on QuickDraw and the Window/Dialog/Sound Managers, with some direct
screen drawing. The more a game looks like them, the less is missing.

## Popular and closest to what runs (2D strategy and simulation)

| Game | Folder | CPU | Fits |
|---|---|---|---|
| Civilization | Civilization | 68k (20 CODE) | MicroProse 2D, menus and windows: close to SimCity |
| Colonization | Colonization | fat (34) | same family as Civilization |
| Railroad Tycoon | Railroad Tycoon | 68k (39) | MicroProse 2D |
| Pirates! | Pirates | 68k (8) | MicroProse 2D |
| Caesar II | Caesar | fat (4) | Impressions city builder |
| Warlords | WarLords, Classic Games Collection | 68k (46) | turn-based strategy |
| SimCity 2000 (the original, not the SE) | Maxis_ | 68k (16) | the same engine as SimCity 2000 SE |
| SimAnt, SimEarth, SimLife, SimFarm | Maxis_ | 68k (13-41) | Maxis, the same kind of program as SimCity |
| Theme Park | Maxis_ (MacThemePark) | 68k (19) | Bullfrog sim, 256 colours |
| SimTower | Maxis_ | fat (16) | Maxis |
| Lemmings, Oh No! More Lemmings, Holiday Lemmings | Lemmings | 68k (5) | small 2D, good first try |
| Prince of Persia 1 and 2 | Prince Of Persia | 68k (5, 24) | 2D |
| The Incredible Machine | Incredible Machine | 68k (15) | 2D |
| Monopoly, Risk, Shanghai II, Tetris | (their folders) | 68k | simple 2D |

## Popular adventures (68k; some are only in installer archives)

| Game | Folder | CPU | Notes |
|---|---|---|---|
| The Secret of Monkey Island | Monkey Island | 68k (8) | SCUMM |
| Sam & Max | (its folder) | installer, 68k (12) | The game is inside a VISE installer. It has to be installed on a Mac first (Basilisk). |
| King's Quest VI, Space Quest, Leisure Suit Larry 1-6 | (their folders) | 68k (8-39) | Sierra |
| Out of This World | Out Of This World | 68k (7) | 2D, draws directly |
| Might and Magic | Might And Magic | 68k (35) | |

## Popular action games (68k or fat, but fast drawing straight to the screen)

These are the hardest: they push pixels directly every frame and some need sound tricks. They are
68k-capable, though.

| Game | Folder | CPU |
|---|---|---|
| Doom, Ultimate Doom, Doom II | Doom | fat (9) |
| Marathon, Marathon 2, Marathon Infinity | Marathon | fat (25-30) |
| Hexen | Hexen | fat (12) |
| Abuse | Abuse | fat (13) |
| Dark Castle, Shufflepuck Café, Maelstrom, Glider | (their folders) | 68k |
| Falcon, Flight Simulator, Red Baron, Spectre | (their folders) | 68k |

## Not possible (PowerPC only, or nothing found)

* **PowerPC only:** Age of Empires (I and II), MDK, Oni, Tomb Raider II, Duke Nukem 3D,
  Descent, Heretic, Carmageddon, Command & Conquer (only its demo is 68k), Starcraft,
  MechWarrior 2 (the shell is PowerPC), Quake.
* **Unreal, Unreal Tournament and Titanic:** nothing that runs was found. Unreal is PowerPC era
  anyway.
* **System Shock and Terminal Velocity:** Disk Copy 6 `.img` images whose chunks use a
  compression MacBrowse does not decode yet (chunk type `$F0`; MacBrowse 1.4 reads the ADC ones).
  Their CPU is unknown. (Comanche, the third such image, is ADC: it reads since 1.4 and is fat,
  9 CODE resources.)
* **Settlers II and Titanic `.toast`:** not HFS. The Settlers II that runs comes from another
  image.
