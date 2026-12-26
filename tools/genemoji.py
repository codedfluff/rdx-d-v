"""Draws RDX's own emoji: a font with coloured letters (COLR), made of the
shapes below. Every picture is on a square of 100 by 100, y downwards.
    python tools/genemoji.py [picture.png]
writes user/files/RDXEmoji.ttf and user/desktop/emoji.inc (their names, for
the picker)."""
import math
import os
import sys
import unicodedata

from fontTools.colorLib.builder import buildCOLR, buildCPAL
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.basePen import BasePen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SECTIONS = []  # (name, [code, ...]): how the picker shows them
ICONS = {}     # code -> [(colour, [contour, ...])]; a contour: [(x, y), ...] or curves
K = 0.5522847498


# ---- shapes: each is (colour, list of contours); a contour is a list of
#      ("M", x, y), ("L", x, y), ("C", x1, y1, x2, y2, x, y)
def ell(col, cx, cy, rx, ry=None, rot=0, hole=0):
    ry = rx if ry is None else ry
    a, s, c = math.radians(rot), None, None
    s, c = math.sin(a), math.cos(a)
    at = lambda x, y: (cx + x * rx * c - y * ry * s, cy + x * rx * s + y * ry * c)
    out = [("M", *at(1, 0))]
    for x1, y1, x2, y2, x, y in ((1, K, K, 1, 0, 1), (-K, 1, -1, K, -1, 0), (-1, -K, -K, -1, 0, -1), (K, -1, 1, -K, 1, 0)):
        out.append(("C", *at(x1, y1), *at(x2, y2), *at(x, y)))
    return (col, [turn(out) if hole else out])


def turn(contour):
    """The same outline the other way round (a hole)."""
    points = [contour[0][1:]]
    kinds = []
    for step in contour[1:]:
        kinds.append(step)
        points.append(step[-2:])
    out = [("M", *points[-1])]
    for i in range(len(kinds) - 1, -1, -1):
        step = kinds[i]
        out.append(("L", *points[i]) if step[0] == "L" else ("C", step[3], step[4], step[1], step[2], *points[i]))
    return out


def ring(col, cx, cy, r, w):
    return (col, ell(col, cx, cy, r + w / 2)[1] + ell(col, cx, cy, r - w / 2, hole=1)[1])


def poly(col, *xy):
    pts = list(zip(xy[::2], xy[1::2]))
    area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))
    if area < 0:
        pts.reverse()
    return (col, [[("M", *pts[0])] + [("L", *p) for p in pts[1:]] + [("L", *pts[0])]])


def rect(col, x, y, w, h, r=0):
    if not r:
        return poly(col, x, y, x + w, y, x + w, y + h, x, y + h)
    k = r * (1 - K)
    X, Y = x + w, y + h
    return (col, [[("M", x + r, y), ("L", X - r, y), ("C", X - k, y, X, y + k, X, y + r), ("L", X, Y - r), ("C", X, Y - k, X - k, Y, X - r, Y),
                   ("L", x + r, Y), ("C", x + k, Y, x, Y - k, x, Y - r), ("L", x, y + r), ("C", x, y + k, x + k, y, x + r, y)]])


def line(col, w, *xy):
    """A line through the points, with round ends."""
    pts, out = list(zip(xy[::2], xy[1::2])), []
    for a, b in zip(pts, pts[1:]):
        dx, dy = b[0] - a[0], b[1] - a[1]
        n = math.hypot(dx, dy) or 1
        ox, oy = -dy / n * w / 2, dx / n * w / 2
        out += poly(col, a[0] + ox, a[1] + oy, b[0] + ox, b[1] + oy, b[0] - ox, b[1] - oy, a[0] - ox, a[1] - oy)[1]
    for p in pts:
        out += ell(col, *p, w / 2)[1]
    return (col, out)


def arc(col, w, cx, cy, rx, ry, a, b):
    """Part of an ellipse as a line; degrees, 0 to the right, 90 down."""
    n = max(4, int(abs(b - a) / 15))
    pts = []
    for i in range(n + 1):
        t = math.radians(a + (b - a) * i / n)
        pts += [cx + rx * math.cos(t), cy + ry * math.sin(t)]
    return line(col, w, *pts)


def path(col, d):
    class Pen(BasePen):
        def __init__(self):
            super().__init__(None)
            self.out = []

        def _moveTo(self, p): self.out.append([("M", *p)])
        def _lineTo(self, p): self.out[-1].append(("L", *p))
        def _curveToOne(self, a, b, c): self.out[-1].append(("C", *a, *b, *c))
        def _closePath(self): pass
    pen = Pen()
    parse_path(d, pen)
    out = []
    for c in pen.out:
        pts = [s[-2:] for s in c]
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))
        out.append(turn(c) if area < 0 else c)
    return (col, out)


def star(col, cx, cy, r, inner=0.45, points=5, rot=-90):
    xy = []
    for i in range(points * 2):
        t, q = math.radians(rot + 180 * i / points), r if i % 2 == 0 else r * inner
        xy += [cx + q * math.cos(t), cy + q * math.sin(t)]
    return poly(col, *xy)


def heart(col, cx=50, cy=50, s=1.0):
    k = lambda x, y: f"{cx + (x - 50) * s:.2f} {cy + (y - 50) * s:.2f} "
    return path(col, "M" + k(50, 90) + "C" + k(20, 66) + k(5, 50) + k(5, 32) + "C" + k(5, 8) + k(38, 4) + k(50, 26) +
                "C" + k(62, 4) + k(95, 8) + k(95, 32) + "C" + k(95, 50) + k(80, 66) + k(50, 90) + "Z")


def moved(shapes, dx=0, dy=0, sx=1.0, sy=None, rot=0):
    sy = sx if sy is None else sy
    s, c = math.sin(math.radians(rot)), math.cos(math.radians(rot))

    def at(x, y):
        x, y = (x - 50) * sx, (y - 50) * sy
        return 50 + dx + x * c - y * s, 50 + dy + x * s + y * c
    out = []
    for col, contours in shapes:
        new = []
        for con in contours:
            m = [(st[0], *[v for i in range(1, len(st), 2) for v in at(st[i], st[i + 1])]) for st in con]
            new.append(turn(m) if sx * sy < 0 else m)
        out.append((col, new))
    return out


def put(what, *shapes):
    flat = []
    for s in shapes:
        flat += s if isinstance(s, list) else [s]
    codes = [what] if isinstance(what, int) else list(what)
    if codes[0] not in ICONS and codes[0] not in range(0x1F1E6, 0x1F200):
        SECTIONS[-1][1].append(codes[0])
    for c in codes:
        ICONS[c] = flat


def section(name):
    SECTIONS.append((name, []))


# ---------------------------------------------------------------- faces
section("Faces")
Y, YD, INK, RED, BLUE, WHITE = "FFD24A", "F0A830", "5B3A12", "E8453C", "4FB0F0", "FFFFFF"
GREEN, GREY, DARK, BROWN, ORANGE, PINK, PURPLE = "57B04A", "A9B4C0", "39424E", "8A5A34", "F58B2E", "F58FB0", "9A5BC8"


def head(col=Y, rim=YD):
    return [ell(rim, 50, 51, 46), ell(col, 50, 49, 44)]


def eyes(kind):
    out = []
    for i, x in enumerate((33, 67)):
        k = kind[i] if isinstance(kind, tuple) else kind
        side = -1 if i == 0 else 1
        out += {
            "dot": [ell(INK, x, 40, 5.5, 7.5)], "big": [ell(INK, x, 39, 7, 9), ell(WHITE, x + 2, 35.5, 2.4)],
            "happy": [arc(INK, 5, x, 45, 9, 10, 200, 340)], "closed": [arc(INK, 5, x, 37, 9, 8, 20, 160)],
            "line": [line(INK, 5, x - 8, 41, x + 8, 41)], "heart": [heart(RED, x, 39, 0.30)],
            "star": [star("F26A2E", x, 39, 14)], "x": [line(INK, 4.5, x - 7, 34, x + 7, 47), line(INK, 4.5, x + 7, 34, x - 7, 47)],
            "squint": [line(INK, 4.5, x + side * 8, 33, x - side * 7, 41, x + side * 8, 48)],
            "wide": [ell(WHITE, x, 38, 11), ell(INK, x, 38, 5)], "roll": [ell(WHITE, x, 38, 11), ell(INK, x, 32, 4.5)],
            "side": [ell(WHITE, x, 40, 11, 8), ell(INK, x + 6, 40, 4.5), line(INK, 4, x - 10, 33, x + 10, 33)],
            "plead": [ell(INK, x, 42, 11, 12), ell(WHITE, x - 3, 38, 4), ell(WHITE, x + 4, 47, 2.4)],
            "swirl": [ring(INK, x, 40, 8, 3.5), ell(INK, x, 40, 2.5)],
            "money": [rect("3E8E41", x - 9, 29, 18, 20, 4), line(WHITE, 3, x, 32, x, 46), arc(WHITE, 3, x, 39, 4, 4, -60, -300)], "none": [],
        }[k]
    return out


def mouth(kind):
    return {
        "smile": [arc(INK, 5, 50, 50, 24, 24, 25, 155)], "small": [arc(INK, 4.5, 50, 54, 15, 14, 25, 155)],
        "grin": [path("7A3B1D", "M22 54H78C78 74 66 84 50 84C34 84 22 74 22 54Z"), path(WHITE, "M25 55H75L73 63H27Z"), ell("E8607A", 50, 79, 13, 5)],
        "teeth": [path(INK, "M22 54H78C78 74 66 82 50 82C34 82 22 74 22 54Z"), path(WHITE, "M26 57H74C74 71 64 78 50 78C36 78 26 71 26 57Z"), line("C9D2DC", 1.6, 27, 67, 73, 67)],
        "flat": [line(INK, 5, 33, 67, 67, 67)], "frown": [arc(INK, 5, 50, 80, 18, 14, 205, 335)], "bigfrown": [arc(INK, 5, 50, 86, 24, 22, 210, 330)],
        "o": [ell("7A3B1D", 50, 70, 9, 11)], "bigo": [ell("7A3B1D", 50, 71, 14, 17), ell("E8607A", 50, 81, 9, 5)], "tiny": [ell("7A3B1D", 50, 68, 5, 6)],
        "tongue": [path("7A3B1D", "M28 57H72C72 71 62 77 50 77C38 77 28 71 28 57Z"), rect("F0708C", 40, 65, 20, 25, 10), line("D04868", 2, 50, 68, 50, 78)],
        "yum": [arc(INK, 5, 48, 50, 24, 22, 25, 155), rect("F0708C", 58, 62, 15, 18, 7.5)],
        "kiss": [line(INK, 4.5, 47, 59, 55, 64, 48, 68, 55, 72, 47, 77)], "smirk": [arc(INK, 5, 58, 54, 18, 14, 20, 130)],
        "wavy": [line(INK, 5, 30, 71, 38, 65, 46, 71, 54, 65, 62, 71, 70, 65)], "askew": [line(INK, 5, 36, 72, 64, 64)], "none": [],
        "grimace": [rect(INK, 23, 56, 54, 22, 10), rect(WHITE, 26, 59, 48, 16, 7), line("9AA4B0", 1.8, 27, 67, 73, 67), line("9AA4B0", 1.8, 38, 60, 38, 74), line("9AA4B0", 1.8, 50, 60, 50, 74), line("9AA4B0", 1.8, 62, 60, 62, 74)],
        "zip": [line("8B96A3", 6, 28, 68, 72, 68), line(WHITE, 1.6, 30, 68, 70, 68), rect("8B96A3", 66, 64, 8, 15, 3)],
        "weary": [path("7A3B1D", "M30 80C30 62 40 56 50 56C60 56 70 62 70 80Z")],
    }[kind]


def tear(x, y, s=1.0, col=BLUE):
    return path(col, f"M{x} {y - 11 * s}C{x + 4 * s} {y - 4 * s} {x + 7 * s} {y} {x + 7 * s} {y + 4 * s}C{x + 7 * s} {y + 13 * s} {x - 7 * s} {y + 13 * s} {x - 7 * s} {y + 4 * s}C{x - 7 * s} {y} {x - 4 * s} {y - 4 * s} {x} {y - 11 * s}Z")


blush = [ell("F79A6B", 20, 58, 8, 5), ell("F79A6B", 80, 58, 8, 5)]
sweat = [tear(82, 24, 1.1)]
angry = [line(INK, 5, 22, 28, 41, 35), line(INK, 5, 78, 28, 59, 35)]
worry = [line(INK, 4, 24, 31, 40, 24), line(INK, 4, 76, 31, 60, 24)]
high = [arc(INK, 4, 33, 27, 9, 6, 200, 340), arc(INK, 4, 67, 27, 9, 6, 200, 340)]
zzz = [line("3E7FC4", 5, 66, 8, 82, 8, 66, 24, 82, 24), line("3E7FC4", 4, 84, 28, 95, 28, 84, 39, 95, 39)]
F = lambda code, e, m, *more, **kw: put(code, head(**kw), eyes(e), mouth(m), *more)
F(0x1F600, "dot", "grin"); F(0x1F601, "happy", "teeth"); F(0x1F602, "happy", "grin", tear(13, 58, 1.2), tear(87, 58, 1.2)); F(0x1F603, "big", "grin")
F(0x1F604, "happy", "grin"); F(0x1F605, "happy", "grin", sweat); F(0x1F606, "squint", "grin")
F(0x1F607, "happy", "smile", ring("7EC8F5", 50, 8, 4, 4), ell("7EC8F5", 50, 8, 26, 6), ell("D8F0FF", 50, 8, 19, 2.6))
put(0x1F608, path("7E45AE", "M8 6C10 24 20 30 30 28L24 16Z"), path("7E45AE", "M92 6C90 24 80 30 70 28L76 16Z"), head("A66BD0", "7E45AE"), eyes("dot"), angry, mouth("smile"))
put(0x1F47F, ICONS[0x1F608][:4], eyes("dot"), angry, mouth("frown"))
F(0x1F609, ("dot", "happy"), "smile"); F(0x1F60A, "happy", "smile", blush); F(0x1F60B, "happy", "yum"); F(0x1F60C, "closed", "small"); F(0x1F60D, "heart", "grin")
F(0x1F60E, "none", "smile", path("2B313A", "M12 30H88L86 40C84 52 60 52 56 38H44C40 52 16 52 14 40Z"), line("69788A", 2.5, 22, 35, 32, 35), line("69788A", 2.5, 64, 35, 74, 35))
F(0x1F60F, "side", "smirk"); F(0x1F610, "dot", "flat"); F(0x1F611, "line", "flat"); F(0x1F612, "side", "frown"); F(0x1F613, "closed", "frown", sweat)
F(0x1F614, "closed", "frown"); F(0x1F615, "dot", "askew"); F(0x1F616, "squint", "wavy"); F(0x1F617, "dot", "kiss"); F(0x1F618, ("dot", "happy"), "kiss", heart(RED, 76, 70, 0.30))
F(0x1F619, "happy", "kiss"); F(0x1F61A, "closed", "kiss", blush); F(0x1F61B, "dot", "tongue"); F(0x1F61C, ("dot", "squint"), "tongue"); F(0x1F61D, "squint", "tongue")
F(0x1F61E, "dot", "frown", worry); F(0x1F61F, "big", "frown", worry); F(0x1F620, "dot", "frown", angry); F(0x1F621, "dot", "frown", angry, col="F0604A", rim="C93A2C")
F(0x1F622, "dot", "frown", worry, tear(30, 64, 1.1)); F(0x1F623, "squint", "frown"); F(0x1F624, "closed", "frown", angry, ell("DDE8F2", 24, 78, 13, 8), ell("DDE8F2", 76, 78, 13, 8))
F(0x1F625, "dot", "frown", worry, sweat); F(0x1F626, "dot", "o"); F(0x1F627, "dot", "o", worry); F(0x1F628, "wide", "o", worry, col="A9D4F5", rim="6FAEE0"); F(0x1F629, "closed", "weary", worry)
F(0x1F62A, "closed", "small", tear(66, 62, 1.1)); F(0x1F62B, "squint", "weary"); F(0x1F62C, "dot", "grimace")
F(0x1F62D, "closed", "weary", rect(BLUE, 24, 46, 12, 44, 6), rect(BLUE, 64, 46, 12, 44, 6)); F(0x1F62E, "dot", "bigo"); F(0x1F62F, "dot", "o", high); F(0x1F630, "dot", "frown", worry, sweat, col="A9D4F5", rim="6FAEE0")
F(0x1F631, "wide", "bigo", ell(YD, 12, 70, 8, 20, 10), ell(YD, 88, 70, 8, 20, -10), col="BFD9F2", rim="6FAEE0"); F(0x1F632, "wide", "bigo", high); F(0x1F633, "wide", "tiny", blush)
F(0x1F634, "closed", "o", zzz); F(0x1F635, "x", "bigo"); F(0x1F636, "dot", "none")
F(0x1F637, "dot", "none", path("EAF2F8", "M18 56C36 50 64 50 82 56C82 78 68 88 50 90C32 88 18 78 18 56Z"), line("A8BACB", 2.5, 34, 66, 66, 66), line("A8BACB", 2.5, 36, 76, 64, 76), line("EAF2F8", 3, 5, 44, 19, 57), line("EAF2F8", 3, 95, 44, 81, 57))
F(0x1F641, "dot", "frown"); F(0x1F642, "dot", "smile"); put(0x1F643, moved(ICONS[0x1F642], rot=180)); F(0x1F644, "roll", "flat"); F(0x1F910, "dot", "zip"); F(0x1F911, "money", "grin")
F(0x1F912, "closed", "frown", line(WHITE, 8, 52, 72, 84, 50), line(RED, 3.5, 60, 66, 80, 53)); F(0x1F913, "big", "teeth", ring("2B313A", 33, 40, 15, 4), ring("2B313A", 67, 40, 15, 4), line("2B313A", 4, 48, 38, 52, 38))
HAND, HANDD = "FBBF3B", "D98E1F"
F(0x1F914, "dot", "askew", arc(INK, 4, 33, 28, 10, 7, 200, 340), line(INK, 4, 58, 25, 77, 27), line(HANDD, 15, 30, 91, 40, 82), line(HAND, 12, 30, 92, 42, 82), line(HAND, 9, 40, 82, 64, 78))
F(0x1F915, "dot", "frown", poly("F4F7FA", 8, 28, 82, 14, 92, 34, 14, 46), line("C7D2DD", 2, 40, 26, 52, 36), line("C7D2DD", 2, 52, 24, 40, 38))
F(0x1F917, "happy", "smile", blush, *[ell(HANDD, x, 82, 15, 12) for x in (18, 82)], *[ell(HAND, x, 81, 13, 10.5) for x in (18, 82)]); F(0x1F922, "closed", "wavy", col="A6CF5A", rim="76A332")
put(0x1F923, moved(ICONS[0x1F602], rot=-25)); F(0x1F924, "closed", "small", tear(68, 74, 1.4)); F(0x1F925, "dot", "flat", ell("F0A070", 72, 54, 22, 6, -8)); F(0x1F927, "closed", "none", path(WHITE, "M26 58L74 58L82 88L62 80L50 92L38 80L18 88Z"))
F(0x1F928, "dot", "flat", line(INK, 4.5, 24, 30, 41, 32), arc(INK, 4.5, 67, 26, 11, 9, 200, 340)); F(0x1F929, "star", "grin"); F(0x1F92A, ("wide", "dot"), "tongue")
F(0x1F92B, "dot", "small", line(HANDD, 13, 50, 95, 50, 64), line(HAND, 10, 50, 95, 50, 64)); F(0x1F92C, "dot", "none", angry, rect("2B313A", 16, 58, 68, 20, 6), line("FF8A70", 3, 25, 73, 32, 62), line("FFD24A", 3, 40, 63, 40, 73, ), line("FFD24A", 3, 46, 63, 46, 73), line("FFD24A", 3, 36, 68, 50, 68), star("7EC8F5", 61, 68, 7), line("FF8A70", 3.4, 76, 62, 76, 68), ell("FF8A70", 76, 73, 1.8), col="F0604A", rim="C93A2C")
F(0x1F92D, "happy", "smile", blush, ell(HANDD, 52, 76, 22, 14), ell(HAND, 52, 75, 20, 12)); F(0x1F92E, "squint", "none", ell("7A3B1D", 50, 64, 14, 9), path("8CC63F", "M39 64H61L64 96H36Z"))
F(0x1F92F, "wide", "o", path("F4F7FA", "M14 26C0 14 22 0 32 8C40 -4 60 -4 68 8C78 0 100 14 86 26Z"), path(ORANGE, "M30 28L40 12L50 24L60 12L70 28Z"))
F(0x1F970, "happy", "smile", blush, heart(RED, 14, 26, 0.26), heart(RED, 86, 30, 0.26), heart(RED, 78, 82, 0.30)); F(0x1F971, "closed", "bigo", worry, ell(HANDD, 66, 82, 15, 10, -20), ell(HAND, 66, 81, 13, 8.5, -20))
F(0x1F973, ("dot", "happy"), "smile", poly(PURPLE, 22, 26, 44, 9, 16, -4), line("FFD24A", 3, 26, 14, 36, 14), ell(BLUE, 82, 14, 3.5), ell(RED, 92, 30, 3.5), rect(GREEN, 66, 4, 7, 5), line("3E7FC4", 5, 66, 70, 90, 76), ell("7EC8F5", 91, 76, 5, 8))
F(0x1F974, ("closed", "dot"), "wavy", blush); F(0x1F975, "dot", "tongue", worry, sweat, col="F0604A", rim="C93A2C"); F(0x1F976, "wide", "grimace", col="8CC8F5", rim="5B9FD8"); F(0x1F97A, "plead", "small", worry); F(0x1F979, "plead", "smile")
F(0x1F920, "dot", "grin", ell("7A4A22", 50, 24, 48, 8), path("9C6532", "M26 22C28 -2 40 6 50 2C60 6 72 -2 74 22Z")); F(0x1F978, "dot", "none", ring("2B313A", 33, 40, 15, 4), ring("2B313A", 67, 40, 15, 4), ell("F0A070", 50, 54, 8, 12), path("4A3524", "M22 74C30 60 46 62 50 68C54 62 70 60 78 74C66 78 56 78 50 73C44 78 34 78 22 74Z"))
put(0x1F480, path("E4EAF0", "M50 6C20 6 8 26 8 46C8 60 16 68 26 72V88H74V72C84 68 92 60 92 46C92 26 80 6 50 6Z"), ell(DARK, 31, 46, 12, 13), ell(DARK, 69, 46, 12, 13), poly(DARK, 50, 56, 44, 68, 56, 68), *[line(DARK, 2.6, x, 78, x, 88) for x in (38, 50, 62)])
put((0x2620, 0x1F571), moved([line("C5CED8", 9, 12, 60, 88, 94), line("C5CED8", 9, 88, 60, 12, 94)]), moved(ICONS[0x1F480], 0, -12, 0.72))
put(0x1F47B, path("F4F7FC", "M50 5C26 5 14 24 14 48V92C22 84 28 84 34 92C40 84 46 84 50 92C56 84 62 84 66 92C72 84 78 84 86 92V48C86 24 74 5 50 5Z"), ell(DARK, 37, 40, 6, 8), ell(DARK, 63, 40, 6, 8), ell("E8607A", 50, 60, 9, 10))
put(0x1F47D, path("B7D3C0", "M50 5C20 5 8 26 14 50C20 72 36 94 50 94C64 94 80 72 86 50C92 26 80 5 50 5Z"), ell("23313A", 31, 48, 9, 16, -35), ell("23313A", 69, 48, 9, 16, 35), arc("5F8370", 3, 50, 70, 8, 6, 30, 150))
put(0x1F916, line(GREY, 4, 50, 8, 50, 22), ell(RED, 50, 8, 6), rect("5F7185", 4, 42, 10, 24, 4), rect("5F7185", 86, 42, 10, 24, 4), rect("B4C3D1", 13, 20, 74, 68, 12), ell(WHITE, 33, 46, 11), ell(WHITE, 67, 46, 11), ell("2F7FD0", 33, 46, 5.5), ell("2F7FD0", 67, 46, 5.5), rect(DARK, 28, 66, 44, 13, 4), *[line("B4C3D1", 2, x, 66, x, 79) for x in (39, 50, 61)])
put(0x1F4A9, ell("7A4A2C", 50, 78, 42, 16), ell("8A5735", 50, 60, 33, 15), ell("9A6540", 50, 42, 24, 13), path("A8724A", "M34 34C34 20 52 22 48 6C64 14 70 24 64 36Z"), ell(WHITE, 38, 56, 8, 10), ell(WHITE, 62, 56, 8, 10), ell(DARK, 39, 57, 4), ell(DARK, 61, 57, 4), path(WHITE, "M32 72H68C64 86 36 86 32 72Z"))
put(0x1F383, ell("E06A1C", 50, 56, 46, 36), ell(ORANGE, 50, 56, 28, 36), ell("FFA24A", 50, 56, 12, 36), rect("4E7D2C", 45, 8, 10, 16, 3), poly("4A2408", 24, 52, 34, 36, 44, 52), poly("4A2408", 56, 52, 66, 36, 76, 52), path("4A2408", "M20 62L32 68L40 62L50 68L60 62L68 68L80 62C74 84 26 84 20 62Z"))

# ---------------------------------------------------------------- hearts, hands, people
section("People")
for code, col in ((0x2764, RED), (0x2665, RED), (0x1F9E1, ORANGE), (0x1F49B, "FFD23A"), (0x1F49A, GREEN), (0x1F499, "3F86E0"), (0x1F49C, PURPLE), (0x1F5A4, "2B313A"), (0x1F90D, "EDF1F6"), (0x1F90E, BROWN), (0x1FA77, "F58FB0"), (0x1FA75, "7EC8F5"), (0x1FA76, GREY)):
    put(code, heart(col))
put(0x1F494, heart(RED), poly("7A1C18", 52, 24, 40, 42, 54, 52, 42, 68, 50, 92, 48, 70, 62, 50, 48, 40, 58, 22)); put(0x1F495, heart(PINK, 36, 40, 0.68), heart("E8507A", 70, 70, 0.52)); put(0x1F496, heart(PINK), star("FFF3A8", 32, 34, 13, 0.3, 4), star("FFF3A8", 68, 48, 9, 0.3, 4))
put(0x1F497, heart("F9B7CB"), heart(PINK, 50, 52, 0.68), heart("E8507A", 50, 54, 0.38)); put(0x1F493, heart("E8507A", 50, 54, 0.8), arc(PINK, 4, 20, 22, 14, 14, 180, 270), arc(PINK, 4, 80, 22, 14, 14, 270, 360)); put(0x1F498, heart(PINK), line("3E7FC4", 5, 6, 76, 94, 20), poly("3E7FC4", 98, 16, 80, 18, 90, 34))
put(0x1F48B, path("D8324A", "M4 46C20 30 34 20 42 28L50 34L58 28C66 20 80 30 96 46C80 74 64 82 50 82C36 82 20 74 4 46Z"), path(WHITE, "M12 47C30 42 40 48 50 46C60 48 70 42 88 47C70 54 60 52 50 54C40 52 30 54 12 47Z"))


def fingers(*tips, base=(30, 56, 40, 36), w=10):
    """A hand: a palm, and a finger to each tip (from where it begins)."""
    x, y, a, b = base
    return [line(HANDD, w + 3, *t) for t in tips] + [rect(HANDD, x - 1.5, y - 1.5, a + 3, b + 3, 13)] + [line(HAND, w, *t) for t in tips] + [rect(HAND, x, y, a, b, 12)]


open_hand = fingers((34, 62, 24, 26), (44, 60, 41, 14), (55, 60, 58, 14), (66, 62, 75, 26), (34, 80, 12, 58))
put(0x270B, open_hand); put(0x1F44B, moved(open_hand, rot=18), arc("7EA7CC", 3.5, 84, 20, 10, 10, 250, 20), arc("7EA7CC", 3.5, 14, 80, 12, 12, 80, 190)); put(0x1F590, open_hand); put(0x1F596, fingers((34, 62, 20, 28), (44, 60, 34, 14), (56, 60, 66, 14), (66, 62, 80, 28), (34, 80, 12, 60)))
fist = [rect(HANDD, 24, 40, 54, 48, 13), *[rect(HAND, 26, 42 + i * 11.2, 50, 10, 5) for i in range(4)]]
up = [line(HANDD, 17, 40, 48, 46, 14), line(HAND, 13, 40, 52, 46, 15), path(HAND, "M24 52L34 40H60V60H24Z"), *[line(HANDD, 13, 52, 49 + i * 11, 76, 49 + i * 11) for i in range(4)], *[line(HAND, 10, 48, 49 + i * 11, 76, 49 + i * 11) for i in range(4)], rect(HAND, 24, 46, 26, 41, 8), rect("3E7FC4", 6, 46, 16, 44, 3)]
put(0x1F44D, up); put(0x1F44E, moved(up, sy=-1.0)); put(0x270A, fingers((34, 54, 34, 34), (45, 52, 45, 30), (56, 52, 56, 30), (67, 54, 67, 34), base=(26, 48, 48, 42)), line(HANDD, 13, 34, 66, 62, 64), line(HAND, 10, 34, 66, 62, 64)); put(0x1F44A, moved(ICONS[0x270A], sx=1.08))
put(0x270C, fingers((42, 58, 30, 12), (58, 58, 72, 12)), line(HANDD, 13, 34, 72, 58, 70), line(HAND, 10, 34, 72, 58, 70)); put(0x1F91E, fingers((42, 58, 58, 12), (58, 58, 44, 12)), line(HANDD, 13, 34, 72, 58, 70), line(HAND, 10, 34, 72, 58, 70)); put(0x1F918, fingers((35, 58, 28, 16), (66, 58, 74, 16)), line(HANDD, 13, 34, 72, 62, 70), line(HAND, 10, 34, 72, 62, 70))
put(0x1F44C, fingers((46, 60, 46, 16), (58, 60, 64, 18), (67, 64, 80, 30), base=(34, 58, 38, 32)), ring(HANDD, 30, 44, 13, 13), ring(HAND, 30, 44, 13, 10)); put(0x1F919, fingers((67, 62, 86, 34), (34, 70, 10, 48)))
point = fingers((44, 60, 44, 10), base=(28, 50, 44, 40)) + [line(HANDD, 13, 32, 70, 54, 66), line(HAND, 10, 32, 70, 54, 66)]
put((0x261D, 0x1F446), point); put(0x1F447, moved(point, rot=180)); put(0x1F448, moved(point, rot=-90)); put(0x1F449, moved(point, rot=90))
put(0x1F64F, moved(fingers((50, 62, 50, 12), base=(40, 50, 14, 40), w=13), -8), moved(fingers((50, 62, 50, 12), base=(46, 50, 14, 40), w=13), 8), rect("3E7FC4", 28, 82, 44, 16, 4)); put(0x1F44F, moved(open_hand, -10, 6, 0.8, rot=-20), moved(open_hand, 14, 6, 0.8, rot=16), line("F0A830", 4, 20, 10, 26, 20), line("F0A830", 4, 50, 2, 50, 12), line("F0A830", 4, 82, 8, 76, 18))
put(0x1F64C, moved(open_hand, -24, 8, 0.58), moved(open_hand, 24, 8, -0.58, 0.58), line("3E7FC4", 4, 34, 6, 38, 16), line("3E7FC4", 4, 66, 6, 62, 16), line("3E7FC4", 4, 50, 2, 50, 12)); put(0x1F91D, line("3E7FC4", 24, 4, 60, 18, 56), line("57B04A", 24, 96, 60, 82, 56), line(HANDD, 23, 28, 54, 66, 60), line(HAND, 19, 28, 54, 66, 60), line(HANDD, 19, 40, 46, 74, 54), line("FFD48A", 16, 42, 46, 76, 54))
put(0x1F4AA, path(HANDD, "M22 10C34 4 46 10 46 22C46 30 40 32 36 34C34 44 38 52 44 56C56 40 86 44 92 66C96 84 74 94 48 92C22 90 8 74 8 54C8 38 14 20 22 10Z"), path(HAND, "M24 13C34 8 43 13 43 22C43 28 37 29 33 32C30 45 36 56 45 61C56 46 83 48 89 67C92 81 72 91 48 89C25 87 11 72 11 54C11 39 17 21 24 13Z"))
put(0x1F440, *[s for x in (28, 72) for s in (ell(DARK, x, 50, 23, 34), ell(WHITE, x, 50, 19, 30), ell(DARK, x + 6, 54, 9, 13))]); put(0x1F441, path(DARK, "M3 50C22 18 78 18 97 50C78 82 22 82 3 50Z"), path(WHITE, "M9 50C26 24 74 24 91 50C74 76 26 76 9 50Z"), ell("3F86E0", 50, 50, 18), ell(DARK, 50, 50, 9), ell(WHITE, 56, 44, 4))
SKIN = "FFCF8F"


def person(hair, shirt, long=0, extra=()):
    return [path(shirt, "M10 98C12 76 30 70 50 70C70 70 88 76 90 98Z"), *([rect(hair, 20, 20, 60, 62, 26)] if long else []), rect("EDB36F", 42, 60, 16, 16, 6), ell(SKIN, 50, 42, 25, 28), path(hair, "M22 42C20 12 36 6 50 6C64 6 80 12 78 42C74 30 64 24 50 26C36 24 26 30 22 42Z"), ell(INK, 41, 44, 3, 4), ell(INK, 59, 44, 3, 4), arc(INK, 2.8, 50, 52, 8, 7, 25, 155), *extra]


put((0x1F468, 0x1F9D1), person("5A3A22", "3E7FC4")); put(0x1F469, person("5A3A22", "D0506E", 1)); put(0x1F466, person("8A5A34", GREEN)); put(0x1F467, person("8A5A34", ORANGE, 1)); put(0x1F474, person("D8DEE6", "8B96A3")); put(0x1F475, person("D8DEE6", PURPLE, 1)); put(0x1F476, ell("EDB36F", 50, 54, 42, 40), ell(SKIN, 50, 52, 40, 38), arc("8A5A34", 4, 50, 16, 8, 8, 90, 330), ell(INK, 35, 52, 4, 5), ell(INK, 65, 52, 4, 5), arc(INK, 3.4, 50, 64, 9, 7, 25, 155))
put(0x1F477, person("5A3A22", ORANGE, 0, (path("FFD24A", "M20 32C20 8 36 2 50 2C64 2 80 8 80 32Z"), line("F0A830", 6, 16, 32, 84, 32)))); put(0x1F46E, person("2C3E57", "2C4F86", 0, (path("2C4F86", "M18 26C24 8 76 8 82 26L76 34H24Z"), star("FFD24A", 50, 22, 7)))); put(0x1F385, person("F4F7FA", RED, 0, (path("F4F7FA", "M26 48C28 84 72 84 74 48C66 58 34 58 26 48Z"), path(RED, "M22 28C26 0 66 -8 88 20L78 30Z"), line("F4F7FA", 9, 24, 28, 78, 28), ell("F4F7FA", 90, 24, 7))))
put(0x1F464, ell("5F7185", 50, 34, 22, 26), path("5F7185", "M8 94C10 68 30 62 50 62C70 62 90 68 92 94Z")); put(0x1F465, moved(ICONS[0x1F464], 18, -4, 0.8), moved([(c if c != "5F7185" else "3F5166", s) for c, s in ICONS[0x1F464]], -14, 6, 0.86))
put(0x1F5E3, ICONS[0x1F464][0:2], line("3E7FC4", 5, 78, 30, 94, 22), line("3E7FC4", 5, 80, 42, 97, 42)); put(0x1F4A4, line("3E7FC4", 9, 12, 48, 44, 48, 12, 88, 44, 88), line("3E7FC4", 7, 52, 22, 76, 22, 52, 52, 76, 52), line("3E7FC4", 5, 80, 6, 94, 6, 80, 24, 94, 24))

# ---------------------------------------------------------------- animals
section("Animals")


def animal(col, ears, nose="", inner=None, muzzle=None, rim=None):
    rim = rim or col
    out = []
    if ears == "point":
        out += [poly(col, 10, 4, 14, 48, 44, 22), poly(col, 90, 4, 86, 48, 56, 22), poly(inner or PINK, 17, 16, 20, 40, 36, 26), poly(inner or PINK, 83, 16, 80, 40, 64, 26)]
    if ears == "round":
        out += [ell(col, 18, 22, 16), ell(col, 82, 22, 16), ell(inner or PINK, 18, 22, 9), ell(inner or PINK, 82, 22, 9)]
    if ears == "long":
        out += [ell(col, 34, 22, 10, 26, -8), ell(col, 66, 22, 10, 26, 8), ell(inner or PINK, 34, 22, 5, 20, -8), ell(inner or PINK, 66, 22, 5, 20, 8)]
    if ears == "flop":
        out += [ell(inner or BROWN, 12, 42, 13, 28, 12), ell(inner or BROWN, 88, 42, 13, 28, -12)]
    out += [ell(rim, 50, 56, 40, 38)] if ears != "flop" else [ell(col, 50, 52, 38, 42)]
    if muzzle:
        out += [ell(muzzle, 50, 72, 21, 16)]
    out += [ell(DARK, 34, 50, 5, 6), ell(DARK, 66, 50, 5, 6)]
    if nose:
        out += [ell(nose, 50, 65, 7, 5), line(DARK, 2.6, 50, 68, 50, 74), arc(DARK, 2.6, 43, 73, 7, 6, 0, 130), arc(DARK, 2.6, 57, 73, 7, 6, 50, 180)]
    return out


whiskers = [line("8B96A3", 2, 4, 62, 24, 66), line("8B96A3", 2, 4, 76, 24, 72), line("8B96A3", 2, 96, 62, 76, 66), line("8B96A3", 2, 96, 76, 76, 72)]
put(0x1F436, animal("E8C08A", "flop", DARK, "9A6540", "FFF3E0")); put(0x1F431, animal("F5B04A", "point", "E8607A", None, "FFF0D8"), whiskers); put(0x1F42D, animal("B8C4D0", "round", "E8607A", None, "E8EEF4"), whiskers); put(0x1F439, animal("E8B070", "round", "E8607A", None, WHITE)); put(0x1F430, animal("E6EAF0", "long", "E8607A", None, WHITE))
put(0x1F98A, animal("EE7A2B", "point", DARK, "5A2E14", WHITE)); put(0x1F43B, animal("9A6540", "round", DARK, "D8A878", "D8A878")); put(0x1F43C, animal("F4F7FA", "round", DARK, "2B313A"), [ell("2B313A", 18, 22, 16), ell("2B313A", 82, 22, 16), ell("2B313A", 33, 51, 11, 13, 25), ell("2B313A", 67, 51, 11, 13, -25), ell(WHITE, 35, 50, 4), ell(WHITE, 65, 50, 4)])
put(0x1F428, animal("A9B4C0", "round", "", "D8DEE6"), ell("39424E", 50, 62, 8, 13)); put(0x1F42F, animal("F5A03A", "round", "E8607A", "FFF0D8", "FFF6E8"), *[line(DARK, 4, *t) for t in ((50, 20, 50, 34), (40, 22, 42, 33), (60, 22, 58, 33), (12, 58, 24, 60), (88, 58, 76, 60), (14, 70, 25, 69), (86, 70, 75, 69))])
put(0x1F981, star("B8661E", 50, 52, 50, 0.84, 14), ell("F5B84A", 50, 54, 34, 34), animal("F5B84A", "none", DARK, None, "FFF0D8")[0:0], ell("FFF0D8", 50, 70, 18, 13), ell(DARK, 37, 48, 4.5, 5.5), ell(DARK, 63, 48, 4.5, 5.5), ell(DARK, 50, 63, 7, 5), arc(DARK, 2.6, 43, 71, 7, 6, 0, 130), arc(DARK, 2.6, 57, 71, 7, 6, 50, 180))
put(0x1F42E, ell("9A6540", 12, 36, 14, 8, 20), ell("9A6540", 88, 36, 14, 8, -20), path("D8C8A8", "M24 24C16 18 16 8 20 4C22 14 30 16 34 20Z"), path("D8C8A8", "M76 24C84 18 84 8 80 4C78 14 70 16 66 20Z"), ell("F4F7FA", 50, 50, 32, 40), ell("5A4030", 34, 36, 13, 17, 15), ell("F2B8B0", 50, 76, 27, 18), ell(DARK, 36, 44, 4.5, 5.5), ell(DARK, 64, 44, 4.5, 5.5), ell("B0706A", 41, 76, 4, 5), ell("B0706A", 59, 76, 4, 5))
put(0x1F437, poly("F090A8", 12, 12, 18, 42, 42, 22), poly("F090A8", 88, 12, 82, 42, 58, 22), ell("F9B0C0", 50, 54, 42, 38), ell("F090A8", 50, 64, 19, 14), ell("A84860", 43, 64, 4, 6), ell("A84860", 57, 64, 4, 6), ell(DARK, 30, 46, 4.5, 5.5), ell(DARK, 70, 46, 4.5, 5.5))
put(0x1F438, ell("6BBF4A", 28, 26, 16), ell("6BBF4A", 72, 26, 16), ell("6BBF4A", 50, 58, 44, 34), ell(WHITE, 28, 26, 10), ell(WHITE, 72, 26, 10), ell(DARK, 28, 27, 5.5), ell(DARK, 72, 27, 5.5), arc("2E6B1C", 4, 50, 56, 28, 16, 15, 165)); put(0x1F435, ell("9A6540", 12, 50, 11, 13), ell("9A6540", 88, 50, 11, 13), ell(SKIN, 12, 50, 6, 8), ell(SKIN, 88, 50, 6, 8), ell("9A6540", 50, 48, 38, 42), ell(SKIN, 36, 44, 15, 16), ell(SKIN, 64, 44, 15, 16), ell(SKIN, 50, 68, 26, 20), ell(DARK, 37, 45, 4.5, 6), ell(DARK, 63, 45, 4.5, 6), arc("7A3B1D", 3.4, 50, 66, 14, 10, 20, 160), ell("7A3B1D", 46, 60, 2), ell("7A3B1D", 54, 60, 2))
put(0x1F648, ICONS[0x1F435], line("7A4A2C", 19, 14, 90, 36, 44), line("7A4A2C", 19, 86, 90, 64, 44), ell("9A6540", 38, 44, 12, 11), ell("9A6540", 62, 44, 12, 11)); put(0x1F649, ICONS[0x1F435], line("7A4A2C", 17, 22, 94, 12, 52), line("7A4A2C", 17, 78, 94, 88, 52)); put(0x1F64A, ICONS[0x1F435], line("7A4A2C", 17, 12, 92, 42, 70), line("7A4A2C", 17, 88, 92, 58, 70), ell("9A6540", 50, 70, 17, 10))
put(0x1F414, path(RED, "M34 20C30 4 44 6 46 14C48 0 62 4 60 16C70 12 72 24 64 28Z"), ell("F4F7FA", 50, 56, 36, 38), poly("F5A03A", 38, 52, 62, 52, 50, 68), ell(RED, 50, 74, 6, 9), ell(DARK, 34, 46, 4.5, 5.5), ell(DARK, 66, 46, 4.5, 5.5)); put((0x1F425, 0x1F424), ell("F0B828", 50, 54, 40, 40), ell("FFD84A", 50, 50, 38, 38), poly("F08A2E", 38, 54, 62, 54, 50, 66), ell(DARK, 34, 44, 4.5, 5.5), ell(DARK, 66, 44, 4.5, 5.5), line("F08A2E", 5, 38, 92, 38, 98), line("F08A2E", 5, 62, 92, 62, 98))
put(0x1F427, ell("2B3A4E", 50, 52, 40, 44), ell("F4F7FA", 34, 46, 14, 17), ell("F4F7FA", 66, 46, 14, 17), ell("F4F7FA", 50, 72, 24, 22), poly("F5A03A", 40, 54, 60, 54, 50, 66), ell(DARK, 37, 46, 4.5, 5.5), ell(DARK, 63, 46, 4.5, 5.5)); put(0x1F426, path("3F86E0", "M8 46C10 20 40 8 60 20C80 28 84 54 98 70C74 72 74 88 44 88C20 86 10 66 8 46Z"), path("2C66B8", "M40 50C56 44 76 56 84 72C66 78 46 76 40 50Z"), ell(WHITE, 32, 38, 7), ell(DARK, 31, 38, 3.8), poly("F5A03A", 10, 40, 10, 54, -2, 50))
put(0x1F989, poly("7A4A2C", 14, 6, 20, 40, 44, 16), poly("7A4A2C", 86, 6, 80, 40, 56, 16), ell("9A6540", 50, 54, 40, 42), ell("F0DDC0", 32, 42, 17), ell("F0DDC0", 68, 42, 17), ell("F5A03A", 32, 42, 11), ell("F5A03A", 68, 42, 11), ell(DARK, 32, 42, 6), ell(DARK, 68, 42, 6), poly("F5A03A", 43, 54, 57, 54, 50, 68)); put(0x1F984, path("F4F7FA", "M26 94C24 70 14 74 8 66C4 58 18 44 30 30C44 14 76 16 86 44C92 64 88 84 86 94Z"), poly("F5C04A", 34, 28, 26, -2, 48, 20), path(PURPLE, "M46 18C66 4 98 20 96 60C96 76 90 86 84 94C88 70 78 44 46 18Z"), path(PINK, "M60 20C84 26 88 56 84 84C80 58 74 38 60 20Z"), ell(DARK, 38, 48, 4, 5.5))
put(0x1F41D, ell("CFE6F7", 38, 24, 14, 20, -20), ell("CFE6F7", 62, 24, 14, 20, 20), ell("FFD24A", 50, 60, 40, 27), *[rect("2B313A", x, 36, 9, 48, 3) for x in (34, 52, 70)], ell(DARK, 20, 56, 4), line(DARK, 3, 18, 36, 24, 44)); put(0x1F98B, ell("3F86E0", 26, 34, 24, 24, 30), ell("3F86E0", 74, 34, 24, 24, -30), ell("7EC8F5", 30, 70, 17, 19), ell("7EC8F5", 70, 70, 17, 19), ell("CFE6F7", 26, 34, 10), ell("CFE6F7", 74, 34, 10), rect("2B313A", 46, 22, 8, 62, 4), line(DARK, 2.6, 48, 24, 38, 8), line(DARK, 2.6, 52, 24, 62, 8))
put(0x1F41E, ell(DARK, 50, 20, 18, 14), ell("DC3A30", 50, 56, 40, 40), line(DARK, 4, 50, 18, 50, 96), *[ell(DARK, x, y, 7) for x, y in ((30, 42), (70, 42), (26, 66), (74, 66), (38, 82), (62, 82))]); put(0x1F41B, *[ell("6BBF4A" if i % 2 else "57A63A", 84 - i * 15, 66 - (12 if i % 2 else 0), 13) for i in range(5)], ell("8AD468", 20, 52, 17), ell(DARK, 16, 50, 3.4), line(DARK, 2.6, 18, 36, 12, 24))
put(0x1F40C, path("D8B070", "M4 88C4 70 6 58 12 50L18 34L22 50C24 66 34 76 60 76H92C92 86 86 90 78 90H10Z"), ell("9A6540", 60, 50, 32), ring("C48A54", 60, 50, 20, 6), ell("C48A54", 60, 50, 8)); put(0x1F422, ell("7CB85A", 86, 50, 13, 11), rect("7CB85A", 18, 66, 14, 20, 6), rect("7CB85A", 62, 66, 14, 20, 6), path("3F7D3A", "M6 70C6 36 24 22 46 22C68 22 84 38 84 70Z"), poly("6BA84A", 36, 34, 54, 34, 62, 50, 45, 62, 28, 50), ell(DARK, 90, 47, 3))
put(0x1F40D, line("57A63A", 14, 84, 82, 24, 82, 16, 70, 26, 60, 70, 60, 82, 48, 72, 36, 40, 36, 30, 26, 36, 14, 56, 14), line("8AD468", 4, 30, 82, 78, 82), ell("57A63A", 60, 15, 14, 10), ell(DARK, 63, 12, 3), line(RED, 2.4, 73, 16, 86, 18)); put(0x1F419, ell("D8607A", 50, 38, 32, 32), *[line("D8607A", 11, 50 + dx, 60, 50 + dx * 1.9, 78, 50 + dx * 1.6, 92) for dx in (-24, -9, 9, 24)], ell(WHITE, 39, 40, 7), ell(WHITE, 61, 40, 7), ell(DARK, 39, 41, 3.8), ell(DARK, 61, 41, 3.8), arc("7A2038", 3, 50, 50, 8, 7, 20, 160))
fish = lambda a, b: [poly(b, 70, 50, 98, 24, 98, 76), path(a, "M4 52C18 22 60 20 80 50C60 82 18 80 4 52Z"), path(b, "M40 28C46 10 60 14 62 32Z"), ell(WHITE, 22, 46, 6), ell(DARK, 21, 46, 3.4), arc(b, 3, 34, 52, 8, 16, -70, 70)]
put(0x1F41F, fish("6FA8DC", "3E7FC4")); put(0x1F420, fish("FFC83A", "F08A2E"), line("3E7FC4", 5, 50, 32, 50, 70), line("3E7FC4", 5, 64, 38, 64, 63)); put(0x1F988, path("7D92A6", "M2 58C20 34 40 30 48 28L58 6L68 32C82 38 90 32 98 22C96 46 98 58 92 74C82 60 70 66 50 70C30 72 12 70 2 58Z"), path("E4EBF2", "M4 60C20 60 40 64 60 58C46 72 14 74 4 60Z"), ell(DARK, 22, 48, 3.4))
put((0x1F433, 0x1F40B), path("4A90D0", "M6 60C6 34 28 28 48 32C70 36 72 56 84 50C92 46 88 34 80 28C92 28 98 34 98 44C98 78 70 92 44 90C20 88 6 78 6 60Z"), path("CFE6F7", "M8 68C24 76 44 78 60 74C46 90 14 88 8 68Z"), ell(DARK, 26, 56, 3.8), arc("7EC8F5", 4, 34, 22, 9, 12, 180, 300), arc("7EC8F5", 4, 50, 22, 9, 12, 240, 360)); put(0x1F42C, path("4A90D0", "M2 56C8 48 14 46 20 40C34 22 58 22 62 26L74 14L74 34C86 46 90 62 98 80L84 78L72 88C72 76 66 66 54 62C40 62 24 64 2 56Z"), ell(DARK, 28, 44, 3.4))
put(0x1F577, *[line("2B313A", 4, 50, 54, 50 + s * 26, 54 - dy, 50 + s * 44, 54 - dy + 22) for s in (-1, 1) for dy in (34, 14, -8, -24)], ell("2B313A", 50, 62, 22, 25), ell("3F4854", 50, 36, 13, 12), ell(RED, 45, 34, 2.8), ell(RED, 55, 34, 2.8)); put(0x1F43E, *[ell("7A4A2C", *t) for t in ((50, 70, 24, 20), (18, 46, 10, 13), (38, 26, 10, 14), (62, 26, 10, 14), (82, 46, 10, 13))])

# ---------------------------------------------------------------- plants, weather, sky
section("Nature")
put(0x1F335, rect("4E9A4A", 38, 6, 24, 90, 12), line("4E9A4A", 15, 14, 34, 14, 56, 44, 60), line("4E9A4A", 15, 86, 26, 86, 46, 56, 50), *[line("9AD08A", 2.4, x, 16, x, 88) for x in (45, 55)]); put(0x1F332, rect("7A4A2C", 43, 80, 14, 18), poly("2F7D3A", 50, 2, 80, 38, 20, 38), poly("358A42", 50, 22, 88, 62, 12, 62), poly("3E984C", 50, 44, 94, 84, 6, 84)); put(0x1F384, ICONS[0x1F332], star("FFD24A", 50, 6, 12), *[ell(c, x, y, 5) for c, x, y in ((RED, 38, 34), ("FFD24A", 58, 50), (BLUE, 34, 60), (RED, 66, 72), ("FFD24A", 30, 78), (BLUE, 50, 76))])
put(0x1F333, rect("7A4A2C", 42, 60, 16, 38, 3), ell("4E9A3A", 50, 38, 40, 34), ell("62B04A", 40, 30, 20, 16)); put(0x1F334, path("9A6540", "M44 98C52 72 50 48 44 32L56 32C62 52 62 76 58 98Z"), *[path("3E984C", f"M50 32C{50 + s * 20} {a} {50 + s * 40} {b} {50 + s * 48} {c}C{50 + s * 30} {c - 6} {50 + s * 16} {b + 4} 50 32Z") for s in (-1, 1) for a, b, c in ((4, 8, 24), (20, 30, 52))]); put((0x1F331, 0x1F33F), line("57A63A", 6, 50, 96, 50, 46), path("6BBF4A", "M50 56C24 60 10 44 8 22C34 20 50 32 50 56Z"), path("57A63A", "M50 48C74 50 90 36 92 14C66 12 50 26 50 48Z"))
put(0x1F340, line("3E8A3A", 5, 50, 52, 62, 96), *[s for r in (0, 90, 180, 270) for s in moved([heart("57B04A", 50, 26, 0.48)], rot=r)]); put(0x2618, line("3E8A3A", 5, 50, 52, 60, 96), *[s for r in (0, 115, 245) for s in moved([heart("57B04A", 50, 26, 0.5)], rot=r)]); leaf = lambda a, b: [path(a, "M50 4L60 24L76 16L72 40L96 40L80 58L86 66L56 70L50 80L44 70L14 66L20 58L4 40L28 40L24 16L40 24Z"), line(b, 4, 50, 30, 50, 98), line(b, 2.6, 50, 58, 30, 46), line(b, 2.6, 50, 58, 70, 46)]
put(0x1F341, leaf("E0503A", "A8301E")); put(0x1F342, leaf("D88A3A", "8A5A24")); put(0x1F337, line("57A63A", 6, 50, 96, 50, 50), path("6BBF4A", "M50 92C34 90 24 76 24 56C40 62 50 74 50 92Z"), path("E8607A", "M24 12C32 14 36 18 40 22L50 6L60 22C64 18 68 14 76 12C80 40 70 56 50 56C30 56 20 40 24 12Z")); put(0x1F339, line("3E8A3A", 6, 50, 98, 50, 48), path("57A63A", "M50 84C36 86 24 78 20 64C36 62 48 68 50 84Z"), ell("D8283A", 50, 32, 28, 28), ring("9A1428", 50, 30, 15, 4), ell("9A1428", 50, 30, 5), path("B81C30", "M24 34C34 56 66 56 76 34C76 54 62 62 50 62C38 62 24 54 24 34Z"))
flower = lambda petal, mid, n=5, r=17: [*[ell(petal, 50 + 26 * math.cos(math.radians(a * 360 / n - 90)), 50 + 26 * math.sin(math.radians(a * 360 / n - 90)), r) for a in range(n)], ell(mid, 50, 50, 14)]
put(0x1F338, flower("F9B0C8", "E8607A")); put(0x1F33C, flower("FFD84A", "F08A2E", 6, 15)); put(0x1F33A, flower("E8453C", "FFD24A")); put(0x1F33B, star("FFC22E", 50, 48, 46, 0.66, 14), ell("7A4A2C", 50, 48, 22), ell("5A3218", 50, 48, 14)); put(0x1F490, moved(flower("F9B0C8", "E8607A"), -18, -16, 0.55), moved(flower("FFD84A", "F08A2E"), 18, -18, 0.55), moved(flower("E8453C", "FFD24A"), 0, 2, 0.6), poly("8AD468", 26, 58, 74, 58, 60, 98, 40, 98), line("E8607A", 6, 36, 78, 64, 78))
sun = lambda r=24: [star("FFB52E", 50, 50, 48, 0.68, 12), ell("FFD84A", 50, 50, r + 6)]
cloud = lambda col="DDE8F2", rim="B4C6D8": [ell(rim, 30, 62, 24, 20), ell(rim, 54, 44, 26, 26), ell(rim, 76, 62, 20, 20), rect(rim, 24, 60, 54, 22, 10), ell(col, 30, 60, 22, 18), ell(col, 54, 44, 24, 24), ell(col, 75, 60, 18, 18), rect(col, 26, 58, 50, 21, 9)]
drops = [line(BLUE, 5, 32, 84, 28, 94), line(BLUE, 5, 52, 84, 48, 94), line(BLUE, 5, 72, 84, 68, 94)]
put(0x2600, sun()); put(0x1F31E, sun(), ell(INK, 40, 46, 3.4, 4.6), ell(INK, 60, 46, 3.4, 4.6), arc(INK, 3, 50, 52, 12, 9, 25, 155)); put(0x2601, cloud()); put((0x26C5, 0x1F324, 0x1F325), moved(sun(), 14, -14, 0.8), moved(cloud(), -6, 12, 0.86)); put((0x1F327, 0x1F326), moved(cloud("C0CEDC", "95A8BB"), 0, -8), drops); put(0x1F328, moved(cloud(), 0, -8), *[ell("7EC8F5", x, 90, 5) for x in (30, 50, 70)]); bolt = lambda dx=0, dy=0, s=1.0: moved([poly("FFC22E", 58, 2, 18, 56, 44, 56, 36, 98, 82, 38, 54, 38)], dx, dy, s)
put(0x26A1, bolt()); put(0x1F329, moved(cloud("C0CEDC", "95A8BB"), 0, -8), bolt(0, 26, 0.5)); put(0x26C8, moved(cloud("AEBECD", "8496A8"), 0, -8), bolt(4, 26, 0.5), drops[0], drops[2]); put(0x2744, *[s for r in range(0, 180, 60) for s in moved([line("5BB0EC", 6, 50, 4, 50, 96), line("5BB0EC", 5, 38, 14, 50, 26, 62, 14), line("5BB0EC", 5, 38, 86, 50, 74, 62, 86)], rot=r)])
put((0x26C4, 0x2603), ell("DDE8F2", 50, 70, 30, 27), ell("EEF4FA", 50, 34, 21), rect("2B313A", 34, 2, 32, 16, 2), line("2B313A", 6, 28, 18, 72, 18), ell(DARK, 43, 32, 2.8), ell(DARK, 57, 32, 2.8), poly(ORANGE, 48, 36, 48, 42, 66, 41), *[ell(DARK, 50, y, 2.8) for y in (62, 72, 82)], line("8A5A34", 4, 24, 62, 6, 48), line("8A5A34", 4, 76, 62, 94, 48), line(RED, 7, 34, 52, 66, 52)); put(0x1F525, path("F06A24", "M50 2C56 22 84 34 84 64C84 84 68 98 50 98C32 98 16 84 16 64C16 48 26 40 30 26C36 32 38 38 38 44C46 34 50 18 50 2Z"), path("FFC22E", "M52 40C56 54 70 58 70 74C70 88 60 96 50 96C40 96 30 88 30 74C30 64 36 60 40 52C44 56 44 60 44 64C50 58 52 50 52 40Z"))
put(0x1F4A7, tear(50, 54, 3.4)); put(0x1F4A6, tear(28, 40, 1.8), tear(70, 30, 1.6), tear(56, 72, 2.0)); put(0x1F30A, path("3E90DC", "M2 96V60C10 24 44 4 76 18C64 20 58 32 66 42C76 52 90 48 98 40V96Z"), path("CFE6F7", "M76 18C56 14 34 22 24 40C40 28 52 28 60 34C58 26 66 20 76 18Z"), arc("8CC8F5", 4, 50, 70, 30, 12, 10, 170)); put(0x1F308, *[(c, arc(c, 7.6, 50, 80, r, r, 180, 360)[1]) for c, r in ((RED, 44), (ORANGE, 37), ("FFD23A", 30), (GREEN, 23), ("3F86E0", 16))], ell("EEF4FA", 12, 82, 12, 9), ell("EEF4FA", 88, 82, 12, 9))
umbrella = [path(PURPLE, "M4 52C6 22 28 8 50 8C72 8 94 22 96 52C88 44 78 44 72 52C66 44 56 44 50 52C44 44 34 44 28 52C22 44 12 44 4 52Z"), line("7A4A2C", 5, 50, 46, 50, 84), arc("7A4A2C", 5, 58, 84, 8, 9, 0, 180)]
put((0x2602, 0x1F302), umbrella); put(0x2614, umbrella, tear(20, 74, .9), tear(80, 74, .9), tear(34, 90, .8)); moon = [path("FFD24A", "M62 4C34 8 16 28 16 52C16 78 36 96 62 96C72 96 80 92 86 86C60 86 42 70 42 48C42 28 50 12 62 4Z")]
put((0x1F319, 0x263D), moon); put((0x1F31B, 0x1F31C), moon, ell(INK, 32, 48, 3), arc(INK, 3, 38, 62, 8, 6, 60, 170)); put((0x2B50, 0x1F7CA), star("F5B52E", 50, 53, 49), star("FFD84A", 50, 53, 42)); put(0x1F31F, star("FFD84A", 50, 54, 40), *[line("FFB52E", 4, 50 + 40 * math.cos(math.radians(a)), 54 + 40 * math.sin(math.radians(a)), 50 + 47 * math.cos(math.radians(a)), 54 + 47 * math.sin(math.radians(a))) for a in (-54, 18, 90, 162, 234)]); put(0x2728, star("FFC83A", 42, 56, 40, 0.32, 4), star("FFC83A", 82, 20, 18, 0.32, 4), star("FFC83A", 16, 16, 13, 0.32, 4)); put(0x1F4AB, star("FFD24A", 34, 34, 28), arc("F5B52E", 6, 46, 44, 44, 44, 10, 100), arc("F5B52E", 5, 44, 42, 28, 28, 20, 85))
earth = lambda *land: [ell("3E90DC", 50, 50, 46), *[path("57B04A", d) for d in land]]
put(0x1F30D, earth("M36 8C52 6 66 12 72 20L60 26L50 22L38 28L34 40L52 38L66 50L60 66L54 84L46 80L44 62L30 52L24 34Z", "M78 34L92 40L90 58L80 52Z")); put(0x1F30E, earth("M20 18L46 8L56 18L44 26L48 34L34 42L38 52L24 46L12 32Z", "M44 54L64 58L72 68L58 84L52 94L46 78Z")); put(0x1F30F, earth("M28 14L60 6L82 18L88 36L70 40L62 56L52 42L38 40L26 26Z", "M64 66L84 62L84 78L68 80Z")); put(0x1F310, ring("3E7FC4", 50, 50, 42, 6), line("3E7FC4", 4, 8, 50, 92, 50), arc("3E7FC4", 4, 50, 50, 18, 42, 0, 360), arc("3E7FC4", 4, 50, 12, 34, 16, 20, 160), arc("3E7FC4", 4, 50, 88, 34, 16, 200, 340))
put(0x1FA90, ell("E8B060", 50, 50, 28), path("C88A3C", "M24 58C40 64 62 60 76 48L78 52C66 66 40 72 26 64Z"), arc("8A6BC0", 6, 50, 50, 46, 15, 150, 395)); put(0x1F30B, poly("7A5A44", 34, 40, 66, 40, 98, 96, 2, 96), path(RED, "M34 40H66L62 62L54 52L48 74L42 52L38 58Z"), ell("AEB8C4", 40, 20, 14, 11), ell("AEB8C4", 58, 14, 15, 12))

# ---------------------------------------------------------------- food
section("Food")
stem = [path("6BBF4A", "M52 22C56 8 70 4 80 8C78 20 66 26 52 22Z"), line("7A4A2C", 4.5, 50, 28, 46, 10)]
apple = lambda a: [path(a, "M50 28C34 14 6 24 8 54C10 80 28 98 40 96C46 94 54 94 60 96C72 98 90 80 92 54C94 24 66 14 50 28Z"), ell("FFFFFF", 26, 46, 5, 10, 20), *stem]
put(0x1F34E, apple("DC3A30")); put(0x1F34F, apple("8CC63F")); put(0x1F350, path("C4D63F", "M50 16C62 16 62 34 68 46C76 58 84 66 80 80C76 94 62 98 50 98C38 98 24 94 20 80C16 66 24 58 32 46C38 34 38 16 50 16Z"), line("7A4A2C", 4.5, 50, 20, 56, 4)); put(0x1F34A, ell("F58B2E", 50, 56, 42, 40), ell("FFB060", 34, 40, 9, 6, -30), path("57B04A", "M50 18C56 4 74 4 82 10C76 22 62 24 50 18Z")); put(0x1F34B, ell("FFD83A", 50, 52, 44, 32, -25), ell("FFD83A", 90, 30, 9, 7, -25), ell("FFF0A0", 38, 44, 10, 6, -30)); put(0x1F34C, path("FFD83A", "M18 12C20 46 44 78 90 78C94 84 90 90 84 92C40 100 6 60 10 14Z"), line("7A5A24", 7, 14, 12, 16, 6), line("E0B020", 3, 20, 30, 44, 74, 84, 84))
put(0x1F349, path("3E984C", "M2 30H98C98 66 78 90 50 90C22 90 2 66 2 30Z"), path("E8F5D0", "M9 30H91C91 62 74 83 50 83C26 83 9 62 9 30Z"), path("E8453C", "M14 30H86C86 58 70 77 50 77C30 77 14 58 14 30Z"), *[ell(DARK, x, y, 2.6, 4) for x, y in ((32, 42), (50, 42), (68, 42), (40, 57), (60, 57), (50, 69))]); put(0x1F347, line("6B8A2C", 5, 50, 20, 54, 4), *[ell("8A4FC0" if (i + j) % 2 else "7440A8", 50 + (i - (3 - j) / 2) * 21, 30 + j * 18, 12) for j in range(4) for i in range(4 - j)], path("6BBF4A", "M52 18C62 4 80 8 86 18C74 26 62 26 52 18Z"))
put(0x1F353, path("E0304A", "M50 24C70 14 92 24 88 46C84 72 62 98 50 98C38 98 16 72 12 46C8 24 30 14 50 24Z"), *[ell("FFD98A", x, y, 2.2, 3.4) for x, y in ((32, 44), (50, 40), (68, 44), (40, 58), (60, 58), (50, 74), (30, 60), (70, 60))], poly("57B04A", 24, 20, 40, 22, 50, 6, 60, 22, 76, 20, 64, 32, 50, 28, 36, 32)); put(0x1F352, line("57A63A", 4, 30, 66, 48, 14, 72, 58), path("6BBF4A", "M48 14C60 2 80 6 88 16C74 24 58 24 48 14Z"), ell("D8283A", 28, 74, 20), ell("D8283A", 74, 68, 20), ell("FF9AA0", 22, 68, 4, 6, 30), ell("FF9AA0", 68, 62, 4, 6, 30)); put(0x1F351, path("FFB07A", "M50 24C24 14 6 36 10 60C14 82 32 96 50 96C68 96 86 82 90 60C94 36 76 14 50 24Z"), arc("E88450", 4, 74, 58, 32, 40, 150, 215), path("57B04A", "M50 24C52 8 72 2 84 8C78 22 64 28 50 24Z"))
put(0x1F34D, ell("F0A82E", 50, 66, 27, 32), *[line("C47C1C", 2.6, 26, y, 74, y + 14) for y in (46, 58, 70)], *[line("C47C1C", 2.6, 74, y, 26, y + 14) for y in (46, 58, 70)], poly("57B04A", 50, 40, 28, 30, 38, 28, 28, 10, 42, 20, 50, 0, 58, 20, 72, 10, 62, 28, 72, 30)); put(0x1F95D, ell("8A6A3C", 50, 50, 44, 40), ell("8CC63F", 50, 50, 38, 34), ell("F4F7D8", 50, 50, 13, 11), *[ell(DARK, 50 + 21 * math.cos(math.radians(a)), 50 + 18 * math.sin(math.radians(a)), 2.2, 3) for a in range(0, 360, 36)]); put(0x1F345, ell("E0402E", 50, 58, 44, 38), ell("FF9A88", 30, 46, 8, 5, -30), star("57A63A", 50, 26, 22, 0.35)); put(0x1F346, path("7A3FA0", "M66 22C84 34 70 60 58 78C46 96 20 100 12 84C6 70 28 62 40 46C50 32 54 18 66 22Z"), path("57A63A", "M52 28C56 12 70 10 84 4C90 16 84 30 78 44C70 32 62 28 52 28Z"))
put(0x1F955, path("F58B2E", "M62 24C76 26 80 38 74 46C58 66 34 86 6 96C14 66 34 40 52 26Z"), line("D06A18", 3, 46, 44, 54, 50), line("D06A18", 3, 32, 62, 40, 68), line("57A63A", 7, 68, 30, 72, 6), line("57A63A", 7, 70, 32, 94, 28), line("6BBF4A", 7, 69, 31, 88, 12)); put(0x1F33D, ell("FFD23A", 50, 44, 20, 42), *[line("E0A820", 2, 32, y, 68, y) for y in range(16, 78, 9)], line("E0A820", 2, 44, 6, 44, 80), line("E0A820", 2, 56, 6, 56, 80), path("6BBF4A", "M50 98C24 90 16 62 24 38C40 52 50 72 50 98Z"), path("57A63A", "M50 98C76 90 84 62 76 38C60 52 50 72 50 98Z"))
put(0x1F35E, path("B87333", "M8 38C2 18 24 12 50 12C76 12 98 18 92 38C92 44 88 46 86 48V88H14V48C12 46 8 44 8 38Z"), path("F5D49A", "M15 38C10 22 28 18 50 18C72 18 90 22 85 38C84 42 80 44 80 46V82H20V46C20 44 16 42 15 38Z")); put(0x1F9C0, poly("F0A828", 4, 52, 96, 52, 96, 90, 4, 90), path("FFD24A", "M4 52L70 16C86 20 96 34 96 52Z"), ell("D88A18", 28, 72, 8), ell("D88A18", 60, 66, 6), ell("D88A18", 78, 80, 7)); put((0x1F373, 0x1F95A), path("F4F7FA", "M14 44C10 18 46 6 62 18C80 12 98 36 88 56C94 80 64 96 46 84C22 92 2 68 14 44Z"), ell("FFB52E", 50, 50, 18), ell("FFE08A", 44, 44, 5)); put(0x1F354, path("D88A3A", "M8 44C8 20 26 10 50 10C74 10 92 20 92 44Z"), *[ell("FFE8C0", x, y, 2.4, 3.4) for x, y in ((32, 26), (50, 20), (68, 26), (42, 34), (60, 34))], line("57B04A", 8, 10, 52, 90, 52), rect("7A3B1D", 8, 56, 84, 14, 6), poly("FFC22E", 20, 56, 80, 56, 62, 68), path("D88A3A", "M8 74H92C92 88 84 92 76 92H24C16 92 8 88 8 74Z"))
put(0x1F35F, *[rect("FFD23A" if i % 2 else "F5BC20", 20 + i * 8, 8 + (i * 7) % 13, 7, 50) for i in range(8)], path("DC3A30", "M14 44C30 56 70 56 86 44L78 96H22Z")); put(0x1F355, path("D8963A", "M4 18C32 2 68 2 96 18L92 28H8Z"), poly("FFCB4A", 9, 26, 91, 26, 50, 98), *[ell("D83A2C", x, y, 8) for x, y in ((34, 38), (62, 40), (50, 64))]); put(0x1F32D, line("E8B060", 32, 22, 70, 78, 40), line("C8502E", 17, 14, 70, 86, 34), line("FFD23A", 4, 22, 68, 34, 56, 44, 60, 54, 46, 64, 50, 76, 36)); put(0x1F37F, *[ell("FFF3C8", x, y, 11) for x, y in ((26, 28), (44, 20), (62, 22), (78, 30), (36, 34), (56, 34))], poly("DC3A30", 12, 38, 88, 38, 78, 96, 22, 96), poly(WHITE, 29, 38, 42, 38, 44, 96, 35, 96), poly(WHITE, 58, 38, 71, 38, 65, 96, 56, 96))
put(0x1F369, ell("D8964A", 50, 52, 46, 42), ell("F58FB0", 50, 48, 41, 36), *[line(c, 4, x, y, x + 6, y + 3) for c, x, y in ((BLUE, 22, 40), ("FFD24A", 40, 20), (WHITE, 66, 24), (GREEN, 78, 46), (BLUE, 62, 70), ("FFD24A", 28, 64))], ell("D8964A", 50, 50, 16, 13), ell("8A5A2C", 50, 52, 12, 9)); put(0x1F36A, ell("D8A05A", 50, 50, 44), *[ell("6B3E1E", x, y, r) for x, y, r in ((34, 32, 7), (62, 28, 6), (70, 54, 7), (44, 58, 7), (28, 62, 5), (56, 78, 6))]); cake = [rect("F9D0DC", 10, 48, 80, 44, 8), path("E8607A", "M10 56C10 44 16 44 24 44H76C84 44 90 44 90 56C84 66 76 66 70 56C64 66 56 66 50 56C44 66 36 66 30 56C24 66 16 66 10 56Z")]
put(0x1F382, cake, *[s for x in (28, 50, 72) for s in (rect("7EC8F5", x - 3, 24, 6, 22), tear(x, 16, 0.8, "FFB52E"))]); put(0x1F370, path("F5D49A", "M6 50L78 22C90 28 96 38 96 50V88H6Z"), path("FFF3F6", "M6 50L78 22C90 28 96 38 96 50Z"), rect("E8607A", 6, 64, 90, 8), ell("D8283A", 66, 22, 11)); put(0x1F36B, rect("5A2E14", 18, 6, 64, 60, 4), *[rect("7A4422", 23 + i * 19, 11 + j * 18, 16, 15, 2) for i in range(3) for j in range(3)], rect("DC3A30", 14, 46, 72, 50, 4), rect("FFD24A", 14, 60, 72, 14)); put(0x1F36C, poly("E8607A", 24, 50, 2, 28, 2, 72), poly("E8607A", 76, 50, 98, 28, 98, 72), ell("F58FB0", 50, 50, 28), arc(WHITE, 5, 50, 50, 16, 16, 200, 330)); put(0x1F36D, line("D8DEE6", 6, 50, 60, 50, 98), ell("E8607A", 50, 34, 32), arc(WHITE, 5, 50, 34, 21, 21, 0, 270), arc(WHITE, 5, 50, 34, 10, 10, 90, 330))
put(0x1F366, poly("D8963A", 28, 54, 72, 54, 50, 98), line("A86A1E", 2, 36, 60, 56, 84), line("A86A1E", 2, 64, 60, 44, 84), ell("FFF0D8", 50, 46, 26, 13), ell("FFF6E8", 50, 32, 20, 12), path("FFFAF0", "M34 24C36 10 46 14 48 0C60 6 66 14 66 24Z")); put(0x1F368, path("7EC8F5", "M10 52H90C90 76 70 84 58 86V92H72V98H28V92H42V86C30 84 10 76 10 52Z"), ell("F9B0C8", 34, 38, 20), ell("FFF0C8", 64, 38, 20), ell("D8283A", 50, 14, 8)); mug = [path("F4F7FA", "M14 34H74V74C74 86 66 92 56 92H32C22 92 14 86 14 74Z"), arc("F4F7FA", 8, 76, 54, 14, 14, -90, 90), ell("6B3E1E", 44, 36, 30, 7)]
put(0x2615, mug, *[line("AEB8C4", 4, x, 24, x + 4, 16, x, 8) for x in (32, 46, 60)]); put(0x1F375, path("7CB87A", "M12 44H88C88 70 76 84 64 88H36C24 84 12 70 12 44Z"), ell("C4DC8A", 50, 44, 38, 9), *[line("AEB8C4", 4, x, 32, x + 4, 22, x, 12) for x in (38, 58)]); beer = lambda: [rect("F5B52E", 18, 30, 52, 64, 6), arc("DDE4EC", 8, 72, 60, 14, 17, -90, 90), *[line("FFD98A", 4, x, 48, x, 84) for x in (30, 44, 58)], ell(WHITE, 28, 28, 14, 12), ell(WHITE, 46, 22, 15, 13), ell(WHITE, 62, 28, 13, 12)]
put(0x1F37A, beer()); put(0x1F37B, moved(beer(), 22, 8, 0.66, rot=12), moved(beer(), -22, 8, -0.66, 0.66, rot=-12), line("F5B52E", 4, 50, 4, 50, 14)); put(0x1F377, path("CFDDEA", "M26 6H74C78 34 72 54 50 56C28 54 22 34 26 6Z"), path("A81C3C", "M26 24H74C74 42 68 50 50 51C32 50 26 42 26 24Z"), line("CFDDEA", 6, 50, 56, 50, 90), line("CFDDEA", 7, 30, 93, 70, 93)); put(0x1F378, poly("CFDDEA", 6, 12, 94, 12, 50, 60), poly("8AD4C0", 18, 22, 82, 22, 50, 56), line("CFDDEA", 6, 50, 56, 50, 90), line("CFDDEA", 7, 30, 93, 70, 93), ell("6B8A2C", 60, 22, 8), line("8A5A34", 3, 54, 26, 82, 4))
put(0x1F942, moved([poly("CFDDEA", 34, 6, 66, 6, 60, 54, 40, 54), poly("FFE08A", 36, 20, 64, 20, 59, 51, 41, 51), line("CFDDEA", 5, 50, 54, 50, 88), line("CFDDEA", 6, 34, 91, 66, 91)], -20, 4, 0.9, rot=16), moved([poly("CFDDEA", 34, 6, 66, 6, 60, 54, 40, 54), poly("FFE08A", 36, 20, 64, 20, 59, 51, 41, 51), line("CFDDEA", 5, 50, 54, 50, 88), line("CFDDEA", 6, 34, 91, 66, 91)], 20, 4, 0.9, rot=-16)); put(0x1F95B, poly("CFDDEA", 20, 6, 80, 6, 72, 96, 28, 96), poly("F8FAFD", 24, 26, 76, 26, 69, 91, 31, 91)); put(0x1F964, poly("DC3A30", 20, 26, 80, 26, 70, 98, 30, 98), rect("F4F7FA", 14, 16, 72, 12, 4), line(WHITE, 5, 54, 18, 62, -2, 78, -2)); put(0x1F374, line("8B96A3", 7, 28, 40, 28, 96), rect("A9B4C0", 16, 4, 5, 32, 2), rect("A9B4C0", 25.5, 4, 5, 32, 2), rect("A9B4C0", 35, 4, 5, 32, 2), rect("A9B4C0", 16, 30, 24, 14, 7), path("A9B4C0", "M66 4C82 8 86 36 80 56H68Z"), line("8B96A3", 7, 71, 56, 71, 96))

# ---------------------------------------------------------------- play, music, feasts
section("Fun")
put(0x26BD, ell("39424E", 50, 50, 46), ell("F4F7FA", 50, 50, 43), star("39424E", 50, 50, 17, 0.82), *[line("39424E", 3, 50 + 15 * math.cos(math.radians(a)), 50 + 15 * math.sin(math.radians(a)), 50 + 32 * math.cos(math.radians(a)), 50 + 32 * math.sin(math.radians(a))) for a in range(-90, 270, 72)], *[ell("39424E", 50 + 37 * math.cos(math.radians(a)), 50 + 37 * math.sin(math.radians(a)), 8.5) for a in range(-90, 270, 72)])
put(0x1F3C0, ell("A84A14", 50, 50, 46), ell("F08A2E", 50, 50, 43), line("5A2408", 3.4, 50, 7, 50, 93), line("5A2408", 3.4, 7, 50, 93, 50), arc("5A2408", 3.4, 4, 50, 28, 34, -80, 80), arc("5A2408", 3.4, 96, 50, 28, 34, 100, 260)); put(0x1F3C8, ell("8A4A24", 50, 50, 48, 28, -35), line(WHITE, 4, 36, 60, 64, 40), *[line(WHITE, 3.4, x - 4, y - 5, x + 4, y + 5) for x, y in ((40, 57), (50, 50), (60, 43))]); put(0x26BE, ell("C5CED8", 50, 50, 46), ell("F8FAFD", 50, 50, 43), arc(RED, 3.4, 4, 50, 30, 36, -70, 70), arc(RED, 3.4, 96, 50, 30, 36, 110, 250)); put(0x1F3BE, ell("9AB81C", 50, 50, 46), ell("D0E83A", 50, 50, 43), arc(WHITE, 4, 4, 50, 32, 38, -70, 70), arc(WHITE, 4, 96, 50, 32, 38, 110, 250)); put(0x1F3D0, ell("C5CED8", 50, 50, 46), ell("F8FAFD", 50, 50, 43), *[arc("7D92A6", 3.4, 50 + 40 * math.cos(math.radians(a)), 50 + 40 * math.sin(math.radians(a)), 42, 42, a + 130, a + 230) for a in (30, 150, 270)]); put(0x1F3B1, ell("23282F", 50, 50, 46), ell(WHITE, 50, 42, 20), ring(DARK, 50, 37, 5, 3.6), ring(DARK, 50, 48, 6, 3.6))
put(0x1F3C6, arc("F0A828", 7, 24, 30, 16, 16, 90, 270), arc("F0A828", 7, 76, 30, 16, 16, -90, 90), path("FFC83A", "M22 8H78C78 38 70 58 50 60C30 58 22 38 22 8Z"), rect("F0A828", 44, 56, 12, 20), rect("7A4A2C", 28, 76, 44, 18, 4), ell("FFE08A", 36, 26, 4, 11)); medal = lambda c, d, n: [poly("3E7FC4", 24, 2, 44, 2, 56, 42, 42, 46), poly("DC3A30", 76, 2, 56, 2, 44, 42, 58, 46), ell(d, 50, 66, 31), ell(c, 50, 66, 26), n]
put(0x1F947, medal("FFD24A", "E0A020", line("8A5A10", 5.5, 44, 58, 51, 53, 51, 79))); put(0x1F948, medal("DDE4EC", "A9B4C0", line("5F7185", 5.5, 42, 58, 50, 53, 58, 59, 42, 79, 59, 79))); put(0x1F949, medal("E0A06A", "B0703A", line("6B3E1E", 5.5, 42, 54, 57, 54, 50, 64, 58, 71, 50, 79, 42, 77))); put(0x1F3C5, medal("FFD24A", "E0A020", star("E08A10", 50, 66, 16)))
put(0x1F3AE, path("5F6B7A", "M24 26C40 34 60 34 76 26C92 24 100 60 96 78C92 90 80 84 70 68H30C20 84 8 90 4 78C0 60 8 24 24 26Z"), rect("E4EAF0", 18, 44, 20, 7, 2), rect("E4EAF0", 24.5, 37.5, 7, 20, 2), ell(RED, 76, 40, 4.6), ell("FFD24A", 68, 49, 4.6), ell(BLUE, 84, 49, 4.6), ell(GREEN, 76, 58, 4.6)); put((0x1F3B2, 0x2680), rect("DC3A30", 10, 10, 80, 80, 14), *[ell(WHITE, x, y, 7.5) for x, y in ((30, 30), (70, 30), (50, 50), (30, 70), (70, 70))]); put(0x1F3AF, ell(RED, 48, 52, 44), ell(WHITE, 48, 52, 34), ell(RED, 48, 52, 24), ell(WHITE, 48, 52, 14), ell(RED, 48, 52, 6), line("39424E", 4, 48, 52, 86, 14), poly("3E7FC4", 78, 22, 80, 6, 90, -2, 90, 10, 100, 12, 92, 22))
put(0x1F3B8, line("7A4A2C", 8, 46, 54, 86, 14), rect("5A2E14", 80, 2, 16, 18, 4), ell("D8702E", 32, 68, 26, 24, -40), ell("D8702E", 48, 52, 17, 16), ell("3A1E0C", 42, 60, 8), line("E4EAF0", 2, 30, 72, 84, 18)); note = lambda dx=0, dy=0, s=1.0: moved([ell("3E7FC4", 34, 80, 17, 13, -20), line("3E7FC4", 7, 48, 78, 48, 12), path("3E7FC4", "M46 8C54 24 78 24 78 50C72 38 58 36 46 36Z")], dx, dy, s)
put((0x1F3B5, 0x266A), note()); put((0x1F3B6, 0x266B), note(-22, 10, 0.75), note(24, -12, 0.65)); put(0x1F3A4, line("39424E", 14, 46, 54, 14, 90), ell("8B96A3", 64, 34, 26), ell("B4C0CC", 58, 28, 12, 9, -40), line("FFD24A", 7, 40, 46, 54, 60)); put(0x1F3A7, arc("39424E", 9, 50, 54, 38, 44, 180, 360), rect("3E7FC4", 4, 50, 22, 38, 9), rect("3E7FC4", 74, 50, 22, 38, 9)); put(0x1F3A8, path("D8A878", "M50 8C76 8 98 24 98 48C98 66 82 68 70 64C58 62 54 72 60 80C64 88 58 94 48 94C20 94 2 74 2 50C2 26 24 8 50 8Z"), *[ell(c, x, y, 8) for c, x, y in ((RED, 26, 36), ("FFD24A", 50, 24), (GREEN, 74, 34), (BLUE, 20, 58), (PURPLE, 34, 76))])
put(0x1F3AC, rect("2B313A", 6, 38, 88, 56, 6), moved([rect("2B313A", 6, 18, 88, 16, 3), *[poly(WHITE, x, 18, x + 12, 18, x + 4, 34, x - 8, 34) for x in (24, 48, 72)]], 0, 0, rot=-8), *[poly(WHITE, x, 38, x + 12, 38, x + 20, 52, x + 8, 52) for x in (14, 38, 62)]); put(0x1F389, poly("F5B52E", 8, 94, 30, 36, 66, 70), line("DC3A30", 6, 22, 58, 44, 80), line("DC3A30", 6, 14, 78, 24, 88), arc(PURPLE, 5, 66, 28, 14, 14, 90, 300), line("3E7FC4", 5, 56, 60, 72, 52, 80, 60, 94, 52), *[ell(c, x, y, 4.6) for c, x, y in ((RED, 44, 12), (GREEN, 86, 34), ("FFD24A", 90, 76), (BLUE, 30, 20))], rect(GREEN, 58, 4, 8, 8), rect("F58FB0", 78, 82, 9, 7), star("FFD24A", 84, 12, 9)); put(0x1F38A, ell("F5B52E", 50, 26, 22), *[line(c, 5, x, 48, x - 3, 62, x + 3, 74, x - 2, 90) for c, x in ((RED, 26), (GREEN, 42), (BLUE, 58), (PURPLE, 74))], line("DC3A30", 5, 28, 26, 72, 26))
put(0x1F388, line("8B96A3", 2.6, 50, 70, 46, 82, 54, 98), poly("B82C24", 50, 64, 42, 76, 58, 76), ell("E8453C", 50, 36, 32, 34), ell("FFA8A0", 38, 24, 6, 10, 25)); put(0x1F381, rect("E8453C", 12, 42, 76, 54, 4), rect("C8302A", 6, 30, 88, 18, 4), rect("FFD24A", 43, 30, 14, 66), ring("FFD24A", 34, 20, 11, 7), ring("FFD24A", 66, 20, 11, 7)); put(0x1F380, ell("E8507A", 24, 42, 24, 18, 15), ell("E8507A", 76, 42, 24, 18, -15), poly("D03A66", 46, 46, 28, 92, 42, 88, 52, 50), poly("D03A66", 54, 46, 72, 92, 58, 88, 48, 50), ell("F58FB0", 50, 44, 11)); put(0x1F386, ell("23304A", 50, 50, 47), *[line(c, 3.6, 50 + 10 * math.cos(math.radians(a)), 46 + 10 * math.sin(math.radians(a)), 50 + 32 * math.cos(math.radians(a)), 46 + 32 * math.sin(math.radians(a))) for a, c in zip(range(0, 360, 30), [RED, "FFD24A", BLUE] * 4)])
put(0x1F0CF, rect("F8FAFD", 18, 4, 64, 92, 8), star(PURPLE, 50, 44, 24), ell(SKIN, 50, 52, 12), line(RED, 5, 40, 72, 60, 72)); put(0x265F, ell("39424E", 50, 26, 17), poly("39424E", 42, 40, 58, 40, 68, 82, 32, 82), rect("39424E", 22, 80, 56, 14, 5)); put(0x1F9E9, path("57B04A", "M10 30H34C28 10 58 10 52 30H76V52C98 46 98 76 76 70V94H10V70C28 76 28 46 10 52Z")); put(0x1F9F8, ell("9A6540", 24, 18, 12), ell("9A6540", 76, 18, 12), ell("B07A4A", 50, 72, 32, 26), ell("B07A4A", 50, 34, 30, 28), ell("F0D8B0", 50, 42, 13, 10), ell(DARK, 39, 30, 3.6), ell(DARK, 61, 30, 3.6), ell(DARK, 50, 38, 4.5, 3.4), ell("F0D8B0", 50, 76, 17, 15))

# ---------------------------------------------------------------- travel
section("Travel")
wheels = lambda *xs: [s for x in xs for s in (ell("2B313A", x, 78, 12), ell("AEB8C4", x, 78, 5))]
car = lambda c, d, *more: [path(c, "M4 76V56C4 50 8 48 16 46L28 26C30 22 34 22 38 22H64C70 22 74 24 78 28L88 46C94 48 97 52 97 58V76Z"), path("CFE6F7", "M26 46L34 30H48V46Z"), path("CFE6F7", "M53 30H64C68 30 70 32 72 34L80 46H53Z"), rect(d, 4, 60, 93, 5), *more, *wheels(26, 76)]
put(0x1F697, car("E8453C", "B82C24")); put(0x1F695, car("FFC22E", "2B313A", rect("2B313A", 40, 12, 20, 10, 2))); put(0x1F699, car("3E7FC4", "2C5C96")); put(0x1F693, car("F4F7FA", "2C4F86", rect(RED, 40, 14, 10, 8, 2), rect("3F86E0", 50, 14, 10, 8, 2))); put(0x1F3CE, path("E8453C", "M2 72L6 56L34 52L46 40H60L66 52L96 60V74H2Z"), rect("2B313A", 84, 36, 12, 8, 2), line("2B313A", 5, 90, 42, 90, 60), ell("FFD24A", 54, 42, 8), *wheels(22, 80))
box = lambda c, d, *more: [rect(c, 3, 22, 94, 56, 8), *[rect("CFE6F7", 10 + i * 21, 30, 17, 17, 2) for i in range(4)], rect(d, 3, 56, 94, 6), *more, *wheels(24, 76)]
put(0x1F68C, box("57A0D8", "F4F7FA")); put(0x1F691, rect("F4F7FA", 3, 18, 60, 60, 5), path("F4F7FA", "M62 34H82L96 54V78H62Z"), path("CFE6F7", "M68 40H80L88 54H68Z"), rect(RED, 27, 28, 9, 27), rect(RED, 18, 37, 27, 9), rect(RED, 3, 62, 93, 5), *wheels(24, 76)); put(0x1F692, rect("DC3A30", 3, 30, 94, 48, 5), rect("CFE6F7", 72, 36, 18, 16, 2), line("AEB8C4", 4, 6, 14, 70, 14), line("AEB8C4", 4, 6, 24, 70, 24), *[line("AEB8C4", 3, x, 14, x, 24) for x in (18, 32, 46, 60)], rect("FFD24A", 3, 60, 94, 5), *wheels(24, 76)); put(0x1F69A, rect("57B04A", 2, 20, 60, 58, 4), path("F4F7FA", "M62 36H82L97 56V78H62Z"), path("CFE6F7", "M68 42H80L89 56H68Z"), *wheels(22, 78))
put(0x1F6B2, ring("39424E", 22, 68, 17, 5), ring("39424E", 78, 68, 17, 5), line("E8453C", 5, 22, 68, 38, 36, 68, 36, 48, 68, 22, 68), line("E8453C", 5, 38, 36, 48, 68), line("E8453C", 5, 78, 68, 66, 26, 76, 24), line("39424E", 6, 30, 30, 44, 30)); put((0x1F682, 0x1F686), rect("DC3A30", 40, 14, 48, 50, 4), rect("CFE6F7", 52, 22, 24, 20, 2), rect("39424E", 8, 40, 40, 26, 8), rect("39424E", 14, 18, 12, 24, 2), ell("DDE4EC", 24, 10, 9, 6), rect("FFC22E", 4, 64, 88, 8, 2), *[s for x in (18, 42, 72) for s in (ell("2B313A", x, 82, 11), ell("DC3A30", x, 82, 5))])
plane = moved([path("DDE6EF", "M50 0C56 0 58 10 58 20V38L98 62V72L58 58V80L72 92V98L50 92L28 98V92L42 80V58L2 72V62L42 38V20C42 10 44 0 50 0Z"), path("3E7FC4", "M50 4C54 4 55 10 55 16H45C45 10 46 4 50 4Z")], rot=45)
put(0x2708, plane); put(0x1F680, moved([poly("DC3A30", 30, 60, 14, 86, 34, 80), poly("DC3A30", 70, 60, 86, 86, 66, 80), path("F5A03A", "M40 82H60L50 106Z"), path("EEF2F7", "M50 -4C70 16 70 50 64 84H36C30 50 30 16 50 -4Z"), path("DC3A30", "M50 -4C60 6 64 14 66 24H34C36 14 40 6 50 -4Z"), ell("3E7FC4", 50, 42, 10), ell("CFE6F7", 50, 42, 6)], -2, 2, 0.86, rot=40)); put(0x1F6F8, path("CFE6F7", "M28 44C28 12 72 12 72 44Z"), ell("8B96A3", 50, 52, 48, 17), ell("B4C0CC", 50, 47, 40, 11), *[ell(c, x, y, 4) for c, x, y in ((RED, 18, 54), ("FFD24A", 38, 62), (GREEN, 62, 62), (RED, 82, 54))], poly("FFF0A8", 38, 70, 62, 70, 76, 98, 24, 98)); put((0x26F5, 0x1F6A2), poly("F4F7FA", 46, 4, 46, 62, 8, 62), poly("E8453C", 52, 14, 52, 62, 88, 62), path("7A4A2C", "M4 68H96C92 84 84 90 74 92H26C16 90 8 84 4 68Z"), line("3E90DC", 5, 2, 96, 98, 96)); put(0x1F681, line("39424E", 5, 14, 12, 86, 12), line("39424E", 5, 50, 12, 50, 28), ell("57B04A", 42, 50, 32, 24), path("57B04A", "M60 40L98 30V44L68 60Z"), ell("CFE6F7", 26, 46, 13, 13), line("39424E", 5, 18, 88, 70, 88), line("39424E", 4, 32, 72, 32, 88), line("39424E", 4, 56, 72, 56, 88))
house = lambda c="F5E0B8", r="C8502E": [rect(c, 16, 44, 68, 50, 2), poly(r, 50, 8, 98, 50, 2, 50), rect("7A4A2C", 42, 64, 17, 30, 2), rect("8CC8F5", 22, 56, 14, 14, 1), rect("8CC8F5", 65, 56, 14, 14, 1)]
put((0x1F3E0, 0x1F3E1), house()); put(0x1F3E2, rect("8FA4BA", 18, 4, 64, 92, 3), *[rect("DDEBF7", 26 + i * 18, 12 + j * 15, 12, 9, 1) for i in range(3) for j in range(4)], rect("39424E", 42, 76, 16, 20)); put(0x1F3ED, rect("C8705A", 4, 50, 92, 46), poly("C8705A", 4, 50, 34, 28, 34, 50), poly("C8705A", 34, 50, 64, 28, 64, 50), rect("8A4A3A", 74, 8, 14, 46), ell("C5CED8", 72, 6, 12, 7), *[rect("FFE08A", 14 + i * 21, 64, 13, 13, 1) for i in range(4)]); put((0x1F3F0, 0x1F3EF), rect("B4C0CC", 20, 44, 60, 52), *[rect("95A5B5", x, 26, 20, 70) for x in (6, 74)], *[poly("C8502E", x - 4, 28, x + 24, 28, x + 10, 4) for x in (6, 74)], rect("B4C0CC", 38, 22, 24, 34), poly("C8502E", 33, 24, 67, 24, 50, 0), path("5A4030", "M40 96V76C40 66 60 66 60 76V96Z")); put(0x1F3EB, house("F0D0A0", "8A4A3A")[0:3], line("8B96A3", 3, 50, 8, 50, -4), rect(RED, 50, -6, 18, 10)); put(0x1F3E5, rect("F4F7FA", 12, 10, 76, 86, 3), rect(RED, 45, 18, 10, 30), rect(RED, 35, 28, 30, 10), *[rect("8CC8F5", x, 58, 12, 12) for x in (20, 68)], rect("5F7185", 40, 66, 20, 30))
put((0x26FA, 0x1F3D5), poly("F5A03A", 50, 14, 98, 92, 2, 92), poly("8A4A1E", 50, 40, 68, 92, 32, 92), line("7A4A2C", 4, 46, 6, 54, 20), line("7A4A2C", 4, 54, 6, 46, 20)); put((0x26F0, 0x1F3D4, 0x1F5FB), poly("7D92A6", 36, 14, 74, 92, 0, 92), poly("5F7489", 68, 34, 100, 92, 34, 92), poly("F4F7FA", 36, 14, 48, 38, 40, 34, 34, 42, 24, 38), poly("F4F7FA", 68, 34, 77, 51, 68, 47, 59, 51)); put((0x1F3D6, 0x1F3DD), path("F5D49A", "M0 92C20 70 80 70 100 92V98H0Z"), rect("3E90DC", 0, 88, 100, 10), line("F4F7FA", 5, 54, 80, 44, 24), path("E8453C", "M6 44C8 14 52 0 80 26Z"), path("FFD24A", "M22 38C26 16 44 10 52 14L62 31Z")); put(0x1F6A6, rect("39424E", 28, 2, 44, 94, 10), ell(RED, 50, 20, 12), ell("FFC22E", 50, 49, 12), ell(GREEN, 50, 78, 12)); put(0x26FD, rect("DC3A30", 14, 8, 48, 84, 5), rect("CFE6F7", 22, 18, 32, 22, 2), rect("8B96A3", 8, 88, 60, 9, 2), line("39424E", 5, 62, 50, 74, 52, 76, 78, 86, 78, 88, 38, 76, 24)); put(0x1F6D1, moved([star("DC3A30", 50, 50, 47, 0.93, 8, 22.5)]), rect(WHITE, 22, 43, 56, 14, 3)); put(0x2693, ring("5F7185", 50, 14, 8, 6), line("5F7185", 8, 50, 24, 50, 90), line("5F7185", 7, 32, 36, 68, 36), arc("5F7185", 8, 50, 54, 38, 36, 5, 175))
put((0x1F5FA,), rect("8CC8F5", 2, 18, 96, 64, 4), path("57B04A", "M10 28L34 24L40 36L28 46L32 66L22 60L12 40Z"), path("57B04A", "M50 26L86 24L90 40L78 48L70 42L64 70L54 58L50 40Z")); put(0x1F9ED, ell("8B96A3", 50, 50, 46), ell("F4F7FA", 50, 50, 38), poly(RED, 66, 24, 57, 57, 43, 43), poly("3E7FC4", 34, 76, 43, 43, 57, 57)); put(0x1F9F3, rect("7A4A2C", 38, 6, 24, 16, 5), rect("C8702E", 10, 18, 80, 72, 8), rect("8A4A1E", 24, 18, 8, 72), rect("8A4A1E", 68, 18, 8, 72))

# ---------------------------------------------------------------- things
section("Things")
put(0x231A, rect("7A4A2C", 34, 0, 32, 100, 6), ell("8B96A3", 50, 50, 33), ell("F8FAFD", 50, 50, 27), line(DARK, 4.5, 50, 32, 50, 50, 64, 56)); put(0x23F0, line("39424E", 7, 26, 84, 16, 96), line("39424E", 7, 74, 84, 84, 96), ell("F5B52E", 22, 18, 15, 11, -40), ell("F5B52E", 78, 18, 15, 11, 40), ell("DC3A30", 50, 54, 40), ell("F8FAFD", 50, 54, 32), line(DARK, 5, 50, 34, 50, 54, 66, 62)); put((0x1F550, 0x1F55B, 0x1F552), ell("5F7185", 50, 50, 46), ell("F8FAFD", 50, 50, 39), line(DARK, 5.5, 50, 24, 50, 50, 68, 50)); put(0x23F1, rect("8B96A3", 42, 0, 16, 14, 3), ell("8B96A3", 50, 56, 42), ell("F8FAFD", 50, 56, 34), line(RED, 4.5, 50, 56, 66, 34)); glass = lambda a, b: [path("CFE6F7", "M22 10H78C78 34 58 42 56 50C58 58 78 66 78 90H22C22 66 42 58 44 50C42 42 22 34 22 10Z"), a, b, rect("7A4A2C", 14, 2, 72, 9, 3), rect("7A4A2C", 14, 89, 72, 9, 3)]
put(0x23F3, glass(path("F0B84A", "M30 24H70C66 36 54 42 50 50C46 42 34 36 30 24Z"), path("F0B84A", "M28 88C30 78 44 74 50 70C56 74 70 78 72 88Z"))); put(0x231B, glass(rect("F0B84A", 48, 50, 4, 20), path("F0B84A", "M24 88C26 70 42 64 50 60C58 64 74 70 76 88Z")))
put(0x1F4F1, rect("2B313A", 24, 2, 52, 96, 9), rect("57A0D8", 29, 12, 42, 72, 1), *[rect(c, 33 + i * 12.5, 18 + j * 13, 9, 9, 2) for j, row in enumerate(((RED, "FFD24A", GREEN), (WHITE, PURPLE, ORANGE))) for i, c in enumerate(row)], ell("8B96A3", 50, 91, 3.4)); screen = lambda x, y, w, h: [rect("39424E", x, y, w, h, 5), rect("57A0D8", x + 5, y + 5, w - 10, h - 10, 1), poly("8CC8F5", x + 5, y + h - 5, x + 5, y + 5, x + w * .55, y + 5)]
put(0x1F4BB, screen(14, 14, 72, 54), path("8B96A3", "M14 68H86L98 88H2Z"), rect("5F7185", 38, 80, 24, 5, 2)); put(0x1F5A5, screen(4, 8, 92, 62), rect("8B96A3", 42, 70, 16, 16), rect("8B96A3", 26, 84, 48, 9, 3)); put(0x2328, rect("8B96A3", 2, 26, 96, 50, 6), *[rect("F4F7FA", 8 + i * 12.4, 33 + j * 12, 9.5, 9, 1.5) for i in range(7) for j in range(2)], rect("F4F7FA", 24, 59, 52, 9, 1.5)); put(0x1F5B1, rect("DDE4EC", 24, 6, 52, 88, 26), line("8B96A3", 3, 50, 6, 50, 42), line("8B96A3", 3, 24, 42, 76, 42), rect("5F7185", 46, 18, 8, 16, 4)); put(0x1F5A8, rect("F4F7FA", 24, 4, 52, 32), rect("5F7185", 6, 32, 88, 42, 6), rect("F4F7FA", 22, 58, 56, 38), line("AEB8C4", 3, 30, 70, 70, 70), line("AEB8C4", 3, 30, 82, 60, 82), ell(GREEN, 84, 42, 3.4))
put(0x1F4BE, path("3E5F96", "M8 8H80L92 20V92H8Z"), rect("CFDDEA", 28, 8, 42, 28), rect("3E5F96", 54, 12, 10, 20), rect("F4F7FA", 20, 50, 60, 42), line("AEB8C4", 3, 28, 62, 72, 62), line("AEB8C4", 3, 28, 74, 72, 74)); disc = lambda a, b: [ell(a, 50, 50, 46), path(b, "M50 50L88 24C98 40 98 60 88 76Z"), path(b, "M50 50L12 76C2 60 2 40 12 24Z"), ell("F4F7FA", 50, 50, 14), ell("8B96A3", 50, 50, 6)]
put(0x1F4BF, disc("C5D0DC", "DDE8F2")); put(0x1F4C0, disc("F0C04A", "FFDF8A")); put((0x1F4F7, 0x1F4F8), rect("39424E", 4, 24, 92, 64, 8), rect("39424E", 34, 12, 32, 18, 4), ell("8B96A3", 50, 56, 25), ell("23304A", 50, 56, 19), ell("57A0D8", 50, 56, 11), ell(WHITE, 45, 50, 3.6), ell(RED, 84, 34, 4)); put((0x1F4F9, 0x1F3A5), rect("39424E", 4, 26, 62, 50, 8), poly("5F7185", 68, 48, 96, 28, 96, 74, 68, 56), ell(RED, 18, 38, 5), ell("57A0D8", 42, 52, 13)); put(0x1F4FA, line("5F7185", 4, 34, 4, 50, 22, 66, 4), rect("7A4A2C", 4, 20, 92, 68, 8), rect("CFE6F7", 12, 28, 58, 52, 6), ell("F0D8B0", 83, 38, 5), ell("F0D8B0", 83, 54, 5), rect("5A3218", 18, 88, 10, 8), rect("5A3218", 72, 88, 10, 8)); put(0x1F4FB, line("8B96A3", 4, 24, 28, 78, 4), rect("B8502E", 4, 28, 92, 62, 8), ell("39424E", 30, 60, 20), ell("8B96A3", 30, 60, 11), rect("F0D8B0", 56, 40, 32, 12, 2), ell("F0D8B0", 64, 70, 6), ell("F0D8B0", 82, 70, 6))
put((0x260E, 0x1F4DE), path("DC3A30", "M6 34C6 14 94 14 94 34V46H70V34H30V46H6Z"), path("DC3A30", "M30 40H70L88 88H12Z"), ell("F4F7FA", 50, 64, 14), ell("DC3A30", 50, 64, 6)); put(0x1F50B, rect("39424E", 40, 2, 20, 10, 2), rect("39424E", 26, 10, 48, 88, 8), rect("57B04A", 32, 32, 36, 60, 4)); put(0x1F50C, line("39424E", 7, 50, 60, 50, 78, 24, 82, 20, 98), rect("39424E", 26, 26, 48, 36, 10), rect("8B96A3", 34, 4, 8, 24, 2), rect("8B96A3", 58, 4, 8, 24, 2))
put(0x1F4A1, path("FFD84A", "M50 4C26 4 14 22 16 40C18 56 32 60 34 74H66C68 60 82 56 84 40C86 22 74 4 50 4Z"), line("F0A828", 3, 42, 74, 38, 48, 50, 54, 62, 48, 58, 74), rect("8B96A3", 35, 74, 30, 8, 3), rect("8B96A3", 38, 84, 24, 7, 3)); put(0x1F526, moved([rect("39424E", 40, 44, 20, 52, 4), poly("5F7185", 30, 26, 70, 26, 60, 46, 40, 46), poly("FFF0A8", 30, 24, 70, 24, 88, -6, 12, -6)], 0, 4, 0.9, rot=40)); put(0x1F56F, rect("F4EBD8", 36, 40, 28, 48, 4), tear(50, 22, 1.5, "FFB52E"), line(DARK, 3, 50, 32, 50, 42), ell("B8863A", 50, 90, 30, 7)); bill = lambda c, d: [rect(c, 2, 24, 96, 52, 4), rect(d, 8, 30, 84, 40, 2), ell(c, 50, 50, 14)]
put(0x1F4B5, bill("57A04A", "8AC87A"), line(WHITE, 4, 50, 40, 50, 60)); put(0x1F4B6, bill("3E7FC4", "8CC8F5"), arc(WHITE, 4, 52, 50, 7, 8, 50, 310), line(WHITE, 3, 42, 50, 54, 50)); put(0x1F4B0, path("C89A4A", "M36 22C10 40 2 66 8 82C14 96 86 96 92 82C98 66 90 40 64 22Z"), path("A87A2E", "M30 4L42 12L50 4L58 12L70 4L64 24H36Z"), line("6B4A14", 5, 50, 42, 50, 82), line("6B4A14", 5, 60, 50, 42, 50, 42, 62, 58, 62, 58, 74, 40, 74)); put(0x1F4B3, rect("3E7FC4", 2, 18, 96, 64, 8), rect("23304A", 2, 32, 96, 12), rect("F4F7FA", 12, 56, 40, 8, 2), ell("FFC22E", 82, 66, 8), ell(RED, 72, 66, 8)); put(0x1F48E, poly("4FB0F0", 22, 12, 78, 12, 98, 38, 50, 94, 2, 38), poly("A8DCFA", 22, 12, 36, 38, 2, 38), poly("A8DCFA", 78, 12, 64, 38, 98, 38), poly("CFEEFF", 36, 38, 64, 38, 50, 12), poly("2F8FD8", 36, 38, 64, 38, 50, 94)); put(0x1FA99, ell("D8942A", 50, 50, 44), ell("FFC83A", 50, 50, 37), star("D8942A", 50, 50, 20))
put(0x1F527, line("8B96A3", 14, 38, 62, 74, 26) if False else line("8B96A3", 15, 20, 82, 66, 36), ell("8B96A3", 70, 30, 24), moved([rect("F4F7FA", 42, -10, 16, 34)], 20, -20, 1, rot=45)[0:0], poly("FFFFFF", 70, 28, 84, 2, 100, 18)); put(0x1F528, line("9A6540", 12, 22, 90, 60, 40), moved([rect("5F7185", 24, 22, 56, 24, 5)], 8, -4, rot=40)); put(0x1FA9B, moved([rect("DC3A30", 40, 2, 20, 42, 7), rect("8B96A3", 46, 44, 8, 42), poly("8B96A3", 42, 84, 58, 84, 54, 98, 46, 98)], rot=45)); gear = [star("7D8C9C", 50, 50, 47, 0.76, 9), ell("7D8C9C", 50, 50, 37), ell("AEBBC8", 50, 50, 25), ell("5F6E7E", 50, 50, 12)]
put(0x2699, gear); put(0x1F6E0, moved(ICONS[0x1F528], -4, 0, 0.95), moved(ICONS[0x1FA9B], 4, 2, -0.9, 0.9)); put(0x1F4A3, ell("2B313A", 46, 60, 36), rect("5F7185", 54, 18, 18, 14, 3), arc("9A6540", 4, 78, 22, 14, 12, 180, 330), star("FFB52E", 92, 14, 12, 0.45, 7), ell("7D8C9C", 32, 46, 6, 9, 35)); put(0x1F52A, moved([path("C5D0DC", "M42 2C62 8 62 40 60 62H42Z"), rect("39424E", 40, 62, 20, 36, 5)], rot=40)); put(0x2694, moved([rect("C5D0DC", 46, -4, 8, 74, 3), rect("F0A828", 34, 68, 32, 7, 3), rect("7A4A2C", 46, 74, 8, 22, 3)], rot=45), moved([rect("DDE6EF", 46, -4, 8, 74, 3), rect("F0A828", 34, 68, 32, 7, 3), rect("7A4A2C", 46, 74, 8, 22, 3)], rot=-45)); put(0x1F6E1, path("5F7185", "M50 2L94 16C94 54 82 82 50 98C18 82 6 54 6 16Z"), path("3E7FC4", "M50 11L86 22C85 54 76 76 50 89Z"), path("8CC8F5", "M50 11L14 22C15 54 24 76 50 89Z"))
put(0x1F52E, path("8A6A3C", "M24 78H76L86 96H14Z"), ell("9A6BD0", 50, 44, 40), ell("C8A0F0", 38, 32, 14, 10, -30), star("F0E0FF", 58, 54, 12, 0.35, 4)); put(0x1F48A, moved([rect("F4F7FA", 34, 4, 32, 92, 16), path("E8453C", "M34 50V20C34 -2 66 -2 66 20V50Z")], rot=45)); put(0x1F489, moved([rect("CFE6F7", 38, 24, 24, 50, 3), rect("57B04A", 38, 48, 24, 26, 3), rect("8B96A3", 47, 74, 6, 26), line("8B96A3", 6, 50, 8, 50, 26), line("8B96A3", 6, 38, 6, 62, 6)], rot=45)); put(0x1F9EA, moved([path("CFE6F7", "M36 4H64V80C64 100 36 100 36 80Z"), path("57B04A", "M39 46H61V80C61 96 39 96 39 80Z"), rect("8B96A3", 31, 0, 38, 8, 3)], rot=25)); put(0x1F52C, line("39424E", 7, 20, 94, 80, 94), arc("39424E", 8, 44, 62, 34, 32, -60, 90), moved([rect("8B96A3", 40, 6, 20, 54, 4), rect("39424E", 44, 60, 12, 12)], -8, 0, rot=20), rect("39424E", 20, 74, 34, 7, 2)); put(0x1F52D, moved([rect("3E7FC4", 14, 36, 50, 22, 4), rect("5F7185", 62, 32, 24, 30, 4)], rot=-25), line("7A4A2C", 5, 46, 58, 26, 98), line("7A4A2C", 5, 50, 58, 74, 98)); put(0x1F9F2, path("DC3A30", "M8 6H34V52C34 74 66 74 66 52V6H92V52C92 108 8 108 8 52Z"), rect("DDE4EC", 8, 6, 26, 18), rect("DDE4EC", 66, 6, 26, 18))
key = [ring("F0B52E", 30, 30, 18, 11), line("F0B52E", 10, 44, 44, 88, 88), line("F0B52E", 9, 74, 74, 86, 62), line("F0B52E", 9, 60, 60, 70, 50)]
put((0x1F511, 0x1F5DD), key); lock = lambda x: [arc("8B96A3", 9, 50 + x, 40, 20, 26, 180, 360), line("8B96A3", 9, 30 + x, 40, 30 + x, 50), *([] if x else [line("8B96A3", 9, 70, 40, 70, 50)]), rect("F0B52E", 16, 46, 68, 50, 8), ell("7A5210", 50, 66, 7), rect("7A5210", 47, 66, 6, 17, 2)]
put(0x1F512, lock(0)); put(0x1F513, lock(24)); put(0x1F510, lock(0), moved(key, 26, 24, 0.5)); put(0x1F4E6, poly("C89A5A", 50, 22, 96, 32, 96, 84, 50, 98), poly("DDB070", 50, 22, 4, 32, 4, 84, 50, 98), poly("F0CC90", 50, 8, 96, 32, 50, 50, 4, 32), poly("A87A3A", 64, 14, 78, 22, 34, 44, 20, 38)); env = [rect("E4EBF2", 2, 18, 96, 64, 5), line("8FA4BA", 4, 6, 24, 50, 56, 94, 24), line("8FA4BA", 3, 6, 78, 36, 50), line("8FA4BA", 3, 94, 78, 64, 50)]
put(0x2709, env); put(0x1F4E7, env, ell("3E7FC4", 74, 70, 20), ring(WHITE, 74, 70, 6, 3.6), arc(WHITE, 3.6, 74, 70, 13, 13, 40, 360)); put((0x1F4E9, 0x1F48C), env, heart(RED, 50, 58, 0.42)); put((0x1F4EB, 0x1F4EA, 0x1F4EC), rect("7A4A2C", 44, 62, 12, 36), path("3E7FC4", "M6 66V38C6 12 40 12 40 38V66Z"), path("5B9FE0", "M24 18H76C94 20 96 38 94 66H40V38C40 26 34 18 24 18Z"), rect(RED, 66, 6, 6, 32), rect(RED, 66, 6, 20, 12)); cal = lambda *more: [rect("F8FAFD", 8, 12, 84, 82, 6), path("DC3A30", "M14 12H86C90 12 92 14 92 18V34H8V18C8 14 10 12 14 12Z"), line("8B96A3", 6, 30, 4, 30, 20), line("8B96A3", 6, 70, 4, 70, 20), *more]
put(0x1F4C5, cal(line(DARK, 7, 38, 50, 50, 44, 50, 84))); put((0x1F4C6, 0x1F5D3), cal(*[rect("AEB8C4", 16 + i * 15, 42 + j * 17, 10, 11, 1.5) for i in range(5) for j in range(3)])); chart = lambda *more: [rect("F8FAFD", 4, 6, 92, 88, 5), line("5F7185", 4, 14, 14, 14, 84, 88, 84), *more]
put(0x1F4CA, chart(rect(GREEN, 24, 50, 14, 32), rect(RED, 46, 30, 14, 52), rect("3E7FC4", 68, 20, 14, 62))); put(0x1F4C8, chart(line(RED, 6, 22, 74, 40, 54, 54, 62, 84, 22))); put(0x1F4C9, chart(line("3E7FC4", 6, 22, 24, 40, 46, 54, 38, 84, 74)))
paper = lambda *more: [path("F8FAFD", "M16 4H66L86 24V96H16Z"), path("C5D3E0", "M66 4L86 24H66Z"), *more]; lines_ = [line("8FA4BA", 4, 26, y, 74, y) for y in (38, 52, 66, 80)]
put((0x1F4C4, 0x1F4C3, 0x1F5CE), paper(*lines_)); put(0x1F4CB, rect("9A6540", 12, 10, 76, 88, 6), rect("F8FAFD", 20, 20, 60, 70), rect("8B96A3", 34, 2, 32, 18, 5), *[line("8FA4BA", 4, 28, y, 72, y) for y in (36, 50, 64, 78)]); put(0x1F4CC, moved([ell("DC3A30", 50, 14, 22, 9), rect("E8605A", 38, 14, 24, 28), ell("DC3A30", 50, 44, 27, 10), line("8B96A3", 5, 50, 52, 50, 96)], rot=30)); put(0x1F4CD, line("8B96A3", 5, 50, 44, 50, 98), ell("DC3A30", 50, 26, 24), ell("FFA8A0", 42, 18, 6)); put(0x1F4CE, line("7D92A6", 6, 72, 30, 34, 72, 26, 62, 66, 16, 80, 14, 86, 28, 40, 84, 18, 84, 14, 64, 48, 24)); put(0x2702, ring("DC3A30", 26, 78, 13, 8), ring("DC3A30", 74, 78, 13, 8), poly("AEB8C4", 32, 66, 40, 72, 78, 4, 68, 4), poly("C5D0DC", 68, 66, 60, 72, 22, 4, 32, 4), ell("5F7185", 50, 46, 4))
pencil = lambda s=1.0, dx=0, dy=0: moved([rect("FFC22E", 40, 14, 20, 62), rect("F58FB0", 40, 0, 20, 12, 4), rect("AEB8C4", 40, 10, 20, 6), poly("F5D8A8", 40, 76, 60, 76, 50, 100), poly(DARK, 46, 90, 54, 90, 50, 100)], dx, dy, s, rot=45); put((0x270F, 0x1F589), pencil()); put(0x1F4DD, paper(*lines_[:3]), pencil(0.62, 18, 14)); put((0x1F58A, 0x1F58B, 0x2712), moved([rect("3E7FC4", 41, 4, 18, 70, 5), poly("39424E", 41, 74, 59, 74, 50, 98), rect("FFC22E", 41, 60, 18, 6)], rot=45))
put(0x1F58D, moved([rect("DC3A30", 38, 22, 24, 74, 3), poly("DC3A30", 40, 22, 60, 22, 54, 2, 46, 2), rect("B82C24", 38, 34, 24, 6), rect("B82C24", 38, 80, 24, 6)], rot=30)); folder = [path("E0982E", "M4 20C4 14 8 12 12 12H38L48 24H88C94 24 96 28 96 32V84H4Z")]
put(0x1F4C1, folder, rect("FFC84A", 4, 34, 92, 54, 5)); put(0x1F4C2, folder, path("FFC84A", "M18 42H100L86 88H4Z")); book = lambda c: [rect(c, 14, 4, 72, 92, 6), rect("F8FAFD", 22, 82, 64, 9), rect("FFE08A", 30, 20, 40, 14, 2)]
put(0x1F4D5, book("C8383A")); put(0x1F4D7, book("3E984C")); put(0x1F4D8, book("3E7FC4")); put(0x1F4D9, book("E8862E")); put(0x1F4D6, path("3E7FC4", "M2 20H98V90H2Z"), path("F8FAFD", "M8 14C24 8 42 12 50 20C58 12 76 8 92 14V80C76 76 58 78 50 86C42 78 24 76 8 80Z"), line("AEB8C4", 3, 50, 20, 50, 84), *[line("AEB8C4", 3, x, y, x + 24, y + 2) for x in (17, 60) for y in (30, 44, 58)]); put(0x1F4DA, moved([rect("C8383A", 8, 62, 84, 24, 4), rect("F8FAFD", 20, 67, 72, 14)], 0, 8), rect("3E984C", 14, 46, 78, 22, 4), rect("F8FAFD", 26, 50, 66, 14), moved([rect("3E7FC4", 10, 20, 78, 22, 4), rect("F8FAFD", 22, 24, 66, 14)], 0, 2, rot=-6)); put(0x1F4F0, rect("E4EAF0", 6, 12, 88, 78, 4), rect("5F7185", 14, 20, 72, 12, 2), rect("8CC8F5", 14, 40, 32, 24), *[line("8FA4BA", 3.4, x, y, 84, y) for x, y in ((54, 42), (54, 52), (54, 62), (16, 73), (16, 82))])
put(0x1F5D1, path("8B96A3", "M18 26H82L74 98H26Z"), rect("5F7185", 10, 14, 80, 12, 4), rect("5F7185", 38, 4, 24, 12, 4), *[line("5F7185", 5, 50 + d, 38, 50 + d * .85, 86) for d in (-18, 0, 18)]); lens = [line("7A4A2C", 13, 62, 62, 90, 90), ell("5F7185", 40, 40, 36), ell("CFE6F7", 40, 40, 28), arc(WHITE, 5, 40, 40, 19, 19, 190, 260)]; put(0x1F50D, lens); put(0x1F50E, moved(lens, sx=-1.0, sy=1.0)); bell = [ell("F0A828", 50, 88, 11, 8), path("FFC83A", "M50 8C74 8 78 28 78 48C78 66 86 72 92 80H8C14 72 22 66 22 48C22 28 26 8 50 8Z"), ell("F0A828", 50, 7, 6)]
put(0x1F514, bell); put(0x1F515, bell, line("DC3A30", 9, 10, 10, 90, 92)); put((0x1F4E2, 0x1F4E3), path("DC3A30", "M18 36L84 8V80L18 56Z"), ell("F9A8A0", 84, 44, 8, 36), rect("8B96A3", 6, 34, 16, 24, 4), path("8B96A3", "M28 60L42 64L48 90H34Z")); speaker = poly("5F7185", 4, 34, 24, 34, 50, 10, 50, 90, 24, 66, 4, 66); waves = [arc("3E7FC4", 6, 50, 50, r, r, -45, 45) for r in (16, 30, 44)]
put(0x1F50A, speaker, *waves); put(0x1F509, speaker, *waves[:2]); put(0x1F508, speaker, waves[0]); put(0x1F507, speaker, line("DC3A30", 8, 64, 36, 92, 64), line("DC3A30", 8, 92, 36, 64, 64)); put(0x1F6D2, line("5F7185", 6, 2, 12, 18, 14, 32, 68, 82, 68), poly("8FA4BA", 20, 24, 96, 24, 84, 58, 30, 58), ell(DARK, 38, 84, 8), ell(DARK, 76, 84, 8)); put(0x1F455, path("3E7FC4", "M34 8C38 20 62 20 66 8L98 26L86 46L76 42V94H24V42L14 46L2 26Z")); put(0x1F453, ring("2B313A", 26, 54, 19, 6), ring("2B313A", 74, 54, 19, 6), line("2B313A", 5, 44, 50, 56, 50), line("2B313A", 5, 8, 46, 2, 34), line("2B313A", 5, 92, 46, 98, 34)); put(0x1F576, path("2B313A", "M2 34H98L94 50C90 70 62 70 56 46H44C38 70 10 70 6 50Z")); put(0x1F451, path("FFC83A", "M8 84L2 26L28 48L50 10L72 48L98 26L92 84Z"), rect("F0A828", 8, 78, 84, 12, 3), ell(RED, 50, 64, 7), ell("3E7FC4", 26, 66, 5), ell("3E7FC4", 74, 66, 5)); put(0x1F3A9, ell("2B313A", 50, 82, 48, 11), path("39424E", "M22 80L18 10H82L78 80Z"), rect("DC3A30", 21, 60, 58, 14)); put(0x1F393, poly("2B313A", 50, 14, 100, 38, 50, 62, 0, 38), path("39424E", "M22 50V72C34 86 66 86 78 72V50L50 63Z"), line("FFC22E", 4, 50, 38, 90, 44, 90, 74), ell("FFC22E", 90, 78, 5, 9))
put(0x1F48D, ring("F0B52E", 50, 64, 26, 9), poly("8CD0F8", 34, 10, 66, 10, 74, 24, 50, 44, 26, 24)); put((0x1F6CF, 0x1F6CC), rect("7A4A2C", 2, 20, 8, 72, 2), rect("7A4A2C", 90, 48, 8, 44, 2), rect("8CC8F5", 6, 54, 88, 24, 5), rect("F4F7FA", 12, 42, 28, 16, 6)); put(0x1F6BD, rect("DDE4EC", 24, 4, 52, 36, 5), path("EEF2F7", "M14 44H86C86 66 72 74 66 78V96H34V78C28 74 14 66 14 44Z")); put(0x1F9FB, rect("EEF2F7", 30, 14, 60, 70, 6), ell("C5D0DC", 30, 49, 16, 35), ell("9A7A5A", 30, 49, 6, 14), rect("EEF2F7", 62, 60, 28, 38)); put(0x1F6AA, rect("7A4A2C", 18, 2, 64, 96, 3), rect("9A6540", 26, 10, 48, 34, 2), rect("9A6540", 26, 52, 48, 38, 2), ell("FFC22E", 70, 48, 4.5)); put(0x1FA9F, rect("9A6540", 8, 8, 84, 84, 4), *[rect("8CC8F5", x, y, 33, 33) for x in (15, 52) for y in (15, 52)])
put(0x1F5BC, rect("C8963A", 4, 12, 92, 76, 4), rect("8CC8F5", 13, 21, 74, 58), poly("57B04A", 13, 79, 40, 44, 58, 66, 68, 54, 87, 79), ell("FFD24A", 70, 34, 7)); put(0x1F517, moved([(c, s) for c, s in (rect("5F7185", 4, 34, 52, 32, 16), rect("FFFFFF", 14, 44, 32, 12, 6), rect("7D92A6", 44, 34, 52, 32, 16), rect("FFFFFF", 54, 44, 32, 12, 6))], rot=-45)); put(0x1F4F6, rect("3E7FC4", 2, 2, 96, 96, 14), *[rect(WHITE, 16 + i * 18, 72 - i * 15, 12, 12 + i * 15, 2) for i in range(4)]); put(0x1F6E2, rect("8B96A3", 16, 8, 68, 84, 8), rect("DC3A30", 16, 34, 68, 30), line("5F7185", 4, 16, 28, 84, 28), line("5F7185", 4, 16, 70, 84, 70)); put(0x1F9F9, moved([line("9A6540", 7, 50, 0, 50, 56), path("F0B84A", "M34 56H66L76 98H24Z"), rect("DC3A30", 34, 54, 32, 9, 2)], rot=30))
put(0x1F9E0, ell("F0A0B0", 34, 46, 28, 32), ell("F0A0B0", 66, 46, 28, 32), ell("E88CA0", 66, 78, 16, 11), line("C86880", 3.4, 50, 14, 50, 80), *[arc("C86880", 3.4, x, y, 11, 9, a, a + 200) for x, y, a in ((30, 34, 160), (34, 58, 0), (68, 36, 180), (70, 58, -20))]); put(0x1F441 + 0x100000 if False else 0x1F9B4, moved([rect("F0EBDD", 24, 41, 52, 18, 4), *[ell("F0EBDD", x, y, 14) for x in (20, 80) for y in (38, 62)]], rot=-40)); put(0x1F9B7, path("F4F7FA", "M50 16C34 4 10 10 12 38C14 58 22 62 26 84C28 100 40 98 42 80C44 66 56 66 58 80C60 98 72 100 74 84C78 62 86 58 88 38C90 10 66 4 50 16Z"))

# ---------------------------------------------------------------- signs
section("Signs")
sign = lambda c, *more: [rect(c, 3, 3, 94, 94, 16), *more]
put(0x2705, sign("4CAF50", line(WHITE, 13, 24, 52, 43, 71, 77, 30))); put((0x2714, 0x2713), line("3E984C", 15, 12, 54, 38, 80, 88, 20)); put((0x274C, 0x2716, 0x2715), line("E0352B", 17, 16, 16, 84, 84), line("E0352B", 17, 84, 16, 16, 84)); put(0x274E, sign("4CAF50", line(WHITE, 12, 28, 28, 72, 72), line(WHITE, 12, 72, 28, 28, 72))); put(0x2757, line("E0352B", 17, 50, 14, 50, 60), ell("E0352B", 50, 86, 10)); put(0x2755, line("C5CED8", 17, 50, 14, 50, 60), ell("C5CED8", 50, 86, 10)); quest = lambda c: [arc(c, 15, 50, 32, 21, 21, 190, 400), line(c, 15, 65, 47, 50, 60, 50, 64), ell(c, 50, 88, 9)]
put(0x2753, quest("E0352B")); put(0x2754, quest("C5CED8")); put(0x203C, *[s for x in (32, 68) for s in (line("E0352B", 15, x, 14, x, 60), ell("E0352B", x, 86, 9))]); put(0x2049, moved(quest("E0352B"), 20, 0, 0.8, 1), line("E0352B", 14, 24, 14, 24, 60), ell("E0352B", 24, 86, 8.5)); put(0x26A0, path("F0A828", "M50 4C54 4 56 6 58 10L97 86C100 92 97 96 92 96H8C3 96 0 92 3 86L42 10C44 6 46 4 50 4Z"), line(DARK, 11, 50, 38, 50, 62), ell(DARK, 50, 80, 6.5)); put(0x1F6AB, ring("E0352B", 50, 50, 39, 13), line("E0352B", 12, 24, 24, 76, 76)); put(0x26D4, ell("E0352B", 50, 50, 46), rect(WHITE, 20, 41, 60, 18, 3)); put(0x1F6B7, ICONS[0x1F6AB]); put(0x267B, sign("4CAF50", *[s for r in (0, 120, 240) for s in moved([line(WHITE, 9, 34, 36, 50, 22, 62, 36), poly(WHITE, 54, 42, 74, 40, 68, 24)], 0, 4, 0.86, rot=r)]))
put(0x1F4AF, *[(c, s) for c, s in moved([line("E0352B", 8, 10, 24, 18, 18, 18, 60), arc("E0352B", 8, 42, 39, 11, 20, 0, 360), arc("E0352B", 8, 76, 39, 11, 20, 0, 360), line("E0352B", 6, 12, 78, 86, 72), line("E0352B", 6, 24, 90, 76, 86)], rot=-8)]); put(0x1F4A2, *[arc("E0352B", 9, x, y, 34, 34, a, a + 70) for x, y, a in ((14, 14, 10), (86, 14, 100), (86, 86, 190), (14, 86, 280))]); put(0x1F4A5, star("F06A24", 50, 50, 49, 0.6, 11), star("FFC22E", 50, 50, 32, 0.6, 11), star(WHITE, 50, 50, 14, 0.6, 9)); put(0x1F4A8, line("AEBBC8", 11, 6, 36, 58, 36, 66, 26, 56, 18), line("AEBBC8", 11, 10, 56, 82, 56, 90, 68, 78, 78), line("AEBBC8", 11, 18, 76, 50, 76, 54, 88, 44, 92)); put(0x1F4AC, path("8CC8F5", "M12 8H88C96 8 98 12 98 20V64C98 72 94 74 88 74H48L26 96V74H12C4 74 2 72 2 64V20C2 12 4 8 12 8Z"), *[ell(WHITE, x, 41, 7) for x in (28, 50, 72)]); put(0x1F5E8, ICONS[0x1F4AC][0]); put(0x1F4AD, ell("DDE8F2", 34, 38, 28, 24), ell("DDE8F2", 64, 34, 30, 26), ell("DDE8F2", 56, 56, 34, 18), ell("DDE8F2", 26, 80, 9), ell("DDE8F2", 12, 94, 5)); put(0x1F5EF, star("F4F7FA", 50, 50, 49, 0.7, 10), line(RED, 9, 50, 28, 50, 54), ell(RED, 50, 70, 5.5))
put(0x2795, rect("5F7185", 41, 10, 18, 80, 4), rect("5F7185", 10, 41, 80, 18, 4)); put(0x2796, rect("5F7185", 10, 41, 80, 18, 4)); put(0x2797, rect("5F7185", 10, 42, 80, 16, 4), ell("5F7185", 50, 20, 10), ell("5F7185", 50, 80, 10)); put(0x267E, *[line("3E7FC4", 10, *[v for i in range(41) for t in [math.radians(i * 9)] for v in (50 + 44 * math.cos(t) / (1 + math.sin(t) ** 2), 50 + 62 * math.sin(t) * math.cos(t) / (1 + math.sin(t) ** 2))])]); arrow = [line(WHITE, 11, 50, 78, 50, 26), line(WHITE, 11, 28, 46, 50, 24, 72, 46)]
for i, c in enumerate((0x2B06, 0x2197, 0x27A1, 0x2198, 0x2B07, 0x2199, 0x2B05, 0x2196)): put(c, sign("3E7FC4"), moved(arrow, rot=45 * i))
put(0x2195, sign("3E7FC4"), line(WHITE, 10, 50, 20, 50, 80), line(WHITE, 10, 34, 34, 50, 18, 66, 34), line(WHITE, 10, 34, 66, 50, 82, 66, 66)); put(0x2194, moved(ICONS[0x2195], rot=90)); put((0x1F504, 0x1F503), sign("3E7FC4"), arc(WHITE, 9, 50, 50, 25, 25, 200, 330), arc(WHITE, 9, 50, 50, 25, 25, 20, 150), poly(WHITE, 84, 26, 80, 50, 60, 36), poly(WHITE, 16, 74, 20, 50, 40, 64))
for c, col in ((0x1F534, "E0352B"), (0x1F7E0, "F58B2E"), (0x1F7E1, "FFCF2E"), (0x1F7E2, "4CAF50"), (0x1F535, "3E7FC4"), (0x1F7E3, "9A5BC8"), (0x1F7E4, "8A5A34"), (0x26AB, "2B313A"), (0x26AA, "E4EAF0")): put(c, ell(col, 50, 50, 45))
for c, col in ((0x1F7E5, "E0352B"), (0x1F7E7, "F58B2E"), (0x1F7E8, "FFCF2E"), (0x1F7E9, "4CAF50"), (0x1F7E6, "3E7FC4"), (0x1F7EA, "9A5BC8"), (0x1F7EB, "8A5A34"), (0x2B1B, "2B313A"), (0x2B1C, "E4EAF0")): put(c, rect(col, 5, 5, 90, 90, 8))
put(0x1F536, poly("F58B2E", 50, 2, 98, 50, 50, 98, 2, 50)); put(0x1F537, poly("3E7FC4", 50, 2, 98, 50, 50, 98, 2, 50)); put(0x1F538, poly("F58B2E", 50, 24, 76, 50, 50, 76, 24, 50)); put(0x1F539, poly("3E7FC4", 50, 24, 76, 50, 50, 76, 24, 50)); put(0x1F53A, poly("E0352B", 50, 12, 98, 90, 2, 90)); put(0x1F53B, poly("E0352B", 50, 88, 98, 10, 2, 10)); put(0x2B55, ring("E0352B", 50, 50, 36, 17))
PLAY = "F58B2E"
put(0x25B6, sign(PLAY, poly(WHITE, 32, 22, 32, 78, 78, 50))); put(0x25C0, sign(PLAY, poly(WHITE, 68, 22, 68, 78, 22, 50))); put(0x23F8, sign(PLAY, rect(WHITE, 28, 24, 15, 52, 2), rect(WHITE, 57, 24, 15, 52, 2))); put(0x23F9, sign(PLAY, rect(WHITE, 27, 27, 46, 46, 3))); put(0x23FA, sign(PLAY, ell(WHITE, 50, 50, 25))); put(0x23E9, sign(PLAY, poly(WHITE, 16, 26, 16, 74, 48, 50), poly(WHITE, 48, 26, 48, 74, 82, 50))); put(0x23EA, sign(PLAY, poly(WHITE, 84, 26, 84, 74, 52, 50), poly(WHITE, 52, 26, 52, 74, 18, 50))); put(0x23ED, sign(PLAY, poly(WHITE, 16, 28, 16, 72, 44, 50), poly(WHITE, 44, 28, 44, 72, 72, 50), rect(WHITE, 74, 28, 9, 44))); put(0x23EE, sign(PLAY, poly(WHITE, 84, 28, 84, 72, 56, 50), poly(WHITE, 56, 28, 56, 72, 28, 50), rect(WHITE, 17, 28, 9, 44)))
put(0x2139, sign("3E7FC4", ell(WHITE, 50, 26, 8), rect(WHITE, 42, 40, 16, 42, 3))); put(0x1F197, sign("3E7FC4", arc(WHITE, 9, 30, 50, 13, 20, 0, 360), line(WHITE, 9, 57, 29, 57, 71), line(WHITE, 9, 80, 29, 58, 51, 80, 71))); put(0x1F195, sign("F58B2E", line(WHITE, 6.5, 12, 66, 12, 34, 30, 66, 30, 34), line(WHITE, 6.5, 54, 34, 40, 34, 40, 66, 54, 66), line(WHITE, 6.5, 40, 50, 52, 50), line(WHITE, 6.5, 62, 34, 68, 66, 75, 44, 82, 66, 88, 34))); put(0x1F198, sign("E0352B", line(WHITE, 6.5, 30, 34, 14, 34, 14, 50, 30, 50, 30, 66, 14, 66), arc(WHITE, 6.5, 50, 50, 9, 16, 0, 360), line(WHITE, 6.5, 86, 34, 70, 34, 70, 50, 86, 50, 86, 66, 70, 66)))
put(0x1F170, sign("E0352B", line(WHITE, 10, 26, 78, 50, 22, 74, 78), line(WHITE, 9, 36, 60, 64, 60))); put(0x1F171, sign("E0352B", line(WHITE, 10, 32, 24, 32, 76, 60, 76, 70, 64, 60, 50, 32, 50), line(WHITE, 10, 32, 24, 58, 24, 66, 36, 58, 50))); put(0x1F17F, sign("3E7FC4", line(WHITE, 11, 34, 80, 34, 22, 62, 22, 72, 38, 62, 54, 34, 54))); put(0x1F6BB, sign("3E7FC4", ell(WHITE, 30, 22, 8), rect(WHITE, 21, 33, 18, 46, 5), ell(WHITE, 70, 22, 8), poly(WHITE, 70, 32, 84, 66, 56, 66), rect(WHITE, 63, 64, 14, 16, 3)))
put(0x262E, sign(PURPLE, ring(WHITE, 50, 50, 31, 7), line(WHITE, 7, 50, 19, 50, 81), line(WHITE, 7, 28, 72, 50, 50, 72, 72))); put(0x262F, ell("9A5BC8", 50, 50, 46), ell(WHITE, 50, 50, 38), path("9A5BC8", "M50 12C75 12 88 30 88 50C88 70 74 88 50 88C62 88 69 79 69 69C69 60 62 50 50 50C38 50 31 41 31 31C31 21 38 12 50 12Z"), ell(WHITE, 50, 69, 6), ell("9A5BC8", 50, 31, 6)); put((0x2660,), path("2B313A", "M50 4C56 26 94 36 94 60C94 80 68 84 56 70L62 96H38L44 70C32 84 6 80 6 60C6 36 44 26 50 4Z")); put(0x2663, ell("2B313A", 50, 26, 21), ell("2B313A", 26, 58, 21), ell("2B313A", 74, 58, 21), poly("2B313A", 50, 40, 64, 96, 36, 96)); put(0x2666, poly(RED, 50, 2, 86, 50, 50, 98, 14, 50))
put(0x1F6A9, line("5F7185", 6, 20, 4, 20, 98), poly(RED, 22, 6, 90, 28, 22, 52)); put(0x1F3C1, line("5F7185", 6, 12, 4, 12, 98), rect("F8FAFD", 14, 8, 80, 52), *[rect("2B313A", 14 + i * 16, 8 + j * 13, 16, 13) for i in range(5) for j in range(4) if (i + j) % 2 == 0]); put(0x1F3F3, line("5F7185", 6, 12, 4, 12, 98), rect("EEF2F7", 14, 8, 80, 52, 2)); put(0x1F3F4, line("5F7185", 6, 12, 4, 12, 98), rect("2B313A", 14, 8, 80, 52, 2))

# ---------------------------------------------------------------- flags: simple ones
section("Flags")
FW, FR, FB, FG_, FY, FK = "F8FAFD", "D8202E", "1F4FA0", "1E8A4A", "FFCB1E", "23282F"


def flag(name, *shapes):
    a, b = (ord(c) - 65 for c in name)
    put(0xF1000 + a * 26 + b, rect("C5CED8", 1, 17, 98, 66, 5), *shapes)


def bars(name, *cols, down=0, extra=()):
    n = len(cols)
    flag(name, *[rect(c, 3 + 94 * i / n, 19, 94 / n + .1, 62) if down else rect(c, 3, 19 + 62 * i / n, 94, 62 / n + .1) for i, c in enumerate(cols)], *extra)


for n, cols in {"FR": (FB, FW, FR), "IT": (FG_, FW, FR), "IE": (FG_, FW, "F08A2E"), "BE": (FK, FY, FR), "RO": (FB, FY, FR), "NG": (FG_, FW, FG_), "PE": (FR, FW, FR), "ML": (FG_, FY, FR), "TD": (FB, FY, FR), "GN": (FR, FY, FG_), "CI": ("F08A2E", FW, FG_)}.items(): bars(n, *cols, down=1)
for n, cols in {"DE": (FK, FR, FY), "NL": ("B02030", FW, "23468A"), "LU": (FR, FW, "3FA0D8"), "AT": (FR, FW, FR), "HU": (FR, FW, FG_), "BG": (FW, FG_, FR), "RU": (FW, FB, FR), "UA": ("2F6FC8", FY), "PL": (FW, FR), "ID": (FR, FW), "MC": (FR, FW), "EE": ("3F7FC8", FK, FW), "LT": (FY, FG_, FR), "LV": ("8A2030", "8A2030", FW, "8A2030", "8A2030"), "AM": (FR, FB, "F0A020"), "YE": (FR, FW, FK), "BO": (FR, FY, FG_), "GA": (FG_, FY, "3F7FC8"), "SL": (FG_, FW, "3F7FC8"), "CO": (FY, FY, FB, FR), "ES": (FR, FY, FY, FR), "TH": (FR, FW, FB, FB, FW, FR), "IN": ("F08A2E", FW, FG_)}.items(): bars(n, *cols)
bars("CZ", FW, FR, extra=(poly(FB, 3, 19, 48, 50, 3, 81),)); bars("SK", FW, FB, FR, extra=(path(FR, "M16 30H44V52C44 62 36 68 30 70C24 68 16 62 16 52Z"), rect(FW, 28, 34, 4, 26), rect(FW, 23, 39, 14, 4), rect(FW, 21, 47, 18, 4))); bars("SI", FW, FB, FR, extra=(path(FB, "M18 26H40V44C40 50 34 54 29 56C24 54 18 50 18 44Z"), poly(FW, 29, 34, 38, 48, 20, 48))); bars("HR", FR, FW, FB, extra=(rect(FW, 38, 32, 24, 30), *[rect(FR, 38 + i * 6, 32 + j * 6, 6, 6) for i in range(4) for j in range(5) if (i + j) % 2 == 0])); bars("RS", FR, FB, FW, extra=(path(FW, "M28 30H46V52C46 58 40 62 37 64C34 62 28 58 28 52Z"), rect(FR, 31, 34, 12, 20))); bars("MX", FG_, FW, FR, down=1, extra=(ell("8A5A34", 50, 50, 8),)); bars("PT", FG_, FG_, FR, FR, FR, down=1, extra=(ell(FY, 40, 50, 13), rect(FR, 34, 42, 12, 15, 3), rect(FW, 37, 45, 6, 9))); bars("AR", "7FBCE8", FW, "7FBCE8", extra=(ell("F0B020", 50, 50, 8),)); bars("EG", FR, FW, FK, extra=(ell("C89A2A", 50, 50, 7),)); bars("IR", FG_, FW, FR, extra=(ell(FR, 50, 50, 6),)); bars("AF", FK, FR, FG_, down=1); bars("GH", FR, FY, FG_, extra=(star(FK, 50, 50, 11),)); bars("SN", FG_, FY, FR, down=1, extra=(star(FG_, 50, 50, 11),)); bars("CM", FG_, FR, FY, down=1, extra=(star(FY, 50, 50, 10),)); bars("KE", FK, FR, FG_, extra=(ell(FW, 50, 50, 11, 22), ell(FR, 50, 50, 7, 18))); bars("SG", FR, FW, extra=(ell(FW, 22, 34, 10), ell(FR, 26, 34, 9)))
cross = lambda name, bg, c, inner=None: flag(name, rect(bg, 3, 19, 94, 62), rect(c, 28, 19, 14, 62), rect(c, 3, 43, 94, 14), *([rect(inner, 31.5, 19, 7, 62), rect(inner, 3, 46.5, 94, 7)] if inner else []))
cross("SE", "1F5FA8", FY); cross("DK", FR, FW); cross("FI", FW, "1F4FA0"); cross("NO", FR, FW, FB); cross("IS", FB, FW, FR); flag("CH", rect(FR, 3, 19, 94, 62), rect(FW, 44, 32, 12, 36), rect(FW, 32, 44, 36, 12)); flag("GR", *[rect(FB if i % 2 == 0 else FW, 3, 19 + i * 6.89, 94, 7) for i in range(9)], rect(FB, 3, 19, 34.5, 34.5), rect(FW, 16.8, 19, 7, 34.5), rect(FW, 3, 32.8, 34.5, 7))
uk = [rect(FB, 3, 19, 94, 62), line(FW, 13, 9, 23, 91, 77), line(FW, 13, 91, 23, 9, 77), line(FR, 4.5, 8, 22, 92, 78), line(FR, 4.5, 92, 22, 8, 78), rect(FW, 40, 19, 20, 62), rect(FW, 3, 40, 94, 20), rect(FR, 44, 19, 12, 62), rect(FR, 3, 44, 94, 12)]
flag("GB", *uk); flag("US", *[rect(FR if i % 2 == 0 else FW, 3, 19 + i * 4.77, 94, 4.9) for i in range(13)], rect("2A3F7A", 3, 19, 42, 33.4), *[star(FW, 9 + i * 7.5, 24 + j * 6, 2.6) for i in range(5) for j in range(5)]); flag("CA", rect(FR, 3, 19, 94, 62), rect(FW, 27, 19, 46, 62), *moved(leaf(FR, FR), 0, 0, 0.42)); flag("JP", rect(FW, 3, 19, 94, 62), ell("C8102E", 50, 50, 19)); flag("KR", rect(FW, 3, 19, 94, 62), ell(FR, 50, 50, 17), path(FB, "M33 50C36 42 46 44 50 50C54 56 64 58 67 50C67 72 33 72 33 50Z"), *[line(FK, 3, x, y, x + 9 * s, y + 9) for x, y, s in ((18, 34, -1), (82, 34, 1), (18, 58, 1), (82, 58, -1))]); flag("CN", rect("DE2910", 3, 19, 94, 62), star(FY, 22, 37, 12), *[star(FY, x, y, 4) for x, y in ((40, 26), (46, 33), (46, 43), (40, 50))]); flag("VN", rect("DA251D", 3, 19, 94, 62), star(FY, 50, 51, 22, 0.4)); flag("TR", rect("E30A17", 3, 19, 94, 62), ell(FW, 40, 50, 17), ell("E30A17", 44, 50, 14), star(FW, 62, 50, 9, 0.4, 5, 0)); flag("BR", rect("1F9A48", 3, 19, 94, 62), poly(FY, 50, 24, 92, 50, 50, 76, 8, 50), ell("23357A", 50, 50, 15), arc(FW, 3, 44, 68, 22, 22, 235, 310)); flag("IL", rect(FW, 3, 19, 94, 62), rect("2F5FC0", 3, 26, 94, 8), rect("2F5FC0", 3, 66, 94, 8), line("2F5FC0", 2.4, 50, 38, 60, 56, 40, 56, 50, 38), line("2F5FC0", 2.4, 50, 62, 60, 44, 40, 44, 50, 62)); flag("AU", rect("1F3F8A", 3, 19, 94, 62), *moved(uk, -23.5, -15.5, 0.5), *[star(FW, x, y, r, 0.5, 7) for x, y, r in ((26, 68, 7), (74, 30, 5), (84, 46, 5), (64, 50, 5), (74, 70, 5))]); flag("NZ", rect("1F3F8A", 3, 19, 94, 62), *moved(uk, -23.5, -15.5, 0.5), *[star(FR, x, y, 5) for x, y in ((74, 30), (84, 46), (64, 48), (74, 68))]); flag("ZA", rect(FR, 3, 19, 94, 31), rect(FB, 3, 50, 94, 31), poly(FW, 3, 19, 20, 19, 48, 40, 97, 40, 97, 60, 48, 60, 20, 81, 3, 81), poly(FG_, 3, 19, 12, 19, 46, 44, 97, 44, 97, 56, 46, 56, 12, 81, 3, 81), poly(FY, 3, 28, 33, 50, 3, 72), poly(FK, 3, 33, 26, 50, 3, 67))
flag("EU", rect("1F3F9A", 3, 19, 94, 62), *[star(FY, 50 + 21 * math.cos(math.radians(a)), 50 + 21 * math.sin(math.radians(a)), 4.4) for a in range(0, 360, 30)]); flag("CL", rect(FW, 3, 19, 94, 31), rect(FR, 3, 50, 94, 31), rect(FB, 3, 19, 32, 31), star(FW, 19, 35, 9)); flag("CU", *[rect(FB if i % 2 == 0 else FW, 3, 19 + i * 12.4, 94, 12.5) for i in range(5)], poly(FR, 3, 19, 50, 50, 3, 81), star(FW, 18, 50, 9)); flag("PH", rect(FB, 3, 19, 94, 31), rect(FR, 3, 50, 94, 31), poly(FW, 3, 19, 52, 50, 3, 81), star(FY, 18, 50, 9, 0.5, 8)); flag("PK", rect(FW, 3, 19, 94, 62), rect("0F5030", 26, 19, 71, 62), ell(FW, 60, 51, 17), ell("0F5030", 66, 46, 15), star(FW, 72, 40, 7)); flag("SA", rect("1F7A3E", 3, 19, 94, 62), line(FW, 4, 26, 42, 74, 42), line(FW, 3, 26, 64, 70, 64))
LETTER = {}  # the letters of flags that are not here: A to Z in a box
SEGMENTS = {"A": "28 78 50 22 72 78|37 58 63 58", "B": "34 22 34 78 58 78 67 64 58 50 34 50|34 22 56 22 64 36 56 50", "C": "68 32 54 22 38 28 32 50 38 72 54 78 68 68", "D": "34 22 34 78 52 78 68 64 68 36 52 22 34 22", "E": "66 22 34 22 34 78 66 78|34 50 60 50", "F": "66 22 34 22 34 78|34 50 60 50", "G": "68 32 54 22 38 28 32 50 38 72 54 78 68 70 68 54 54 54", "H": "32 22 32 78|68 22 68 78|32 50 68 50", "I": "50 22 50 78", "J": "62 22 62 66 50 78 36 70", "K": "34 22 34 78|66 22 36 52 68 78", "L": "36 22 36 78 66 78", "M": "26 78 30 22 50 58 70 22 74 78", "N": "32 78 32 22 68 78 68 22", "O": "50 22 32 34 32 66 50 78 68 66 68 34 50 22", "P": "34 78 34 22 58 22 67 37 58 52 34 52", "Q": "50 22 32 34 32 66 50 78 68 66 68 34 50 22|54 64 70 82", "R": "34 78 34 22 58 22 67 37 58 52 34 52|50 52 68 78", "S": "66 30 52 22 36 28 38 46 62 54 66 70 50 78 34 70", "T": "30 22 70 22|50 22 50 78", "U": "32 22 32 66 50 78 68 66 68 22", "V": "30 22 50 78 70 22", "W": "24 22 36 78 50 40 64 78 76 22", "X": "30 22 70 78|70 22 30 78", "Y": "30 22 50 52 70 22|50 52 50 78", "Z": "32 22 68 22 32 78 68 78"}
for i, (ch, d) in enumerate(SEGMENTS.items()):
    put(0x1F1E6 + i, rect("3E7FC4", 12, 6, 76, 88, 12), *[line(WHITE, 9, *map(float, part.split())) for part in d.split("|")])

# ---------------------------------------------------------------- the font
UNITS, WIDTH, SCALE, LEFT, TOP = 1000, 1240, 11.2, 60, 930
palette, colours, glyphs, layers, cmap = [], {}, {".notdef": TTGlyphPen(None).glyph()}, {}, {}


def draw(contours):
    pen = TTGlyphPen(None)
    curves = Cu2QuPen(pen, 2.0, reverse_direction=False)
    at = lambda x, y: (round(LEFT + x * SCALE), round(TOP - y * SCALE))
    for con in contours:
        curves.moveTo(at(*con[0][1:]))
        for step in con[1:]:
            if step[0] == "L":
                if at(*step[1:]) != at(*con[0][1:]) or step is not con[-1]:
                    curves.lineTo(at(*step[1:]))
            else:
                curves.curveTo(at(*step[1:3]), at(*step[3:5]), at(*step[5:7]))
        curves.closePath()
    return pen.glyph()


seen = {}
for code, shapes in sorted(ICONS.items()):
    joined = []  # neighbours of one colour are one layer
    for col, contours in shapes:
        if joined and joined[-1][0] == col:
            joined[-1][1].extend(contours)
        else:
            joined.append((col, list(contours)))
    name = f"u{code:05X}"
    glyphs[name] = TTGlyphPen(None).glyph()
    cmap[code] = name
    layers[name] = []
    for col, contours in joined:
        key_ = repr(contours)
        if key_ not in seen:
            seen[key_] = f"s{len(seen)}"
            glyphs[seen[key_]] = draw(contours)
        if col not in colours:
            colours[col] = len(palette)
            palette.append(tuple(int(col[i:i + 2], 16) / 255 for i in (0, 2, 4)) + (1.0,))
        layers[name].append((seen[key_], colours[col]))
    whole = TTGlyphPen(glyphs)  # all layers in one colour, for whoever knows no colours
    for part, _ in layers[name]:
        whole.addComponent(part, (1, 0, 0, 1, 0, 0))
    glyphs[name] = whole.glyph()
fb = FontBuilder(UNITS, isTTF=True)
fb.setupGlyphOrder(list(glyphs))
fb.setupCharacterMap(cmap)
fb.setupGlyf(glyphs)
fb.setupHorizontalMetrics({n: (WIDTH, getattr(fb.font["glyf"][n], "xMin", 0)) for n in glyphs})
fb.setupHorizontalHeader(ascent=950, descent=-250)
fb.setupNameTable({"familyName": "RDX Emoji", "styleName": "Regular"})
fb.setupOS2(sTypoAscender=950, sTypoDescender=-250, usWinAscent=950, usWinDescent=250)
fb.setupPost(keepGlyphNames=False)
fb.font["COLR"] = buildCOLR(layers, version=0)
fb.font["CPAL"] = buildCPAL([palette])
fb.font["head"].created = fb.font["head"].modified = 3800000000  # (the same file each time)
fb.font.recalcTimestamp = False
out = os.path.join(ROOT, "user", "files", "RDXEmoji.ttf")
fb.save(out)
print(len(ICONS), "emoji,", len(glyphs), "outlines,", len(palette), "colours,", os.path.getsize(out), "bytes")
if len(sys.argv) > 1:
    from PIL import Image, ImageDraw, ImageFont
    font, cols, cell = ImageFont.truetype(out, 48), 30, 66
    sheet = Image.new("RGB", (cols * cell, (len(ICONS) // cols + 1) * cell), "white")
    pen = ImageDraw.Draw(sheet)
    for i, code in enumerate(sorted(ICONS)):
        pen.text((i % cols * cell + 3, i // cols * cell + 3), chr(code), font=font, embedded_color=True)
    sheet.save(sys.argv[1])

# ---------------------------------------------------------------- the picker's list
COUNTRIES = dict(p.split("=") for p in """AF=Afghanistan|AM=Armenia|AR=Argentina|AT=Austria|AU=Australia|BE=Belgium|BG=Bulgaria|BO=Bolivia|BR=Brazil|CA=Canada|CH=Switzerland|CI=Ivory Coast|CL=Chile|CM=Cameroon|CN=China|CO=Colombia|CU=Cuba|CZ=Czechia|DE=Germany|DK=Denmark|EE=Estonia|EG=Egypt|ES=Spain|EU=European Union|FI=Finland|FR=France|GA=Gabon|GB=United Kingdom|GH=Ghana|GN=Guinea|GR=Greece|HR=Croatia|HU=Hungary|ID=Indonesia|IE=Ireland|IL=Israel|IN=India|IR=Iran|IS=Iceland|IT=Italy|JP=Japan|KE=Kenya|KR=South Korea|LT=Lithuania|LU=Luxembourg|LV=Latvia|MC=Monaco|ML=Mali|MX=Mexico|NG=Nigeria|NL=Netherlands|NO=Norway|NZ=New Zealand|PE=Peru|PH=Philippines|PK=Pakistan|PL=Poland|PT=Portugal|RO=Romania|RS=Serbia|RU=Russia|SA=Saudi Arabia|SE=Sweden|SG=Singapore|SI=Slovenia|SK=Slovakia|SL=Sierra Leone|SN=Senegal|TD=Chad|TH=Thailand|TR=Turkey|UA=Ukraine|US=United States|VN=Vietnam|YE=Yemen|ZA=South Africa""".split("|"))
MORE = {0x1F600: "happy smile", 0x1F601: "happy smile", 0x1F602: "lol laugh", 0x1F923: "lol laugh rofl", 0x1F606: "lol laugh", 0x1F609: "wink", 0x1F60A: "happy blush", 0x1F60D: "love", 0x1F970: "love",
        0x1F618: "love", 0x1F60E: "cool", 0x1F622: "sad", 0x1F62D: "sad cry", 0x1F641: "sad", 0x1F61E: "sad", 0x1F620: "mad", 0x1F621: "mad angry", 0x1F914: "hmm", 0x1F631: "scared omg", 0x1F632: "wow",
        0x1F62E: "wow", 0x1F92F: "wow mind blown", 0x1F973: "party birthday", 0x1F974: "drunk", 0x1F922: "sick", 0x1F92E: "sick vomit", 0x1F634: "tired zzz", 0x1F644: "whatever", 0x1F913: "geek", 0x1F917: "hug",
        0x2764: "love red", 0x1F44D: "yes ok good like", 0x1F44E: "no bad", 0x1F44C: "perfect", 0x1F44F: "bravo", 0x1F64F: "please thanks pray", 0x1F4AA: "strong muscle", 0x1F44B: "hello bye", 0x270C: "peace",
        0x1F389: "tada congratulations", 0x1F382: "cake", 0x1F381: "gift", 0x1F525: "hot lit", 0x2728: "new magic", 0x1F4A9: "poop shit", 0x1F480: "dead", 0x1F916: "bot", 0x1F468: "male", 0x1F469: "female",
        0x2705: "yes done ok tick", 0x2714: "yes done tick", 0x274C: "no wrong x", 0x26A0: "attention", 0x1F6AB: "forbidden no", 0x2757: "important", 0x1F4AF: "perfect", 0x1F680: "launch", 0x1F4BB: "laptop", 0x1F41B: "caterpillar insect",
        0x1F697: "car", 0x1F699: "car suv", 0x2708: "plane flight", 0x1F4DE: "phone call", 0x1F4F1: "phone", 0x2615: "coffee tea", 0x1F37A: "beer", 0x1F37B: "beer cheers", 0x1F942: "cheers", 0x1F355: "pizza",
        0x1F35F: "chips", 0x1F41F: "fish", 0x26BD: "football", 0x1F3C6: "win cup", 0x1F4B0: "dollar rich", 0x1F512: "secure", 0x1F511: "password", 0x2699: "settings", 0x1F527: "tool settings", 0x1F50D: "search find",
        0x1F5D1: "bin trash delete", 0x1F4BE: "save", 0x2709: "mail letter", 0x23F0: "time", 0x231A: "time", 0x1F31E: "sunny", 0x2600: "sunny weather", 0x1F327: "rainy weather", 0x2744: "cold winter", 0x26C4: "winter", 0x1F384: "xmas"}
SIGNS = "–—…„“”‚‘’«»‹›•·†‡§¶©®™°′″№¡¿€£¥₹₽₩₿₴₺₫¢¤±×÷≠≈≤≥∞√∑∏∫∂∆∈∉∅∩∪⊂⊃∀∃¬∧∨∝∠⊕⊗←↑→↓↔↕⇐⇒⇔⇧⌘⌥⏎½¼¾⅓⅔⅛¹²³⁴⁵⁶⁷⁸⁹⁰ⁿ₀₁₂₃αβγδεζηθικλμνξοπρστυφχψωΓΔΘΛΞΠΣΦΨΩßæÆøØåÅœŒłŁđĐþÞðÐıñÑçÇ■□▪▫●○◆◇▲△▼▽◄►★☆✓✗♀♂♪♫"
known = set()
from fontTools.ttLib import TTFont  # noqa: E402
for file in ("LiberationSans-Regular.ttf", "DejaVuSans.ttf"):
    known |= set(TTFont(os.path.join(ROOT, "user", "files", file)).getBestCmap())
SECTIONS.append(("Characters", [ord(c) for c in dict.fromkeys(SIGNS) if ord(c) in known]))
print("not in a font:", "".join(c for c in SIGNS if ord(c) not in known))


def called(code):
    if code >= 0xF1000:
        both = divmod(code - 0xF1000, 26)
        return "flag " + COUNTRIES[chr(65 + both[0]) + chr(65 + both[1])]
    name = unicodedata.name(chr(code)).lower()
    for a, b in (("smiling face with open mouth", "smiling face"), ("black ", ""), ("white ", ""), ("latin ", ""), (" sign", ""), ("heavy ", "")):
        name = name.replace(a, b) if len(name.replace(a, b)) > 3 else name
    return name


with open(os.path.join(ROOT, "user", "desktop", "emoji.inc"), "w", newline="\n") as f:
    f.write("/* GENERATED by tools/genemoji.py: do not edit. */\n/* (names, then a | and other words to find them by) */\nstatic const struct { unsigned code; const char *name; } EMOJI[] = {\n")
    firsts, total = [], 0
    for name, codes in SECTIONS:
        firsts.append((name, total))
        total += len(codes)
        for c in codes:
            f.write(f'    {{{c:#x}, "{called(c)}{"|" + MORE[c] if c in MORE else ""}"}},\n')
    f.write("};\n#define EMOJI_COUNT %d\nstatic const struct { const char *name; int first; } EMOJI_SECTIONS[] = {\n" % total)
    for name, first in firsts:
        f.write(f'    {{"{name}", {first}}},\n')
    f.write("};\n#define EMOJI_SECTION_COUNT %d\n" % len(firsts))
