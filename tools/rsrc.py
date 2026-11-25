"""rsrc.py - Mac resource fork reader.
As a script: rsrc.py FORK  lists the types, IDs, names and sizes."""
import struct, sys


def parse(buf):
    """Return {type(str): {id: (name, bytes, attrs)}}."""
    doff, moff, dlen, mlen = struct.unpack('>IIII', buf[:16])
    m = buf[moff:moff + mlen]
    tl_off, nl_off = struct.unpack('>HH', m[24:28])
    ntypes = struct.unpack('>H', m[tl_off:tl_off + 2])[0] + 1
    out = {}
    for t in range(ntypes):
        e = tl_off + 2 + 8 * t
        rtype = m[e:e + 4].decode('mac_roman')
        cnt = struct.unpack('>H', m[e + 4:e + 6])[0] + 1
        roff = struct.unpack('>H', m[e + 6:e + 8])[0]
        d = out.setdefault(rtype, {})
        for i in range(cnt):
            r = tl_off + roff + 12 * i
            rid, noff = struct.unpack('>hH', m[r:r + 4])
            attrs = m[r + 4]
            dat = struct.unpack('>I', b'\0' + m[r + 5:r + 8])[0]
            name = None
            if noff != 0xFFFF:
                p = nl_off + noff
                name = m[p + 1:p + 1 + m[p]].decode('mac_roman')
            p = doff + dat
            ln = struct.unpack('>I', buf[p:p + 4])[0]
            d[rid] = (name, buf[p + 4:p + 4 + ln], attrs)
    return out


if __name__ == '__main__':
    res = parse(open(sys.argv[1], 'rb').read())
    for t in sorted(res):
        items = res[t]
        tot = sum(len(v[1]) for v in items.values())
        ids = ' '.join('%d%s(%d)' % (k, '"' + v[0] + '"' if v[0] else '', len(v[1]))
                       for k, v in sorted(items.items()))
        print('%-4s %3d items %8d bytes: %s' % (t, len(items), tot, ids[:300]))
