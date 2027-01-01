"""mkpef.py OUT --name NAME [--export a,b,...] [--from LIB=sym,sym ...] [--weak LIB] [--type TYPE] [--also NAME=FILE] FILE.o
A PowerPC Mac program or library (PEF, with its 'cfrg' and type in OUT.rsrc) from one object of clang --target=powerpc-ibm-aix: the Mac uses AIX's
calling convention. What the object lacks comes from the LIB that --from names, else from InterfaceLib; init, term and main are taken by those names.
--pass NAME=sym passes on an imported symbol as NAME. --also puts another container (made by this) behind this one in the file. Used by tools/libtest."""
import argparse, struct
p = argparse.ArgumentParser(); p.add_argument('out'); p.add_argument('obj'); p.add_argument('--name', required=True)
p.add_argument('--export', default=''); p.add_argument('--from', dest='frm', action='append', default=[]); p.add_argument('--weak', action='append', default=[])
p.add_argument('--type', default='shlb'); p.add_argument('--also', action='append', default=[]); p.add_argument('--pass', dest='passed', action='append', default=[]); p.add_argument('--data', default='')
a = p.parse_args(); d = open(a.obj, 'rb').read()
magic, ns, _, symp, nsym, opt, _ = struct.unpack_from('>HHiIIHH', d, 0); assert magic == 0x1DF
sec = {}
for i in range(ns):
    n, pa, va, size, at, rel, _, nrel, _, _ = struct.unpack_from('>8s6IHHI', d, 20 + opt + 40 * i); sec[n.rstrip(b'\0').decode()] = (i + 1, va, size, at, rel, nrel)
strs = symp + 18 * nsym; syms = {}; i = 0
while i < nsym:
    e = d[symp + 18 * i:symp + 18 * i + 18]; v, sn, ty, sc, na = struct.unpack('>IhHBB', e[8:])
    n = e[:8].rstrip(b'\0') if e[:4] != bytes(4) else d[strs + struct.unpack('>I', e[4:8])[0]:].split(b'\0', 1)[0]
    smtyp = d[symp + 18 * (i + na) + 10] & 7 if na and sc in (2, 107, 111) else None; smcl = d[symp + 18 * (i + na) + 11] if na else 0
    syms[i] = (n.decode(), v, sn, sc, smtyp, smcl); i += 1 + na
tno, tva, tsize, tat, trel, tn = sec['.text']; dno, dva, dsize, dat, drel, dn = sec['.data']; bss = sec.get('.bss', (99, dva + dsize, 0, 0, 0, 0))
text = bytearray(d[tat:tat + tsize]); data = bytearray(d[dat:dat + dsize]); toc = next(v for n, v, sn, sc, t, c in syms.values() if n == 'TOC') - dva
assert bss[1] == dva + dsize or not bss[2]
libof = {s: l for x in a.frm for l, ss in [x.split('=')] for s in ss.split(',')}; imps = []
datas = set(a.data.split(','))
def imp(n):
    if n not in imps: imps.append(n)
    return n
rel = []                                        # (offset in data, 'c' | 'd' | import)
extra = bytearray(); stubs = {}; bsspad = -len(data) % 4; data += bytes(bsspad)
shift = lambda v: v - dva                       # (bss moves behind the extra words; it is only reached through words that are relocated)
def target(s, w):
    n, v, sn, *_ = syms[s]
    if sn == 0: return 'I' + imp(n.lstrip('.')), w
    if sn == tno: return 'c', w - tva
    if sn == dno: return 'd', w - dva
    return 'b', w - bss[1]
words = []
for k in range(dn):
    va, s, rs, rt = struct.unpack_from('>IIBB', d, drel + 10 * k)
    if rt == 0xF: continue
    assert rt == 0, rt
    o = va - dva; words.append((o, *target(s, struct.unpack_from('>I', data, o)[0])))
calls = []
for k in range(tn):
    va, s, rs, rt = struct.unpack_from('>IIBB', d, trel + 10 * k); n, v, sn, *_ = syms[s]
    if rt in (0xA, 0x1A) and sn == 0: calls.append((va - tva, imp(n.lstrip('.'))))
    else: assert rt in (3, 0xF, 0xA, 0x1A), (rt, n)
for o, n in calls:
    if n not in stubs:
        t = len(data) + len(extra); words.append((t, 'I' + n, 0)); extra += bytes(4); stubs[n] = len(text)
        assert 0 <= t - toc < 0x8000; text += struct.pack('>6I', 0x81820000 | t - toc, 0x90410014, 0x800C0000, 0x804C0004, 0x7C0903A6, 0x4E800420)
    struct.pack_into('>I', text, o, 0x48000001 | (stubs[n] - o) & 0x3FFFFFC)
    if struct.unpack_from('>I', text, o + 4)[0] in (0x60000000, 0x4DEF7B82): struct.pack_into('>I', text, o + 4, 0x80410014)
data += extra; bssat = len(data)
passed = dict(x.split('=') for x in a.passed); [imp(s) for s in passed.values()]
libs = []; [libs.append(l) for l in [libof.get(n, 'InterfaceLib') for n in imps] + a.weak if l not in libs]
order = [n for l in libs for n in imps if libof.get(n, 'InterfaceLib') == l]
st = bytearray()
def name(s): o = len(st); st.extend(s.encode() + b'\0'); return o
R = []
for o, t, w in sorted(words):
    if t == 'b': t, w = 'd', w + bssat
    struct.pack_into('>I', data, o, w & 0xFFFFFFFF)
    R += [0xA000 | o >> 16, o & 0xFFFF]                                                              # go there
    R += [0x4000] if t == 'c' else [0x4200] if t == 'd' else [0xA400, order.index(t[1:])]            # add the code's place, the data's, an import's
LI = b''; first = 0
for l in libs:
    n = sum(libof.get(x, 'InterfaceLib') == l for x in order); LI += struct.pack('>5IB3x', name(l), 0, 0, n, first, 0x40 if l in a.weak else 0); first += n
SY = b''.join(struct.pack('>I', (1 if n in datas else 2) << 24 | name(n)) for n in order)
defs = {n: (v, sn, c) for n, v, sn, sc, t, c in syms.values() if t in (1, 2) and sn in (dno, bss[0]) and sc in (2, 111)}
def place(n): v, sn, c = defs[n]; return (v - dva if sn == dno else v - bss[1] + bssat), c
def hashof(s):
    h = 0
    for c in s.encode(): h = ((h << 1) - (h >> 16) ^ c) & 0xFFFFFFFF; h = h - (1 << 32) if h >> 31 else h
    return len(s) << 16 | (h ^ h >> 16) & 0xFFFF
ex = [(n, *(lambda x: (2 if x[1] == 10 else 1, x[0], 1))(place(n))) for n in a.export.split(',') if n] + [(n, 2, order.index(s), -3) for n, s in passed.items()]
power = 2; slot = lambda k: (k ^ k >> power) & (1 << power) - 1
ex.sort(key=lambda e: slot(hashof(e[0]))); KEY = b''.join(struct.pack('>I', hashof(e[0])) for e in ex); EX = b''.join(struct.pack('>IIh', c << 24 | name(n), v & 0xFFFFFFFF, s) for n, c, v, s in ex)
HT = b''.join(struct.pack('>I', len(g) << 18 | (g[0] if g else 0)) for b in range(1 << power) for g in [[i for i, e in enumerate(ex) if slot(hashof(e[0])) == b]])
while len(st) % 4: st.append(0)
relb = struct.pack('>%dH' % len(R), *R); relb += bytes(-len(relb) % 4)
so = 56 + len(LI) + len(SY) + 12 + len(relb); entry = lambda n: (1, place(n)[0]) if n in defs else (-1, 0)
ld = struct.pack('>iIiIiI8I', *entry('main'), *entry('init'), *entry('term'), len(libs), len(order), 1, 56 + len(LI) + len(SY) + 12, so, so + len(st), power, len(ex)) + LI + SY + struct.pack('>HHII', 1, 0, len(R), 0) + relb + st + HT + KEY + EX
def pack(x):                                    # the data as the little program that PEF has for it: blocks and zeros
    o = bytearray(); arg = lambda n: bytes([n >> 28 & 127 | 128, n >> 21 & 127 | 128, n >> 14 & 127 | 128, n >> 7 & 127 | 128, n & 127]); i = 0
    while i < len(x):
        j = i
        while j < len(x) and not x[j]: j += 1
        if j - i > 3: o += bytes([0]) + arg(j - i); i = j; continue
        j = i
        while j < len(x) and x[j:j + 4] != bytes(4): j += 1
        o += bytes([0x20]) + arg(j - i) + x[i:j]; i = j
    return bytes(o)
pd = pack(bytes(data)); pos = 40 + 28 * 3; pos += -pos % 16; out = bytearray(b'Joy!peffpwpc' + struct.pack('>5IHHI', 1, 0, 0, 0, 0, 3, 2, 0)); body = b''
for kind, x, total, unp in (0, bytes(text), len(text), len(text)), (2, pd, bssat + bss[2], len(data)), (4, ld, 0, 0):
    out += struct.pack('>iIIIIIBBBB', -1, 0, total, unp, len(x), pos + len(body), kind, 1 if kind else 4, 4, 0); body += x + bytes(-len(x) % 16)
out += bytes(pos - len(out)) + body
E = [(a.name, 1 if a.type == 'APPL' else 0, 0, len(out))]
for x in a.also: n, f = x.split('='); b = open(f, 'rb').read(); E.append((n, 0, len(out), len(b))); out += b
open(a.out, 'wb').write(out)
c = bytearray(32); struct.pack_into('>H', c, 10, 1); struct.pack_into('>I', c, 28, len(E))
for n, u, o, l in E:
    m = b'pwpc' + struct.pack('>4IHBBIII4x', 0, 0, 0, 0, 0, u, 1, o, l, 0)[:36]; m = m + bytes(40 - len(m)); t = bytes([len(n)]) + n.encode(); t += bytes(-(42 + len(t)) % 4); c += m + struct.pack('>H', 42 + len(t)) + t
rd = struct.pack('>I', len(c)) + bytes(c); mp = bytes(24) + struct.pack('>HHH', 28, 28 + 2 + 8 + 12, 0) + b'cfrg' + struct.pack('>HH', 0, 10) + struct.pack('>hHII', 0, 0xFFFF, 0, 0)
rs = struct.pack('>4I', 256, 256 + len(rd), len(rd), len(mp)) + bytes(240) + rd + mp
fi = a.type.encode() + b'TEST' + bytes(24)
open(a.out + '.rsrc', 'wb').write(struct.pack('>II16xH', 0x51607, 0x20000, 2) + struct.pack('>6I', 9, 50, 32, 2, 82, len(rs)) + fi + rs)
print(a.out, len(out), 'bytes;', len(order), 'imports from', ', '.join(libs), ';', len(ex), 'exports')
