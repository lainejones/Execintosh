"""zipplug.py ZIP PREFIX OUTDIR: extract the Mac files under PREFIX of a macOS zip (data fork + __MACOSX
AppleDouble) as Execintosh/Copperline wants them: NAME (data, maybe empty), NAME.rsrc (resource fork),
NAME.uaem / NAME.rsrc.uaem (the "MacType TYPE CREA" comment). Names: Mac Roman bytes as Latin-1."""
import sys, os, struct, zipfile
sys.stdout.reconfigure(encoding='utf-8', errors='replace')
zp, prefix, out = sys.argv[1], sys.argv[2], sys.argv[3]
double = len(sys.argv) > 4 and sys.argv[4] == 'DOUBLE'     # write NAME + ._NAME (AppleDouble, for MacBrowse PUT) instead
z = zipfile.ZipFile(zp)
names = z.namelist()
have = set(names)

import unicodedata
def hostname(n):
    n = unicodedata.normalize('NFC', n)
    b = bytes(c if c >= 0x20 and chr(c) not in '?*:<>|"\\/' else 0x5F for c in n.encode('mac_roman', 'replace'))
    # Mac Roman bytes that are C1 controls in Latin-1 (0x80-0x9F) cannot be Windows names: '_' too
    return ''.join('_' if 0x80 <= c <= 0x9F else chr(c) for c in b)

def fourcc(b): return b.decode('latin-1').replace('\0', '_')

nf = nd = 0
for n in names:
    if not n.startswith(prefix) or n.startswith('__MACOSX'): continue
    rel = n[len(prefix):].lstrip('/')
    if not rel: continue
    parts = [hostname(p) for p in rel.rstrip('/').split('/')]
    dst = os.path.join(out, *parts)
    if n.endswith('/'):
        os.makedirs(dst, exist_ok=True); nd += 1; continue
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    data = z.read(n)
    d, leaf = n.rsplit('/', 1)
    ad = '__MACOSX/' + d + '/._' + leaf
    rs, fi = b'', b''
    if ad in have:
        b = z.read(ad)
        if b[:4] == b'\x00\x05\x16\x07':
            for i in range(struct.unpack('>H', b[24:26])[0]):
                eid, off, ln = struct.unpack('>III', b[26 + 12 * i:38 + 12 * i])
                if eid == 2: rs = b[off:off + ln]
                if eid == 9: fi = b[off:off + 8]
    open(dst, 'wb').write(data)
    if double:
        if ad in have: open(os.path.join(os.path.dirname(dst), '._' + os.path.basename(dst)), 'wb').write(z.read(ad))
        nf += 1
        continue
    if rs: open(dst + '.rsrc', 'wb').write(rs)
    if len(fi) == 8 and fi != b'\0' * 8:
        c = '----rwed 2026-11-27 12:00:00.00 MacType %s %s\n' % (fourcc(fi[:4]), fourcc(fi[4:]))
        open(dst + '.uaem', 'w', encoding='latin-1').write(c)
        if rs: open(dst + '.rsrc.uaem', 'w', encoding='latin-1').write(c)
    nf += 1
print(nf, 'files', nd, 'folders')
