"""Makes .rdxapp packages, and folders of them, on the PC (in RDX: pkg build, pkg index; the format is in user/package.h).

    python tools/mkpkg.py build FOLDER KEYFILE [OUT.rdxapp]
    python tools/mkpkg.py index FOLDER KEYFILE [TITLE]

KEYFILE holds 64 hexadecimal digits, as ~/.pkgkey in RDX does; it is made if it is not there. Keep it to yourself."""
import gzip
import hashlib
import io
import os
import sys
import tarfile
import time

P = 2 ** 255 - 19
L = 2 ** 252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P


def add(p, q):
    a, b = (p[1] - p[0]) * (q[1] - q[0]) % P, (p[1] + p[0]) * (q[1] + q[0]) % P
    c, d = 2 * p[3] * q[3] * D % P, 2 * p[2] * q[2] % P
    e, f, g, h = b - a, d - c, d + c, b + a
    return e * f % P, g * h % P, f * g % P, e * h % P


BY = 4 * pow(5, -1, P) % P
BX = 15112221349535400772501151409588531511454012693041857206046113283949847762202


def times_base(n):
    out, p = (0, 1, 1, 0), (BX, BY, 1, BX * BY % P)
    while n:
        if n & 1:
            out = add(out, p)
        p, n = add(p, p), n >> 1
    z = pow(out[2], -1, P)
    return (out[1] * z % P | (out[0] * z % P & 1) << 255).to_bytes(32, "little")


def number(data):
    return int.from_bytes(hashlib.sha512(data).digest(), "little")


def sign(data, seed):
    """The public key and the signature (Ed25519, RFC 8032)."""
    h = hashlib.sha512(seed).digest()
    secret = int.from_bytes(h[:32], "little") & ((1 << 254) - 8) | 1 << 254
    public = times_base(secret)
    r = number(h[32:] + data) % L
    first = times_base(r)
    return public, first + ((r + number(first + public + data) * secret) % L).to_bytes(32, "little")


def signed(magic, data, seed):
    public, signature = sign(magic + hashlib.sha512(data).digest(), seed)
    return magic + public + signature + data


def package(files, seed):
    """files: name -> bytes (app.cfg among them)."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name in sorted(files):
            info = tarfile.TarInfo(name)
            info.size = len(files[name])
            tar.addfile(info, io.BytesIO(files[name]))
    return signed(b"RDXAPP1\n", gzip.compress(out.getvalue(), 9, mtime=0), seed)


def about(data):
    with tarfile.open(fileobj=io.BytesIO(gzip.decompress(data[104:]))) as tar:
        text = tar.extractfile("app.cfg").read().decode()
    return dict(line.split("=", 1) for line in text.splitlines() if "=" in line and line[0] != "#")


def index(packages, seed, title="Packages", date=None):
    """packages: file name -> bytes."""
    text = f"date={int(time.time()) if date is None else date}\ntitle={title}\n"
    for file in sorted(packages):
        data = packages[file]
        a = about(data)
        text += "".join(f"{k}={a.get(k, '')}\n" for k in ("name", "version", "title", "about", "needs"))
        text += f"file={file}\nsize={len(data)}\nsha256={hashlib.sha256(data).hexdigest()}\nkey={data[8:40].hex()}\n"
    return signed(b"RDXIDX1\n", text.encode(), seed)


def main():
    if len(sys.argv) < 4 or sys.argv[1] not in ("build", "index"):
        sys.exit(__doc__)
    folder, key = sys.argv[2:4]
    if not os.path.exists(key):
        with open(key, "w") as f:
            f.write(os.urandom(32).hex())
        print(f"a new key: {key}")
    seed = bytes.fromhex(open(key).read().strip())
    if sys.argv[1] == "build":
        files = {}
        for at, folders, names in os.walk(folder):
            folders[:] = [d for d in folders if not d.startswith(".")]
            for name in names:
                if not name.startswith("."):
                    path = os.path.join(at, name)
                    files[os.path.relpath(path, folder).replace(os.sep, "/")] = open(path, "rb").read()
        data = package(files, seed)
        a = about(data)
        out = sys.argv[4] if len(sys.argv) > 4 else f"{a['name']}-{a['version']}.rdxapp"
    else:
        data = index({n: open(os.path.join(folder, n), "rb").read() for n in os.listdir(folder) if n.endswith(".rdxapp")}, seed, *sys.argv[4:5])
        out = os.path.join(folder, "index.rdxidx")
    with open(out, "wb") as f:
        f.write(data)
    print(f"{out}: {len(data)} bytes")


if __name__ == "__main__":
    main()
