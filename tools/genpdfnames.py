"""Writes user/pdf/names.h: what the letters in PDF fonts are called, and the
usual encodings. The names are in the lists every font tool has (fontTools
is used here; it has to be installed to run this, not to build RDX)."""
import os
from fontTools import agl
from fontTools.cffLib import cffStandardStrings
from fontTools.encodings.MacRoman import MacRoman
from fontTools.encodings.StandardEncoding import StandardEncoding

SYMBOL = {32: "space exclam universal numbersign existential percent ampersand suchthat parenleft parenright asteriskmath plus comma minus period slash "
              "zero one two three four five six seven eight nine colon semicolon less equal greater question congruent Alpha Beta Chi Delta Epsilon Phi Gamma Eta Iota theta1 "
              "Kappa Lambda Mu Nu Omicron Pi Theta Rho Sigma Tau Upsilon sigma1 Omega Xi Psi Zeta bracketleft therefore bracketright perpendicular underscore radicalex "
              "alpha beta chi delta epsilon phi gamma eta iota phi1 kappa lambda mu nu omicron pi theta rho sigma tau upsilon omega1 omega xi psi zeta braceleft bar braceright similar",
          160: "Euro Upsilon1 minute lessequal fraction infinity florin club diamond heart spade arrowboth arrowleft arrowup arrowright arrowdown degree plusminus second greaterequal "
               "multiply proportional partialdiff bullet divide notequal equivalence approxequal ellipsis arrowvertex arrowhorizex carriagereturn aleph Ifraktur Rfraktur weierstrass "
               "circlemultiply circleplus emptyset intersection union propersuperset reflexsuperset notsubset propersubset reflexsubset element notelement angle gradient "
               "registerserif copyrightserif trademarkserif product radical dotmath logicalnot logicaland logicalor arrowdblboth arrowdblleft arrowdblup arrowdblright arrowdbldown "
               "lozenge angleleft registersans copyrightsans trademarksans summation parenlefttp parenleftex parenleftbt bracketlefttp bracketleftex bracketleftbt bracelefttp "
               "braceleftmid braceleftbt braceex .notdef angleright integral integraltp integralex integralbt parenrighttp parenrightex parenrightbt bracketrighttp bracketrightex "
               "bracketrightbt bracerighttp bracerightmid bracerightbt"}
symbol = [".notdef"] * 256
for at, names in SYMBOL.items():
    for i, n in enumerate(names.split()):
        symbol[at + i] = n
assert symbol[126] == "similar" and symbol[254] == "bracerightbt" and symbol[241] == "angleright"

known = dict(agl.AGL2UV)
full = dict(agl.LEGACY_AGL2UV) if hasattr(agl, "LEGACY_AGL2UV") else {}
for n in set(symbol) | {"radicalex", "nbspace", "sfthyphen", "middot", "overscore", "macron", "Euro", "mu1", "dotlessj", "ff", "ffi", "ffl", "fi", "fl", "Delta", "Omega", "mu", "commaaccent", "afii61352", "afii08941"}:
    if n not in known and n in full:
        v = full[n]
        known[n] = v if isinstance(v, int) else v[0]
for n, v in full.items():  # (the older, longer list: European letters and signs only)
    v = v if isinstance(v, int) else v[0]
    if n not in known and (v < 0x590 or 0x2000 <= v < 0x2700) and len(n) < 24:
        known[n] = v
known.update({"onesuperior": 0xB9, "twosuperior": 0xB2, "threesuperior": 0xB3, "apple": 0xF8FF})
known.update({"Delta": 0x394, "Omega": 0x3A9, "mu": 0xB5, "radicalex": 0x203E, "arrowvertex": 0x23D0, "arrowhorizex": 0x23AF, "registerserif": 0xAE, "copyrightserif": 0xA9, "trademarkserif": 0x2122,
              "registersans": 0xAE, "copyrightsans": 0xA9, "trademarksans": 0x2122, "parenlefttp": 0x239B, "parenleftex": 0x239C, "parenleftbt": 0x239D, "bracketlefttp": 0x23A1, "bracketleftex": 0x23A2,
              "bracketleftbt": 0x23A3, "bracelefttp": 0x23A7, "braceleftmid": 0x23A8, "braceleftbt": 0x23A9, "braceex": 0x23AA, "integralex": 0x23AE, "parenrighttp": 0x239E, "parenrightex": 0x239F,
              "parenrightbt": 0x23A0, "bracketrighttp": 0x23A4, "bracketrightex": 0x23A5, "bracketrightbt": 0x23A6, "bracerighttp": 0x23AB, "bracerightmid": 0x23AC, "bracerightbt": 0x23AD,
              "ff": 0xFB00, "ffi": 0xFB03, "ffl": 0xFB04, "dotlessj": 0x237, "nbspace": 0xA0, "middot": 0xB7, "sfthyphen": 0xAD})
DINGS = ("2701 2702 2703 2704 260E 2706 2707 2708 2709 261B 261E 270C 270D 270E 270F 2710 2711 2712 2713 2714 2715 2716 2717 2718 2719 271A 271B 271C 271D 271E 271F 2720 2721 2722 2723 2724 2725 2726 2727 2605 "
         "2729 272A 272B 272C 272D 272E 272F 2730 2731 2732 2733 2734 2735 2736 2737 2738 2739 273A 273B 273C 273D 273E 273F 2740 2741 2742 2743 2744 2745 2746 2747 2748 2749 274A 274B 25CF 274D 25A0 274F 2750 2751 "
         "2752 25B2 25BC 25C6 2756 25D7 2758 2759 275A 275B 275C 275D 275E").split()
dings = [0] * 256
dings[32] = 32
for i, h in enumerate(DINGS):
    dings[33 + i] = int(h, 16)
for i in range(7):
    dings[161 + i] = 0x2761 + i
for i, u in enumerate([0x2663, 0x2666, 0x2665, 0x2660]):
    dings[168 + i] = u
for i in range(10):
    dings[172 + i] = 0x2460 + i
for i in range(30):
    dings[182 + i] = 0x2776 + i
dings[212] = 0x2794
dings[213:216] = [0x2192, 0x2194, 0x2195]
for i in range(216, 255):
    dings[i] = 0x2798 + i - 216 if i != 240 else 0

back = {}
for n, u in sorted(agl.AGL2UV.items()):
    back.setdefault(u if isinstance(u, int) else u[0], n)
win = []
for i in range(256):
    try:
        u = ord(bytes([i]).decode("cp1252")) if i >= 32 else 0
    except UnicodeDecodeError:
        u = 0x2022
    win.append({0xA0: "space", 0xAD: "hyphen", 0xB5: "mu", 0xB7: "periodcentered", 0xAF: "macron", 0x20: "space", 0x2D: "hyphen", 0x7F: "bullet"}.get(u, back.get(u, ".notdef")))
mac = [n if n != "nbspace" else "space" for n in (list(MacRoman) + [".notdef"] * 256)[:256]]


def words(name, items):
    out, line = [f"static const char {name}[] ="], ""
    for w in items:
        if len(line) + len(w) > 150:
            out.append(f'    "{line}"')
            line = ""
        line += w + " "
    out.append(f'    "{line}";')
    return "\n".join(out)


table = sorted((n, u if isinstance(u, int) else u[0]) for n, u in known.items() if n != ".notdef")
rows, line = [], "   "
for n, u in table:
    item = f' {{"{n}", 0x{u:X}}},'
    if len(line) + len(item) > 170:
        rows.append(line)
        line = "   "
    line += item
rows.append(line)
text = f"""/* pdf/names.h - what letters are called in fonts, and the encodings PDF
   files count on. Written by tools/genpdfnames.py. */
#pragma once

/* Name and letter (Unicode), by name. */
static const struct {{ const char *name; unsigned short letter; }} LETTER_NAMES[] = {{
{chr(10).join(rows)}
}};
/* The 256 names of an encoding, one after the other. */
{words("ENC_STANDARD", StandardEncoding)}
{words("ENC_MAC", mac)}
{words("ENC_WIN", win)}
{words("ENC_SYMBOL", symbol)}
/* What the font ZapfDingbats has at each place. */
static const unsigned short DINGBATS[256] = {{{", ".join(hex(d) if d else "0" for d in dings)}}};
/* The names every CFF font knows by number. */
#define CFF_STRINGS {len(cffStandardStrings)}
{words("CFF_NAMES", cffStandardStrings)}
"""
at = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "user", "pdf", "names.h")
open(at, "w", encoding="utf-8", newline="\n").write(text)
print(len(table), "names,", len(text), "bytes")
missing = {n for e in (StandardEncoding, mac, win, symbol) for n in e} - {n for n, _ in table} - {".notdef"}
print("without a letter:", missing)
