"""The shell's tests: small scripts (cases.txt) and what a POSIX shell prints
for each (expected.txt). The smoke test runs them all in RDX and compares.

    python tools/shtests/make.py DASH    writes expected.txt anew, with that shell
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def cases():
    """[(name, script)]"""
    text = open(os.path.join(HERE, "cases.txt"), encoding="utf-8", newline="").read().replace("\r\n", "\n")
    parts = re.split(r"^### (\S+)\n", text, flags=re.M)
    return list(zip(parts[1::2], parts[2::2]))


def expected():
    """{name: output}"""
    text = open(os.path.join(HERE, "expected.txt"), encoding="utf-8", newline="").read().replace("\r\n", "\n")
    parts = re.split(r"^### (\S+)\n", text, flags=re.M)
    return dict(zip(parts[1::2], parts[2::2]))


def write_scripts(folder):
    """The scripts as files for RDX's boot disk, and one that runs them all."""
    everything = ["mkdir /shtests.tmp; cd /shtests.tmp"]
    for i, (name, script) in enumerate(cases()):
        with open(os.path.join(folder, f"sht{i:03}.sh"), "w", encoding="utf-8", newline="\n") as f:
            f.write(script)
        everything.append(f"echo '### {name}'; sh /sht{i:03}.sh | cat")
    everything.append("echo '### all-done'; cd /; rm -r /shtests.tmp")
    with open(os.path.join(folder, "shtall.sh"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(everything) + "\n")


if __name__ == "__main__":
    out = []
    with tempfile.TemporaryDirectory() as folder:
        env = dict(os.environ, PATH=os.path.dirname(sys.argv[1]) + os.pathsep + os.environ["PATH"])
        # (dash knows `echo -e`-like escapes in every echo; the tests avoid them)
        os.mkdir(os.path.join(folder, "scripts"))
        os.mkdir(os.path.join(folder, "work"))
        for name, script in cases():
            path = os.path.join(folder, "scripts", "x.sh")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(script)
            r = subprocess.run([sys.argv[1], path], cwd=os.path.join(folder, "work"), env=env, capture_output=True, timeout=30, stdin=subprocess.DEVNULL)
            text = r.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
            if r.stderr:
                print(name, "said:", r.stderr.decode("utf-8", "replace").strip())
            out.append(f"### {name}\n{text}" + ("" if text.endswith("\n") or not text else "\n"))
    with open(os.path.join(HERE, "expected.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(out))
    print(len(out), "scripts")
