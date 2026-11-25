#!/usr/bin/env python3
"""makeicon_execintosh.py OUT.info [preview.png] - Execintosh's Workbench icon (WBTOOL).

A round wooden shield with two crossed swords, drawn procedurally at 48x40 as a colour
(OS 3.5+) icon with a 4-colour planar fallback, using C:\\projects\\tools\\iconlib.py.
Tool types: HEAP=16384, plus PEER/NETPORT/LOG switched off with brackets (the user takes
the brackets away to use them). Stack 16384."""
import math, sys
sys.path.insert(0, r'C:\projects\tools')
import iconlib

W, H = 48, 40
# 0 transparent, 1 black, 2 white, 3 WB blue, 4 dark wood, 5 wood, 6 light wood, 7 steel dark,
# 8 steel, 9 steel light, 10 gold, 11 dark gold, 12 red
PAL = [(170, 170, 170), (0, 0, 0), (255, 255, 255), (102, 136, 187), (92, 52, 22), (140, 86, 40),
       (186, 124, 64), (90, 96, 110), (160, 168, 182), (226, 232, 240), (236, 190, 60), (160, 112, 20),
       (176, 30, 24)]
# colour -> 4-colour pen (0 grey, 1 black, 2 white, 3 blue)
PMAP = [0, 1, 2, 3, 1, 1, 2, 1, 2, 2, 2, 1, 1]

img = [[0] * W for _ in range(H)]


def put(x, y, c):
    if 0 <= x < W and 0 <= y < H:
        img[y][x] = c


# shield: an ellipse (the icon pixels are wider than tall on most Workbench modes)
cx, cy, rx, ry = 24, 20, 17, 16
for y in range(H):
    for x in range(W):
        d = ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2
        if d <= 1.0:
            plank = (x - (cx - rx)) // 6
            c = 5 if plank % 2 == 0 else 6
            if d > 0.80:
                c = 11 if d <= 0.92 else 1          # gold rim, black edge
            elif (x - (cx - rx)) % 6 == 0:
                c = 4                               # plank seams
            put(x, y, c)
# boss in the middle
for y in range(H):
    for x in range(W):
        d = ((x - cx) / 4.5) ** 2 + ((y - cy) / 4.2) ** 2
        if d <= 1.0:
            put(x, y, 1 if d > 0.7 else (10 if (x + y) % 3 else 11))


def sword(x0, y0, x1, y1):
    """blade from (x0,y0) (tip) to (x1,y1) (hilt end), guard and grip at the hilt end"""
    n = int(max(abs(x1 - x0), abs(y1 - y0)))
    dx, dy = (x1 - x0) / n, (y1 - y0) / n
    px, py = -dy, dx                                # perpendicular
    for i in range(n + 1):
        x, y = x0 + dx * i, y0 + dy * i
        t = i / n
        if t < 0.70:                                # blade: dark edge, steel, light ridge
            w = 1.0 if t > 0.06 else 0.5
            put(round(x - px * (w + 1)), round(y - py * (w + 1)), 1)
            put(round(x + px * (w + 1)), round(y + py * (w + 1)), 1)
            put(round(x - px * w), round(y - py * w), 8)
            put(round(x + px * w), round(y + py * w), 7)
            put(round(x), round(y), 9)
        elif t < 0.76:                              # guard
            for k in range(-5, 6):
                put(round(x + px * k), round(y + py * k), 10 if abs(k) < 5 else 1)
                put(round(x + px * k + dx), round(y + py * k + dy), 11 if abs(k) < 5 else 1)
        elif t < 0.95:                              # grip
            put(round(x - px), round(y - py), 1)
            put(round(x), round(y), 12)
            put(round(x + px), round(y + py), 1)
        else:                                       # pommel
            for k in (-1, 0, 1):
                put(round(x + px * k), round(y + py * k), 10)


sword(41, 2, 6, 37)
sword(7, 2, 42, 37)

tool_types = ["HEAP=16384", "(PEER=192.168.1.10)", "(NETPORT=6112)", "(LOG=Execintosh.log)"]
data = iconlib.build_info(img, PAL, PMAP, w=W, h=H, transparent=0, stack=16384, tool_types=tool_types)
open(sys.argv[1], 'wb').write(data)
if len(sys.argv) > 2:
    iconlib.write_png(sys.argv[2], img, PAL, w=W, h=H, transparent=0)
print('%s: %d bytes' % (sys.argv[1], len(data)))
