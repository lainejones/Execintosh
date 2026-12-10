# Execintosh

Execintosh runs 68k Macintosh games and other programs directly on AmigaOS. There is no Mac
emulation and no Mac ROM: the program's own 68k code runs on the Amiga's CPU, and Execintosh
supplies the Mac Toolbox it calls (QuickDraw, windows, menus, dialogs, sound, files and more) on
top of AmigaOS.

It is made for particular programs and grows program by program. Other 68k Mac programs may run,
but expect missing pieces.

| Program | State |
|---|---|
| Warcraft: Orcs & Humans | plays, including two players over TCP/IP |
| Warcraft II: Tides of Darkness (1.22, 1.23) | plays, two players over TCP/IP |
| The Settlers II (1.1) | plays to its map and further |
| SimCity 2000 Special Edition | plays: building, scrolling, windows, graphs |
| Sid Meier's Colonization | runs to the game map, with music and sound |
| Sid Meier's Civilization (1.1) | runs to the map and the city screen |
| Sid Meier's Civilization II (the CD's 68K build) | runs through a new game to the map and founding the first city |
| Railroad Tycoon | runs to its game map; laying track works |
| Sid Meier's Pirates! Gold | a new career: era, nationality, the sword duel, towns and taverns, sailing the Caribbean |
| Lemmings (1.4.2) | plays, with music |
| Marathon (1.2) | plays, with sound effects (no music) |
| Marathon 2: Durandal | plays, with music and sound |
| Marathon Infinity | plays |
| The Ultimate DOOM | plays, with sound effects (no music) |
| Dark Castle (3.0.2) | plays, with sound |
| Maelstrom (1.0) | plays, with sound |
| Ms. MacPerson | plays |
| Prince of Persia | plays, in colour and in black and white |
| Star Wars: X-Wing (CD) | intro, concourse, flying in the Proving Ground |
| Microsoft Word 5.1 | typing, formatting dialogs, tables, Find/Replace, Save/Open, Print Preview |
| Microsoft Excel 4.0 | worksheets, formulas, menus and dialogs, Save/Open |
| Microsoft Excel 5.0 (68k) | workbooks with sheet tabs, toolbars, formulas, Format Cells, Save (see below) |
| ClarisWorks 2.1 | word processing, spreadsheet, drawing, painting, database |
| ClarisWorks 5.0 | word processing, spreadsheet, drawing, painting, database, assistants; save, close and reopen |
| ClarisImpact 2.0 | starts, opens a drawing and draws |
| Adobe Photoshop 4.0 | painting, selections, layers, filters with plug-ins, Save/Open in its own dialogs |
| Adobe Photoshop 2.0.1 and 3.0.4 | start, make and paint an image; 2.0.1 saves and reopens |

Saving and loading, game by game: [docs/save-load.md](docs/save-load.md).

Microsoft Excel 5.0 looks for its helper files next to the program: copy the contents of its
`extensions for system folder` and `VBA Ext 68k` folders into the Excel folder itself. It warns once
at start-up that object linking and embedding is not available; press Return.

## What you need

* AmigaOS 3.1 or newer (tested mostly on 3.2) with a 68020 or better. A 68030 or 68060 is
  recommended.
* An 8-bit 640x480 screen: RTG or AGA. For RTG we suggest PrismRTG, the RTG system Execintosh is
  tested with on real Amigas; Picasso96 and CyberGraphX work too. On AGA, Execintosh does its own
  chunky-to-planar conversion. Or, with `WINDOW`, a window on the Workbench screen (see Starting
  Execintosh).
* About 20 MB of Fast RAM free: 16 MB for the Mac heap (`HEAP=16384`), the rest for
  Execintosh and the game's program and resources (Warcraft uses about 20 MB in all).
* AHI for sound (optional).
* The fonts `helvetica.font`, `times.font` and `courier.font` in `FONTS:` (they come with
  AmigaOS).
* Optional: your own Mac's System file in `FONTS:Mac`, for the Mac's Chicago, Geneva and Monaco
  (see Mac fonts below).
* For two-player games: a TCP/IP stack (bsdsocket.library). We suggest PrismNet, the stack
  two-player Warcraft was tested with on real Amigas; other stacks with a bsdsocket.library
  should work as well.
* The game itself, from its Mac CD or disk, as a disk image or as files.

## Installing Execintosh

1. Unpack the archive where you want it, for example to `Work:`. This gives a drawer
   `Work:Execintosh`.
2. Open that drawer on Workbench. **Execintosh** in it is the game list.

## The game list

Double-click **Execintosh** in the Execintosh drawer. The window "Execintosh - Mac games" lists
your games:

* **Play**, or a double-click on a game, starts it.
* **Add from CD...** adds a game from its Mac CD in the Amiga's CD drive.
* **Add from image...** adds a game from an image of its Mac CD or disk.
* **Add from folder...** adds a game whose Mac folder is already on the Amiga.
* **Games** shows the drawer your games go to; **Change...** picks another one. The first time
  it is a drawer `Games` in the Execintosh drawer (it is made when the first game is added).

The game list needs gadtools.library and asl.library (part of AmigaOS). Starting a game from it
needs workbench.library 44 (OS 3.5 or newer); on OS 3.1 the game is started from a Shell window
instead.

## Getting the Mac files onto the Amiga

A walkthrough with pictures, from a CD image to the game running, is in
[docs/getting-games.md](https://github.com/lainejones/Execintosh/blob/main/docs/getting-games.md).

A Mac file has two parts: the data fork and the resource fork, where a Mac program keeps its code,
pictures and sounds. AmigaOS files have only one part, so the resource fork travels in a second file
beside it: `._name` (AppleDouble). Execintosh reads `._name` (or `name.rsrc`). However the files come
over, the `._` files must come with them; without them a program cannot start.

Pick the way that fits what you have:

* **A Mac game CD and a CD drive on the Amiga.** Put the CD in the drive and use **Add from
  CD...** (below). MacBrowse reads the Mac CD straight from the drive (`CD0:` or whatever your
  drive is called), whatever the Amiga's CD filesystem makes of it. This is the easiest way.
* **An image of the Mac CD or disk** (`.iso`, `.cdr`, `.toast`, `.img`, `.hfv`, `.cue`/`.bin`,
  DiskCopy 4.2), made from an HFS disk. Copy the image file to the Amiga and use **Add from
  image...** (below). Nothing else is needed: MacBrowse reads the image on the Amiga.
* **A Mac game CD but no CD drive on the Amiga.** Make an image of it on any computer (on
  Windows with a tool that writes `.iso` or `.bin`/`.cue`, on Linux with `dd` or `cdrdao`), copy
  the image over and use **Add from image...**.
* **An archive from the internet** (`.sit`, `.sitx`, `.sea`, `.hqx`, `.bin`, `.cpt`). Unpack it on
  a PC with The Unarchiver's command line tool, which keeps the resource forks as `._` files:

  ```
  unar -forks hidden "Maelstrom 1.0.sit"
  ```

  (`unar` comes with The Unarchiver on macOS, and as a package on Linux and Windows.) Copy the
  folder it makes, `._` files and all, to the Amiga (network share, CF card, USB stick) and use
  **Add from folder...**. Some files are made of a resource fork only; for those you get just
  `._name`, which is fine.
* **A disk image made on Mac OS X** (HFS+) or a compressed Disk Copy 6 `.img`: MacBrowse reads
  these too, so use **Add from image...**. A compressed `.img` needs its resource fork beside it,
  as `._name` (keep it when you copy the image over) or `name.rsrc`. A `.dmg` (UDIF) is not read:
  on a Mac, mount it and copy the game's folder to a FAT-formatted card or stick, or to an SMB
  share (macOS writes the `._` files by itself), then use **Add from folder...**.
* **Files on a real Mac.** Copy them the same way, to a FAT card or stick or an SMB share, and use
  **Add from folder...**.

Copying with a tool that does not know about `._` files (a ZIP made on Windows, for example) loses
the resource forks. When in doubt, look for the `._` files on the Amiga before adding the game.

To look at a Mac CD or image first, double-click **MacBrowse** in the Execintosh drawer: it shows
what is on it, and copies folders off it with their `._` files (see "MacBrowse" below).

## Adding a game

You need the game in one of two forms: an image of its Mac CD or disk (see "Images MacBrowse
can read" below), or its Mac folder already copied to the Amiga, with its `._` files.

### Step by step: from the Mac CD in the CD drive

1. Put the game's Mac CD in the Amiga's CD drive. (Workbench may show it as an unreadable disk, or
   by its Mac name; either is fine.)
2. Double-click **Execintosh** in the Execintosh drawer and click **Add from CD...**. With more
   than one CD drive, a list asks which one.
3. A list shows the folders on the CD. From here on it is the same as from an image (steps 5 to 9
   below). If the game needs its CD while it plays, answer **Yes**: the game then reads it from the
   drive, so leave the CD in when you play.

Execintosh finds the CD drives by their 2048-byte blocks (`CD0:` and the like). They need an
exec device that can read the drive (scsi.device on the A1200, A600 and A4000 IDE port, or your
controller's device), as for any CD.

### Step by step: from a CD or disk image

1. Double-click **Execintosh** in the Execintosh drawer. The game list opens.
2. Optional: to put your games somewhere else than `Games` in the Execintosh drawer, click
   **Change...** and choose that drawer. This is kept for next time.
3. Click **Add from image...**.
4. In the file requester, choose the image file (for example `SimCity.cdr`, or the `.cue` of a
   `.cue`/`.bin` CD) and click **OK**.
5. A list shows the folders on the image. Click the game's folder, then **OK** (or double-click
   it). Choose **(the whole disk)** when the game is not in a folder of its own, or when the CD
   is the game (The Settlers II).
6. If the folder has more than one program, a second list asks which one starts the game.
   Choose it and click **OK**. With one program this step is skipped.
7. A requester asks whether the game needs its CD while it plays. Click **Yes** for most CD
   games (SimCity 2000, Warcraft II, The Settlers II), **No** for games that run from their
   files alone (Warcraft, Civilization, Colonization). With Yes the image must stay where it is,
   because the game reads it while it plays.
8. A window "Adding a game" shows the copying. This can take a few minutes for a CD. When it
   says **Done**, close the window.
9. The game is now in the list. Click it and click **Play**.

### Step by step: from a Mac folder already on the Amiga

Use this when you copied the game over yourself, for example with MacMount and Workbench.

1. Double-click **Execintosh** in the Execintosh drawer.
2. Click **Add from folder...**.
3. In the requester, go into the game's Mac folder (the one with the program in it) and click
   **OK**.
4. If there is more than one program (or Execintosh cannot tell which files are programs), a list
   asks which one starts the game. Choose it and click **OK**.
5. Answer whether the game needs its CD while it plays. With **Yes** a second requester asks for
   the CD image (or a drawer with the CD's files).
6. When the "Adding a game" window says **Done**, close it. The game is in the list.

The folder is copied into the games drawer. If it is in the games drawer itself already, it is
moved instead of copied.

### More games

Repeat the steps for each game. Each game gets a drawer of its own in the games drawer, named
after its Mac folder (a trailing " Folder" is left out, so "Warcraft II Folder" gives
`Warcraft II`). If a game's drawer is there already, nothing is changed: delete or rename the
old drawer first to add the game again.

### Playing without the game list

Each game's drawer has its own **Execintosh** icon: open the drawer (for example
`Work:Execintosh/Games/Warcraft`) on Workbench and double-click it. The Mac files are in a folder
beside it that has no icon. From the Shell:

```
Execute "Work:Execintosh/Games/Warcraft/Play"
```

### Adding a game from the Shell

`InstallGame` does the same as the Add buttons. Open a Shell and go to the Execintosh drawer:

```
CD Work:Execintosh
```

From an image:

1. Look at what is on the image (give the image and the drawer for your games):

   ```
   Execute InstallGame Work:Images/SimCity.cdr Work:Games
   ```

2. Install the game's folder and name the program in it:

   ```
   Execute InstallGame Work:Images/SimCity.cdr Work:Games FOLDER "SimCity 2000#?" APP "SimCity 2000#?Edition" CD
   ```

   Instead of an image you can give the CD drive with the Mac CD in it, for example `CD0:`.

   * `Work:Games`: the drawer for your games. It is made if it is not there.
   * `FOLDER`: the Mac folder to copy, as the list showed it (`":"` for the whole disk).
   * `APP`: the program inside that folder that starts the game.
   * `CD`: add it if the game needs its CD while it plays. The image must then stay where it is.
   * `#?` stands for any characters, handy for signs like ® that are hard to type.

From a Mac folder already on the Amiga:

```
Execute InstallGame Work:Downloads/Colonization Work:Games APP Colonization
```

Without `APP` it lists the files in the folder so you can see the program's name. If the game needs
its CD, add `CDIMAGE Work:Images/game.cdr` (an image, or a drawer with the CD's files).

### Images MacBrowse can read

MacBrowse 1.5, MacMount and MacHFS-Handler come with Execintosh (from the MacBrowse project,
GPL-3.0, https://github.com/lainejones/MacBrowse). They read Mac disk images, and Mac disks in a
drive (`CD0:`, or an exec device and unit such as `scsi.device/2`), without a Mac:

* `.iso`, `.cdr`, `.toast`, `.img`, `.hfv` and DiskCopy 4.2 images (HFS)
* HFS+ volumes (made on Mac OS X), read-only, also inside an HFS wrapper
* compressed Disk Copy 6 images (`.img` with its `._` file), read-only; ADC compression only
* CD images with raw 2352-byte sectors: give the `.cue` (or the `.bin`)
* Images with an Apple partition map. Use `PARTS` to list the partitions and `PART n` to choose one.

Not read: `.dmg` (UDIF) images, and Disk Copy 6 images with other compression.

### MacBrowse

Double-click **MacBrowse** in the Execintosh drawer to look at a Mac disk and copy from it:

* **Open...** opens an image file; **CD drive...** reads the Mac CD in the CD drive.
* Double-click a folder to open it. **Copy out...** copies the selected file or folder to a
  drawer; shift-click marks several first. Copying out as AppleDouble (the default) keeps the
  `._` files, which is what Execintosh needs.
* **Mount** makes the disk a volume (`HFV0:`) that Workbench and any other program can use;
  click it again to unmount. Disks that can only be read are mounted read-only.
* **Info...** shows the disk's format and size.

The manual, `MacBrowse.readme`, is on the MacBrowse project page.


### By hand

Execintosh needs:

* the application and its resource fork, either as AppleDouble (`name` plus `._name`, as MacBrowse
  `GET ... MODE DOUBLE` and the MacHFS-Handler give it) or as `name.rsrc`
* the files and folders the game expects next to it
* its CD, if it needs one: a drawer, a mounted volume or the image file (`CD=`)

You can copy the game's folder out with the MacBrowse window, or mount the image (MacBrowse's
**Mount** button, or `MacMount HFV0: <image> RO`) and copy the files with any tool, such as the
Workbench, Directory Opus or the Shell. Keep the `._name` files. Then put Execintosh and its
icon in a drawer and set the icon up with `SETICON` (below).

## Starting Execintosh

```
Execintosh [DIR] [APP=name] [CD=...] [HEAP=kbytes] [CUE=file.cue] [WINDOW] [SIZE=WxH|MAX] [VRAM|VRAMLOCK] [MODEID=hex] [PEER=host[:port]] [NETPORT=n] [LOG=file] [SETICON] [DRAWERNAME] [GAMENAME] [LAUNCHER]
```

* `DIR`: the drawer with the game. The default is the drawer Execintosh is in.
* `APP`: the application's file name, which may be an AmigaDOS pattern. The default is
  `Warcraft`.
* `CD`: the game's CD.
  * `CD="Volume name=Work:CD"` uses a drawer (or a mounted volume) as the Mac volume of that
    name.
  * `CD=Work:Images/game.cdr` mounts the image read-only for as long as the game runs (the name
    comes from the image). This needs MacMount and MacHFS-Handler next to Execintosh, or in C:
    and L:.
  * `CD=CD0:` does the same with the Mac CD in the CD drive.
  * A `.cue` also gives the CD's track list to games that check their CD's tracks.
* `HEAP`: the Mac heap in KB. 16384 is right for these games.
* `CUE`: the CD's track list from a `.cue`, when `CD` is a drawer.
* `WINDOW`: show the Mac screen in a window on the Workbench screen instead of on a screen of its
  own. The Mac menu bar becomes the window's menus (the right mouse button), and the window's close
  gadget is Command-Q for the program, which may ask about unsaved work. On a Workbench screen deeper
  than 8 bits this needs cybergraphics.library (PrismRTG, Picasso96 or CyberGraphX); on 8 bits or fewer each
  Mac colour is drawn with the nearest pen the screen has, so a Workbench with few colours gives a
  rough picture. If the window does not fit, the program gets a screen of its own.
* `SIZE`: with `WINDOW`, the size of the Mac screen in the window. The default is 640x480;
  `SIZE=800x600` asks for that size, and `SIZE=MAX` for as much as the Workbench screen can show.
  The width is rounded down to a multiple of 32 and the height to a multiple of 8, between
  640x480 and 1280x1024. Programs that use their windows (Word, Photoshop) gain from a bigger
  screen; most games want 640x480.
* `VRAM`: on a graphics card (PrismRTG, Picasso96 or CyberGraphX, 8-bit chunky screen), the Mac screen is the
  card's own video memory, so the program draws straight onto the card. This suits games that redraw
  much of the screen every frame with long writes: Marathon runs about 30% faster with it on a ZZ9000.
  Programs that draw in small pieces or read the screen back can get slower, because the card's
  memory is slow to reach from the CPU. Without a graphics card, or with `WINDOW`, it is ignored.
  `VRAMLOCK` is the same, but keeps the screen's bitmap locked for the whole run. Only PrismRTG allows
  that (it is for cards with too little memory, where a screen in the back is moved out of video
  memory); Picasso96 and CyberGraphX freeze with it.
* `MODEID`: the screen mode for the Mac screen, as a hexadecimal mode ID (for example
  `MODEID=7A000001`; ScreenMode prefs and most mode lists show it). Without it, Execintosh takes
  the graphics card's 640x480 8-bit mode when there is a card (cybergraphics.library: PrismRTG,
  Picasso96, CyberGraphX), and otherwise an AGA mode. The log (`LOG`) names the mode it chose.
* `PEER` and `NETPORT`: two players over TCP/IP (Warcraft, Warcraft II).
* `LOG`: write a log there. This is useful for a bug report.
* `SETICON`: do not start the game; write `APP`, `CD`, `HEAP` and (when the game is not in
  Execintosh's own drawer) `DIR` into the tool types of this Execintosh's icon (other tool types
  stay), give the icon the Mac program's own icon (the one the Finder shows: `icl8`, else `icl4`,
  else `ICN#`, as a colour icon on OS 3.5 and later with a 4-colour image for older Workbenches),
  and give Execintosh's drawer and the one above it a drawer icon where they have none.
  InstallGame does this. Example: `Work:Games/Warcraft/Execintosh Work:Games/Warcraft/Warcraft APP=Warcraft SETICON`
* `DRAWERNAME`: do not start the game; print the name of the drawer `DIR`, or return WARN when
  it is not a drawer. InstallGame uses it.
* `GAMENAME`: do not start the game; print the name InstallGame gives the game's drawer for the
  folder `DIR`. InstallGame uses it.
* `LAUNCHER`: open the game list (see above).

From Workbench, the same options are tool types of the Execintosh icon. Copy Execintosh and its
icon into the game's drawer and set the `APP`, `CD` and `HEAP` tool types, by hand in Information or
with `SETICON`.

## Notes on the games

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

* **Lemmings, Dark Castle, Maelstrom, Marathon, Marathon 2, Marathon Infinity, The Ultimate
  DOOM**: from their folders (unpacked from their archives, see "Getting the Mac files onto the
  Amiga"), with **Add from folder...**; none of them needs its CD. On a graphics card add the
  `VRAM` tool type for Marathon and DOOM: it makes them noticeably faster. Marathon 2 asks for its
  serial number at the first start. DOOM's keys are in its own Preferences (by default I/K/J/L to
  move and turn, D to fire, Space to use); Maelstrom's are in its "Configure the game controls"
  screen. Maelstrom's status line needs the Mac's Geneva 9 (see Mac fonts); without it the labels
  overlap.

## Known limits

* No CD audio (music tracks): games that play their music from the CD are silent.
* No QuickTime: movies are skipped, and music played through QuickTime (Marathon, DOOM) is silent.
* No printing.
* Without `WINDOW`, only one screen mode (640x480, 256 colours).
* `.dmg` (UDIF) images cannot be read on the Amiga (copy the files over instead, see "Getting the
  Mac files onto the Amiga").
* PowerPC-only programs cannot run; only 68K code.
* Text uses a Mac bitmap font when there is one at the asked size (the game's own, then
  `FONTS:Mac`); otherwise, and for TrueType-only fonts such as Charcoal, an Amiga font of a similar
  size. Italic, outline and shadow are not drawn in Mac fonts.

## Mac fonts

Games that bring their own bitmap fonts (Civilization's CivTimes) use them as they are. Buttons and
dialogs use the Mac's system font, Chicago, which is part of the Mac's System file and cannot come
with Execintosh. To use it, copy the resource fork of the System file from your own Mac system disk
into a drawer `FONTS:Mac`, for example with MacBrowse from a System 7 or Mac OS 8 disk image:

    MakeDir FONTS:Mac
    MacBrowse Work:MacOS8.hfv GET "System Folder:System" TO FONTS:Mac MODE RSRC

Execintosh reads every file in `FONTS:Mac` (a raw resource fork, a font suitcase or an AppleDouble
`._` file) and keeps only the bitmap fonts: from a System file Chicago 12, Geneva 9 and 12 and
Monaco 9. Without `FONTS:Mac` those are drawn with Amiga fonts.

Some games use the Mac's Helvetica and Times (Colonization does, for all its text). Those are
suitcases in the Mac's Fonts folder; copy them too for the Mac's bitmap sizes (9, 10, 12, 14, 18
and 24):

    MacBrowse Work:MacOS8.hfv GET "System Folder:Fonts:Helvetica" "System Folder:Fonts:Times" TO FONTS:Mac MODE RSRC

Sizes a suitcase has only as TrueType (16, for example) still use the Amiga font of that size.

## Building

Execintosh is built with amiga-gcc (bebbo) in WSL: `./build.sh` gives `out/Execintosh`.
`docs/loader.md` has the details and the test tools.

## Licence

GPL-3.0, see `LICENSE`. The bundled MacBrowse, MacMount and MacHFS-Handler are GPL-3.0 as well (https://github.com/lainejones/MacBrowse).
