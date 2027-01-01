#!/bin/sh
# mk68.sh OUTDIR (Linux, with m68k-amigaos-gcc and Python 3) - Thr68, threads of an ordinary 68k program. Run: Execintosh OUTDIR APP=Thr68 HEAP=4096
set -e
mkdir -p "$1"; O=$(cd "$1" && pwd); cd "$(dirname "$0")"; T=$(mktemp); trap 'rm "$T"' EXIT; PATH=/opt/amiga/bin:$PATH
m68k-amigaos-gcc -O1 -m68020 -m68881 -mpcrel -fomit-frame-pointer -fno-builtin -nostdlib -s -o "$T" thread68.c
python3 mk68.py "$T" "$O/Thr68"
