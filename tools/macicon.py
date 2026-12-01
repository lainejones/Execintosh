#!/usr/bin/env python3
"""macicon.py - a game's Workbench icon from the Mac program's own icon.

  macicon.py GAMEDRAWER [OUT.info] [preview.png]
      GAMEDRAWER is a drawer InstallGame made (Execintosh, Execintosh.info, Play and the Mac
      folder). The Mac program is found from the APP= tool type (or Play) and the Mac folder
      from Play's command line. OUT.info defaults to GAMEDRAWER/Execintosh.info itself.
  macicon.py --app MACPROGRAM TOOL.info OUT.info [preview.png]
      MACPROGRAM is the Mac file (its fork is MACPROGRAM.rsrc or the AppleDouble ._MACPROGRAM);
      TOOL.info gives the tool types, default tool and stack, which stay as they are.

The icon is the one the Finder shows for the program: BNDL -> FREF of type APPL -> its local
icon ID -> the ICN# resource ID, then the best image of that family: icl8 (standard Mac 8-bit
palette), else icl4 (standard 16 colours), else ICN# itself (black and white). The ICN# mask
makes the rest transparent. Written as a colour (OS 3.5+) icon with a 4-colour planar image for
older Workbenches, through C:\\projects\\tools\\iconlib.py. Execintosh SETICON (InstallGame) does
the same on the Amiga; this script is for drawers made before that, and for previews."""
import fnmatch, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, r'C:\projects\tools')
import rsrc
import iconlib


def mac8_palette():
    """the standard Mac 8-bit colour table (clut 8): a 6x6x6 cube, then red, green, blue and
    grey ramps, black last"""
    pal = []
    lv = [0xFF, 0xCC, 0x99, 0x66, 0x33, 0x00]
    for r in lv:
        for g in lv:
            for b in lv:
                pal.append((r, g, b))
    pal = pal[:215]                          # the cube's last entry (black) is index 255
    ramp = [0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11]
    for c in range(3):
        for v in ramp:
            pal.append(tuple(v if k == c else 0 for k in range(3)))
    for v in ramp:
        pal.append((v, v, v))
    pal.append((0, 0, 0))
    assert len(pal) == 256
    return pal


MAC4 = [(0xFF, 0xFF, 0xFF), (0xFC, 0xF3, 0x05), (0xFF, 0x64, 0x02), (0xDD, 0x08, 0x06),
        (0xF2, 0x08, 0x84), (0x46, 0x00, 0xA5), (0x00, 0x00, 0xD4), (0x02, 0xAB, 0xEA),
        (0x1F, 0xB7, 0x14), (0x00, 0x64, 0x11), (0x56, 0x2C, 0x05), (0x90, 0x71, 0x3A),
        (0xC0, 0xC0, 0xC0), (0x80, 0x80, 0x80), (0x40, 0x40, 0x40), (0x00, 0x00, 0x00)]
MAC8 = mac8_palette()


def read_fork(path):
    """the resource fork of Mac file PATH: PATH.rsrc, or the AppleDouble ._NAME beside it"""
    if os.path.exists(path + '.rsrc'):
        return open(path + '.rsrc', 'rb').read()
    ad = os.path.join(os.path.dirname(path), '._' + os.path.basename(path))
    if os.path.exists(ad):
        b = open(ad, 'rb').read()
        if b[:4] in (b'\x00\x05\x16\x07', b'\x00\x05\x16\x00'):     # AppleDouble / AppleSingle
            n = struct.unpack('>H', b[24:26])[0]
            for i in range(n):
                eid, off, ln = struct.unpack('>III', b[26 + 12 * i:38 + 12 * i])
                if eid == 2:
                    return b[off:off + ln]
            return None
        return b
    return None


def icon_id(res):
    """the ICN# resource ID of the program's own (APPL) icon"""
    if 'BNDL' in res and 'FREF' in res:
        for _, (_, b, _) in sorted(res['BNDL'].items()):
            n = struct.unpack('>H', b[6:8])[0] + 1
            p, maps = 8, {}
            for _ in range(n):
                t = b[p:p + 4].decode('mac_roman'); c = struct.unpack('>H', b[p + 4:p + 6])[0] + 1
                p += 6
                maps[t] = {}
                for _ in range(c):
                    lid, rid = struct.unpack('>hh', b[p:p + 4]); p += 4
                    maps[t][lid] = rid
            for lid, rid in maps.get('FREF', {}).items():
                f = res['FREF'].get(rid)
                if f and f[1][:4] == b'APPL':
                    li = struct.unpack('>h', f[1][4:6])[0]
                    if li in maps.get('ICN#', {}):
                        return maps['ICN#'][li]
    for t in ('ICN#', 'icl8', 'icl4'):       # no bundle: the lowest icon there is
        if t in res and res[t]:
            ids = sorted(res[t])
            return 128 if 128 in ids else ids[0]
    return None


def mac_icon(res):
    """(rows of RGB-or-None, kind) for the APPL icon: 32x32, None = transparent"""
    rid = icon_id(res)
    if rid is None:
        return None, None
    icn = res.get('ICN#', {}).get(rid)
    bits = icn[1] if icn and len(icn[1]) >= 256 else None
    mask = bits[128:256] if bits else None

    def bit(buf, x, y):
        return (buf[y * 4 + x // 8] >> (7 - x % 8)) & 1
    rows, kind = [], None
    i8 = res.get('icl8', {}).get(rid)
    i4 = res.get('icl4', {}).get(rid)
    for y in range(32):
        row = []
        for x in range(32):
            if i8 and len(i8[1]) >= 1024:
                c = MAC8[i8[1][y * 32 + x]]; kind = 'icl8'
            elif i4 and len(i4[1]) >= 512:
                v = i4[1][y * 16 + x // 2]
                c = MAC4[(v >> 4) if x % 2 == 0 else (v & 15)]; kind = 'icl4'
            elif bits:
                c = (0, 0, 0) if bit(bits, x, y) else (255, 255, 255); kind = 'ICN#'
            else:
                return None, None
            if mask and not bit(mask, x, y):
                c = None
            row.append(c)
        rows.append(row)
    return rows, kind


# the Workbench 4 colours, for the planar image of OS 3.1 and older
WB4 = [(170, 170, 170), (0, 0, 0), (255, 255, 255), (102, 136, 187)]


def build(rows, tool_types, stack, default_tool=None):
    """the .info bytes for a 32x32 image (rows of RGB or None)"""
    pal, idx = [(170, 170, 170)], {}         # 0: transparent
    cidx = []
    for row in rows:
        out = []
        for c in row:
            if c is None:
                out.append(0); continue
            if c not in idx:
                if len(pal) == 256:          # (a Mac icon has 256 colours at most; one may go)
                    c = min(idx, key=lambda k: sum((a - b) ** 2 for a, b in zip(k, c)))
                else:
                    idx[c] = len(pal); pal.append(c)
            out.append(idx[c])
        cidx.append(out)

    def pen(c):                              # nearest Workbench pen; never 0 (the background)
        if c is None:
            return 0
        lum = (c[0] * 30 + c[1] * 59 + c[2] * 11) / 100
        if lum < 70: return 1
        if lum > 200: return 2
        return min((1, 2, 3), key=lambda k: sum((a - b) ** 2 for a, b in zip(WB4[k], c)))
    pmap = [0] + [pen(c) for c in pal[1:]]
    return iconlib.build_info(cidx, pal, pmap, w=32, h=32, transparent=0, stack=stack,
                              default_tool=default_tool, tool_types=tool_types), cidx, pal


def read_info(path):
    """(tool types, stack, default tool) of a Workbench icon"""
    src = open(path, 'rb').read()
    assert src[:2] == b'\xe3\x10', path + ': not an icon'
    gr, sr = struct.unpack('>II', src[22:30])
    userdata = struct.unpack('>I', src[44:48])[0]
    dtool, ttypes, cx, cy, ddata, twin, stack = struct.unpack('>IIiiIII', src[0x32:0x4e])
    p = 78 + (56 if ddata else 0)

    def image(p):
        w, h, d = struct.unpack('>HHH', src[p + 4:p + 10])
        data = struct.unpack('>I', src[p + 10:p + 14])[0]
        return p + 20 + (((w + 15) // 16) * 2 * h * d if data else 0)

    def string(p):
        n = struct.unpack('>I', src[p:p + 4])[0]
        return src[p + 4:p + 4 + n].rstrip(b'\0').decode('latin-1'), p + 4 + n
    if gr: p = image(p)
    if sr: p = image(p)
    dt, tts = None, []
    if dtool:
        dt, p = string(p)
    if ttypes:
        n = struct.unpack('>I', src[p:p + 4])[0] // 4 - 1; p += 4
        for _ in range(n):
            s, p = string(p); tts.append(s)
    return tts, stack, dt


def find_app(folder, pattern):
    """the Mac program in FOLDER that APP= names (AmigaDOS #? / ? patterns allowed)"""
    pat = pattern.replace('#?', '*')
    for n in sorted(os.listdir(folder)):
        if n.startswith('._') or n.endswith('.rsrc') or n.endswith('.info'):
            continue
        if fnmatch.fnmatch(n.lower(), pat.lower()) and os.path.isfile(os.path.join(folder, n)):
            return os.path.join(folder, n)
    return None


def game_drawer(d):
    """(Mac program, Execintosh.info) of a drawer InstallGame made"""
    info = os.path.join(d, 'Execintosh.info')
    tts = read_info(info)[0]
    app = next((t[4:] for t in tts if t.upper().startswith('APP=')), None)
    folder = None
    play = os.path.join(d, 'Play')
    if os.path.exists(play):
        for ln in open(play, 'rb').read().decode('latin-1').splitlines():
            q = re.findall(r'"([^"]*)"', ln)
            if not ln.startswith(';') and len(q) >= 2:
                folder = os.path.join(d, re.split(r'[:/]', q[1])[-1])
                if app is None:
                    m = re.search(r'APP="([^"]*)"', ln)
                    app = m and m.group(1)
    if folder is None or not os.path.isdir(folder):      # no Play: the one Mac folder in it
        subs = [n for n in os.listdir(d) if os.path.isdir(os.path.join(d, n))]
        folder = os.path.join(d, subs[0]) if len(subs) == 1 else None
    if not app or not folder:
        raise SystemExit('%s: cannot tell the Mac program (APP= tool type, Play)' % d)
    path = find_app(folder, app)
    if not path:
        raise SystemExit('%s: no %s in %s' % (d, app, folder))
    return path, info


def main(a):
    if a and a[0] == '--app':
        app, tool, out = a[1], a[2], a[3]
        png = a[4] if len(a) > 4 else None
    elif a:
        app, tool = game_drawer(a[0])
        out = a[1] if len(a) > 1 else tool
        png = a[2] if len(a) > 2 else None
    else:
        print(__doc__); return 5
    fork = read_fork(app)
    if not fork:
        print('%s: no resource fork' % app); return 10
    rows, kind = mac_icon(rsrc.parse(fork))
    if not rows:
        print('%s: no icon in the resource fork' % app); return 10
    tts, stack, dt = read_info(tool)
    data, cidx, pal = build(rows, tts, stack, dt)
    open(out, 'wb').write(data)
    if png:
        iconlib.write_png(png, cidx, pal, w=32, h=32, transparent=0)
    print('%s: %s icon of %s, %d colours, %d bytes' % (out, kind, os.path.basename(app), len(pal) - 1, len(data)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
