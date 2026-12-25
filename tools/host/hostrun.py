"""Run the RDX browser as a Windows program, for developing it: fast, and
with a debugger's help. (What it does in RDX itself is still checked with
tools/smoke.py and tools/desktopshot.py.)

Usage:
  python tools/host/hostrun.py --dump URL
  python tools/host/hostrun.py --shots PREFIX --steps "wait 3000;shot a;click 100 200;wait 1000;shot b" URL

Steps: wait MS, shot NAME, click X Y, move X Y, wheel N, key CODE, type TEXT,
resize W H, quit.

Options: --width N --height N (the window, default 1008x720), --heap MB
(default 500, as in RDX), --set NAME=VALUE (an environment variable for the
browser, e.g. BROWSER_CONSOLE=1), --timeout SECONDS, --nobuild, --keep (keep
cookies from the last run). Crash addresses are turned into function names.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import array
import collections
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LLVM = r"C:\Program Files\LLVM\bin"
OUT = os.path.join(ROOT, "build", "host")
EXE = os.path.join(OUT, "browser.exe")
FILES = os.path.join(OUT, "root")
CFLAGS = ("--target=x86_64-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe -O2 -Wall -Wextra "
          "-ffunction-sections -fdata-sections -Iuser -DRDX_HOST -g -gcodeview").split()


def build():
    os.makedirs(FILES, exist_ok=True)
    sources = glob.glob(os.path.join(ROOT, "user", "*.c")) + glob.glob(os.path.join(ROOT, "user", "media", "*.c")) + [os.path.join(ROOT, "user", "programs", "browser.c"),
                                                              os.path.join(ROOT, "tools", "host", "hostsys.c")]
    headers = glob.glob(os.path.join(ROOT, "user", "*.h")) + glob.glob(os.path.join(ROOT, "user", "media", "*.h"))
    web = glob.glob(os.path.join(ROOT, "user", "web", "*.c"))
    newest_header = max(os.path.getmtime(h) for h in headers)
    objects, rebuilt = [], False
    for src in sources:
        obj = os.path.join(OUT, os.path.splitext(os.path.basename(src))[0] + ".obj")
        objects.append(obj)
        stamp = max([os.path.getmtime(src), newest_header] + ([os.path.getmtime(w) for w in web] if src.endswith(("browser.c", "ui.c")) else []))
        if os.path.exists(obj) and os.path.getmtime(obj) > stamp:
            continue
        rebuilt = True
        r = subprocess.run([os.path.join(LLVM, "clang.exe")] + CFLAGS + ["-c", src, "-o", obj], cwd=ROOT, capture_output=True, text=True)
        for line in r.stderr.splitlines():
            if "error" in line or ("warning" in line and "is_block_level" not in line):
                print(line)
        if r.returncode:
            if os.path.exists(obj):
                os.remove(obj)
            sys.exit(1)
    if rebuilt or not os.path.exists(EXE):
        kits = sorted(glob.glob(r"C:\Program Files (x86)\Windows Kits\10\Lib\*\um\x64\kernel32.lib"))
        lib = os.path.dirname(kits[-1])
        subprocess.run([os.path.join(LLVM, "lld-link.exe"), "/subsystem:console", "/entry:host_start", "/nodefaultlib", "/fixed",
                        "/base:0x10000400000", "/nologo", "/opt:ref", "/debug", "/stack:0x1000000,0x1000000", f"/out:{EXE}"]
                       + objects + [os.path.join(lib, n) for n in ("kernel32.lib", "ws2_32.lib", "advapi32.lib")], check=True)
    for f in glob.glob(os.path.join(ROOT, "user", "files", "*")):
        to = os.path.join(FILES, os.path.basename(f))
        if not os.path.exists(to) or os.path.getmtime(to) < os.path.getmtime(f):
            shutil.copy(f, to)


def symbols(text):
    """Crash addresses -> function names."""
    for line in re.findall(r"\[host\] (?:CRASH .*|stack:.*)", text):
        addresses = re.findall(r"rip \+([0-9a-f]+)", line) or re.findall(r" ([0-9a-f]+)", line)
        wanted = "\n".join(hex(0x10000400000 + int(a, 16)) for a in addresses)
        r = subprocess.run([os.path.join(LLVM, "llvm-symbolizer.exe"), f"--obj={EXE}", "--no-inlines", "--output-style=GNU", "-f", "-s"],
                           input=wanted, capture_output=True, text=True)
        rows = r.stdout.split("\n")
        print("[symbols] " + " < ".join(f"{rows[i]} ({rows[i + 1]})" for i in range(0, len(rows) - 1, 2)))


def profile():
    """The samples -> time per function: at the top of the stack (self), and anywhere on it."""
    data = array.array("I", open(os.path.join(FILES, "profile.bin"), "rb").read())
    rows = [data[i:i + 24] for i in range(0, len(data), 24)]
    addresses = sorted({x for row in rows for x in row if x > 1})
    r = subprocess.run([os.path.join(LLVM, "llvm-symbolizer.exe"), f"--obj={EXE}", "--no-inlines", "--output-style=GNU", "-f", "-s"],
                       input="\n".join(hex(0x10000400000 + x) for x in addresses), capture_output=True, text=True).stdout.split("\n")
    names = {x: r[i * 2].split("(")[0] for i, x in enumerate(addresses)}
    own, anywhere = collections.Counter(), collections.Counter()
    for row in rows:
        own[names.get(row[0], "(Windows)")] += 1
        for name in {names.get(x, "(Windows)") for x in row if x}:
            anywhere[name] += 1
    print(f"[profile] {len(rows)} samples; self:")
    for name, n in own.most_common(30):
        print(f"  {n:6} {name}")
    print("[profile] on the stack (nearby):")
    for name, n in anywhere.most_common(45):
        print(f"  {n:6} {name}")


p = argparse.ArgumentParser()
p.add_argument("url")
p.add_argument("--dump", action="store_true")
p.add_argument("--shots", default=os.path.join(OUT, "shot-"))
p.add_argument("--steps", default="wait 5000;shot end")
p.add_argument("--width", type=int, default=1008)
p.add_argument("--height", type=int, default=720)
p.add_argument("--heap", type=int, default=1200)
p.add_argument("--set", action="append", default=[])
p.add_argument("--timeout", type=float, default=120)
p.add_argument("--nobuild", action="store_true")
p.add_argument("--keep", action="store_true")
p.add_argument("--profile", action="store_true", help="sample what the program does; print the busiest functions")
a = p.parse_args()
if not a.nobuild:
    build()
if not a.keep:
    for f in glob.glob(os.path.join(FILES, "cookies*")):
        os.remove(f)
shots = os.path.abspath(a.shots)
os.makedirs(os.path.dirname(shots), exist_ok=True)
e = dict(os.environ, RDX_ROOT=FILES, RDX_STEPS=a.steps, RDX_SHOTS=shots, RDX_WIDTH=str(a.width), RDX_HEIGHT=str(a.height), RDX_HEAP_MB=str(a.heap))
if a.profile:
    e["RDX_PROFILE"] = "1"
for s in a.set:
    name, _, value = s.partition("=")
    e[name] = value or "1"
try:
    r = subprocess.run([EXE] + (["--dump"] if a.dump else []) + [a.url], env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=a.timeout)
    out, code = r.stdout, r.returncode
except subprocess.TimeoutExpired as t:
    out, code = t.stdout or b"", "timed out"
text = out.decode("utf-8", "replace")
print(text)
print(f"[exit {code}]")
symbols(text)
if a.profile:
    profile()
from PIL import Image  # noqa: E402

for bmp in glob.glob(shots + "*.bmp"):
    Image.open(bmp).convert("RGB").save(bmp[:-4] + ".png")
    os.remove(bmp)
