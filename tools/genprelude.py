"""Turn user/web/prelude.js, prelude_dom.js, prelude_net.js and prelude_intl.js into user/web/js_prelude.c (a C string the
browser runs before each page's scripts). Run after changing them:
    python tools/genprelude.py          (--check: only say whether it was done)
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = ("prelude.js", "prelude_dom.js", "prelude_net.js", "prelude_media.js", "prelude_intl.js")
srcs = [os.path.join(ROOT, "user", "web", name) for name in NAMES]
out = os.path.join(ROOT, "user", "web", "js_prelude.c")

lines = "\n".join(open(src, encoding="utf-8").read() for src in srcs).split("\n")
body = []
for line in lines:
    if line.strip().startswith("//"):
        continue  # (comments stay in prelude.js)
    esc = line.replace("\\", "\\\\").replace('"', '\\"')
    body.append('    "' + esc + '\\n"')
text = ("/* web/js_prelude.c - GENERATED from web/prelude*.js by tools/genprelude.py:\n"
        "   do not edit; change those and run the script. Part of the browser. */\n\n"
        "static const char JS_PRELUDE[] =\n" + "\n".join(body) + ";\n")
if "--check" in sys.argv:  # (somebody may have changed only one of them)
    same = open(out, encoding="utf-8").read() == text
    print("js_prelude.c is what the scripts give" if same else "js_prelude.c is NOT what the scripts give")
    sys.exit(0 if same else 1)
open(out, "w", encoding="utf-8", newline="\n").write(text)
print(f"wrote {out}: {len(body)} lines")
