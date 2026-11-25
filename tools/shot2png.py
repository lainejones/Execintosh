"""shot2png.py SHOT PNG - convert Execintosh's screen dump (WMSHOT01, w, h, 768-byte palette, pixels)."""
import sys, struct
from PIL import Image
d = open(sys.argv[1], 'rb').read()
assert d[:8] == b'WMSHOT01'
w, h = struct.unpack('>HH', d[8:12])
im = Image.frombytes('P', (w, h), d[12 + 768:12 + 768 + w * h])
im.putpalette(d[12:12 + 768])
im.convert('RGB').save(sys.argv[2])
print(sys.argv[2], w, h)
