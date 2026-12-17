# Adding a game

Every way to get a Mac program onto the Amiga and into the game list. The
[walkthrough with pictures](getting-games.md) shows the usual way, from a CD image.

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
[getting-games.md](getting-games.md).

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

* **A Mac installer** (Installer VISE): some run in Execintosh. Start the installer with Execintosh like
  any program, press Return for its Install button, and it unpacks the game into a folder beside
  itself; add that folder. Lode Runner: The Legend Returns 1.1.4 was installed this way. Its message
  boxes have no text yet; Return closes them.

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

MacBrowse 1.6, MacMount and MacHFS-Handler come with Execintosh (from the MacBrowse project,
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
icon in a drawer and set the icon up with `SETICON` (see [Start options](options.md)).
