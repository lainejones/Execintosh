#!/bin/sh
# In Git Bash: card/build.sh: card/kernel.h (in git: build.sh needs it) and out/cardtest. Zig makes the kernel (PowerPC), amiga-gcc in WSL the rest; the test's native pieces are MiniKick's (its tools/mkppctest.sh makes them)
set -e
cd "$(dirname "$0")/.."; mkdir -p obj out; MK=${MINIKICK:-../MiniKick}
echo 'SECTIONS { . = 0xFFF00000; .text : { *(.text.kernel) } /DISCARD/ : { *(.comment) *(.note*) *(.gnu*) *(.eh_frame*) } }' > obj/kernel.ld
"${ZIG:-/c/Tools/zig/zig.exe}" cc -target powerpc-freestanding-none -mcpu=604e -nostdlib -static -Wl,-T,obj/kernel.ld -Wl,-e,kernel -Wl,--build-id=none -o obj/kernel.elf card/kernel.S
"${PYTHON:-/c/Users/$USERNAME/AppData/Local/Programs/Python/Python313/python.exe}" - <<'P'
import struct
d = open("obj/kernel.elf", "rb").read(); o = struct.unpack_from(">I", d, 32)[0]; n = struct.unpack_from(">H", d, 48)[0]
t = [h for h in (struct.unpack_from(">10I", d, o + 40 * k) for k in range(n)) if h[3] == 0xFFF00000 and h[1] == 1]
assert len(t) == 1; t = d[t[0][4]:t[0][4] + t[0][5]]; assert len(t) <= 0x4000 and len(t) % 4 == 0
open("card/kernel.h", "w").write("static const ULONG kernel[] = {" + ",".join("0x%08X" % x for x in struct.unpack(">%dI" % (len(t) // 4), t)) + "};\n"); print("kernel:", len(t), "bytes")
P
MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 -- sh -c "PATH=/opt/amiga/bin:/usr/bin:/bin m68k-amigaos-gcc -O2 -m68020 -noixemul -Wall -Wno-pointer-sign -Wno-format -fomit-frame-pointer -fno-auto-inc-dec -Icard -I$MK/out -I$MK/src/68k -o out/cardtest card/cardtest.c card/card.c -lm" </dev/null
ls -l out/cardtest
