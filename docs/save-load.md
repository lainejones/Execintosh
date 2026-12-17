# Saving and loading, game by game

Checked 2026-11-26 on Copperline (A1200, 68030 JIT, OS 3.2.3, game folders on a host drive):
each game saved a game, the machine was rebooted, and the save was loaded back, unless the table
says otherwise.

| Game | How it saves | Where | Save | Load after reboot |
|---|---|---|---|---|
| Warcraft: Orcs & Humans | Cmd-S: CustomPutFile, FSpCreate, data fork (`SavG`/`War1`) | game folder | yes | yes |
| Warcraft II 1.22 and 1.23 | Game menu (F10) > Save: CustomPutFile, FSpCreate + FSpCreateResFile (`W2sg`/`W2gm`); Load filters with the game's own file filter | game folder | yes | yes |
| Civilization 1.1 | File > Save Game: SFPutFile, PBCreate, PBOpen/PBWrite, PBSetFInfo (`CvSv`/`CvMM`) | game folder | yes | yes (start menu > Load a Saved Game) |
| Colonization | File > Save Game: Standard File, FSpCreate (`SAVG`/`PJS!`); autosaves `auto01.sav`... | game folder | yes | yes (start menu > LOAD Game) |
| SimCity 2000 SE | File > Save City As: StandardPutFile, PBCreate (`CITY`/`SCDH`); Save City over a scenario is refused by the game itself, as on a Mac | game folder | yes | yes (Load Saved City) |
| Railroad Tycoon | File > Save: SFPutFile, Create + CreateResFile, both forks (`RTgf`/`RTgm`) | game folder | yes | yes (Load Saved RR) |
| Goblins 3 (checked 2026-12-17) | disk icon > Save: its own list, in `Data/Cat.inf` and `Data/Ima.inf` | game folder | yes | yes (after restarting the game) |
| The Settlers II 1.1 | its own save trays: FSpCreate in `Settlers II Save` (an `Index` file plus one file per tray) | `Settlers II Save` | not driven | not driven |

The Settlers II: the save folder and its index file are written correctly, but the in-game save
and load were not exercised (the test rig's mouse clicks did not reach the game's own dialogs
reliably). Still to do: save into a tray in a running game and load it back.

## What was fixed for this

* Warcraft II 1.23 never got past "Please insert the Warcraft II CD", so single-player games
  (and so saving) were impossible. It finds its CD by the driver of each volume
  (GetDCtlEntry on ioVDRefNum must give a driver named `.AppleCD`), the hardware-lock bit of the
  volume (ioVAtrb bit 7) and the modification date of `:Data:War Resources`. Execintosh now has a
  unit table with an `.AppleCD` entry for the CD volume, sets bit 7, and reports file dates.
* Mac file types are now also read from AppleDouble `._NAME` files (as MacBrowse writes them with
  MODE DOUBLE, which InstallGame uses). Without them every installed file was `TEXT`, and
  SimCity 2000 and Railroad Tycoon showed no saved games or scenarios.
* Finder info is kept per path, not per file name, so files in sub-folders get their own type.
* Indexed PBGetCatInfo / PBGetFInfo (listing a folder by number): SimCity 2000's scenario browser
  was empty without it.
* `/` in a Mac file name becomes `_` on the Amiga (as in MacBrowse): Civilization's default name
  "Chf. Caesar/4000 BC" used to be taken as a drawer.
* Standard File: the default name in the Save box starts selected (typing replaces it), and
  AppleDouble `._` files are no longer listed separately.
* Colonization crashed on its first sound when AHI was not there (SndStartFilePlay with sound off).

## Notes

* Saves go into the game's own folder; Standard File here cannot change folders, so a game's
  sample files in a sub-folder (SimCity 2000's `Cities`) cannot be opened from its Open box.
* The Mac type of a saved game is kept in its Amiga file comment (`MacType TYPE CREA`). Copying
  saves with a tool that drops comments (or from a WinUAE host drive to another emulator) loses
  the type, and the game's Open box then leaves the file out.
