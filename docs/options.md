# Start options

```
Execintosh [DIR] [APP=name] [CD=...] [HEAP=kbytes] [CUE=file.cue] [WINDOW] [SIZE=WxH|MAX] [DEPTH=1|4|8] [MUSIC=OFF|LOW|HIGH] [RMB=COMMAND|OPTION] [MEM24] [PPC] [VRAM|VRAMLOCK] [MODEID=hex] [PEER=host[:port]] [NETPORT=n] [LOG=file] [SETICON] [DRAWERNAME] [GAMENAME] [LAUNCHER]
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
* `SIZE` without `WINDOW`: a smaller Mac screen in the middle of the 640x480 screen.
  `SIZE=512x342` is the screen of the first Macs. Black-and-white programs written for it that
  draw straight to the screen need it: without it Defender of the Crown sits in the top-left
  corner and shows only part of its title. Execintosh knows Defender of the Crown, The King of
  Chicago and Beyond Dark Castle and does this by itself.
* `DEPTH`: the colours of the Mac screen: `DEPTH=1` is black and white, `DEPTH=4` is 16 colours,
  and the default is 256. A few programs accept nothing else, and tell you to change the Monitors
  control panel. Execintosh knows Beyond Dark Castle (black and white) and Oids (16 colours;
  `DEPTH=1` works too) and does this by itself. `VRAM` does not go with it.
* `MUSIC`: how music that a game plays through QuickTime (DOOM, Marathon) is made.
  `MUSIC=LOW` is 11 kHz and takes about a fifth of a 68030 at 50 MHz; `MUSIC=HIGH` is 22 kHz
  and takes about 40% of it, or 14% of a 68060 at 50 MHz. Both have 9 voices, as DOOM's OPL2 chip had.
  The default is `LOW` on a 68020 or 68030 and `HIGH` on a 68040 or 68060. `MUSIC=OFF` leaves
  the music out, as before, and gives the game that time.
  Other music is not changed by it.
* `RMB`: what the right mouse button is on the Mac screen (not with `WINDOW`, where it shows the
  menus). `RMB=COMMAND`, the default, is a Command-click. `RMB=OPTION` is the button with Option
  held for as long as the right button is down. Settlers II scrolls its map with Option-drag, so
  Execintosh uses `OPTION` for it by itself, and right-drag scrolls the map as on the PC.
* `MEM24`: takes the Mac's memory from below 16 MB. Programs of the 24-bit days that cut the top
  byte off addresses need it (The King of Chicago). It needs that much free memory there, so use
  a small `HEAP`, such as `HEAP=1024`.
* `PPC`: run the PowerPC half of a program that has both kinds of code. It needs a Mac mini G4 with
  MiniKick 0.12 or later, or WinUAE 6.1 with a CyberStorm PPC. Programs with PowerPC code only start that way by themselves.
  See [PowerPC programs](powerpc.md).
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
* `LAUNCHER`: open the game list.

From Workbench, the same options are tool types of the Execintosh icon. Copy Execintosh and its
icon into the game's drawer and set the `APP`, `CD` and `HEAP` tool types, by hand in Information or
with `SETICON`.
