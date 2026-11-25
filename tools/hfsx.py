"""hfsx.py IMAGE NAME OUTBASE [PARENTNAME] - extract both forks of a file from a bare HFS image.
Writes OUTBASE.data and OUTBASE.rsrc. PARENTNAME picks the file whose parent folder has that
name (HFS allows the same file name in many folders). Only the catalog record's three
extents are read; a warning is printed if a fork is longer than that."""
import struct, sys
img, want, outbase = sys.argv[1], sys.argv[2], sys.argv[3]
wantpar = sys.argv[4] if len(sys.argv) > 4 else None
f = open(img, 'rb')
f.seek(1024); mdb = f.read(512)
assert mdb[:2] == b'BD', 'not HFS'
alblksiz = struct.unpack('>I', mdb[20:24])[0]
alblst = struct.unpack('>H', mdb[28:30])[0]
ctsize = struct.unpack('>I', mdb[146:150])[0]
ext = [struct.unpack('>HH', mdb[150+4*i:154+4*i]) for i in range(3)]
cat = b''
for st, cnt in ext:
    if cnt:
        f.seek(alblst * 512 + st * alblksiz); cat += f.read(cnt * alblksiz)
cat = cat[:ctsize]
nodesize = struct.unpack('>H', cat[14+18:14+20])[0]
recs = []
dirname = {}
for n in range(len(cat) // nodesize):
    node = cat[n*nodesize:(n+1)*nodesize]
    if node[8] != 0xff: continue
    nrec = struct.unpack('>H', node[10:12])[0]
    for r in range(nrec):
        off = struct.unpack('>H', node[nodesize-2-2*r:nodesize-2*r])[0]
        klen = node[off]
        if klen == 0: continue
        par = struct.unpack('>I', node[off+2:off+6])[0]
        nl = node[off+6]; name = node[off+7:off+7+nl].decode('mac_roman')
        d = off + 1 + klen; d += d & 1
        if node[d] == 1:
            dirname[struct.unpack('>I', node[d+6:d+10])[0]] = name
        elif node[d] == 2 and name == want:
            recs.append((par, node[d:d+102]))
for par, rec in recs:
    if wantpar and dirname.get(par) != wantpar: continue
    print('type/creator', rec[4:8], rec[8:12], 'in folder', dirname.get(par))
    for fork, lo, eo in (('data', 26, 74), ('rsrc', 36, 86)):
        length = struct.unpack('>I', rec[lo:lo+4])[0]
        buf = b''
        for i in range(3):
            st, cnt = struct.unpack('>HH', rec[eo+4*i:eo+4*i+4])
            if cnt:
                f.seek(alblst * 512 + st * alblksiz); buf += f.read(cnt * alblksiz)
        if len(buf) < length:
            print('warning: %s fork has extents beyond the catalog record; truncated' % fork, file=sys.stderr)
        open(outbase + '.' + fork, 'wb').write(buf[:length])
        print('wrote', outbase + '.' + fork, min(len(buf), length), 'of', length)
    sys.exit(0)
sys.exit('not found: ' + want)
