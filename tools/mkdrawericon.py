#!/usr/bin/env python3
"""mkdrawericon.py TOOL.info OUT.info - make a drawer icon with the same images (classic and OS 3.5
colour) as a tool icon: type WBDRAWER, a DrawerData for a 400x150 window, no default tool or tool
types. Used for the drawer icon of the release archive."""
import struct, sys

src = open(sys.argv[1], 'rb').read()
assert src[:2] == b'\xe3\x10', 'not an icon'
hdr = bytearray(src[:78])
gr, sr = struct.unpack('>II', src[22:30])
userdata = struct.unpack('>I', src[44:48])[0]
dtype = src[0x30]
dtool, ttypes, cx, cy, ddata, twin, stack = struct.unpack('>IIiiIII', src[0x32:0x4e])
p = 78
if ddata: p += 56
def image(p):
    w, h, d = struct.unpack('>HHH', src[p+4:p+10])
    data = struct.unpack('>I', src[p+10:p+14])[0]
    n = ((w + 15) // 16) * 2 * h * d if data else 0
    return p + 20 + n
img0 = p
if gr: p = image(p)
if sr: p = image(p)
imgs = src[img0:p]
if dtool: p += 4 + struct.unpack('>I', src[p:p+4])[0]
if ttypes:
    n = struct.unpack('>I', src[p:p+4])[0] // 4 - 1; p += 4
    for _ in range(n): p += 4 + struct.unpack('>I', src[p:p+4])[0]
if twin: p += 4 + struct.unpack('>I', src[p:p+4])[0]
if ddata and userdata == 1: p += 6
rest = src[p:]                       # the OS 3.5 FORM ICON (colour images), if any
assert not rest or rest[:4] == b'FORM', 'unexpected data after the classic icon'

hdr[0x30] = 2                        # WBDRAWER
struct.pack_into('>IIIIIII', hdr, 0x32, 0, 0, 0, 0, 1, 0, 0)    # no tool, tool types, window; DrawerData follows
struct.pack_into('>II', hdr, 0x3a, 0x80000000, 0x80000000)   # NO_ICON_POSITION (unsigned)
struct.pack_into('>I', hdr, 44, 1)   # UserData = 1: DrawerData2 follows
# DrawerData: NewWindow (48 bytes) + dd_CurrentX/Y
nw = struct.pack('>hhhhBBIIIIIIIhhHHH', 80, 40, 400, 150, 255, 255, 0, 0x0000100F, 0, 0, 0, 0, 0, 90, 40, 0xFFFF, 0xFFFF, 1)
dd = nw + struct.pack('>ii', 0, 0)
assert len(dd) == 56
dd2 = struct.pack('>IH', 0, 0)       # dd_Flags 0 (default), dd_ViewModes 0 (default)
open(sys.argv[2], 'wb').write(bytes(hdr) + dd + imgs + dd2 + rest)
print(sys.argv[2], len(bytes(hdr) + dd + imgs + dd2 + rest), 'bytes, colour part', len(rest))
