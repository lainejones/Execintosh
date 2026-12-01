"""hfstree.py IMAGE OUTDIR [FOLDER] - extract a bare HFS volume (or one folder of it) to a host folder.
Data fork -> NAME, resource fork -> NAME.rsrc (what Execintosh's Resource Manager reads), type/creator
-> OUTDIR/_types.txt (one 'path<TAB>TYPE<TAB>CREA' per line). Names keep their Mac bytes read as
Latin-1, which is what Execintosh sees through a WinUAE host directory. Uses the extents overflow
file, so fragmented forks come out whole."""
import os, struct, sys

img, outdir = sys.argv[1], sys.argv[2]
only = sys.argv[3] if len(sys.argv) > 3 else None
f = open(img, 'rb')
f.seek(1024); mdb = f.read(512)
assert mdb[:2] == b'BD', 'not HFS'
alblksiz = struct.unpack('>I', mdb[20:24])[0]
alblst = struct.unpack('>H', mdb[28:30])[0]

def rdext(ext, size):
    out = b''
    for st, cnt in ext:
        if not cnt: continue
        f.seek(alblst * 512 + st * alblksiz); out += f.read(cnt * alblksiz)
    return out[:size]

def exts(b):
    return [struct.unpack('>HH', b[4*i:4*i+4]) for i in range(3)]

def leaves(data):
    nodesize = struct.unpack('>H', data[14+18:14+20])[0]
    for n in range(len(data) // nodesize):
        node = data[n*nodesize:(n+1)*nodesize]
        if node[8] != 0xff: continue
        nrec = struct.unpack('>H', node[10:12])[0]
        offs = [struct.unpack('>H', node[nodesize-2-2*i:nodesize-2*i])[0] for i in range(nrec)]
        for o in offs:
            yield node, o

# extents overflow: (fork, fileID, startblock) -> 3 extents
xtsize = struct.unpack('>I', mdb[130:134])[0]
xt = rdext(exts(mdb[134:146]), xtsize)
over = {}
for node, o in leaves(xt):
    if node[o] != 7: continue
    fork, fid, sb = node[o+1], struct.unpack('>I', node[o+2:o+6])[0], struct.unpack('>H', node[o+6:o+8])[0]
    over[(fork, fid, sb)] = exts(node[o+8:o+20])

def fork(fid, ftype, ext, size):
    ext = list(ext)
    have = sum(c for _, c in ext)
    while have * alblksiz < size:
        more = over.get((ftype, fid, have))
        if not more: print('  warning: short fork', fid, ftype); break
        ext += more; have += sum(c for _, c in more)
    return rdext(ext, size)

ctsize = struct.unpack('>I', mdb[146:150])[0]
cat = rdext(exts(mdb[150:162]), ctsize)
dirs, files = {}, []
for node, o in leaves(cat):
    klen = node[o]
    if klen == 0: continue
    parent = struct.unpack('>I', node[o+2:o+6])[0]
    name = node[o+7:o+7+node[o+6]].decode('latin-1')
    r = o + 1 + klen; r += r & 1
    t = node[r]
    if t == 1: dirs[struct.unpack('>I', node[r+6:r+10])[0]] = (parent, name)
    elif t == 2:
        fid = struct.unpack('>I', node[r+20:r+24])[0]
        dlen = struct.unpack('>I', node[r+26:r+30])[0]
        rlen = struct.unpack('>I', node[r+36:r+40])[0]
        files.append((parent, name, node[r+4:r+8].decode('latin-1'), node[r+8:r+12].decode('latin-1'), fid,
                      exts(node[r+74:r+86]), dlen, exts(node[r+86:r+98]), rlen))

def path(did):
    p = []
    while did in dirs and did != 1:
        par, nm = dirs[did]; p.append(nm); did = par
    return p[::-1][1:]          # drop the volume name

types = []
for parent, name, typ, cre, fid, dext, dlen, rext, rlen in files:
    p = path(parent)
    if only:
        k = [i for i, n in enumerate(p) if n.startswith(only)]      # FOLDER may be a name prefix
        if not k: continue
        p = p[k[0]+1:]
    if any(ord(c) < 32 for c in name):              # "Icon\r" (a folder's custom icon): no such name on the host
        print('skipped', repr('/'.join(p + [name]))); continue
    d = os.path.join(outdir, *p); os.makedirs(d, exist_ok=True)
    fn = os.path.join(d, name)
    open(fn, 'wb').write(fork(fid, 0, dext, dlen))
    if rlen: open(fn + '.rsrc', 'wb').write(fork(fid, 0xff, rext, rlen))
    types.append('%s\t%s\t%s' % ('/'.join(p + [name]), typ, cre))
open(os.path.join(outdir, '_types.txt'), 'w', encoding='latin-1').write('\n'.join(types) + '\n')
print(len(types), 'files')
