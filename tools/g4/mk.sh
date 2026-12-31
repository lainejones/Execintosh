#!/bin/sh
# mk.sh (Git Bash or Linux, with Zig and Python 3) - src/g4code.h from work.c. Only needed when work.c changes.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -r "$T"' EXIT
for a in 0x10000 0x7654000; do          # at two addresses: only code that runs anywhere comes out the same
    echo "SECTIONS { . = $a; .text : { *(.text .text.*) } /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu*) } }" > "$T/l.ld"
    "${ZIG:-zig}" cc -target powerpc-freestanding-none -mcpu=7450 -mno-altivec -O2 -ffreestanding -fno-builtin -fno-sanitize=all -fno-stack-protector \
        -fno-pic -fno-jump-tables -Wall -nostdlib -static "-Wl,-T,$T/l.ld" -Wl,-e,work -Wl,--build-id=none -o "$T/$a.elf" work.c
done
"${PYTHON:-python3}" - "$T/0x10000.elf" "$T/0x7654000.elf" ../../src/g4code.h <<'P'
import struct, sys
def text(f):
    d = open(f, "rb").read(); o, n, i = struct.unpack_from(">I", d, 32)[0], *struct.unpack_from(">HH", d, 48)
    h = [struct.unpack_from(">10I", d, o + 40 * k) for k in range(n)]
    kept = [x for x in h if x[2] & 2 and x[1] == 1 and x[5]]
    if len(kept) != 1 or struct.unpack_from(">I", d, 24)[0] != kept[0][3]: raise SystemExit("more than code, or work is not first")
    return d[kept[0][4]:kept[0][4] + kept[0][5]]
a, b = map(text, sys.argv[1:3])
if a != b: raise SystemExit("the code depends on its address")
a += bytes(-len(a) % 4); w = ["0x%08X" % x for x in struct.unpack(">%dI" % (len(a) // 4), a)]
open(sys.argv[3], "w", newline="\n").write("/* made by tools/g4/mk.sh from tools/g4/work.c: PowerPC code */\nstatic const ULONG G4Code[] = {\n"
    + "".join("    " + ", ".join(w[i:i + 8]) + ",\n" for i in range(0, len(w), 8)) + "};\n")
print(len(a), "bytes")
P
