# Getting a Mac game onto the Amiga, step by step

This walks through adding a Mac game to Execintosh from an image of its Mac CD, then shows how
to look inside a Mac disk with MacBrowse. The pictures are from an A1200 with AmigaOS 3.2; the
game is SimCity 2000 Special Edition from its Mac CD.

Before you start, unpack `Execintosh-<version>.lha` (for example to `Work:`). Everything below
comes with it: Execintosh, InstallGame, MacBrowse, MacMount and MacHFS-Handler.

## Why the Mac files need care

A Mac file has two parts: the data fork and the resource fork, where a Mac program keeps its
code, pictures and sounds. AmigaOS files have only one part, so the resource fork travels in a
second file beside it, `._name`. Execintosh and MacBrowse take care of this when they read the
game straight from its Mac CD or an image of it, which is why that is the easiest way. If you
copy Mac files over some other way, the `._` files must come along (see [Adding a game](adding-games.md)).

## Adding a game from a CD image

You need an image of the game's Mac CD (`.iso`, `.cdr`, `.toast`, `.img`, `.hfv`, or a
`.cue`/`.bin` pair) somewhere on the Amiga. Here it is `Test:Images/SimCity2000.iso`.

**1. Open the game list.** Open the Execintosh drawer and double-click **Execintosh**. The list
is empty the first time. *Games* shows where new games go (the `Games` drawer beside
Execintosh); **Change...** picks another drawer.

![The empty game list](walk/01-game-list.png)

**2. Click "Add from image..." and choose the image.** Go to the drawer with the image, choose
it and click **OK**.

![Choosing the CD image](walk/02-choose-image.png)

**3. Choose the game's folder on the CD.** Execintosh shows the folders on the CD. Click the
game's folder (here *SimCity 2000®*) and click **OK**, or double-click it. Choose *(the whole
disk)* when the game is not in a folder of its own.

![Choosing the game's folder](walk/03-choose-folder.png)

**4. Choose the program that starts the game.** When the folder holds more than one program, a
second list asks which one is the game. Here it is *SimCity 2000® Special Edition*. With only
one program this step is skipped.

![Choosing the program](walk/04-choose-program.png)

**5. Does it need its CD while it plays?** Most CD games do: answer **Yes**. The image must then
stay where it is, because the game reads it while it plays. Answer **No** for games that run
from their own files.

![The CD question](walk/05-needs-cd.png)

**6. Wait for "Done".** A window shows the copying (a few minutes for a big game on a real
Amiga). When it says *Done*, close it.

![Adding the game](walk/06-adding.png)

**7. Play.** The game is now in the list. Click it and click **Play**, or double-click it.

![The game in the list](walk/07-game-added.png)

The game starts on its own 640x480 screen with 256 colours. That is an AGA screen on an A1200 or
A4000, or a graphics card screen; for a graphics card we suggest PrismRTG, the RTG system
Execintosh is tested with on real Amigas (Picasso96 and CyberGraphX work too). With a graphics
card, the `VRAM` tool type makes the action games faster (see [Start options](options.md)).

![The game running](walk/08-game-running.png)

Each game also gets its own drawer in `Games`, with an **Execintosh** icon that starts it
without the list.

### From the Mac CD in a CD drive

With the Mac CD in the Amiga's CD drive, click **Add from CD...** instead of *Add from image...*
in step 2. Execintosh finds the CD drive by itself (with several drives it asks which one) and
reads the Mac CD straight from it, whatever Workbench makes of the disc. Steps 3 to 7 are the
same. If the game needs its CD, leave the CD in the drive when you play.

### From an archive or a real Mac

Games from the internet (`.sit`, `.hqx`, `.sea` ...) are unpacked on a PC with The Unarchiver's
`unar -forks hidden`, which keeps the resource forks as `._` files. Copy the folder it makes to
the Amiga and use **Add from folder...**. [Adding a game](adding-games.md) has the details, also for files from a real
Mac.

## Looking inside a Mac disk with MacBrowse

MacBrowse is in the Execintosh drawer too. Double-click it to look at a Mac CD, CD image or disk
image, and to copy files off it. Here it has opened the same SimCity CD image (**Open...** picks
an image; **CD drive...** reads the Mac CD in the drive).

![MacBrowse with the CD image open](walk/09-macbrowse.png)

**Copy files out.** Double-click a folder to open it; Backspace or **Parent** goes back. Click a
file or folder, or shift-click several to mark them (a `*` appears in front), then click **Copy
out...**. *Copy out as AppleDouble* is the right choice for Mac programs: each file comes with
its `._` file.

![Two files marked](walk/10-macbrowse-marked.png)

Choose the drawer to copy to and click **OK**:

![Choosing the drawer](walk/11-macbrowse-copy-to.png)

![Copied](walk/12-macbrowse-copied.png)

**Mount it as a disk.** **Mount** makes the image a disk on Workbench (here *SimCity 2K Special
Edition*), so you can open it and copy files with Workbench, Directory Opus or the Shell, `._`
files and all. A CD image is usually mounted read-only. Click **Mount** again to unmount it.

![The image mounted as a disk](walk/13-macbrowse-mounted.png)

**Info...** shows the disk's format, size and number of files. Copying files in, new folders and
deleting work on Mac disk images that can be written (HFS); for disks that can only be read
(CD drives, HFS+ and Disk Copy 6 images) those buttons are greyed out.

## Playing with two players

Warcraft and Warcraft II can be played by two people on two Amigas over the network. Each Amiga
needs a TCP/IP stack with a bsdsocket.library; we suggest PrismNet, the stack two-player
Warcraft was tested with on real Amigas. Then start a network game in the Warcraft menus on both
Amigas: Execintosh asks the other Amiga's address the first time and remembers it. See `PEER` and
`NETPORT` in [Start options](options.md).

## If something goes wrong

* *"... is missing beside Execintosh"*: MacBrowse or InstallGame is not in the Execintosh
  drawer. Unpack the archive again.
* A game does not start, or says files are missing: check that the `._` files came along, and
  that the CD image is still where it was when the game was added.
* Anything else: start the game with `LOG=RAM:Execintosh.log` (or add `LOG=RAM:Execintosh.log` as
  a tool type of the game's Execintosh icon) and open an issue with the log.
