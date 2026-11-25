"""traps.py RSRCFORK [--csv OUT] [--lowmem]
Static census of the Mac Toolbox/OS traps used by the 68k code (CODE, MDEF, CDEF, ...) in a
resource fork. Linear sweep with capstone; A-line words are recorded as traps and stepped over.
Dispatched traps (_Pack*, HFSDispatch, QDExtensions, SoundDispatch, ...) are resolved to the
function name when the selector is an immediate just before the trap.

Each hit is 'sure' when it sits inside a run of real instructions (>= 3 valid instructions
before it and a valid one after), otherwise 'maybe' (likely data that happens to look like a trap).
"""
import sys, os, glob, re, collections, struct
import yaml, capstone

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import rsrc

DEFS = os.path.join(HERE, '..', 'ext', 'multiversal', 'defs')
CODE_TYPES = ('CODE', 'MDEF', 'CDEF', 'WDEF', 'LDEF', 'MBDF', 'XCMD', 'snth')


def key(word):
    """Normalise a trap word: toolbox -> A800|num, OS -> A000|num (flag bits dropped)."""
    if word & 0x0800:
        return 0xA800 | (word & 0x03FF)
    return 0xA000 | (word & 0x00FF)


def load_defs():
    names = {}          # key -> name
    disp = {}           # key -> (name, selector-location)
    sub = {}            # (dispatcher name, selector) -> function name
    for fn in glob.glob(os.path.join(DEFS, '*.yaml')):
        try:
            items = yaml.safe_load(open(fn, encoding='utf-8')) or []
        except Exception as e:
            print('warning: %s: %s' % (fn, e), file=sys.stderr)
            continue
        for it in items:
            if not isinstance(it, dict):
                continue
            for kind in ('function', 'dispatcher', 'lowmem'):
                d = it.get(kind)
                if not isinstance(d, dict):
                    continue
                if kind == 'dispatcher' and 'trap' in d:
                    disp[key(d['trap'])] = (d['name'], d.get('selector-location', ''))
                    names.setdefault(key(d['trap']), d['name'])
                elif kind == 'function':
                    if 'trap' in d and 'dispatcher' not in d:
                        k = key(d['trap'])
                        # several names may share a trap word (e.g. via flags); keep the first
                        names.setdefault(k, d['name'])
                    if 'dispatcher' in d and 'selector' in d:
                        sub[(d['dispatcher'], d['selector'])] = d['name']
    lowmem = {}
    for fn in glob.glob(os.path.join(DEFS, '*.yaml')):
        try:
            items = yaml.safe_load(open(fn, encoding='utf-8')) or []
        except Exception:
            continue
        for it in items:
            if isinstance(it, dict) and isinstance(it.get('lowmem'), dict):
                lm = it['lowmem']
                if 'address' in lm:
                    a = lm['address']
                    if isinstance(a, str):
                        a = int(a, 0)
                    lowmem[a] = lm['name']
    return names, disp, sub, lowmem


IMM_D0 = re.compile(r'^#\$?(-?[0-9a-fx]+),\s*d0$')
IMM_PUSH = re.compile(r'^#\$?(-?[0-9a-fx]+),\s*-\(a7\)$')
ABS = re.compile(r'\$([0-9a-f]+)\.(w|l)')


def parse_imm(s):
    neg = s.startswith('-')
    s = s.lstrip('-')
    v = int(s, 16)
    return -v if neg else v


def scan(code, md, label, hits, lowhits):
    pos, n = 0, len(code)
    run = 0                  # consecutive valid instructions
    recent = collections.deque(maxlen=6)
    pending = None           # a trap hit waiting to see if the next item is a valid instruction
    while pos + 2 <= n:
        ins = next(md.disasm(code[pos:pos + 10], pos, count=1), None)
        if ins is not None and ins.size > 0:
            if pending:
                pending['after'] = True
                pending = None
            run += 1
            recent.append(ins)
            for m in ABS.finditer(ins.op_str):
                a = int(m.group(1), 16)
                if m.group(2) == 'w' and a >= 0x8000:
                    continue
                if 0x100 <= a < 0x3000:
                    lowhits[a].append((label, pos, ins.mnemonic + ' ' + ins.op_str))
            pos += ins.size
            continue
        w = struct.unpack('>H', code[pos:pos + 2])[0]
        if w >> 12 == 0xA:
            h = {'word': w, 'where': (label, pos), 'before': run, 'after': False,
                 'recent': list(recent)}
            hits.append(h)
            pending = h
            run += 1
            recent.append(None)
        else:
            run = 0
            recent.clear()
            pending = None
        pos += 2


def selector(h, loc):
    """Look back for the immediate that sets the selector."""
    rec = [i for i in h['recent'] if i is not None]
    for ins in reversed(rec[-4:]):
        op = ins.op_str
        if loc.startswith('D0') or loc == '':
            m = IMM_D0.match(op)
            if m and ins.mnemonic in ('moveq', 'move.w', 'move.l', 'move.b'):
                v = parse_imm(m.group(1))
                return v & (0xFF if loc == 'D0B' else 0xFFFF if loc == 'D0W' else 0xFFFFFFFF)
        if loc.startswith('STACK') or loc == '':
            m = IMM_PUSH.match(op)
            if m and ins.mnemonic in ('move.w', 'move.l'):
                return parse_imm(m.group(1)) & 0xFFFF
        if ins.mnemonic.startswith('pea') and loc.startswith('STACK'):
            m = re.match(r'^\$?([0-9a-f]+)\.w$', op)
            if m:
                return int(m.group(1), 16)
    return None


def main():
    args = sys.argv[1:]
    csv = None
    if '--csv' in args:
        i = args.index('--csv'); csv = args[i + 1]; del args[i:i + 2]
    res = rsrc.parse(open(args[0], 'rb').read())
    names, disp, sub, lowmem = load_defs()
    md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_040)
    hits, lowhits = [], collections.defaultdict(list)
    total = 0
    for t in CODE_TYPES:
        for rid, (nm, data, attrs) in sorted(res.get(t, {}).items()):
            if t == 'CODE' and rid == 0:
                continue
            start = 4 if t == 'CODE' else 0
            scan(data[start:], md, '%s %d' % (t, rid), hits, lowhits)
            total += len(data)
    stats = collections.OrderedDict()
    for h in hits:
        k = key(h['word'])
        nm = names.get(k, '?')
        if k in disp:
            dn, loc = disp[k]
            s = selector(h, loc)
            if s is not None:
                fname = sub.get((dn, s))
                if fname is None:
                    fname = '%s sel $%X?' % (dn, s)
                nm = fname
            else:
                nm = dn + ' (selector not found)'
        sure = h['before'] >= 3 and h['after']
        e = stats.setdefault((k, nm), {'sure': 0, 'maybe': 0, 'segs': set(), 'words': set()})
        e['sure' if sure else 'maybe'] += 1
        e['segs'].add(h['where'][0])
        e['words'].add(h['word'])
    rows = sorted(stats.items(), key=lambda kv: (-kv[1]['sure'], -kv[1]['maybe'], kv[0][0]))
    print('scanned %d bytes of 68k code; %d trap words' % (total, len(hits)))
    print('%-6s %-40s %5s %5s  %s' % ('trap', 'name', 'sure', 'maybe', 'segments'))
    for (k, nm), e in rows:
        print('%04X   %-40s %5d %5d  %s' % (k, nm[:40], e['sure'], e['maybe'],
                                           ','.join(sorted(e['segs']))[:60]))
    print()
    print('low-memory globals accessed directly (absolute address < $3000):')
    for a in sorted(lowhits):
        print('  $%04X %-20s %4d  e.g. %s %s' % (a, lowmem.get(a, '?'), len(lowhits[a]),
                                             lowhits[a][0][0], lowhits[a][0][2]))
    if csv:
        with open(csv, 'w') as f:
            f.write('trap,name,sure,maybe,segments\n')
            for (k, nm), e in rows:
                f.write('%04X,"%s",%d,%d,"%s"\n' % (k, nm, e['sure'], e['maybe'],
                                                   ' '.join(sorted(e['segs']))))


if __name__ == '__main__':
    main()
