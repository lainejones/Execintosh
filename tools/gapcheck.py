"""gapcheck.py TRAPLOG IMPL_LIST [PHASE...] - which of a game's Toolbox calls Execintosh does not handle.
TRAPLOG: a census B2_TRAPLOG file (cumulative, lines 'app|sys opcode d0 stackword count').
IMPL_LIST: the traps Execintosh sets (SetTB/SetOS opcodes, space separated, e.g. from
  Select-String 'Set(TB|OS)\\(0x(A...)' over src/*.c).
Only calls made by the game's own code ('app') count. A dispatcher trap (OSDispatch, Pack...,
ResourceDispatch, ...) is listed per selector, marked '?', because Execintosh may implement only some
of its selectors. Prints markdown: missing traps by calls, then dispatcher selectors."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import traps

names, disp, sub, lowmem = traps.load_defs()


def label(op, d0, st):                  # as in census.py
    k = traps.key(op)
    if k in disp:
        dn, loc = disp[k]
        if loc.startswith('D0'):
            s = d0 & (0xFF if loc == 'D0B' else 0xFFFF)
        elif loc.startswith('STACK'):
            s = st
        else:
            s = d0
        n = sub.get((dn, s))
        if n is None and loc.startswith('D0'):
            n = sub.get((dn, d0 & 0xFF))
        return n or '%s sel $%X' % (dn, s)
    return names.get(k, '?')
impl = set(open(sys.argv[2]).read().split())
calls = collections.Counter()
for line in open(sys.argv[1]):
    if line.startswith('#'):
        continue
    f = line.split()
    if f[0] != 'app':
        continue
    op, d0, st, n = int(f[1], 16), int(f[2], 16), int(f[3], 16), int(f[4])
    calls[(op, d0, st)] += n
by = collections.Counter(); sel = collections.Counter()
for (op, d0, st), n in calls.items():
    # a Toolbox trap with the auto-pop bit is the same trap; an OS trap's bits 8-10 are flags
    # (sys/clear/async/immediate), Execintosh dispatches OS traps on the low byte
    hx = '%04X' % ((op & ~0x0400) if op & 0x0800 else (0xA000 | (op & 0xFF)))
    if traps.key(op) in disp:
        sel[(hx, label(op, d0, st))] += n
    else:
        by[hx] += n
tot = sum(calls.values())
print('%d calls by the game itself, %d distinct traps, %d dispatcher selectors\n' % (tot, len(by), len(sel)))
print('## traps Execintosh does not set\n\n| trap | name | calls |\n|---|---|---:|')
miss = 0
for hx, n in by.most_common():
    if hx in impl:
        continue
    miss += 1
    print('| %s | %s | %d |' % (hx, names.get(traps.key(int(hx, 16)), '?'), n))
print('\n%d of %d traps missing\n' % (miss, len(by)))
print('## dispatcher selectors (trap set: %s)\n\n| trap | selector | calls |\n|---|---|---:|')
for (hx, nm), n in sel.most_common():
    print('| %s%s | %s | %d |' % (hx, '' if hx in impl else ' (trap not set)', nm, n))
