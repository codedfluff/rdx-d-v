"""Makes src/layouts.rs, the keyboard layouts, from the tables Windows keeps
in its layout files (System32/KBD*.DLL). They are only read: no layout is
installed or switched to.   python tools/genkeys.py"""
import ctypes
import os
import sys
import unicodedata

# (name in RDX, letters by the clock, what it is called, Windows' file)
LAYOUTS = [
    ("us", "EN", "English (US)", "kbdus"), ("intl", "EN", "English (US, with accents)", "kbdusx"), ("uk", "EN", "English (UK)", "kbduk"),
    ("ie", "IE", "Irish", "kbdir"), ("ca", "CA", "Canadian (multilingual)", "kbdcan"), ("dvorak", "DV", "English (Dvorak)", "kbddv"),
    ("de", "DE", "German", "kbdgr"), ("ch", "CH", "German (Switzerland)", "kbdsg"), ("chfr", "CH", "French (Switzerland)", "kbdsf"),
    ("fr", "FR", "French", "kbdfr"), ("be", "BE", "Belgian", "kbdbe"), ("nl", "NL", "Dutch", "kbdne"), ("es", "ES", "Spanish", "kbdsp"),
    ("latam", "ES", "Spanish (Latin America)", "kbdla"), ("pt", "PT", "Portuguese", "kbdpo"), ("br", "PT", "Portuguese (Brazil)", "kbdbr"),
    ("it", "IT", "Italian", "kbdit"), ("dk", "DA", "Danish", "kbdda"), ("no", "NO", "Norwegian", "kbdno"), ("se", "SV", "Swedish", "kbdsw"),
    ("fi", "FI", "Finnish", "kbdfi"), ("is", "IS", "Icelandic", "kbdic"), ("ee", "ET", "Estonian", "kbdest"), ("lv", "LV", "Latvian", "kbdlv1"),
    ("lt", "LT", "Lithuanian", "kbdlt1"), ("pl", "PL", "Polish", "kbdpl1"), ("cz", "CS", "Czech", "kbdcz"), ("sk", "SK", "Slovak", "kbdsl"),
    ("hu", "HU", "Hungarian", "kbdhu"), ("ro", "RO", "Romanian", "kbdropr"), ("hr", "HR", "Croatian, Slovenian", "kbdcr"),
    ("al", "SQ", "Albanian", "kbdal"), ("tr", "TR", "Turkish", "kbdtuq"), ("gr", "EL", "Greek", "kbdhe"), ("ru", "RU", "Russian", "kbdru"),
    ("ua", "UK", "Ukrainian", "kbdur1"), ("by", "BE", "Belarusian", "kbdblr"), ("bg", "BG", "Bulgarian", "kbdbgph1"),
    ("rs", "SR", "Serbian (Cyrillic)", "kbdycc"), ("mk", "MK", "Macedonian", "kbdmac"),
]
US = "\0\x1b1234567890-=\x08\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 "
CODES = [c for c in range(2, 0x3A) if c < len(US) and US[c] >= " " and c != 0x37] + [0x56, 0x73]

P, W, B, H, D = ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint8, ctypes.c_uint16, ctypes.c_uint32


class Tables(ctypes.Structure):
    _fields_ = [("modifiers", P), ("chars", P), ("dead", P), ("names", P), ("names2", P), ("names3", P), ("keys", P), ("key_count", B)]


class CharTable(ctypes.Structure):
    _fields_ = [("rows", P), ("columns", B), ("size", B)]


# Accents the layouts put on dead keys, as combining characters.
MARKS = {0x60: 0x300, 0xB4: 0x301, 0x27: 0x301, 0x5E: 0x302, 0x7E: 0x303, 0x2DC: 0x303, 0xAF: 0x304, 0x2D8: 0x306, 0x2D9: 0x307, 0xA8: 0x308,
         0x22: 0x308, 0xB0: 0x30A, 0x2DA: 0x30A, 0x2DD: 0x30B, 0x2C7: 0x30C, 0xB8: 0x327, 0x2DB: 0x328, 0x384: 0x301, 0x385: 0x344, 0x2BC: 0x301,
         0x2C6: 0x302, 0x2CB: 0x300, 0x2CA: 0x301, 0x2C9: 0x304, 0x2C: 0x327}


def layout(name, dll, composed):
    lib = ctypes.WinDLL(os.path.join(os.environ["SystemRoot"], "System32", dll + ".dll"))
    lib.KbdLayerDescriptor.restype = P
    t = Tables.from_address(lib.KbdLayerDescriptor())
    # which column of the rows below belongs to which Shift, Ctrl and Alt
    most = W.from_address(t.modifiers + 8).value
    column = lambda bits: B.from_address(t.modifiers + 10 + bits).value if bits <= most else 15
    columns = [0, column(1), column(6), column(7)]
    keys = (H * t.key_count).from_address(t.keys)
    rows, deads, caps = {}, {}, {}
    at = t.chars
    while CharTable.from_address(at).rows:
        table = CharTable.from_address(at)
        row = table.rows
        last = None
        while B.from_address(row).value:
            vk = B.from_address(row).value
            values = [W.from_address(row + 2 + 2 * i).value for i in range(table.columns)]
            if vk == 0xFF:
                deads[last] = values
            else:
                last = vk
                if vk not in rows:
                    rows[vk] = values
                    caps[vk] = B.from_address(row + 1).value & 1
            row += table.size
        at += ctypes.sizeof(CharTable)
    out = []
    for code in CODES:
        vk = keys[code] & 0xFF if code < t.key_count else 0
        if vk not in rows:
            continue
        got = []
        for c in columns:
            v = rows[vk][c] if c < len(rows[vk]) else 0xF000
            if v == 0xF001:
                accent = deads[vk][c]
                v = MARKS.get(accent)
                if v is None:
                    sys.stderr.write(f"{name}: dead {accent:04x} left out\n")
                    v = 0
            elif v >= 0xF000 or v < 32:
                v = 0
            got.append(v)
        out.append((1 if code == 0x56 else 2 if code == 0x73 else ord(US[code]), caps[vk], got))
    # what accents and letters make together
    at = t.dead
    while at and D.from_address(at).value:
        both, made = D.from_address(at).value, W.from_address(at + 4).value
        mark = MARKS.get(both >> 16)
        if mark and (both & 0xFFFF) > 32:
            composed.setdefault((mark, both & 0xFFFF), made)
        at += 8
    return out


composed = {}
for mark in sorted(set(MARKS.values())):  # (what Unicode says, first)
    for base in list(range(0x41, 0x250)) + list(range(0x370, 0x500)):
        one = unicodedata.normalize("NFC", chr(base) + chr(mark))
        if len(one) == 1 and ord(one) < 0x10000:
            composed[(mark, base)] = ord(one)
out = ["//! The keyboard layouts. GENERATED by tools/genkeys.py: do not edit.", "",
       "/// (key by its US name: see keyboard.rs, Caps Lock works like Shift, plain, with Shift, with",
       "/// AltGr, with both). 0: nothing; a combining accent: a dead key.", "pub type Key = (u8, bool, [u16; 4]);", "",
       "pub struct Layout {", "    pub name: &'static str,", "    /// Shown by the clock.", "    pub short: &'static str,", "    pub title: &'static str,",
       "    pub keys: &'static [Key],", "}", "", "pub static LAYOUTS: &[Layout] = &["]
for name, short, title, dll in LAYOUTS:
    keys = layout(name, dll, composed)
    out.append(f'    Layout {{ name: "{name}", short: "{short}", title: "{title}", keys: &[')
    line = "        "
    for key, caps, values in keys:
        item = f"({key}, {str(bool(caps)).lower()}, [{', '.join(map(str, values))}]), "
        if len(line) + len(item) > 170:
            out.append(line.rstrip())
            line = "        "
        line += item
    out += [line.rstrip(), "    ] },"]
out += ["];", "", "/// An accent and a letter: what they make together.", "pub static COMPOSED: &[(u16, u16, u16)] = &["]
line = "    "
for (mark, base), made in sorted(composed.items()):
    item = f"({mark}, {base}, {made}), "
    if len(line) + len(item) > 170:
        out.append(line.rstrip())
        line = "    "
    line += item
out += [line.rstrip(), "];", ""]
with open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "layouts.rs"), "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(out))
print(len(LAYOUTS), "layouts,", len(composed), "compositions")
if "--show" in sys.argv:
    for name, short, title, dll in LAYOUTS:
        rows = {k: v for k, _, v in layout(name, dll, {})}
        print(name.ljust(8), *("".join(chr(rows[ord(c)][n]) if ord(c) in rows and rows[ord(c)][n] else "." for c in "`1234567890-=qwertyuiop[]\\asdfghjkl;'zxcvbnm,./") for n in range(3)), sep="\n   ")
