"""Run a sample of test262, the standard's own JavaScript test suite, in the
host build of the browser (tools/host/hostrun.py must have built it).

Usage: python tools/test262.py SUITE [--only TEXT] [--sample N] [--workers N] [--list]
  SUITE      a checkout of https://github.com/tc39/test262
  --only     only tests whose path contains TEXT (built-ins/Proxy/)
  --sample   about how many tests to run, evenly spread (default 900; 0: all)
  --list     print each failing test and why
Modules, and features outside the engine's plans (Temporal, Atomics, ...) are left out.
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("BROWSER_EXE") or os.path.join(ROOT, "build", "host", "browser.exe")
SKIP = {"Temporal", "Atomics", "SharedArrayBuffer", "ShadowRealm", "Intl", "import-defer", "source-phase-imports", "decorators",
        "resizable-arraybuffer", "arraybuffer-transfer", "cross-realm", "IsHTMLDDA", "explicit-resource-management", "Float16Array",
        "tail-call-optimization", "FinalizationRegistry", "iterator-helpers", "iterator-sequencing", "joint-iteration", "import-attributes", "json-modules", "dynamic-import"}
p = argparse.ArgumentParser()
p.add_argument("suite")
p.add_argument("--only", default="")
p.add_argument("--sample", type=int, default=900)
p.add_argument("--workers", type=int, default=6)
p.add_argument("--list", action="store_true")
a = p.parse_args()

tests = []
for path in sorted(glob.glob(os.path.join(a.suite, "test", "**", "*.js"), recursive=True)):
    name = os.path.relpath(path, os.path.join(a.suite, "test")).replace("\\", "/")
    if a.only in name and "_FIXTURE" not in name and "/module-code/" not in name and "/import/" not in name:
        tests.append((name, path))
if a.sample and len(tests) > a.sample:
    step = len(tests) / a.sample
    tests = [tests[int(i * step)] for i in range(a.sample)]


def field(meta, name):
    m = re.search(rf"^{name}:\s*\[(.*?)\]", meta, re.M | re.S)
    if m:
        return [x.strip() for x in m.group(1).split(",") if x.strip()]
    m = re.search(rf"^{name}:\s*\n((?:\s+- .*\n?)+)", meta, re.M)
    return re.findall(r"- (\S+)", m.group(1)) if m else []


def harness(name):
    with open(os.path.join(a.suite, "harness", name), encoding="utf-8") as f:
        return f.read()


def script(text):
    return "<script>" + re.sub(r"</(script)", r"<\\/\1", text, flags=re.I) + "</script>\n"


def run(job):
    name, path = job
    with open(path, encoding="utf-8", newline="") as f:
        source = f.read()
    m = re.search(r"/\*---(.*?)---\*/", source, re.S)
    meta = m.group(1).replace("\r", "") if m else ""
    flags = field(meta, "flags")
    if "module" in flags or "CanBlockIsFalse" in flags or SKIP & set(field(meta, "features")):
        return name, "skip", ""
    negative = re.search(r"negative:\s*\n\s+phase: (\w+)\n\s+type: (\w+)", meta)
    page = "<html><body>"
    if "raw" not in flags:
        page += script("var print = function (s) { console.log(s); }; var $262 = { global: globalThis, gc: function () {}, detachArrayBuffer: function (b) { b.transfer(); }, evalScript: function (s) { return (0, eval)(s); } };")
        for inc in ["assert.js", "sta.js"] + (["doneprintHandle.js"] if "async" in flags else []) + field(meta, "includes"):
            page += script(harness(inc))
    page += script("console.log('T262 START');") + script(('"use strict";\n' if "onlyStrict" in flags else "") + source) + script("console.log('T262 END');") + "</body></html>"
    fd, file = tempfile.mkstemp(suffix=".html", dir=FILES)
    with os.fdopen(fd, "w", encoding="utf-8", newline="") as f:
        f.write(page)
    e = dict(os.environ, RDX_ROOT=FILES, RDX_HEAP_MB="600", BROWSER_CONSOLE="1", RDX_WIDTH="1008", RDX_HEIGHT="720", BROWSER_WAIT="1000")
    try:
        r = subprocess.run([EXE, "--dump", os.path.basename(file)], env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
        out = r.stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired:
        return name, "fail", "timed out"
    finally:
        os.remove(file)
    if "CRASH" in out or "T262 END" not in out:
        return name, "CRASH", (re.search(r".*CRASH.*", out) or [out[-150:]])[0]
    out = out[out.find("T262 START"):] if "T262 START" in out else out
    error = re.search(r"\[script error\] (.*)", out)
    if negative:
        return (name, "pass", "") if error else (name, "fail", f"no {negative.group(2)}")
    if error:
        return name, "fail", error.group(1)
    if "async" in flags and "Test262:AsyncTestComplete" not in out:
        return name, "fail", (re.search(r"Test262:AsyncTestFailure.*", out) or ["never finished"])[0]
    return name, "pass", ""


FILES = tempfile.mkdtemp(prefix="rdx262-")
try:
    for f in glob.glob(os.path.join(ROOT, "user", "files", "*")):
        shutil.copy(f, FILES)
    with concurrent.futures.ThreadPoolExecutor(a.workers) as ex:
        results = list(ex.map(run, tests))
finally:
    shutil.rmtree(FILES, ignore_errors=True)
areas = collections.defaultdict(collections.Counter)
for name, what, why in results:
    areas["/".join(name.split("/")[:3 if name.startswith("language") else 2])][what] += 1
    if a.list and what not in ("pass", "skip"):
        print(f"{what} {name}: {why[:150]}")
total = collections.Counter(what for _, what, _ in results)
for area, c in sorted(areas.items()):
    if c["fail"] + c["CRASH"]:
        print(f"  {area:45} {c['pass']:4} of {c['pass'] + c['fail'] + c['CRASH']}" + (f"  ({c['CRASH']} crashed)" if c["CRASH"] else ""))
ran = total["pass"] + total["fail"] + total["CRASH"]
print(f"{total['pass']} of {ran} passed ({100 * total['pass'] / max(ran, 1):.1f}%), {total['CRASH']} crashed, {total['skip']} left out")
