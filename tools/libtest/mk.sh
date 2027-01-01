#!/bin/sh
# mk.sh OUTDIR (Git Bash or Linux, with Zig and Python 3) - LibTest, a PowerPC Mac program with its libraries: tests src/ppcfrag.c on a MiniKick machine;
# and Threads/ThrTest, for threads (src/thread.c, ppcmac.c).
# Execintosh OUTDIR APP=LibTest writes OUTDIR/Result.txt; its last line says "all right" or "FAILED"
set -e
mkdir -p "$1"; O=$(cd "$1" && pwd); cd "$(dirname "$0")"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT; P="${PYTHON:-python3}"; M=../mkpef.py
for f in a b c d bad lack lost main thread; do "${ZIG:-zig}" clang --target=powerpc-ibm-aix -mcpu=750 -O1 -ffreestanding -fno-builtin -fpascal-strings -Wno-everything -c -o "$T/$f.o" $f.c; done
A=shared,a_add,a_calls,a_viab,a_apply,a_sum,a_order,a_file,a_ended,a_nothere,a_far
"$P" $M "$O/LibA" "$T/a.o" --name LibA --export shared,a_add,a_calls,a_viab,a_apply,a_sum,a_order,a_file,a_ended --pass a_far=b_far --from LibB=b_times,b_base,b_order,b_far --data b_base,b_order
"$P" $M "$O/Another name" "$T/b.o" --name LibB --export b_times,b_base,b_order,b_far --from LibA=shared --data shared
"$P" $M "$T/c" "$T/c.o" --name LibC --export c_neg
"$P" $M "$O/Plugin" "$T/d.o" --name "Plugin" --type PLUG --export d_next --from LibA=$A --from LibTest=p_count --data shared,a_ended,p_count
"$P" $M "$O/Refuses" "$T/bad.o" --name Refuses --export bad_x --from LibA=$A --data shared
"$P" $M "$O/Lack" "$T/lack.o" --name Lack --export lack_x --from LibA=$A
"$P" $M "$O/Lost" "$T/lost.o" --name Lost --export lost_x --from Nowhere=nowhere_x
"$P" $M "$O/LibTest" "$T/main.o" --name LibTest --type APPL --export p_count --from LibA=$A --from LibC=c_neg --from Extra=gone --from Lost=lost_x --weak Extra --weak Lost --data shared,a_order,a_file,a_ended,gone,lost_x --also LibC="$T/c"
mkdir -p "$O/Threads"
"$P" $M "$O/Threads/ThrTest" "$T/thread.o" --name ThrTest --type APPL --from ThreadsLib=NewThread,DisposeThread,YieldToThread,YieldToAnyThread,GetCurrentThread,GetThreadState,SetThreadState,SetThreadSwitcher,SetThreadTerminator,ThreadCurrentStackSpace,GetDefaultThreadStackSize,GetFreeThreadCount
