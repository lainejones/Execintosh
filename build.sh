#!/bin/bash
# build.sh - build Execintosh (run in WSL): out/Execintosh
set -e
export PATH=/opt/amiga/bin:$PATH
cd "$(dirname "$0")"
mkdir -p out obj
vasmm68k_mot -quiet -Fhunk -m68020 -o obj/entry.o src/entry.s
vasmm68k_mot -quiet -Fhunk -m68020 -o obj/c2p.o src/c2p.s
vasmm68k_mot -quiet -Fhunk -m68020 -o obj/fmloop.o src/fmloop.s
# -fno-auto-inc-dec: gcc 6.5.0b otherwise miscompiles runs of volatile reads (post-increment then a
# displacement that ignores it: PixOf read PixMap bounds 4 bytes too far, 2026-11-19)
m68k-amigaos-gcc -O2 -m68020 -noixemul -Wall -Wno-pointer-sign -Wno-format -fomit-frame-pointer -fno-auto-inc-dec \
  -o out/Execintosh src/main.c src/trap.c src/mem.c src/res.c src/misc.c src/qd.c src/window.c src/palette.c src/fileman.c src/timeman.c src/sound.c src/speech.c src/music.c src/print.c src/fmsyn.c src/ctb.c src/ae.c src/thread.c src/sane.c src/icon.c src/pict.c src/display.c src/depth.c src/input.c src/text.c src/rgn.c src/te.c src/trapnames.c src/trapsigs.c src/launcher.c src/appicon.c src/amenu.c src/g4.c src/ppcmac.c src/ppcfrag.c src/ppcglue.c src/ppcdsp.c src/ppcmore.c src/ppccalls.c card/card.c obj/entry.o obj/c2p.o obj/fmloop.o -lm
ls -l out/Execintosh
