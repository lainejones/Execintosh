"""seqnames.py SEQFILE [FROM [COUNT]] - print the ordered trap log of the census Basilisk
(B2_TRAPSEQ, see b2patch3.py) with trap names and the CODE segment/offset of each call.
Segments are found by matching the code bytes around the call against ref/code/CODExx.bin, so the
offsets line up with Execintosh's own logs. Repeated identical lines are folded ("x N")."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import traps
names, disp, sub, lowmem = traps.load_defs()
HERE = os.path.dirname(os.path.abspath(__file__))
codes = {}
for n in range(20):
    fn = os.path.join(HERE, '..', 'ref', 'code', 'CODE%02d.bin' % n)
    if os.path.exists(fn):
        codes[n] = open(fn, 'rb').read()
segbase = {}          # runtime base address -> segment number (learned from LoadSeg/GetResource order)

def label(op, d0, st):
    k = traps.key(op)
    if k in disp:
        dn, loc = disp[k]
        s = (d0 & 0xFF) if loc == 'D0B' else (st >> 16) if loc.startswith('STACK') else (d0 & 0xFFFF)
        return sub.get((dn, s)) or sub.get((dn, d0)) or '%s sel $%X' % (dn, s)
    return names.get(k, '?')

lines = open(sys.argv[1]).read().split('\n')
start = int(sys.argv[2]) if len(sys.argv) > 2 else 0
count = int(sys.argv[3]) if len(sys.argv) > 3 else 400
prev, rep, shown = None, 0, 0
for i, ln in enumerate(lines[start:], start):
    f = ln.split()
    if len(f) < 6:
        continue
    op, pc, d0, a0, s0, s1 = (int(x, 16) for x in f)
    txt = '%04X %-26s pc=%08X d0=%08X a0=%08X sp:%08X %08X' % (op, label(op, d0, s0), pc, d0, a0, s0, s1)
    key = (op, pc)
    if key == prev:
        rep += 1
        continue
    if rep:
        print('        x %d' % (rep + 1))
    rep = 0
    prev = key
    print('%6d %s' % (i, txt))
    shown += 1
    if shown >= count:
        break
