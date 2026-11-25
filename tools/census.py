"""census.py STATIC_CSV PHASEFILE... - merge run-time trap counts (from the B2_TRAPLOG Basilisk II
build) with the static census. Each PHASEFILE is a cumulative snapshot, lines
'app|sys opcode d0 stackword count' (older logs without the app/sys column count as 'app').
Per-phase numbers are the differences between consecutive snapshots. 'app' = the trap was
executed from code inside the application heap (Warcraft's CODE segments and its own MDEF/CDEFs);
'sys' = from the ROM or System (nested calls the engine would not see).
Writes markdown to stdout: the app table first, then system-only traps."""
import sys, os, collections, csv
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import traps

names, disp, sub, lowmem = traps.load_defs()


def label(op, d0, st):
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


def load(fn):
    c = collections.Counter()
    for line in open(fn):
        if line.startswith('#'):
            continue
        f = line.split()
        who = 'app'
        if f[0] in ('app', 'sys'):
            who = f.pop(0)
        op, d0, st, n = int(f[0], 16), int(f[1], 16), int(f[2], 16), int(f[3])
        c[(who, traps.key(op), label(op, d0, st))] += n
    return c


static = {}
for row in csv.DictReader(open(sys.argv[1])):
    static[row['name']] = int(row['sure']) + int(row['maybe'])

phases = [(os.path.basename(f).split('-', 2)[-1].rsplit('.', 1)[0], load(f)) for f in sys.argv[2:]]
deltas, prev = [], collections.Counter()
for nm, c in phases:
    d = collections.Counter(c); d.subtract(prev)
    deltas.append((nm, +d)); prev = c
total = phases[-1][1]
app = collections.Counter({(k, nm): n for (w, k, nm), n in total.items() if w == 'app'})
sysc = collections.Counter({(k, nm): n for (w, k, nm), n in total.items() if w == 'sys'})
ga, gs = sum(app.values()), sum(sysc.values())
print('## Called by Warcraft\'s own code\n')
print('%d distinct calls, %d calls in total (%d more were made by the ROM/System on its behalf).\n'
      % (len(app), ga, gs))
print('| trap | name | calls | % | ' + ' | '.join(n for n, _ in deltas) + ' | static refs |')
print('|---|---|---:|---:|' + '---:|' * len(deltas) + '---:|')
for (k, nm), n in app.most_common():
    print('| %04X | %s | %d | %.3f | %s | %s |' % (
        k, nm, n, 100.0 * n / ga, ' | '.join(str(d.get(('app', k, nm), 0)) for _, d in deltas),
        static.get(nm, '-')))
appnames = {nm for (k, nm) in app}
print('\n## Referenced in the code but not called during this run\n')
print(', '.join(sorted(set(static) - appnames)))
print('\n## Called only by the ROM/System (not needed by our engine directly)\n')
print('| trap | name | calls |')
print('|---|---|---:|')
for (k, nm), n in sysc.most_common():
    if (k, nm) not in app:
        print('| %04X | %s | %d |' % (k, nm, n))
