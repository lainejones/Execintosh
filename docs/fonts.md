# Mac fonts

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
