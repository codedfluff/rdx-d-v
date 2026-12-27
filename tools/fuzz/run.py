"""Random-input tests for RDX's parsers. RDX's own source is built as a
Windows program with every memory access checked (AddressSanitizer), and
libFuzzer, which comes with LLVM, changes good files at random, keeping what
reaches code nothing reached before.

  python tools/fuzz/run.py                      each target for 60 s, 6 at a time
  python tools/fuzz/run.py --seconds 600 image  one of them, longer
  python tools/fuzz/run.py --found              only what was found before (tools/fuzz/found): quick
  python tools/fuzz/run.py --show image FILE    one input, with the whole report

What breaks something is put into tools/fuzz/found/TARGET-HASH, made as small
as can be: once it is fixed it stays there, and --found keeps trying it.
Everything else is in build/fuzz.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import io
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "build", "fuzz")
FOUND = os.path.join(HERE, "found")
LLVM = os.environ.get("LLVM", r"C:\Program Files\LLVM\bin")
CLANG = os.path.join(LLVM, "clang.exe")
# target: longest input
TARGETS = {"image": 6000, "drawing": 1500, "inflate": 3000, "brotli": 3000, "x509": 6000, "mp4": 6000, "h264": 6000, "aac": 3000, "pattern": 200, "package": 5000, "ics": 1500, "vcf": 1500, "index": 2000, "screen": 3000, "sound": 8000, "pdf": 6000, "sheet": 6000, "words": 6000, "socket": 700, "glsl": 3000, "gl": 1200,
           "html": 3000, "css": 2000, "js": 1500, "svg": 2000, "font": 60000, "jsparse": 5000, "regex": 150}
BROWSER = ("html", "css", "js", "svg", "font", "jsparse", "regex")  # (browser.c here; the others are in targets.c)
WORDY = ("glsl", "html", "css", "js", "svg", "jsparse", "regex")
CFLAGS = ("--target=x86_64-pc-windows-msvc -ffreestanding -fno-builtin -O1 -g -gcodeview -fno-omit-frame-pointer -funwind-tables -Iuser -DRDX_HOST -DRDX_FUZZ -DMAX_PIXELS=40000 -DREGEX_STEPS=200000 -w "
          "-fsanitize=address,bounds -fsanitize-trap=bounds").split()
COVER = ["-fsanitize=fuzzer-no-link"]
# Of RDX's library, what is replaced: the allocator, and what works in larger
# steps than bytes or in assembler, where the checks do not look.
OWN = re.compile(r"^((?:void|size_t|int|char) \*?)(malloc|free|calloc|realloc|strlen|strcpy|strcmp|memcpy|memmove|memset|memcmp|memchr)\((?=.*\{$)", re.M)
CHECKED = """
void *__asan_memcpy(void *, const void *, size_t);
void *__asan_memmove(void *, const void *, size_t);
void *__asan_memset(void *, int, size_t);
void *memcpy(void *d, const void *s, size_t n) { return __asan_memcpy(d, s, n); }
void *memmove(void *d, const void *s, size_t n) { return __asan_memmove(d, s, n); }
void *memset(void *d, int v, size_t n) { return __asan_memset(d, v, n); }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (unsigned char)*a - (unsigned char)*b; }
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
void *memchr(const void *a, int v, size_t n) {
    const unsigned char *x = a;
    for (size_t i = 0; i < n; i++) if (x[i] == (unsigned char)v) return (void *)(x + i);
    return 0;
}
char *strcpy(char *d, const char *s) { __asan_memcpy(d, s, strlen(s) + 1); return d; }
"""


def sh(args, **kw):
    r = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, errors="replace", **kw)
    if r.returncode:
        print(" ".join(args)[:300], "\n", (r.stdout + r.stderr)[-4000:])
        sys.exit(1)
    return r.stdout


def newer(target, sources):
    return os.path.exists(target) and all(os.path.getmtime(target) >= os.path.getmtime(s) for s in sources)


def compile_one(job):
    src, obj, flags = job
    sh([CLANG] + CFLAGS + flags + ["-c", src, "-o", obj + ".new"])


def build(names):
    """One program for each target; returns their paths."""
    objs = os.path.join(OUT, "obj")
    os.makedirs(objs, exist_ok=True)
    headers = [h for d in ("user", "user/media") for h in glob.glob(os.path.join(ROOT, d, "*.h"))] + [os.path.join(HERE, "run.py"), os.path.join(HERE, "guard.h")]
    jobs, linked = [], []
    for src in glob.glob(os.path.join(ROOT, "user", "*.c")) + glob.glob(os.path.join(ROOT, "user", "media", "*.c")) + [os.path.join(ROOT, "tools", "host", "hostsys.c")]:
        name = os.path.basename(src)[:-2]
        obj = os.path.join(objs, name + ".obj")
        linked.append(obj)
        if newer(obj, headers + [src] + (glob.glob(os.path.join(ROOT, "user", "pdf", "*")) + [os.path.join(ROOT, "user", "web", "font.c")] if name == "pdffile" else [])):
            continue
        flags = COVER if name not in ("rdx", "libc", "hostsys") else []
        if name == "rdx":
            text = OWN.sub(r"\1old_\2(", open(src, encoding="utf-8").read())
            text = re.sub(r"\nu64 __security_cookie.*", "\n", text, flags=re.S) # (how a program starts, at its end)
            src = os.path.join(objs, "rdx-fuzz.c")
            open(src, "w", encoding="utf-8").write(text + CHECKED)
        jobs.append((src, obj, flags))
    web = glob.glob(os.path.join(ROOT, "user", "web", "*")) + [os.path.join(ROOT, "user", "programs", "browser.c")]
    for t in names:
        main = os.path.join(HERE, "browser.c" if t in BROWSER else "targets.c")
        obj = os.path.join(objs, "target-" + t + ".obj")
        if not newer(obj, headers + [main] + (web if t in BROWSER else [])):
            jobs.append((main, obj, COVER + ["-DTARGET=fuzz_" + t]))
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        list(pool.map(compile_one, jobs))
    # RDX's library has the same names as the one libFuzzer uses: it gets others.
    lists = [os.path.join(objs, n + ".names") for n in ("rdx", "libc")]
    for path in lists:
        obj = path[:-6] + ".obj"
        if any(j[1] == obj for j in jobs):
            taken = {line.split()[-1] for line in sh([os.path.join(LLVM, "llvm-nm.exe"), "--defined-only", "--extern-only", obj + ".new"]).splitlines()}
            with open(path, "w") as f:
                f.write("".join(f"{n} rdx_{n}\n" for n in sorted(taken) if re.fullmatch(r"[a-z_]\w*", n) and not n.startswith(("rdx_", "__asan", "__sanitizer", "__sancov"))))
    for _, obj, _ in jobs:
        sh([os.path.join(LLVM, "llvm-objcopy.exe")] + ["--redefine-syms=" + path for path in lists] + [obj + ".new", obj])
        os.remove(obj + ".new")
    exes = {}
    dll = glob.glob(os.path.join(os.path.dirname(LLVM), "lib", "clang", "*", "lib", "windows", "clang_rt.asan_dynamic-x86_64.dll"))[0]
    if not os.path.exists(os.path.join(OUT, os.path.basename(dll))):
        shutil.copy(dll, OUT)
    for t in names:
        exe = exes[t] = os.path.join(OUT, t + ".exe")
        obj = os.path.join(objs, "target-" + t + ".obj")
        if not newer(exe, linked + [obj]):
            sh([CLANG, "-g", "-fsanitize=address,fuzzer", obj] + linked + ["-o", exe, "-lws2_32", "-ladvapi32", "-lkernel32", "-Wl,/opt:ref", "-Wl,/stack:0x1000000"])
    return exes


# ---------------------------------------------------------------- good files to begin with

def framed(parts):
    return b"".join(len(p).to_bytes(2, "big") + p for p in parts)


def ffmpeg(*args):
    if not shutil.which("ffmpeg"):
        return b""
    return subprocess.run(["ffmpeg", "-v", "error", *args, "-"], capture_output=True).stdout


def seeds_image():
    from PIL import Image
    base = Image.open(os.path.join(ROOT, "tools", "webtests", "photo.jpg")).convert("RGB")
    small = base.resize((24, 17))
    clear = small.convert("RGBA")
    clear.putalpha(Image.linear_gradient("L").resize(small.size))

    def save(im, kind, **kw):
        f = io.BytesIO()
        im.save(f, kind, **kw)
        return f.getvalue()
    for mode in ("RGB", "L", "P", "1", "RGBA", "LA", "I;16"):
        yield save(clear.convert(mode) if mode in ("RGBA", "LA") else small.convert("L").convert("I;16") if mode == "I;16" else small.convert(mode), "PNG")
    yield save(small.quantize(5), "PNG", bits=4, transparency=1)
    for kw in ({"subsampling": 0}, {"subsampling": 1}, {"subsampling": 2}, {"progressive": True}, {"restart_marker_blocks": 1}):
        yield save(small, "JPEG", quality=60, **kw)
    yield save(small.convert("L"), "JPEG")
    from PIL.TiffImagePlugin import IFDRational
    for turn in (3, 6):
        ex = Image.Exif()
        ex[0x112], ex[0x10F], ex[0x110] = turn, "MAKER", "MAKER 5"
        ex.get_ifd(0x8769).update({0x9003: "2026:12:27 14:05:33", 0x829A: IFDRational(1, 250), 0x829D: IFDRational(28, 10), 0x8827: 400})
        ex.get_ifd(0x8825).update({1: "S", 2: (33.0, 51.0, 30.0), 3: "E", 4: (151.0, 12.0, 36.0)})
        yield save(small, "JPEG", exif=ex)
    yield save(small.convert("CMYK"), "JPEG")
    yield save(small, "GIF")
    yield save(small.convert("P"), "GIF", interlace=1, save_all=True, append_images=[small.rotate(90).convert("P")], transparency=3)
    for kw in ({"quality": 50}, {"lossless": True}, {"quality": 80, "method": 6}):
        yield save(small, "WEBP", **kw)
        yield save(clear, "WEBP", **kw)
    yield save(small.quantize(7).convert("RGB"), "WEBP", lossless=True)
    yield save(clear, "WEBP", save_all=True, append_images=[clear.rotate(90)], quality=40)
    for mode in ("RGB", "P", "1", "L", "RGBA"):
        yield save(small.convert(mode), "BMP")
    yield save(small, "PPM")


def texts():
    text = open(os.path.join(ROOT, "README.md"), "rb").read() if os.path.exists(os.path.join(ROOT, "README.md")) else b"hello " * 300
    return [text[:1500], b"a" * 700, bytes(range(256)) * 3, b"<div class='x'>the of and in to</div>" * 9, b""]


def seeds_inflate():
    import gzip
    import zlib
    for t in texts():
        for level in (0, 1, 9):
            c = zlib.compressobj(level, zlib.DEFLATED, -15)
            yield b"\0" + c.compress(t) + c.flush()
            yield b"\1" + zlib.compress(t, level)
            yield b"\2" + gzip.compress(t, level)
        c = zlib.compressobj(9, zlib.DEFLATED, -15, 9, zlib.Z_FIXED)
        yield b"\0" + c.compress(t) + c.flush()


def seeds_brotli():
    try:
        import brotli
    except ImportError:
        return
    for t in texts():
        for q in (0, 5, 11):
            for mode in (brotli.MODE_GENERIC, brotli.MODE_TEXT, brotli.MODE_FONT):
                yield brotli.compress(t, quality=q, mode=mode, lgwin=16)


def seeds_x509():
    where = os.path.join(OUT, "certs")
    if not shutil.which("openssl"):
        return
    if not os.path.exists(os.path.join(where, "ca_rsa.pem")):
        sh([sys.executable, os.path.join(ROOT, "tools", "gencerts.py"), where])
    der = {}
    for f in glob.glob(os.path.join(where, "*.pem")) + glob.glob(os.path.join(where, "*.crt")):
        r = subprocess.run(["openssl", "x509", "-in", f, "-outform", "DER"], capture_output=True)
        if r.returncode == 0:
            der[os.path.basename(f)] = r.stdout
    leaves, roots = [d for n, d in der.items() if not n.startswith("ca")], [d for n, d in der.items() if n.startswith("ca")]
    for d in der.values():
        yield framed([d])
    for a in leaves:
        for b in roots:
            yield framed([a, b])


def boxes(data):
    at = 0
    while at + 8 <= len(data):
        size = int.from_bytes(data[at:at + 4], "big")
        if size < 8:
            return
        yield data[at + 4:at + 8], data[at:at + size]
        at += size


def seeds_mp4():
    for f in glob.glob(os.path.join(ROOT, "tools", "webtests", "video", "*.mp4")):
        keep = [b for kind, b in boxes(open(f, "rb").read()) if kind in (b"moov", b"moof") and len(b) < 6000]
        yield b"".join(keep[:3])
    for extra in ([], ["-movflags", "frag_keyframe+empty_moov"]):
        made = ffmpeg("-f", "lavfi", "-i", "testsrc=s=32x32:d=0.4", "-f", "lavfi", "-i", "sine=d=0.4", "-c:a", "aac", "-f", "mp4", *(extra or ["-movflags", "frag_keyframe+default_base_moof"]))
        yield b"".join(b for kind, b in boxes(made) if kind in (b"moov", b"moof"))


def seeds_h264():
    source = ["-f", "lavfi", "-i", "testsrc2=s=48x32:r=10:d=0.8"]
    for opts in ("cabac=0:bframes=0:8x8dct=0", "cabac=1:bframes=2:8x8dct=1", "cabac=0:bframes=2:weightb=1:ref=3", "cabac=1:bframes=3:b-pyramid=normal:direct=temporal:weightp=2",
                 "cabac=1:slices=2:partitions=all", "cabac=0:qp=0:bframes=1", "cabac=1:keyint=1"):
        yield b"\0" + ffmpeg(*source, "-pix_fmt", "yuv420p", "-c:v", "libx264", "-x264-params", opts + ":crf=30:sei=0" if "qp" not in opts else opts, "-f", "h264")[:5900]


def seeds_sound():
    import tempfile
    two = "aevalsrc=0.4*sin(2764*t)|0.3*sin(4147*t)+0.2*sin(9000*t*t):d=%s:s=%d"
    with tempfile.TemporaryDirectory() as at:
        for name, rate, length, args in (("a.mp3", 44100, 0.15, ["-c:a", "libmp3lame", "-b:a", "128k", "-metadata", "title=T\u00f6st", "-metadata", "genre=Rock"]), ("b.mp3", 22050, 0.4, ["-c:a", "libmp3lame", "-q:a", "7", "-id3v2_version", "3"]),
                                         ("c.mp3", 32000, 0.2, ["-c:a", "libmp3lame", "-b:a", "64k", "-ac", "1", "-write_xing", "0"]), ("a.flac", 44100, 0.05, ["-metadata", "artist=Me", "-metadata", "REPLAYGAIN_TRACK_GAIN=-3 dB"]),
                                         ("b.flac", 48000, 0.05, ["-compression_level", "12", "-exact_rice_parameters", "1", "-sample_fmt", "s32"]), ("c.flac", 8000, 0.2, ["-compression_level", "0", "-ac", "1"]),
                                         ("a.ogg", 44100, 0.15, ["-c:a", "libvorbis", "-metadata", "album=Three"]), ("b.ogg", 22050, 0.3, ["-c:a", "libvorbis", "-ac", "1"]), ("c.ogg", 44100, 0.3, ["-c:a", "vorbis", "-strict", "-2"]),
                                         ("a.m4a", 44100, 0.3, ["-b:a", "48k", "-metadata", "title=Four"]), ("a.wav", 8000, 0.1, []), ("b.wav", 8000, 0.05, ["-c:a", "pcm_f32le"])):
            path = os.path.join(at, name)
            sh(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", two % (length, rate)] + args + [path])
            yield open(path, "rb").read()[:7900]


def seeds_pdf():
    import tempfile
    with tempfile.TemporaryDirectory() as at, tempfile.TemporaryDirectory() as fonts:
        for f in os.listdir(os.path.join(ROOT, "user", "files")):
            if f.lower().startswith("liberation"): shutil.copy(os.path.join(ROOT, "user", "files", f), os.path.join(fonts, f.lower()))
        sh([sys.executable, os.path.join(ROOT, "tools", "testpdfs", "make.py"), at, fonts])
        for f in sorted(os.listdir(at)):
            data = open(os.path.join(at, f), "rb").read()
            if len(data) < 6000: yield data
    yield b"q 1 0 0 rg 5 5 40 30 re f /A sh /B sh /C sh Q /A gs /Pattern cs /A scn 9 9 50 50 re B* /C cs 0 1 0 0 /B scn 0 0 m 50 60 l 30 5 l h f"
    yield b"/A gs /A Do /B gs q 30 0 0 30 5 5 cm /B Do /C Do Q /C gs /A Do /D gs 9 9 m 20 40 60 60 70 9 c S q 9 9 30 30 re W* n /C sh Q"
    yield b"BT /A 20 Tf 9 30 Td (Hey) Tj 1 Tr [(AV) -200 (W)] TJ 7 Tr T* (clip) Tj ET /A cs .5 scn 0 0 99 99 re f BT /B 30 Tf 1 0 .2 1 5 5 Tm (aba) ' ET"
    yield b"/B cs 50 9 -40 scn 0 0 40 40 re f 5 w 1 J 2 j [5 3] 1 d 9 9 m 50 50 l 70 9 l s q 40 0 0 40 9 9 cm BI /W 4 /H 4 /BPC 8 /CS /G /F /AHx ID 004080c04080c0ff80c0ff00c0ff0040> EI Q"


def seeds_aac():
    for rate, channels, kind in ((44100, 2, "sine=d=0.3"), (22050, 1, "anoisesrc=d=0.4:a=0.4"), (48000, 2, "anoisesrc=d=0.2:c=pink")):
        data, frames, at, config = ffmpeg("-f", "lavfi", "-i", kind, "-ar", str(rate), "-ac", str(channels), "-c:a", "aac", "-b:a", "48k", "-f", "adts"), [], 0, b""
        while at + 7 <= len(data):
            size = (data[at + 3] & 3) << 11 | data[at + 4] << 3 | data[at + 5] >> 5
            index, ch = data[at + 2] >> 2 & 15, (data[at + 2] & 1) << 2 | data[at + 3] >> 6
            config = (2 << 11 | index << 7 | ch << 3).to_bytes(2, "big")
            frames.append(data[at + 7:at + size])
            at += size
        yield bytes([len(config)]) + config + framed(frames[1:6])


def seeds_screen():
    """The terminal: columns, rows, then what programs send; FF and two bytes: another size."""
    yield b"\x14\x05" + b"hello \x1b[31;1mred\x1b[0m\r\n" * 9 + b"\xff\x08\x03" + "wide \u4e2d\u6587 e\u0301\n".encode() * 4 + b"\xff\x30\x09end"
    yield b"\x28\x0a\x1b[?7700h\x1b[?1049h\x1b[2;6r\x1b[H\x1b[3L\x1b[2M\x1b[4@ab\x1b[2P\x1b[3X\x1b7\x1bM\x1bD\x1b8\x1b[?1049l\x1b[3J\x1b[6n\x1b[c"
    yield b"\x1e\x06\x1b]0;title\x07\x1b]7;file:///a%20b\x07\x1b]8;;http://a.b/\x1b\\link\x1b]8;;\x07\x1b(0lqqk\x1b(B\x1b[38;5;200;48:2::1:2:3m\x1b[4:3mx\x1b[9b\t\x1b[Z\x1b[3g\x1bH\x1b[1;1H\x1b[J\x1b[1J\x1b[K"


def web_pages():
    for f in glob.glob(os.path.join(ROOT, "tools", "webtests", "*.html")):
        yield open(f, "rb").read().replace(b"\r\n", b"\n")


def seeds_html():
    for page in web_pages():
        page = re.sub(rb"<script.*?</script>", b"", page, flags=re.S)
        for at in range(0, min(len(page), 12000), 2500):
            yield page[at:at + 2900]


def seeds_css():
    for page in web_pages():
        for style in re.findall(rb"<style[^>]*>(.*?)</style>", page, flags=re.S):
            for at in range(0, min(len(style), 8000), 1700):
                yield style[at:at + 1900]


def seeds_js():
    for page in web_pages():
        for script in re.findall(rb"<script[^>]*>(.*?)</script>", page, flags=re.S):
            parts, now = [], b""
            for line in script.split(b"\n"):  # (whole lines, as many as fit)
                if len(now) + len(line) > 700:
                    parts.append(now)
                    now = b""
                now += line + b"\n"
            for p in parts[:40] + [now]:
                if len(p) < 1450:
                    yield p
    for f in glob.glob(os.path.join(HERE, "js", "*.js")):
        yield open(f, "rb").read()


def seeds_jsparse():
    yield from seeds_js()
    for page in web_pages():
        for script in re.findall(rb"<script[^>]*>(.*?)</script>", page, flags=re.S):
            yield script[:4900]


def seeds_regex():
    for flags, p, s in ((0, r"a(b|c)*?d+", "xabcbcdd"), (1, r"(?<year>\d{4})-(?:\w+)\k<year>", "2024-a2024"), (8, r"\u{1F600}[\p{L}--a]\p{Script=Greek}", "\U0001F600\u03b1"),
                        (0, r"(?<=a)(?!b)[^x-z\d]\b$", "ac"), (16, r"[\w--[a-c]&&[d-z]]{2,3}", "dede"), (2, r"^(a|(b))\2?\1", "aa\nbb"), (0, r"(a*)*b", "aaaaaaaa"), (4, r"(?i:a.)[\s\S]\cA?\x41", "a\n A")):
        yield bytes([flags]) + p.encode() + b"\0" + s.encode()


def seeds_svg():
    for f in glob.glob(os.path.join(ROOT, "tools", "webtests", "*.svg")):
        yield open(f, "rb").read()[:1900]
    for page in web_pages():
        for svg in re.findall(rb"<svg.*?</svg>", page, flags=re.S):
            yield svg[:1900]


def seeds_font():
    from fontTools import subset, ttLib
    for name in ("DejaVuSans", "LiberationSans-Regular"):
        for flavor in (None, "woff", "woff2"):
            opts = subset.Options(glyph_names=False, hinting=False, layout_features=[], name_IDs=[])
            font = ttLib.TTFont(os.path.join(ROOT, "user", "files", name + ".ttf"))
            s = subset.Subsetter(opts)
            s.populate(text="aBé8")
            s.subset(font)
            font.flavor = flavor
            out = io.BytesIO()
            font.save(out)
            yield out.getvalue()
    # PostScript outlines, in a collection and alone; colours.
    path = os.path.join(ROOT, "tools", "webtests", "rdxtest.ttc")
    yield open(path, "rb").read()
    out = io.BytesIO()
    ttLib.TTFont(path, fontNumber=0).save(out)
    yield out.getvalue()
    font = ttLib.TTFont(os.path.join(ROOT, "user", "files", "RDXEmoji.ttf"))
    s = subset.Subsetter(subset.Options(glyph_names=False, hinting=False, layout_features=[], name_IDs=[]))
    s.populate(text="\u2764\u2705\u25b6")
    s.subset(font)
    out = io.BytesIO()
    font.save(out)
    yield out.getvalue()


def words_for(name):
    """What the parser knows by name, for the changes to use."""
    def text(*files):
        return "".join(open(os.path.join(ROOT, "user", "web", f), encoding="utf-8").read() for f in files)
    if name == "css":
        words = re.findall(r'"([a-z-]{3,24})"', text("css.c", "cascade.c", "layout.c", "paint.c"))
        words += ["{", "}", "calc(", "var(--a", ":not(", ":has(", ":is(", ":nth-child(", "@media ", "@supports ", "1e9px", "-1px", "100%", "9999999999px", "!important", "::before{content:"]
    elif name == "regex":
        words = ["(?:", "(?=", "(?!", "(?<=", "(?<!", "(?<a>", "\\k<a>", "\\p{L}", "\\P{Lu}", "\\u{1F600}", "[^", "{2,}", "{0,3}", "*?", "+?", "\\b", "\\1", "--", "&&", "[", "]", "(?i:", "\\ud83d", "(?-i:"]
    elif name in ("js", "jsparse"):
        words = re.findall(r'"([A-Za-z]{2,24})"', text("js_parse.c", "js_builtin.c", "js_array.c", "js_string.c", "js_object.c", "js_typed.c", "js_iterate.c", "js_regex.c", "js_lib.c"))
        words += ["=>", "...", "`${", "?.", "??", "**", "async ", "await ", "yield ", "0xffffffff", "1e308", "-1", "2147483648", "4294967295", ".length=", "[Symbol.iterator]", "new Array(", "/(?<a>.)\\k<a>/u", "10n"]
    elif name == "glsl":
        source = "".join(open(os.path.join(ROOT, "user", f), encoding="utf-8").read() for f in ("glsl.c", "glsl_builtin.h"))
        words = re.findall(r'"([A-Za-z_0-9]{2,30})"', source) + ["#define ", "#if ", "#endif\\n", "[3]", ".xyz", ".rgba", "<<", ">>=", "++", "? 1. : 0.", "0xFFFFFFFFu", "1e30", "2147483648", "for(;;)", "mat4x3", "layout(location=", "void f(){", "\\\\\\n"]
    else:
        words = re.findall(r'"([a-zA-Z-]{1,20})"', text("dom.c", "svg.c", "layout.c") if name == "html" else text("svg.c"))
        words = [w for w in words] + ["<" + w + " " for w in ("table", "td", "svg", "iframe", "select", "option", "template", "p", "li", "math", "style", "script")] + ["</", "/>", "<!--", "-->", "&amp;", "&#x", "<![CDATA["]
    path = os.path.join(OUT, name + ".dict")
    with open(path, "w", encoding="utf-8") as f:
        for w in sorted(set(words)):
            f.write('"' + w.replace("\\", "\\\\").replace('"', '\\"') + '"\n')
    return path


def seeds_ics():
    head, tail = "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:a@b\r\n", "END:VEVENT\r\nEND:VCALENDAR\r\n"
    return [(head + s + tail).encode() for s in (
        "DTSTART:20270104T180000\r\nDURATION:P1DT2H30M\r\nSUMMARY:Choir\\, new\r\nRRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,TH;COUNT=4\r\nEXDATE:20270107T180000\r\n",
        "DTSTART;VALUE=DATE:20280229\r\nDTEND;VALUE=DATE:20280302\r\nSUMMARY:Leap\r\nRRULE:FREQ=YEARLY;UNTIL=20400101\r\nBEGIN:VALARM\r\nTRIGGER;RELATED=START:-PT15M\r\nACTION:DISPLAY\r\nEND:VALARM\r\n",
        "DTSTART;TZID=\"Europe/Paris\":20270104T180000\r\nDTEND:20270104T190000Z\r\nLOCATION:Here\\; there\r\nDESCRIPTION:one\\ntwo\r\n  three\r\nCOLOR:red\r\nRRULE:FREQ=MONTHLY;BYDAY=-1MO\r\nX-A:b\r\n",
        "DTSTART:20270104T180000\r\nRRULE:FREQ=DAILY;COUNT=3\r\nEND:VEVENT\r\nBEGIN:VTIMEZONE\r\nBEGIN:STANDARD\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\nBEGIN:VEVENT\r\nUID:a@b\r\nDTSTART:20270105T000000\r\nRECURRENCE-ID:20270105T180000\r\n")]


def seeds_index():
    return [b"RDXFIND1\x02\x02\x04/a/b\x05\x06\x04\x02/a\x00\x00\x02\x02be\x01\x00\x03abc\x02\x00\x01", b"q\"blue door\" The Caf\xc3\xa9 by the harbour has a blue door <b>x</b> <script>y</script> \xe6\x97\xa5\xe6\x9c\xac"]

def seeds_glsl():
    page = os.path.join(ROOT, "tools", "webtests", "webgl.html")
    page = open(page, encoding="utf-8").read() if os.path.exists(page) else ""
    found = [s.strip() for s in re.findall(r'<script type="x-shader/[a-z-]*"[^>]*>(.*?)</script>', page, re.S)]
    old = ["precision mediump float; varying vec2 v; uniform sampler2D s; uniform vec4 c[3]; void main(){ gl_FragColor = texture2D(s, v) + c[1]; }",
           "#define N 3\n#if N > 2 && defined(GL_ES)\nprecision highp float;\n#endif\nstruct A { float x; vec3 y[2]; }; uniform A a; float f(in float x, inout vec3 y, out int z) { z = 3; y *= x; return x + 1.; } void main(){ vec3 q = a.y[1]; int k; float r = f(a.x, q, k); for (int i = 0; i < 5; i++) { if (i == k) continue; q.zx += r; } gl_FragColor = vec4(q, k > 2 ? 1. : 0.); }",
           "attribute vec4 a; uniform mat4 m; varying float w; void main(){ w = length(a); gl_Position = m * a; }",
           "#version 300 es\nprecision highp float; layout(std140) uniform B { vec3 a; mat2 m[2]; } b; out vec4 o; void main(){ ivec2 p = ivec2(gl_FragCoord.xy); uint h = uint(p.x) * 77u ^ 5u; switch (p.y % 3) { case 0: o = vec4(b.a, 1.); break; default: o.xy = b.m[1] * vec2(h >> 2, ~p.x); } while (o.x > 1.) o.x *= .5; do { o.y--; } while (o.y > 0.); }"]
    return [bytes([0 if "gl_Position" in s else 1]) + s.encode() for s in found + old]


def seeds_drawing():
    layer = b'<layer name="A &amp;amp; B" src="a.png" x="%d" y="0" opacity="0.5" visibility="hidden" composite-op="svg:multiply" selected="true"/>'
    out = [b'\0<image version="0.0.3" w="30" h="20"><stack>' + layer % 2 + layer % -1 + b'</stack></image>']
    rng = random.Random(5)
    for k in range(40):
        out.append(bytes([1 + k % 3, 60 + k]) + b"".join(bytes([rng.randrange(26)]) + rng.randbytes(7) for _ in range(12)))
    return out


def seeds_sheet():
    text = open(os.path.join(ROOT, "user", "formula.c"), encoding="utf-8").read()
    names = re.findall(r'F\(\w+, "([\w.]+)", (\d+)', text)
    args = ["A1", "2", "A1:C3", '"a*"', "{1,2;3,4}", "-1.5", "TRUE", '"d"', "C:C"]
    r = random.Random(3)
    out = [b"\0" + "\n".join("=%s(%s)" % (f, ",".join(r.choice(args) for _ in range(max(1, int(k))))) for f, k in names[i:i + 5]).encode() for i in range(0, len(names), 5)]
    out += [b"\0=1+2*3^-2%&\"x\"<>B6\n=IF(A1>2,SUM($A$1:A3),Sheet1!C2)\n=SUMPRODUCT((A1:A3>1)*(C1:C3))\n=B9+1\n=B8", b"\1a;b;c\n1,5;\"x;\"\"y\";2026-01-02\n00123;+49;50%\n", b"\1\xff\xfea\0,\0b\0",
            b"\2#,##0.00;[Red](#,##0.00);\"zero\";@", b"\2yyyy-mm-dd [h]:mm:ss.00 AM/PM", b"\2# ??/16", b"\2[<10]0.0E+00;[$EUR-407] 000-00", b"\2" + "3 \u20ac".encode()]
    rel = lambda i, t: '<Relationship Id="r%d" Target="%s"/>' % (i, t)
    out.append(b"\3" + "\0".join(['<workbook><sheets><sheet name="A" r:id="r1"/></sheets><definedNames><definedName name="N">A!$A$1</definedName></definedNames></workbook>', rel(1, "worksheets/sheet1.xml"),
        "<sst><si><t>a &amp; b</t></si><si><r><t>c</t></r></si></sst>", '<styleSheet><numFmts><numFmt numFmtId="170" formatCode="0.0"/></numFmts><fonts><font><b/><color theme="4" tint="-0.2"/></font></fonts><fills><fill><patternFill patternType="solid"><fgColor rgb="FF112233"/></patternFill></fill></fills><borders><border><top style="thin"/></border></borders><cellXfs><xf numFmtId="170" fontId="0" fillId="0" borderId="0"><alignment horizontal="center" wrapText="1"/></xf></cellXfs></styleSheet>',
        '<worksheet><sheetViews><sheetView><pane xSplit="1" ySplit="2" state="frozen"/></sheetView></sheetViews><cols><col min="1" max="2" width="12"/></cols><sheetData><row r="1" ht="20" customHeight="1"><c r="A1" t="s" s="0"><v>0</v></c><c r="B1"><f t="shared" si="0" ref="B1:B2">A2+N</f><v>1</v></c></row><row r="2"><c r="A2"><v>2.5</v></c><c r="B2"><f t="shared" si="0"/></c><c r="C2" t="str"><f>X(1)</f><v>q</v></c></row></sheetData><mergeCells><mergeCell ref="A3:B4"/></mergeCells><drawing r:id="r1"/></worksheet>',
        rel(1, "../drawings/drawing1.xml"), '<wsDr><twoCellAnchor><from><col>3</col><row>1</row></from><to><col>9</col><row>12</row></to><chart r:id="r1"/></twoCellAnchor></wsDr>', rel(1, "../charts/chart1.xml"),
        "<chartSpace><chart><title><t>T</t></title><plotArea><lineChart><ser><cat><f>A!$A$1:$A$2</f></cat><val><f>A!$B$1:$B$2</f></val></ser></lineChart></plotArea></chart></chartSpace>", '<theme><clrScheme><accent1><srgbClr val="123456"/></accent1></clrScheme></theme>']).encode())
    return out


def seeds_words():
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import mkdoc
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "a.docx")
        mkdoc.foreign(path)
        whole = open(path, "rb").read()
        with zipfile.ZipFile(path) as z:
            parts = [z.read(n) for n in ("word/document.xml", "word/_rels/document.xml.rels", "word/styles.xml", "word/numbering.xml", "word/header1.xml", "word/footer1.xml")]
    out = [b"\3" + whole, b"\2" + b"\0".join(parts), b"\0One two\n\n- three\tfour \xc3\xa4\xe4\xb8\xad\n", b"\2<w:document><w:body><w:tbl><w:tr><w:tc><w:p><w:r><w:t>a</w:t></w:r></w:p></w:tc><w:tc><w:tcPr><w:gridSpan w:val='3'/></w:tcPr></w:tc></w:tr><w:tr/></w:tbl></w:body></w:document>\0"]
    out += [b"\1" + s for s in (b"<h1>A</h1><p style='text-align:center'>b <b>c</b><i style='color:#ff0000;font-size:14pt'>d</i><br>e<a href='http://x/'>l</a></p><ul><li>1<ul><li>2</ul></ul><ol><li>3</ol>",
                                 b"<table border=0><tr><th colspan=2 style='background:#aabbcc'>h</th></tr><tr><td>1<td><p>2</p><p>3</p><table><tr><td>4</table></td></tr></table>after<pre>a\n b</pre>")]
    return out


def seeds_socket():
    head = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n\0"
    frame = lambda first, data: bytes([first, len(data)]) + data if len(data) < 126 else bytes([first, 126, len(data) >> 8, len(data) & 255]) + data
    return [head + frame(0x81, b"hello") + frame(0x82, bytes(range(200))), b"ws://a.b:81/c?d\0" + frame(1, b"one \xe2\x82") + frame(0x89, b"ping") + frame(0, b"\xac") + frame(0x80, b" end") + frame(0x88, b"\x03\xe8bye"),
            b"x\0" + bytes([0x82, 127, 0, 0, 0, 0, 0, 0, 0, 3]) + b"abc" + frame(0x8A, b"") + frame(0x81, b"")]


def seeds_gl():
    r = random.Random(5)
    return [bytes(r.randrange(256) for _ in range(n)) for n in (60, 200, 400, 700, 1000, 1000, 1000, 1000)]


def seeds_vcf():
    return [b"BEGIN:VCARD\r\nVERSION:3.0\r\nN:Lee;Kim;;;\r\nFN:Kim Lee\r\nORG:Firm;Part\r\nTEL;TYPE=CELL,VOICE:+44 20 7946 0123\r\nitem1.EMAIL;TYPE=WORK:kim@example.com\r\nADR:;;12 High Street;Leeds;;LS1;UK\r\nBDAY:1990-12-27\r\nNOTE:a\\nb\r\nPHOTO;ENCODING=b:AAAA\r\n BBBB\r\nEND:VCARD\r\n",
            b"BEGIN:VCARD\nVERSION:2.1\nN:Sand;Asa\nTEL;WORK:tel:555-0101\nBDAY:--0503\nURL:http://x\nEND:VCARD\nBEGIN:VCARD\nUID:x\nEMAIL:a\nEND:VCARD\n"]


def seeds_package():
    import tarfile
    for files in ({"app.cfg": b"name=a\nversion=1.0\nneeds=b>=1.2, c\nservice=x.service\n", "a.exe": b"MZ", "x.service": b"run=a"},
                  {"app.cfg": b"name=worm\nversion=2\nprogram=bin/x.sh\ntitle=T\nabout=A\n", "bin/x.sh": b"echo"}, {"../evil": b"x"}, {"/evil": b"x"}, {"a/../b": b"", ".hidden": b""}):
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as tar:
            for name, data in files.items():
                info = tarfile.TarInfo(name)
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))
        yield out.getvalue()[:4608]


def seeds_pattern():
    for flags, p, s in ((1, "a(b|c)*d+", "xabcbcdd"), (0, "\\(a*\\)\\1b\\{2,3\\}", "aaaabbb"), (1, "^[^a-c[:digit:]]?x{1,3}$", "zxx"), (3, "(HELLO|wor.d)[]x-]", "Hello]"), (1, "((a|ab)(c|bcd))(d*)", "abcd")):
        yield bytes([flags]) + p.encode() + b"\0" + s.encode()


# ---------------------------------------------------------------- running

ENV = dict(os.environ, RDX_ROOT=os.path.join(ROOT, "user", "files"), ASAN_OPTIONS="allocator_may_return_null=1:fast_unwind_on_malloc=0:detect_stack_use_after_return=0",
           PATH=OUT + os.pathsep + LLVM + os.pathsep + os.environ["PATH"], ASAN_SYMBOLIZER_PATH=os.path.join(LLVM, "llvm-symbolizer.exe"))
LIMITS = ["-timeout=20", "-rss_limit_mb=2500", "-malloc_limit_mb=1500", "-detect_leaks=0"]


def report(text):
    """The first lines that say what and where."""
    kind = re.search(r"==\d+== ?ERROR: (?:\w+: )?(.*)", text)
    where = re.findall(r"#\d+ 0x\w+ in (\S+).*?([\w-]+\.[ch]):(\d+)", text)
    return (kind.group(1)[:110] if kind else "?") + "".join(f"\n      {f}  {p}:{n}" for f, p, n in [w for w in where if "fuzzer::" not in w[0] and "sanitizer" not in w[0]][:9])


def try_file(exe, path):
    r = subprocess.run([exe, *LIMITS, path], env=ENV, capture_output=True, text=True, errors="replace")
    why = hex(r.returncode & 0xFFFFFFFF)
    return r.returncode == 0, r.stdout + r.stderr + (f"\n==0==ERROR: ended with {why}\n" if r.returncode and "ERROR:" not in r.stderr else "")


def fuzz(name, exe, seconds):
    corpus, seeds, bad = (os.path.join(OUT, d, name) for d in ("corpus", "seeds", "bad"))
    if not os.path.isdir(seeds):
        os.makedirs(seeds)
        for s in globals()["seeds_" + name]():
            if s:
                open(os.path.join(seeds, hashlib.sha1(s).hexdigest()[:12]), "wb").write(s)
    os.makedirs(corpus, exist_ok=True)
    os.makedirs(bad, exist_ok=True)
    for f in os.listdir(bad):
        os.remove(os.path.join(bad, f))
    args = [exe, *LIMITS, f"-max_total_time={seconds}", f"-max_len={TARGETS[name]}", f"-artifact_prefix={bad}{os.sep}", "-print_final_stats=1"]
    if name in WORDY:
        args.append(f"-dict={words_for(name)}")
    # (scripts take the longest for each try: several at once, which share what they find)
    many = [subprocess.Popen(args + [corpus, seeds], env=dict(ENV, FUZZ_BAD=os.path.join(bad, f"crash-stopped{k}")), cwd=OUT, stdout=subprocess.DEVNULL, stderr=open(os.path.join(OUT, f"{name}-{k}.log"), "w"))
            for k in range(3 if name in ("js", "html") else 1)]
    code = max(p.wait() for p in many)
    texts = [open(os.path.join(OUT, f"{name}-{k}.log"), encoding="utf-8", errors="replace").read() for k in range(len(many))]
    tries = sum(int(n) for t in texts for n in re.findall(r"number_of_executed_units: (\d+)", t) or re.findall(r"^#(\d+)", t, flags=re.M)[-1:])
    cover = max(int(n) for t in texts for n in ["0"] + re.findall(r"cov: (\d+)", t))
    line = f"{name:9} {tries:>10,} tries, {cover} places reached"
    new = [os.path.join(bad, f) for f in os.listdir(bad)]
    if not new:
        return line + (": nothing found" if code == 0 else f": STOPPED ({code & 0xFFFFFFFF:#x}) " + texts[0][-300:]), code != 0
    small = os.path.join(OUT, name + "-small")
    if "timeout" not in new[0]:
        subprocess.run([exe, *LIMITS, "-minimize_crash=1", "-max_total_time=20", "-exact_artifact_path=" + small, new[0]], env=ENV, capture_output=True)
    if not os.path.exists(small) or try_file(exe, small)[0]:
        shutil.copy(new[0], small)
    data = open(small, "rb").read()
    os.remove(small)
    os.makedirs(FOUND, exist_ok=True)
    kept = os.path.join(FOUND, name + "-" + hashlib.sha1(data).hexdigest()[:10])
    open(kept, "wb").write(data)
    return f"{line}: FOUND {os.path.relpath(kept, ROOT)} ({len(data)} bytes)\n    {report(try_file(exe, kept)[1])}", True


def main():
    p = argparse.ArgumentParser()
    p.add_argument("targets", nargs="*")
    p.add_argument("--seconds", type=int, default=60)
    p.add_argument("--at-once", type=int, default=6)
    p.add_argument("--found", action="store_true")
    p.add_argument("--show", action="store_true")
    a = p.parse_args()
    if a.show:
        name, path = a.targets
        print(try_file(build([name])[name], path)[1])
        return 0
    names = a.targets or list(TARGETS)
    exes = build(names)
    failed = 0
    if a.found:
        for name in names:
            for path in sorted(glob.glob(os.path.join(FOUND, name + "-*"))):
                ok, text = try_file(exes[name], path)
                if not ok:
                    failed += 1
                    print(f"BROKEN {os.path.basename(path)}: {report(text)}")
        print(f"{len(names)} targets, {len(glob.glob(os.path.join(FOUND, '*-*')))} inputs that broke something once: " + (f"{failed} still do" if failed else "all fine"))
        return failed != 0
    with concurrent.futures.ThreadPoolExecutor(a.at_once) as pool:
        for text, bad in pool.map(lambda n: fuzz(n, exes[n], a.seconds), names):
            print(text, flush=True)
            failed += bad
    return failed != 0


if __name__ == "__main__":
    sys.exit(main())
