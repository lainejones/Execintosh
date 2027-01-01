"""genppc.py [IMPORTS.txt ...] - write src/ppccalls.c: how a PowerPC program's call of a Mac OS function becomes a 68k trap,
from Multiversal's definitions. With files of names (one a line): says which of them have no entry.
A name's entry: trap, selector and where that goes, the arguments, one letter each, and the result.
  arguments on the 68k's stack: b w l (a byte lies in the upper half of its word)
  in registers: 0-7 = d0-d7, A-D = a0-a3; p, q = pointer to where a0, d0 goes afterwards, a long; r = the same, d0, a word;
  s = the same, d0, a byte; t = 1: the trap's bit $400 (asynchronous)
  result: v nothing; b w u l from the stack (u: a word without sign); B W U L from d0; P from a0; S a structure of 4 bytes, on the stack"""
import sys, os, glob, yaml
HERE = os.path.dirname(os.path.abspath(__file__))
B = set('Boolean bool char Byte SignedByte UInt8 SInt8 int8_t uint8_t unsigned_char'.split())
U = set('uint16_t UInt16'.split())
W = set('INTEGER short int16_t OSErr CharParameter StyleParameter SInt16 ScriptCode LangCode QDErr'.split()) | U
L = set('LONGINT ULONGINT long int32_t uint32_t Fixed Fract OSType ResType Point Size UInt32 SInt32 LONG ULONG OSStatus ProcPtr Ptr Handle StringPtr StringHandle FourCharCode float'.split())
types, structs, enums, funcs, disp, low = {}, {}, {}, [], {}, []
for fn in sorted(glob.glob(os.path.join(HERE, '..', 'ext', 'multiversal', 'defs', '*.yaml'))):
    for it in yaml.safe_load(open(fn, encoding='utf-8')) or []:
        if not isinstance(it, dict): continue
        g = lambda k: it[k] if isinstance(it.get(k), dict) else None
        if g('typedef'): types[it['typedef']['name']] = it['typedef'].get('type', '')
        if g('struct'): structs[it['struct']['name']] = it['struct'].get('size')
        if g('enum') and it['enum'].get('name'): enums[it['enum']['name']] = it['enum']
        if g('dispatcher'): disp[it['dispatcher']['name']] = it['dispatcher']
        if g('function'): funcs.append(it['function'])
        if g('lowmem'): low.append(it['lowmem'])
        if g('funptr'): types[it['funptr']['name']] = 'ProcPtr'

def kind(t, depth=0):
    t = str(t or 'void').replace('const ', '').strip()
    if t == 'void': return 'v'
    if '*' in t or '[' in t: return 'l'
    if t in B: return 'b'
    if t in U: return 'u'
    if t in W: return 'w'
    if t in L or t.endswith(('Ptr', 'Handle', 'Hndl', 'UPP', 'ProcPtr', 'Ref', 'Hand')): return 'l'
    if t in enums:
        b = enums[t].get('type') or enums[t].get('size')
        return kind(b, depth + 1) if isinstance(b, str) else 'b' if b == 1 else 'l' if b == 4 else 'w'
    if t in structs and structs[t]: return 'l'
    if t in types and depth < 9: return kind(types[t], depth + 1)
    return None

num = lambda v: int(v, 0) if isinstance(v, str) else v
REG = {'D%d' % i: str(i) for i in range(8)}; REG.update({'A0': 'A', 'A1': 'B', 'A2': 'C', 'A3': 'D'})
out, no = {}, {}
for f in funcs:
    name, trap, d, sel = f['name'], f.get('trap'), f.get('dispatcher'), f.get('selector')
    args = [a for a in f.get('args') or [] if isinstance(a, dict)]
    if trap is None and d is None: no[name] = 'no trap'; continue
    where = 0
    if d:
        if d not in disp or sel is None: no[name] = 'dispatcher?'; continue
        loc = disp[d].get('selector-location', ''); trap = disp[d]['trap']
        where = 4 if loc == 'TrapBits' else 1 if loc.startswith('D0') else 2 if loc == 'StackW' else 3 if loc == 'StackL' else None
        if where is None: no[name] = 'selector in %s' % loc; continue
        sel = num(sel)
        if where == 4: trap |= sel; where = sel = 0
    trap = num(trap); s = ''; bad = 0; bits = []
    for a in args:
        k, r = kind(a.get('type')), a.get('register')
        if r is None: s += (k or '?').replace('u', 'w')
        elif r.startswith('TrapBit'): bits.append(r[8:-1])
        elif r in REG: s += REG[r]
        elif r.startswith(('Out<', 'InOut<')) and r[-3:-1] in ('A0', 'D0'):
            p = str(a['type']).replace('const ', '').strip()
            w = kind(p[:-1]) if p.endswith('*') else 'l'
            if r.startswith('InOut<') or w is None: bad = 'register %s' % r; continue
            s += 'p' if 'A0' in r else {'l': 'q', 'w': 'r', 'u': 'r', 'b': 's'}[w]
        else: bad = 'register %s' % r
    rk, rr = kind(f.get('return', 'void')), f.get('returnreg')
    if rk is None or '?' in s: bad = 'type'
    if rr == 'A0': rk = 'P'
    elif rr == 'D0': rk = rk.upper() if rk else rk
    elif rr: bad = 'result in %s' % rr
    elif rk != 'v' and not trap & 0x800: rk = rk.upper()
    if str(f.get('return')) in ('NumVersion', 'Point'): rk = 'S'             # a structure comes back where a hidden first argument says
    if bad: no[name] = bad; continue
    if not trap & 0x900 and (rk == 'P' or 'p' in s): trap |= 0x100; print('answer in a0:', name)     # or the dispatcher puts a0 back
    names = {name: 0}
    if f.get('old_name'): names[f['old_name']] = 0
    if '0x400' in bits: names = {name + 'Sync': 0, name + 'Async': 0x400, name: 't'}
    elif bits:
        for v in [name] + list(f.get('variants') or []):
            v = v if isinstance(v, str) else v.get('name', '')
            names[v] = 0x200 * (v.endswith(('Clear', 'BlockMoveData', 'Stripped')) or 'Strip' in v or 'Marks' in v and 'Case' not in v) | 0x400 * ('Sys' in v[len(name) - 1:])
    for v, b in names.items():
        out.setdefault(v, (trap | (b if b != 't' else 0), sel or 0, where, s + ('t' if b == 't' else ''), rk or 'v'))
out['SetPalette'] = out['NSetPalette']
lm = {}
for l in low:
    k = kind(l.get('type'))
    if k in ('b', 'w', 'u', 'l'): lm[l['name']] = (l['address'], k)
for n, (a, k) in lm.items():
    out.setdefault('LMGet' + n, (0, a, 5, '', k)); out.setdefault('LMSet' + n, (0, a, 6, '', k))
txt = ['/* generated by tools/genppc.py from ext/multiversal - do not edit */', '#include "ppc.h"', 'const struct PpcCall PpcCalls[] = {']
for n in sorted(out):
    t, s, w, a, r = out[n]
    txt.append('    { "%s", 0x%04X, 0x%lX, %d, \'%s\', "%s" },' % (n, t, s & 0xFFFFFFFF, w, r, a))
txt += ['};', 'const int PpcNumCalls = %d;' % len(out), '']
open(os.path.join(HERE, '..', 'src', 'ppccalls.c'), 'w', newline='\n').write('\n'.join(txt))
print(len(out), 'calls;', len(no), 'without')
for f in sys.argv[1:]:
    for n in open(f).read().split():
        if n not in out: print('%s\t%s' % (n, no.get(n, 'unknown')))
