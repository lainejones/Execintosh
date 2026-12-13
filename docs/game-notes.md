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
  Chicago need the tool type `SIZE=512x342` (the screen of those Macs, shown in the middle of the
  Amiga's). Gauntlet starts a game with a held click on its title, then New Game from its
  menus (Command-N). In Defender of the Crown click a lord's name, not his picture. The King of Chicago
  starts from its Projector menu, Start the Show (or by itself after a minute); click a thought
  balloon to choose.

* **Lemmings, Dark Castle, Maelstrom, Marathon, Marathon 2, Marathon Infinity, The Ultimate
  DOOM**: from their folders (unpacked from their archives, see [Adding a game](adding-games.md)), with **Add from folder...**; none of them needs its CD. On a graphics card add the
  `VRAM` tool type for Marathon and DOOM: it makes them noticeably faster. Marathon 2 asks for its
  serial number at the first start. DOOM's keys are in its own Preferences (by default I/K/J/L to
  move and turn, D to fire, Space to use); Maelstrom's are in its "Configure the game controls"
  screen. Maelstrom's status line needs the Mac's Geneva 9 (see [Mac fonts](fonts.md)); without it the labels
  overlap.

## Microsoft Excel 5.0

Excel 5.0 looks for its helper files next to the program: copy the contents of its
`extensions for system folder` and `VBA Ext 68k` folders into the Excel folder itself. It warns once
at start-up that object linking and embedding is not available; press Return.

This is how to set it up, not a fault: since 0.10.1 the `Microsoft OLE Extension` file can stay in the
folder.
