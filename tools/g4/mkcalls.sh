#!/bin/sh
# mkcalls.sh (Git Bash or Linux, with Zig and Python 3) - src/ppcfast.h from calls.c. Only needed when calls.c changes.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -r "$T"' EXIT
"${ZIG:-zig}" cc -target powerpc-freestanding-none -mcpu=750 -O2 -g0 -ffreestanding -fno-builtin -fno-sanitize=all -fno-stack-protector -fno-pic \
    -fno-jump-tables -fno-asynchronous-unwind-tables -Wall -Wno-everything -c -o "$T/c.o" calls.c
"${PYTHON:-python3}" - "$T/c.o" ../../src/ppcfast.h <<'P'
import struct, sys
d = open(sys.argv[1], "rb").read(); o, (n, i) = struct.unpack_from(">I", d, 32)[0], struct.unpack_from(">HH", d, 48)
h = [struct.unpack_from(">10I", d, o + 40 * k) for k in range(n)]
name = lambda x: d[h[i][4] + x[0]:d.index(b"\0", h[i][4] + x[0])].decode()
code, table = [], []
for x in h:
    if name(x).startswith((".rela.fast", ".rel.fast")): raise SystemExit(name(x) + ": the code needs an address")
    if not name(x).startswith(".fast."): continue
    w = struct.unpack(">%dI" % (x[5] // 4), d[x[4]:x[4] + x[5]])
    if any(v >> 26 == 18 and v & 1 for v in w): raise SystemExit(name(x) + " calls something")
    table.append('    { "%s", %d },' % (name(x)[6:], len(code))); code += w
open(sys.argv[2], "w", newline="\n").write("/* made by tools/g4/mkcalls.sh from tools/g4/calls.c: PowerPC code */\nstatic const ULONG FastCode[] = {\n"
    + "".join("    " + ", ".join("0x%08X" % v for v in code[k:k + 8]) + ",\n" for k in range(0, len(code), 8))
    + "};\nstatic const struct { const char *name; UWORD at; } FastCalls[] = {\n" + "\n".join(table) + "\n};\n")
print(len(table), "calls,", 4 * len(code), "bytes")
P
