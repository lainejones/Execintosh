# Notes on the programs

## Games

These are the commands that were tested, run in the Execintosh drawer. Use your own image
names and paths.

* **SimCity 2000 Special Edition**, from its CD image. The first start asks for a name for the
  registration.

  ```
  Execute InstallGame Work:Images/SimCity.cdr Work:Games FOLDER "SimCity 2000#?" APP "SimCity 2000#?Edition" CD
  ```

* **Warcraft II**, from its CD image. The CD's "Warcraft II Folder" is a complete game, version
  1.23. It plays its movies from the CD.

  ```
  Execute InstallGame Work:Images/WarcraftII.toast Work:Games FOLDER "Warcraft II Folder" APP "Warcraft II" CD
  ```

* **The Settlers II**, from its CD image (`.cue`/`.bin`), plus the 1.1 update. Copy the whole
  CD (`FOLDER ":"`), then put the 1.1 application from the update disk image next to it.
  Giving the CD as the `.cue` also gives the game the CD's track list, which it checks. CD music
  is not played.

  ```
  Execute InstallGame Work:Images/Settlers2.cue Work:Games FOLDER ":" APP "Settlers II 1.1" CD
  MacBrowse Work:Images/S2Update11.hfv GET "Settlers II 1.1" TO "Work:Games/Settlers II/Settlers II" MODE DOUBLE
  ```

* **Warcraft: Orcs & Humans**, from a Mac disk image that has the game installed (`Warcraft`
  and `War Data`). It does not need the CD.

  ```
  Execute InstallGame Work:Images/MacHD.hfv Work:Games FOLDER "Warcraft" APP "Warcraft"
  ```

* **Civilization II**, from its Mac CD. The CD has a 68K and a PowerPC build; Execintosh runs the
  68K one. Make one folder with the program from "Civilization II for 68K" and the folder
  "Civilization II Files" next to it (the `Civ2:Video` folder of movies can be left out to save
  330 MB; the game then skips them). The game says it cannot find its CD and plays without it.
  It needs about 10 MB of heap: `HEAP=16384` is fine.

  ```
  Execute InstallGame Work:Transfer/Civ2 Work:Games APP "Civilization II"
  ```

* **Gauntlet, Defender of the Crown, The King of Chicago**: black-and-white games for the first
  Macs, from their folders with **Add from folder...**. Defender of the Crown and The King of
  Chicago use the screen of those Macs, 512x342, shown in the middle of the Amiga's; Execintosh
  sets that by itself. Gauntlet starts a game with a held click on its title, then New Game from its
  menus (Command-N). In Defender of the Crown click again if
  the title does not go on (the game misses some clicks there), and click a lord's name, not his
  picture. The King of Chicago starts from its Projector menu, Start the Show (or by itself after a minute); click a thought
  balloon to choose.

* **Goblins 3**: from its folder, with **Add from folder...** (the program is `Gob3`). After the title
  it asks for a colour from the chart in the game's box: type the colour's number. The icons for
  saving, the hint, the newspaper and so on come down when the pointer is at the top edge, and only
  while you hold no object. Command-Q quits.

* **Beyond Dark Castle**: put its four files, Beyond Dark Castle, BDC Prefs, BDC Data A (disk 1) and
  BDC Data B (disk 2), in one folder and pick `Beyond Dark Castle`. A and D walk, W and S go up and
  down, E ducks, Q opens doors and works switches, the mouse aims and throws; its Options change the
  keys. The lower left door of the Ante Room leads to the room with the save
  switches (saving has not been tested yet).

* **Oids**: keep its galaxy files in the program's folder, with their `._` files (or their Mac types):
  without the types the list of galaxies is empty.

* **Lode Runner: The Legend Returns** 1.1.4: its Mac installer runs in Execintosh (start it with
  APP= and its name, and press Return). It unpacks the game into a folder beside itself; add that
  folder as the game. The numeric keypad moves the runner.

* **Lemmings, Dark Castle, Maelstrom, Marathon, Marathon 2, Marathon Infinity, The Ultimate
  DOOM**: from their folders (unpacked from their archives, see [Adding a game](adding-games.md)), with **Add from folder...**; none of them needs its CD. On a graphics card add the
  `VRAM` tool type for Marathon and DOOM: it makes them noticeably faster. Marathon 2 asks for its
  serial number at the first start. DOOM's keys are in its own Preferences (by default I/K/J/L to
  move and turn, D to fire, Space to use); Maelstrom's are in its "Configure the game controls"
  screen. Maelstrom's status line needs the Mac's Geneva 9 (see [Mac fonts](fonts.md)); without it the labels
  overlap.
  DOOM's music is played with the instruments in its own `DOOM.WAD`. Marathon 1.2 plays music only when
  Background Music is ticked in its Preferences; it uses Execintosh's own instruments, or those of a
  `GENMIDI` file (the instrument list from a DOOM .WAD) or a .WAD in its drawer.

## Maxis games, The Incredible Machine, Monkey Island 2

* SimCity 1.4c, SimAnt and SimLife ask for 16 colours; Execintosh gives them 16 by itself (`DEPTH=8`
  keeps 256, and then SimAnt and SimLife ask whether to switch). SimAnt's black and white build gets
  2 colours: it draws its nest in 1 bit.
* SimCity 2000 1.2 asks for the owner's name the first time.
* The Incredible Machine opens its data files by name, and the names have a (TM) sign in them.
  MacBrowse writes that sign as `T` ("TimT Audio"), and Execintosh looks for the files the same way,
  so copy the game with MacBrowse or InstallGame, not with a tool that drops the sign.
* Monkey Island 2 asks its Mix'n'Mojo question from the code wheel in the box.

## HyperCard 1.x

* HyperCard looks for the Home stack next to the program: copy Home there from the HyperCard Stacks
  folder.
* Stacks that were made into programs of their own (Mac Ghost) run too. Keep their files together.

## Speech: MacinTalk

Programs that speak with the first MacinTalk bring it as a file named `MacinTalk` in their drawer, with its `._` file.
Keep both next to the program. A phrase is computed first and then played in one piece.

## MacSkate

Push with the right arrow first; a trick (space: ollie) has to follow within a quarter of a second, or it is a wipeout.

## ClarisWorks 2.1

* A copy compressed with AutoDoubler can say at the start that it "has been modified by another program
  or virus": its size check comes out too small here. Continue starts it as usual.

## Microsoft Excel 5.0

Excel 5.0 looks for its helper files next to the program: copy the contents of its
`extensions for system folder` and `VBA Ext 68k` folders into the Excel folder itself. It warns once
at start-up that object linking and embedding is not available; press Return.

This is how to set it up, not a fault: since 0.10.1 the `Microsoft OLE Extension` file can stay in the
folder.
