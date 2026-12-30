"""Boot RDX headless in QEMU, drive the shell over the serial port, and check
that it behaves. Boots twice to prove files survive a reboot. Uses its own
scratch disk (build/test-disk.img), never your build/disk.img.

Usage: python tools/smoke.py     (after build.cmd)
Exit code 0 = all checks passed.
"""
import base64
import array
import codecs
import csv
import filecmp
import math
import hashlib
import os
import re
import shutil
import socket
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import doomlevel  # noqa: E402
import mkpkg  # noqa: E402
import mkdoc  # noqa: E402
import mktable  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "shtests"))
import make as shtests  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "fuzz"))
import run as fuzz  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EFI = os.path.join(ROOT, "target", "x86_64-unknown-uefi", "release", "rdx.efi")
ESP = os.path.join(ROOT, "build", "esp")

# The parts do not depend on each other: each boots machines of its own,
# with its own disks, ports and copy of the boot disk. Without arguments
# they all run at the same time (about as long as the longest one), or with
# `--jobs N` so many at once (when the PC has other work: the checks need
# machines that are not starved);
# `--part NAME` runs one, `--serial` one after the other in this process.
ALL_PARTS = ["core", "browser", "net", "usb", "desktop", "disk", "doom", "inputs", "accounts", "line", "apps"]
if "--part" in sys.argv:
    PARTS = [sys.argv[sys.argv.index("--part") + 1]]
    if PARTS[0] not in ALL_PARTS:
        sys.exit(f"no such part: choose from {', '.join(ALL_PARTS)}")
else:
    PARTS = ALL_PARTS
ALONE = PARTS != ALL_PARTS
TAG = "-" + PARTS[0] if ALONE else ""
DISK = os.path.join(ROOT, "build", f"test-disk{TAG}.img")
SHOT = os.path.join(ROOT, "build", f"screenshot{TAG}.ppm")
SOUND = os.path.join(ROOT, "build", f"sound{TAG}.wav")  # what the virtual sound card played
SERIAL_PORT = 45550 + (2 + 2 * ALL_PARTS.index(PARTS[0]) if ALONE else 0)
MONITOR_PORT = SERIAL_PORT + 1

qemu = shutil.which("qemu-system-x86_64") or r"C:\Program Files\qemu\qemu-system-x86_64.exe"
ovmf = os.path.join(os.path.dirname(qemu), "share", "edk2-x86_64-code.fd")

os.makedirs(os.path.join(ESP, "EFI", "BOOT"), exist_ok=True)
BOOT_EFI = os.path.join(ESP, "EFI", "BOOT", "BOOTX64.EFI")
if not (os.path.exists(BOOT_EFI) and filecmp.cmp(EFI, BOOT_EFI, shallow=False)):
    shutil.copyfile(EFI, BOOT_EFI)

if not ALONE and "--serial" not in sys.argv:
    started = time.time()
    children = {}
    at_once = int(sys.argv[sys.argv.index("--jobs") + 1]) if "--jobs" in sys.argv else len(ALL_PARTS)
    for part in sorted(ALL_PARTS, key=lambda p: p not in ("desktop", "browser", "core")):  # (the longest first)
        while sum(child.poll() is None for child, _ in children.values()) >= at_once:
            time.sleep(0.5)
        out = open(os.path.join(ROOT, "build", f"smoke-{part}.txt"), "w+", encoding="utf-8")
        children[part] = (subprocess.Popen([sys.executable, "-u", os.path.abspath(__file__), "--part", part], stdout=out, stderr=subprocess.STDOUT), out)
    bad = 0
    for part, (child, out) in children.items():
        code = child.wait()
        out.seek(0)
        print(f"=== {part}\n{out.read()}", flush=True)
        out.close()
        bad += code != 0
    print(f"\n{bad} of {len(ALL_PARTS)} parts failed, in {time.time() - started:.0f} s.")
    sys.exit(1 if bad else 0)

# Boot from a copy of the boot disk with a few extra C sources on it, so the
# in-OS compiler can be tried on the same programs clang builds.
TEST_ESP = os.path.join(ROOT, "build", "test-esp" + TAG)
shutil.rmtree(TEST_ESP, ignore_errors=True)
shutil.copytree(ESP, TEST_ESP, ignore=lambda at, names: [] if "doom" in PARTS else [n for n in names if n.startswith("freedoom")])  # (21 MB of memory)
shtests.write_scripts(os.path.join(TEST_ESP, "bin"))
if "apps" in PARTS:
    for n in ("snd1.mp3", "snd2.flac", "snd3.ogg", "snd4.m4a", "snd5.mp3"):
        shutil.copy(os.path.join(ROOT, "tools", "testsounds", n), os.path.join(TEST_ESP, "bin"))
    for n in ("book.pdf", "aes256.pdf", "broken.pdf", "pics.pdf", "trans.pdf"):
        shutil.copy(os.path.join(ROOT, "tools", "testpdfs", n), os.path.join(TEST_ESP, "bin"))
SOUNDS_LOUD = [2733, 3029, 3056, 3031, 2729]  # (what play says of them: how loud they are on the whole)
FORMULAS = mktable.formulas(os.path.join(TEST_ESP, "bin", "formulas.xlsx"))
mktable.foreign(os.path.join(TEST_ESP, "bin", "foreign.xlsx"))
def camera_photo():
    """photo.jpg as a camera held upright writes it: lying, with a note to turn it."""
    import struct
    text = b"2026:12:20 10:11:12\0"
    tiff = b"II*\0" + struct.pack("<I", 8) + struct.pack("<H", 2) + struct.pack("<HHIHH", 0x112, 3, 1, 6, 0) + struct.pack("<HHII", 0x8769, 4, 1, 38) + struct.pack("<I", 0)
    tiff += struct.pack("<H", 1) + struct.pack("<HHII", 0x9003, 2, len(text), 56) + struct.pack("<I", 0) + text
    d = open(os.path.join(ROOT, "tools", "webtests", "photo.jpg"), "rb").read()
    return d[:2] + b"\xff\xe1" + struct.pack(">H", len(tiff) + 8) + b"Exif\0\0" + tiff + d[2:]
with open(os.path.join(TEST_ESP, "bin", "held.jpg"), "wb") as f:
    f.write(camera_photo())
mkdoc.foreign(os.path.join(TEST_ESP, "bin", "foreign.docx"))
with open(os.path.join(TEST_ESP, "bin", "desktop.cfg"), "w", newline="\n") as f:
    f.write("toured=1\n")  # (no welcome window over what is tested)
for name in ["hello", "primes", "wc", "uniq"]:
    shutil.copyfile(os.path.join(ROOT, "user", "programs", name + ".c"),
                    os.path.join(TEST_ESP, "bin", "t_" + name + ".c"))
CSS_TEST = """<html><head><title>CSS test</title><style>
/* a comment {with braces} */
.gone { display: none }
#main p.note { font-weight: bold }
@media print { .screen { display: none } }
@media (max-width: 400px) { .wide { display: none } }
.centre { text-align: center }
ul.plain { list-style: none }
.later { display: none } .later { display: block }
</style></head><body>
<p class="gone">HIDDEN-BY-CLASS</p>
<div id="main"><p class="note">visible note</p></div>
<p style="display:none">HIDDEN-BY-STYLE</p>
<p class="screen wide">shown on screens</p>
<p class="later">the later rule wins</p>
<div style="max-width: 200px; margin: 0 auto">a narrow centred column of words</div>
<p class=centre>middle</p>
<ul class="plain"><li>no bullet here</li></ul>
<ul><li>with a bullet</li></ul>
</body></html>
"""
CUTS = [int(x) for x in os.environ.get("RDX_CUTS", "130 710 1290").split()]  # when the power goes during upgrades: ms after the first
KEY_ONE, KEY_TWO = bytes(range(32)), bytes(range(1, 33))  # (for packages; everybody can know them)


def test_packages():
    """name -> bytes: good ones, and some nobody should install."""
    def made(name, version, seed=KEY_ONE, more="", files=None):
        cfg = f"name={name}\nversion={version}\ntitle={name.title()}\nabout=For tests\npublisher=Tester\n{more}"
        return mkpkg.package({"app.cfg": cfg.encode(), f"{name}.sh": f"echo {name} {version}\n".encode(), **(files or {})}, seed)
    return {"parrot-1.0.rdxapp": made("parrot", "1.0"), "parrot-2.0.rdxapp": made("parrot", "2.0", more="needs=seeds>=1.5\n"),
            "seeds-1.5.rdxapp": made("seeds", "1.5"), "stranger.rdxapp": made("parrot", "9.0", KEY_TWO), "escape.rdxapp": made("escape", "1.0", files={"../../evil.txt": b"x"}),
            "ls.rdxapp": made("ls", "1.0"),
            **{f"big-{v}.rdxapp": made("big", v, files={f"part{i}.bin": hashlib.shake_128(f"{i} {v}".encode()).digest(9000) for i in range(40)}) for v in "12"}, "ticker.rdxapp": made("ticker", "1.0", more="service=t.service\n", files={"t.service": b"run=/sh.exe ticker.sh\nabout=Ticks\nrestart=always\n"})}


for name, data in test_packages().items():
    with open(os.path.join(TEST_ESP, "bin", name), "wb") as f:
        f.write(data)
for name in os.listdir(os.path.join(ROOT, "tools", "webtests")):  # pages for the browser's layout and scripts
    if name.endswith(".c") or not os.path.isfile(os.path.join(ROOT, "tools", "webtests", name)):
        continue
    shutil.copyfile(os.path.join(ROOT, "tools", "webtests", name), os.path.join(TEST_ESP, "bin", name))
with open(os.path.join(TEST_ESP, "bin", "csstest.html"), "w", newline="\n") as f:
    f.write(CSS_TEST)
# Test certificates (tools/gencerts.py): authorities RDX is told to trust,
# certificates from them for the test servers, signatures to check.
CERTS = os.path.join(ROOT, "build", "test-certs" + TAG)
HAVE_CERTS = False
GIT_OPENSSL = r"C:\Program Files\Git\usr\bin"  # (Git for Windows brings an openssl)
if not shutil.which("openssl") and os.path.exists(os.path.join(GIT_OPENSSL, "openssl.exe")):
    os.environ["PATH"] += os.pathsep + GIT_OPENSSL
if shutil.which("openssl"):
    shutil.rmtree(CERTS, ignore_errors=True)
    HAVE_CERTS = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gencerts.py"), CERTS],
                                capture_output=True).returncode == 0
if HAVE_CERTS:
    for name in os.listdir(CERTS):
        if name.endswith(".pem") or name.endswith(".bin"):
            shutil.copyfile(os.path.join(CERTS, name), os.path.join(TEST_ESP, "bin", name))
    with open(os.path.join(TEST_ESP, "bin", "roots.pem"), "a", newline="\n") as f:
        f.write(open(os.path.join(CERTS, "test_roots.pem")).read())
ESP = TEST_ESP

# A fresh, empty RDX data disk: signature in sector 0, zeros after.
with open(DISK, "wb") as f:
    f.write(b"RDXDISK1")
    f.truncate(16 * 1024 * 1024)

# ---------------------------------------------------------------- host-side servers
# Things for RDX to connect to. From inside QEMU this PC is 10.0.2.2.
import http.server
import socketserver
import threading
import urllib.request

BIG_TEXT = "".join(f"line {n}\n" for n in range(20000)).encode()  # about 190 KiB
PAGE = (b"<html><head><title>Host page</title><style>p{color:red}</style></head><body>"
        b"<h2>Served by the host</h2><p>Fish &amp; chips &mdash; caf\xc3\xa9 <b>bold</b></p>"
        b"<script>document.write('written by a ' + 'script')</script>"
        b"<ul><li><a href='other.html'>A relative link</a></li><li><a href='/x/../top.html'>Up and back</a></li></ul>"
        b"</body></html>")


FLAKY = {}  # pictures whose first request is dropped: how often each was asked for


class WebHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/flaky"):
            FLAKY[self.path] = FLAKY.get(self.path, 0) + 1
            if FLAKY[self.path] == 1:
                self.close_connection = True
                self.connection.close()
                return
        if self.path == "/old":
            self.send_response(302)
            self.send_header("Location", "/dir/page.html")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        body = {"/small.txt": b"hello from the host\n", "/big.txt": BIG_TEXT, "/dir/page.html": PAGE,
                "/pictures.html": b"<div style='width:9px;height:9px;background-image:url(/flaky1.png)'></div><img src=/flaky2.png>PICTURES"}.get(self.path)
        self.send_response(200 if body is not None else 404)
        body = body if body is not None else b"not here\n"
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class EchoHandler(socketserver.BaseRequestHandler):
    """Reads until the client finishes sending, then answers and closes."""

    def handle(self):
        data = b""
        while chunk := self.request.recv(4096):
            data += chunk
        self.request.sendall(b"you said: " + data)


class UdpHandler(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        sock.sendto(b"echo: " + data, self.client_address)


NTP_TIME = 1893456000  # what the test time server says: 2030-01-01 00:00:00 UTC


class NtpHandler(socketserver.BaseRequestHandler):
    """A time server that always says NTP_TIME."""

    def handle(self):
        data, sock = self.request
        if len(data) >= 48:
            reply = bytearray(48)
            reply[0] = 0x24  # no leap warning, version 4, a server answering
            reply[1] = 2
            reply[40:44] = (NTP_TIME + 2208988800).to_bytes(4, "big")
            sock.sendto(bytes(reply), self.client_address)


def serve(server):
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


WEB_PORT = serve(http.server.ThreadingHTTPServer(("127.0.0.1", 0), WebHandler))



ASKED_AT = {}  # when each address was asked for first


SHOP = {}  # path -> bytes: packages and their list


class ShopHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        data = SHOP.get(self.path)
        self.send_response(302 if self.path.startswith("/moved") else 200 if data else 404)
        if self.path.startswith("/moved"):
            self.send_header("Location", self.path[6:])
        self.send_header("Content-Length", str(len(data or b"")))
        self.end_headers()
        self.wfile.write(data or b"")

    def log_message(self, *args):
        pass


class PagesHandler(http.server.SimpleHTTPRequestHandler):
    """The pages in tools/webtests that check themselves."""

    def __init__(self, *args):
        super().__init__(*args, directory=os.path.join(os.path.dirname(os.path.abspath(__file__)), "webtests"))

    def do_GET(self):
        ASKED_AT.setdefault(self.path, time.time())
        if self.path == "/slow.bin":  # (it takes five seconds)
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", "200000")
            self.end_headers()
            for _ in range(10):
                self.wfile.write(b"slow" * 5000)
                time.sleep(0.5)
            return
        super().do_GET()

    def log_message(self, *args):
        pass


sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "webtests"))
from netsrv import NetHandler
PAGES_PORT = serve(http.server.ThreadingHTTPServer(("127.0.0.1", 0), PagesHandler))
NET_PORT = serve(http.server.ThreadingHTTPServer(("127.0.0.1", 0), NetHandler))

FORUM_CONNECTIONS = set()  # the client ports /forum/ka was asked for on


FORUM_ASKED = []  # (address, the cookies that came with it)


class ForumHandler(http.server.BaseHTTPRequestHandler):
    """A pretend forum: HTTP/1.1 with kept-open connections and chunked
    replies, a login that sets cookies on a redirect, a meta refresh, a 307."""
    protocol_version = "HTTP/1.1"

    def cookies(self):
        jar = {}
        for part in (self.headers.get("Cookie") or "").split(";"):
            if "=" in part:
                k, v = part.strip().split("=", 1)
                jar[k] = v
        return jar

    def reply(self, status, body=b"", headers=(), chunked=False):
        self.send_response(status)
        for k, v in headers:
            self.send_header(k, v)
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(0, len(body), 7):
                piece = body[i:i + 7]
                self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.wfile.write(b"0\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    @staticmethod
    def page(title, body, script=""):
        return f"<html><head><title>{title}</title></head><body>{body}<script>{script}</script></body></html>".encode()

    def do_GET(self):
        FORUM_ASKED.append((self.path, self.headers.get("Cookie") or ""))
        jar = self.cookies()
        if self.path == "/forum/":
            who = "Welcome back, alice" if jar.get("sid") == "s3cret" else "Hello guest"
            body = self.page(who, f"<p>{who} (prefs={jar.get('prefs', 'none')})</p>",
                             "document.title = document.title + ' | js sees: ' + document.cookie;")
            self.reply(200, body, chunked=True)
        elif self.path == "/forum/start":  # logs in from a script, then goes on through a meta refresh
            self.reply(200, self.page("start", "", "fetch('/forum/login', {method: 'POST', body: 'user=alice&pw=pw', "
                                      "headers: {'Content-Type': 'application/x-www-form-urlencoded'}})"
                                      ".then(function (r) { location.href = '/forum/meta'; });"))
        elif self.path == "/forum/meta":
            self.reply(200, b"<html><head><meta http-equiv='refresh' content='0; url=/forum/'><title>moving</title></head>"
                            b"<body>moving on</body></html>")
        elif self.path == "/forum/ka":
            FORUM_CONNECTIONS.add(self.client_address[1])
            self.reply(200, b"ok")
        elif self.path == "/forum/t307":
            self.reply(200, self.page("t307", "", "fetch('/forum/r307', {method: 'POST', body: 'x=1'})"
                                      ".then(function (r) { return r.text(); }).then(function (t) { document.title = t; "
                                      "for (var i = 0; i < 3; i++) { var x = new XMLHttpRequest(); x.open('GET', '/forum/ka', false); x.send(); } });"))
        else:
            self.reply(404, b"not here")

    def do_POST(self):
        data = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        if self.path == "/forum/login":
            headers = [("Location", "/forum/")]
            if data.startswith("user=alice") and self.headers.get("Origin") == f"http://10.0.2.2:{FORUM_PORT}":
                headers += [("Set-Cookie", "sid=s3cret; Path=/forum; HttpOnly"), ("Set-Cookie", "prefs=dark; Max-Age=3600; Path=/")]
            self.reply(303, b"", headers)
        elif self.path == "/forum/r307":
            self.reply(307, b"", [("Location", "/forum/echo")])
        elif self.path == "/forum/echo":
            self.reply(200, f"{self.command} {data}".encode())
        else:
            self.reply(404, b"not here")

    def log_message(self, *args):
        pass


FORUM_PORT = serve(http.server.ThreadingHTTPServer(("127.0.0.1", 0), ForumHandler))

# The same pages over https: with an RSA certificate from the test
# authority, with an EC one through an intermediate, and with a self-signed
# one that RDX must refuse.
import ssl
HTTPS_PORT = HTTPS_EC_PORT = HTTPS_BAD_PORT = HTTPS_12_PORT = HTTPS_12_EC_PORT = None
HTTPS_P256_PORT = HTTPS_P384_PORT = None  # refuse X25519, so they answer with a HelloRetryRequest


def https_server(chain, key, tls12=False, curve=None):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), WebHandler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    if tls12:
        context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    else:
        context.minimum_version = ssl.TLSVersion.TLSv1_3
    if curve:
        context.set_ecdh_curve(curve)
    context.load_cert_chain(os.path.join(CERTS, chain), os.path.join(CERTS, key))
    server.socket = context.wrap_socket(server.socket, server_side=True)
    return serve(server)


if HAVE_CERTS:
    HTTPS_PORT = https_server("chain_rsa.pem", "leaf_rsa.key")
    HTTPS_EC_PORT = https_server("chain_ec.pem", "leaf_ec.key")
    HTTPS_BAD_PORT = https_server("self.pem", "self.key")
    HTTPS_12_PORT = https_server("chain_rsa.pem", "leaf_rsa.key", tls12=True)
    HTTPS_12_EC_PORT = https_server("chain_ec.pem", "leaf_ec.key", tls12=True)
    HTTPS_P256_PORT = https_server("chain_rsa.pem", "leaf_rsa.key", curve="prime256v1")
    HTTPS_P384_PORT = https_server("chain_ec.pem", "leaf_ec.key", curve="secp384r1")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wsserver
SOCKET_PORT = wsserver.start().server_address[1]
SOCKET_TLS_PORT = None
if HAVE_CERTS:
    SOCKET_TLS_PORT = wsserver.start(chain=[os.path.join(CERTS, x) for x in ("chain_rsa.pem", "leaf_rsa.key")]).server_address[1]
ECHO_PORT = serve(socketserver.ThreadingTCPServer(("127.0.0.1", 0), EchoHandler))
UDP_PORT = serve(socketserver.ThreadingUDPServer(("127.0.0.1", 0), UdpHandler))
NTP_PORT = serve(socketserver.ThreadingUDPServer(("127.0.0.1", 0), NtpHandler))
with socket.socket() as probe:  # a free port to forward to RDX's own web server
    probe.bind(("127.0.0.1", 0))
    FORWARD_PORT = probe.getsockname()[1]

log = ""
failures = []
serial = None
mon = None
proc = None


def connect(port):
    for _ in range(200):
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=1)
        except OSError:
            time.sleep(0.1)
    raise RuntimeError(f"could not connect to QEMU on port {port}")


CPUS = os.environ.get("RDX_CPUS", "4")  # how many processors the machines have


def start_qemu(machine="q35", extra=(), sata_disk=True, memory="256M"):
    global serial, mon, proc, cursor
    cursor = len(log)
    proc = subprocess.Popen([
        qemu, "-machine", machine, "-cpu", os.environ.get("RDX_CPU", "max"), "-m", memory,
    ] + sum([["-accel", a] for a in os.environ.get("RDX_ACCEL", "whpx,tcg").split(",")], []) + [
        "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf}",
        "-drive", f"format=raw,file=fat:rw:{ESP}",
    "-fw_cfg", "name=opt/rdx/boot,string=text",  # (stay in the text console: the shell is driven over serial)
    ] + (["-drive", f"format=raw,file={DISK}"] if sata_disk else []) + [
        "-net", "none", "-no-reboot", "-display", "none",
        "-serial", f"tcp:127.0.0.1:{SERIAL_PORT},server=on,wait=off",
        "-monitor", f"tcp:127.0.0.1:{MONITOR_PORT},server=on,wait=off",
    ] + ([] if "-smp" in extra else ["-smp", CPUS]) + list(extra))
    serial = connect(SERIAL_PORT)
    mon = connect(MONITOR_PORT)


def stop_qemu():
    try:
        mon.sendall(b"quit\n")
        proc.wait(timeout=10)
    except Exception:  # noqa: BLE001
        proc.kill()
    serial.close()
    mon.close()
    time.sleep(0.5)


# Programs in a pseudo-terminal send colours and cursor movement as ANSI
# escape sequences; the log keeps the text without them.
ANSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")


# Serial output arrives a few bytes at a time, so an escape sequence is
# often split across reads: an unfinished one at the end is held back until
# the rest of it comes.
pending = ""
letters = codecs.getincrementaldecoder("utf-8")("replace")  # (nor are letters whole)


def take(data):
    global pending
    text = pending + letters.decode(data)
    pending = ""
    cut = text.rfind("\x1b")
    if cut >= 0 and not ANSI.match(text, cut) and len(text) - cut < 32:
        text, pending = text[:cut], text[cut:]
    return ANSI.sub("", text)


# Output is consumed in order: `cursor` is how far into the log the checks
# have read. Each wait_for looks for its text after the cursor and moves the
# cursor past it. (Looking only at output that arrives after the call would
# miss text that came in the same burst as the thing waited for before it,
# which is the normal case now that RDX answers within microseconds.)
cursor = 0


def wait_for(text, timeout):
    """Read serial output until `text` shows up after the cursor."""
    global log, cursor
    deadline = time.time() + timeout
    serial.settimeout(0.2)
    while True:
        found = log.find(text, cursor)
        if found >= 0:
            cursor = found + len(text)
            return True
        if time.time() >= deadline:
            return False
        try:
            data = serial.recv(4096)
            if data:
                log += take(data)
        except (socket.timeout, OSError):
            pass


def send(data):
    """Type something. Output that is already on its way is taken in first
    and skipped, so that later waits only see what this input causes."""
    global log, cursor
    serial.settimeout(0.03)
    while True:
        try:
            chunk = serial.recv(4096)
        except (socket.timeout, OSError):
            break
        if not chunk:
            break
        log += take(chunk)
    cursor = len(log)
    serial.sendall(data)


def run(cmd, expect, timeout=10):
    """Type a command and wait for `expect` in what comes back."""
    send(cmd.encode() + b"\r")
    return wait_for(expect, timeout)


def manual_is_current():
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import genmanual
    with open(genmanual.path(), encoding="utf-8") as f:
        return f.read() == genmanual.manual()


def check(name, passed):
    print(f"{'PASS' if passed else 'FAIL'}  {name}")
    if not passed:
        failures.append(name)
        with open(os.path.join(ROOT, "build", f"serial{TAG}.log"), "w", encoding="utf-8", newline="") as so_far:
            so_far.write(log)  # (should this never end)
        if mon and len(failures) <= 5:  # what the screen showed then
            shot = os.path.join(ROOT, "build", f"fail{TAG}-{len(failures)}.ppm").replace(os.sep, "/")
            try:
                mon.sendall(f'screendump "{shot}"\n'.encode())
                time.sleep(0.3)
            except OSError:
                pass
    return passed


def mouse(*commands):
    for command in commands:
        mon.sendall(command.encode() + b"\n")
        time.sleep(0.06)


def click_at(x, y, button=1):
    # Park the pointer in the top-left corner, then move to (x, y). In
    # steps: QEMU's PS/2 mouse only queues a few packets, and holds back
    # the rest of a big move to add to whatever comes next.
    steps = ["mouse_move -200 -200"] * 8
    while x > 0 or y > 0:
        sx, sy = min(x, 200), min(y, 200)
        steps.append(f"mouse_move {sx} {sy}")
        x, y = x - sx, y - sy
    mouse(*steps, f"mouse_button {button}", "mouse_button 0")
    time.sleep(0.4)

def drag(x, y, to_x, to_y):
    click_at(x, y, 0)  # (only goes there)
    steps = []
    while (x, y) != (to_x, to_y):
        sx, sy = max(-100, min(100, to_x - x)), max(-100, min(100, to_y - y))
        steps.append(f"mouse_move {sx} {sy}")
        x, y = x + sx, y + sy
    mouse("mouse_button 1", *steps, "mouse_button 0")
    time.sleep(0.4)


def type_keys(text):
    send(text.encode())
    time.sleep(0.8)


def tap(key, ms=120):
    # (QEMU waits that long after each key that goes down and each that goes up)
    mon.sendall(f"sendkey {key} {ms}\n".encode())
    time.sleep(ms / 1000 * (2 * len(key.split("-")) - 1) + 0.15)


def layouts_typed():
    """Czech, German and Russian letters, a dead key and AltGr, with Super+Space in between."""
    run("write /proc/settings input.layouts=us,cz,de,ru", "rdx> ")
    send(b"echo ")
    time.sleep(0.3)
    for key in ("meta_l-spc", "2", "3", "4", "equal", "a", "meta_l-spc", "semicolon", "alt_r-q", "meta_l-spc", "a", "shift-b", "meta_l-spc", "a", "ret"):
        tap(key, 60)
    fine = wait_for("\u011b\u0161\u010d\xe1\xf6@\u0444\u0418a\r\n", 5) and wait_for("rdx> ", 5)
    return run("write /proc/settings input.layouts=us", "rdx> ") and fine


def used_memory():
    run("mem", "identity-mapped")
    wait_for("rdx> ", 5)
    return re.findall(r"physical: ([\d.]+) MiB used", log)[-1]


try:
    if "inputs" in PARTS:
        check("the browser's built-in script is what its sources give",
              subprocess.run([sys.executable, os.path.join(ROOT, "tools", "genprelude.py"), "--check"], capture_output=True).returncode == 0)
        # The parsers, here on this PC, with every input that broke one once (see tools/fuzz).
        if os.path.exists(fuzz.CLANG):
            replay = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "fuzz", "run.py"), "--found"], capture_output=True, text=True, errors="replace")
            check("inputs that broke a parser once do not any more", replay.returncode == 0 and "all fine" in replay.stdout)
            if replay.returncode:
                print((replay.stdout + replay.stderr)[-3000:])
        else:
            print("SKIP  inputs that broke a parser once (no clang)")

    if "core" in PARTS:
        # ================================================================ first boot
        start_qemu()
        check("boots to shell prompt", wait_for("rdx> ", 60))
        check(f"all {CPUS} processors run", f" {CPUS} CPU core(s) running" in log)
        check("SATA disk found and mounted", "saved file(s) restored from SATA disk" in log)

        check("help lists commands", run("help", "shutdown"))
        def shell_and_init_seen():
            # (a few tries: a kernel message printed in the middle of the list
            # can break up a line)
            if not (run("ps", "sh.exe") and wait_for("rdx> ", 5)):
                return False
            listing = log[log.rindex(" PID  TID"):]
            return (re.search(r" 3 +[\d.]+ +sh\.exe", listing) is not None
                    and re.search(r" 0 +[\d.]+ +init", listing) is not None)

        check("the shell is a ring 3 program started by init",
              any(shell_and_init_seen() for _ in range(3)))
        check("/proc files describe the kernel",
              run("cat /proc/version", "RDX 0.2.0\r\n") and wait_for("rdx> ", 5)
              and run("ls /proc", "memmap") and wait_for("rdx> ", 5)
              and run("cat /proc/uptime | wc -l", "1\r\n") and wait_for("rdx> ", 5))
        check("/proc cannot be written to",
              run("write /proc/version hacked", "cannot be changed") and wait_for("rdx> ", 5)
              and run("rm /proc/mem", "rdx> ") and run("cat /proc/version", "RDX 0.2.0\r\n") and wait_for("rdx> ", 5))
        check("other keyboard layouts: letters, dead keys, AltGr, Super+Space", layouts_typed())
        name = "\u017elu\u0165ou\u010dk\xfd_\u65e5\u672c\u8a9e_\U0001f389.txt"
        check("a file with a name in many scripts is made, found, renamed, searched and copied",
              run(f"echo 'P\u0159\xedli\u0161 \u65e5\u672c' > {name}", "rdx> ") and run("ls \u017e*\u8a9e*", name) and wait_for("rdx> ", 5)
              and run(f"mv {name} nov\xfd_{name}", "rdx> ") and run("grep -il 'P\u0158\xcdLI\u0160' nov*", f"nov\xfd_{name}\r\n") and wait_for("rdx> ", 5)
              and run("find / -iname 'NOV\xdd*'", f"nov\xfd_{name}\r\n") and wait_for("rdx> ", 5)
              and run(f"cp nov\xfd_{name} {name}; cat {name}", "P\u0159\xedli\u0161 \u65e5\u672c\r\n") and wait_for("rdx> ", 5)
              and run(f"rm nov\xfd_{name} {name}; ls | grep -c luto", "\r\n0\r\n") and wait_for("rdx> ", 5))
        check("the text tools go by characters, not bytes",
              run("echo \u017elu\u0165\xe1_\u65e5\u672c | rev", "\u672c\u65e5_\xe1\u0165ul\u017e\r\n") and wait_for("rdx> ", 5)
              and run("echo \u017elu\u0165\xe1_\u65e5\u672c | cut -c 4-6", "\u0165\xe1_\r\n") and wait_for("rdx> ", 5)
              and run("echo \u017elu\u0165\xe1 | tr '\u017e\u0165\xe1' 'zta'", "zluta\r\n") and wait_for("rdx> ", 5)
              and run("echo \u017elu\u0165\xe1 | sed 's/^./<&>/; s/[\u0160-\u0170]/T/'", "<\u017e>luT\xe1\r\n") and wait_for("rdx> ", 5)
              and run("echo \u017elu\u0165\xe1 | awk '{print length($0), toupper($0), substr($0, 4, 2)}'", "5 \u017dLU\u0164\xc1 \u0165\xe1\r\n") and wait_for("rdx> ", 5)
              and run("X=\u017elu\u0165\xe1_\u65e5\u672c; echo ${#X} ${X:3:2} ${X^^}", "8 \u0165\xe1 \u017dLU\u0164\xc1_\u65e5\u672c\r\n") and wait_for("rdx> ", 5))

        # ---- packages and services ----
        packages = test_packages()
        key = packages["parrot-1.0.rdxapp"][8:40].hex()
        check("a package made on the PC says who signed it", run("pkg info parrot-1.0.rdxapp", "Parrot 1.0 (parrot)") and wait_for("(not known here)", 5) and wait_for("rdx> ", 5))
        check("it is not installed as long as nobody trusts the key", run("pkg install -y parrot-1.0.rdxapp", "say that the key is all right") and wait_for("rdx> ", 5) and run("parrot", "unknown command") and wait_for("rdx> ", 5))
        check("with the key it is, and is a command", run(f"pkg install -y --trust {key} parrot-1.0.rdxapp", "parrot 1.0 is installed") and wait_for("rdx> ", 5) and run("parrot", "parrot 1.0\r\n") and wait_for("rdx> ", 5))
        check("a changed package, one that leaves its folder, one called ls, and one by somebody else are refused",
              run("cp parrot-2.0.rdxapp changed.rdxapp; echo x >> changed.rdxapp; pkg install -y changed.rdxapp", "the signature is wrong") and wait_for("rdx> ", 5)
              and run("pkg install -y escape.rdxapp", "a name or kind that is not allowed") and wait_for("rdx> ", 5) and run("ls /evil.txt", "no such") and wait_for("rdx> ", 5)
              and run("pkg install -y ls.rdxapp", "there is a program of that name already") and wait_for("rdx> ", 5)
              and run(f"pkg install -y --trust {packages['stranger.rdxapp'][8:40].hex()} stranger.rdxapp", "signed by somebody else") and wait_for("rdx> ", 5) and run("parrot", "parrot 1.0\r\n") and wait_for("rdx> ", 5))
        check("what a package needs comes from a source, or it is refused",
              run("pkg install -y parrot-2.0.rdxapp", "needs seeds from version 1.5, which no source has") and wait_for("rdx> ", 5)
              and run("mkdir shop; cp seeds-1.5.rdxapp parrot-2.0.rdxapp shop; pkg index shop; pkg source add shop; pkg search seed", "Seeds: For tests") and wait_for("rdx> ", 5)
              and run("pkg upgrade -y", "parrot 2.0 is installed") and wait_for("rdx> ", 5) and run("parrot; seeds", "parrot 2.0\r\nseeds 1.5\r\n") and wait_for("rdx> ", 5))
        check("a source whose list or files were changed is not believed",
              run("pkg remove -y parrot seeds; echo x >> shop/seeds-1.5.rdxapp; pkg install -y seeds", "is not the file its source tells of") and wait_for("rdx> ", 5)
              and run("echo x >> shop/index.rdxidx; pkg search parrot", "its list is not signed as it should be") and wait_for("rdx> ", 5))
        check("an installation that was cut off is put right by the next one",
              run("pkg install -y parrot-1.0.rdxapp", "is installed") and wait_for("rdx> ", 5) and run("mv /Apps/parrot /Apps/.old-parrot; mkdir /Apps/.new-parrot; pkg install -y parrot-1.0.rdxapp", "is installed already") and wait_for("rdx> ", 5)
              and run("ls -a /Apps", "parrot/\r\n") and "-parrot" not in log[log.rindex("ls -a /Apps"):] and wait_for("rdx> ", 5) and run("pkg check", "all 2 files are as they were") and wait_for("rdx> ", 5)
              and run("echo x >> /Apps/parrot/parrot.sh; pkg check", "parrot.sh was changed") and wait_for("rdx> ", 5))
        check("a package's service is off at first, runs when asked to, and is started again when it dies",
              run("pkg install -y ticker.rdxapp; service", "service on ticker") and wait_for("rdx> ", 5) and re.search(r"ticker +stopped +off +Ticks", log[-600:]) is not None
              and run("service on ticker; sleep 4; service log ticker", "ticker 1.0\r\n") and wait_for("it ended with code 0", 5) and wait_for("ticker 1.0\r\n", 5) and wait_for("rdx> ", 5))
        check("what runs the services is started again when it dies, and stops them with it",
              run("mkdir /etc; mkdir /etc/services; echo run=/sleep.exe 5000 > /etc/services/long.service; service reload; service on long", "long: running, on") and wait_for("rdx> ", 5)
              and run("pkill -9 services; sleep 2; ps | grep -c sleep.exe", "1\r\n") and wait_for("rdx> ", 5) and run("service status long", "long: running, on") and wait_for("rdx> ", 5)
              and run("for i in 1 2 3; do pkill -9 services; sleep 1; done; service status long", "long: running, on") and wait_for("rdx> ", 5))
        check("removing a package removes its service", run("pkg remove -y ticker parrot; service", "was removed") and wait_for("rdx> ", 5) and "Ticks" not in log[log.rindex("was removed"):]
              and run("service off long; sleep 1; rm -r /etc/services /etc/services.cfg /Apps shop; rm changed.rdxapp; service reload", "services are known") and wait_for("rdx> ", 5))

        check("tasks at set times: understood, listed, taken away; a missed one is made up for",
              run('tasks add "0,30 8-18 * * mon-fri" echo hm; tasks add "someday" x', 'tasks: "someday" is no time I understand') and wait_for("rdx> ", 5)
              and run('tasks add "daily 0:00" "echo made up for > /late.txt"; service stop cron; sleep 1; echo 1000000000 > /etc/tasks.last; service start cron; sleep 2; cat late.txt', "\nmade up for\r\n", 12) and wait_for("rdx> ", 5)
              and run("tasks off 1; tasks remove 2; tasks; rm /tasks.cfg /late.txt", "1  off ") and wait_for("rdx> ", 5) and "daily 0:00" not in log[log.rindex("1  off "):])
        check("exit leaves the shell and init starts a new one",
              run("set GONE=yes", "rdx> ") and run("exit", "Type 'help'", 10) and wait_for("rdx> ", 5)
              and run("echo [$GONE]", "[]\r\n") and wait_for("rdx> ", 5))
        check("sh runs a file of commands, and reads commands from a pipe",
              run("echo echo from-sh-file > s.rc", "rdx> ") and run("sh s.rc", "from-sh-file\r\n") and wait_for("rdx> ", 5)
              and run("echo echo piped-into-sh | sh", "piped-into-sh\r\n") and wait_for("rdx> ", 5))
        # A hundred scripts that a POSIX shell (dash) was given too.
        mark = len(log)
        run("sh /shtall.sh 2> /dev/null", "### all-done", 60)
        wait_for("rdx> ", 10)
        printed = re.split(r"^### (\S+)\n", log[mark:].replace("\r\n", "\n"), flags=re.M)
        printed = dict(zip(printed[1::2], printed[2::2]))
        wrong = [name for name, text in shtests.expected().items() if printed.get(name) != text]
        check(f"{len(shtests.cases())} shell scripts print what they do in a POSIX shell{' (not: ' + ', '.join(wrong) + ')' if wrong else ''}", not wrong)
        # What only a person at the keyboard sees.
        check("a command goes on over several lines",
              run("for i in 1 2 3; do", "...> ") and run("echo line-$i", "...> ") and run("done | sort -r", "line-3\r\nline-2\r\nline-1\r\n") and wait_for("rdx> ", 5))
        check("aliases, functions, a prompt of your own",
              run("alias hi='echo hello from'", "rdx> ") and run("hi alias", "hello from alias\r\n") and wait_for("rdx> ", 5)
              and run("twice() { \"$@\"; \"$@\"; }", "rdx> ") and run("twice echo again", "again\r\nagain\r\n") and wait_for("rdx> ", 5)
              and run("PS1='\\w $ '", "/ $ ") and run("unset PS1", "rdx> "))
        check("error messages go where 2> says",
              run("cat nosuchfile 2> /dev/null; echo quiet", "quiet\r\n") and "nosuchfile: no such" not in log[-200:] and wait_for("rdx> ", 5)
              and run("cat nosuchfile 2> said.tmp | wc; cat said.tmp; rm said.tmp", "nosuchfile: no such file") and wait_for("rdx> ", 5))
        check("bc reckons with any number of digits",
              run("bc '2^200; scale=20; sqrt(2); 1/3'", "1606938044258990275541962092341162602522202993782792835301376\r\n1.41421356237309504880\r\n.33333333333333333333\r\n") and wait_for("rdx> ", 5)
              and run("bc 'define f(n) { if (n<=1) return 1; return n*f(n-1) }; f(30)'", "265252859812191058636308480000000\r\n") and wait_for("rdx> ", 5)
              and run("echo '4*a(1); e(1)' | bc -l", "3.1415926535897932384") and wait_for("rdx> ", 5) and "2.7182818284590452353" in log[mark:]
              and run("printf '1/0\\n3+4\\n' | bc", "\n7\r\n") and "division by zero" in log[mark:] and wait_for("rdx> ", 5))
        check("zip and unzip, tar.gz: the same comes out",
              run("mkdir -p zd/in; seq 5000 > zd/in/n.txt; cp hello.exe zd; zip -r z.zip zd > /dev/null; tar czf z.tar.gz zd; mv zd zold; unzip z.zip > /dev/null; diff -r zd zold && echo zip-same", "\r\nzip-same\r\n", 20) and wait_for("rdx> ", 5)
              and run("rm -r zd; tar xzf z.tar.gz; diff -r zd zold && echo tar-same; rm -r zd zold z.zip z.tar.gz", "\r\ntar-same\r\n", 20) and wait_for("rdx> ", 5))
        check("cal, file, stat, which, strings, mktemp",
              run("cal 2 2028", "28 29") and wait_for("rdx> ", 5) and run("file hello.exe readme.txt", "hello.exe: program") and wait_for("rdx> ", 5)
              and run("stat -c %s readme.txt; wc -c readme.txt", "readme.txt\r\n") and wait_for("rdx> ", 5)
              and run("which cat", "/cat.exe\r\n") and wait_for("rdx> ", 5) and run("strings hello.exe | head -1", "DOS mode") and wait_for("rdx> ", 5)
              and run("f=$(mktemp); [ -f $f ] && rm $f && echo made", "\r\nmade\r\n") and wait_for("rdx> ", 5))
        check("time, timeout, pgrep and pkill",
              run("time sleep 0.2", "real  0.2") and wait_for("rdx> ", 5) and run("timeout 0.3 sleep 9; echo code $?", "code 124") and wait_for("rdx> ", 5)
              and run("sleep 777 &", "rdx> ") and run("pgrep -l sleep", " sleep\r\n") and wait_for("rdx> ", 5)
              and run("pkill sleep; sleep 0.2; pgrep sleep || echo none left", "\r\nnone left\r\n") and wait_for("rdx> ", 5))
        check("ls: patterns, the newest first, folders apart",
              run("mkdir -p lt/sub; echo 1 > lt/a.txt; echo 22 > lt/b.txt; touch -d 1000 lt/a.txt; ls -t lt/*.txt; ls -S -1 lt", "lt/b.txt  lt/a.txt\r\n") and wait_for("rdx> ", 5)
              and run("ls -1r lt; rm -r lt", "sub/\r\nb.txt\r\na.txt\r\n") and wait_for("rdx> ", 5))
        # ---- jobs: Ctrl+Z, jobs, fg, bg ----
        prompt = lambda: wait_for("rdx> ", 5)
        check("Ctrl+Z stops a program; bg, fg and jobs",
              run("sleep 300", "sleep 300") and (time.sleep(0.5) or run("\x1a", "[1]+ stopped   sleep 300\r\n")) and prompt()
              and run("jobs", "[1]+ stopped") and prompt() and run("ps", "stopped") and prompt()
              and run("bg", "[1]+ sleep 300 &\r\n") and prompt() and run("jobs", "[1]+ running") and prompt()
              and run("fg", "sleep 300\r\n") and (time.sleep(0.3) or run("\x03", "[sleep.exe was terminated]")) and prompt()
              and run("jobs; echo no''ne", "jobs; echo no''ne\r\nnone\r\n") and prompt())
        check("a stopped program does nothing, with all that it started, and then goes on",
              run("sh -c 'i=0; while :; do i=$((i+1)); echo $i > n.txt; /true; done'", "done") and (time.sleep(1) or run("\x1a", "[1]+ stopped")) and prompt()
              and run("sleep 0.3; a=$(cat n.txt); sleep 1; b=$(cat n.txt); [ $a -gt 3 ] && [ $a = $b ] && echo sti''ll", "still\r\n", 8) and prompt()
              and run("bg; sleep 1; c=$(cat n.txt); [ $c -gt $b ] && echo go''es", "goes\r\n", 8) and prompt()
              and run("kill %1; sleep 0.3; pgrep true; rm n.txt", "[1]+ ") and prompt())
        check("a script that is stopped: what it runs too, and Ctrl+C reaches that again after fg",
              run("sh -c 'sleep 301; echo go''ne on'", "on'") and (time.sleep(0.5) or run("\x1a", "[1]+ stopped")) and prompt()
              and run("%1", "sleep 301") and (time.sleep(0.3) or run("\x03", "rdx> ")) and run("pgrep sleep || echo no''ne", "none\r\n") and prompt())
        check("a pipeline is stopped and goes on as one",
              run("cat | cat -n | cat", "| cat") and (time.sleep(0.5) or run("\x1a", "[1]+ stopped   cat | cat -n | cat\r\n")) and prompt()
              and run("fg", "| cat") and (time.sleep(0.3) or run("some", "1\tsome")) and (send(b"\x04") or prompt()) and run("jobs; echo no''ne", "ne\r\nnone\r\n") and prompt())
        check("a program behind that wants to read waits for its turn",
              run("cat &", "rdx> ") and time.sleep(0.5) is None and run("jobs", "[1]+ stopped") and prompt() and run("echo ty''ped", "\r\ntyped\r\n") and prompt()
              and run("fg", "cat") and (time.sleep(0.3) or run("ab", "ab\r\n")) and (time.sleep(0.3) or send(b"\x04") or prompt()))
        check("the prompt says what has ended, exit asks about what is stopped",
              run("sh -c 'sleep 0.3; exit 7' &", "rdx> ") and time.sleep(0.8) is None and run("", "[1]+ exit 7") and prompt()
              and run("sh", "rdx> ", 8) and run("sleep 302", "302") and (time.sleep(0.5) or run("\x1a", "[1]+ stopped")) and prompt()
              and run("exit", "Leave once more") and prompt() and run("exit", "rdx> ") and run("sleep 0.3; pgrep sleep || echo en''ded", "ended\r\n") and prompt())
        check("the editor goes back to the shell and returns",
              run("write je.txt some words", "rdx> ") and run("edit je.txt", "edit") and (time.sleep(1) or send(b"new ") or time.sleep(0.5) or send(b"\x1a") or wait_for("[1]+ stopped   edit je.txt", 5)) and prompt()
              and run("cat je.txt", "\nsome words") and prompt() and run("fg", "edit") and (time.sleep(0.5) or send(b"er \x13") or time.sleep(0.5) or send(b"\x11") or prompt())
              and run("cat je.txt; rm je.txt; jobs; echo no''ne", "new er some words\r\nnone\r\n") and prompt())
        check("Ctrl+C stops a loop", run("while :; do sleep 50ms; done", "done") and (time.sleep(0.5) or run("\x03", "rdx> ")) and run("echo $?", "130"))
        wait_for("rdx> ", 5)
        check("command lines may be long, arguments may hold anything",
              run("v=xxxx; while [ ${#v} -lt 4000 ]; do v=$v$v; done", "rdx> ") and run("sh -c 'echo ${#1} \"[$2]\" ${#3}' sh $v 'a \"b\"  c' \"$v$v$v$v\"", '4096 [a "b"  c] 16384\r\n', 20) and wait_for("rdx> ", 5)
              and run("unset v", "rdx> "))
        filled = run("mkdir full", "rdx> ") and all(run(f"cp browser.exe full/{i}", "rdx> ", 20) for i in range(6))
        check("a full disk is an error, not a crash, and deleting makes room again",
              filled and run("cp browser.exe full/more", "the disk is full") and wait_for("rdx> ", 5)
              and run("cat full/more", "o such file") and wait_for("rdx> ", 5)
              and run("rm -r full", "rdx> ") and run("cp browser.exe full", "rdx> ", 20)
              and run("rm full", "rdx> "))
        check("a disk may be full again and again: nobody waits for ever for the room of what is gone",
              run("i=0; while [ $i -lt 6 ]; do head -c $((i*23000+1)) browser.exe > pad; mkdir full; for k in 0 1 2 3 4 5 6 7; do cp browser.exe full/$k 2>/dev/null; done; rm -r full; i=$((i+1)); done; rm pad; echo tur''ns: $i",
                  "turns: 6\r\n", 60) and wait_for("rdx> ", 5))
        check("mem reports heap", run("mem", "identity-mapped"))
        check("cpu identifies processor", run("cpu", "flags:"))
        # ---- This computer talking to itself; there is no network card here.
        at = len(log)
        run("httpd 8099 > /h.txt &", "rdx> ")
        run("sleep 1; ping localhost", "4 sent, 4 received", 10)
        wait_for("rdx> ", 5)
        run("write /own.txt said to myself", "rdx> ")
        check("127.0.0.1 without a network card: ping, a web page, netstat", "4 sent, 4 received" in log[at:]
              and run("wget http://localhost:8099/own.txt /own2.txt; cat /own2.txt", "said to myself") and wait_for("rdx> ", 5)
              and run("netstat -l", "listening") and wait_for("rdx> ", 5) and re.search(r"tcp\s+8099\s+-\s+listening .*httpd", log[at:]) is not None)
        at = len(log)
        check("a large file arrives whole over it", run("wget http://127.0.0.1:8099/browser.exe /b.exe; cmp /b.exe /browser.exe && echo 'THE' SAME", "THE SAME", 30) and wait_for("rdx> ", 5))
        run("netbench 127.0.0.1 8099 /own.txt /browser.exe", "KB/s", 30)
        wait_for("rdx> ", 5)
        print("to itself:", re.findall(r"(\d+) KB/s", log[at:])[-1:], "KB/s")
        check("3000 connections in a row, over sooner than they are forgotten", run("for i in $(seq 30); do netbench localhost 8099 /own.txt /own.txt | tail -1 >> /n.txt; done; wc -l < /n.txt; rm /n.txt", "\n30\r\n", 60) and wait_for("rdx> ", 5))
        run("pkill httpd; rm /own.txt /own2.txt /b.exe /h.txt", "rdx> ")
        # ---- passwords, encrypted behind one ----
        def passwords(args, *answers):
            send(f"passwords {args}\r".encode())
            for ask, say in answers:
                if not wait_for(ask, 10):
                    return False
                time.sleep(0.2)
                send(say.encode() + b"\r")
            return True
        at = len(log)
        kept = passwords("--add example.com alice", ("A new master password: ", "easy1")) and wait_for("too easy to guess", 5) and wait_for("rdx> ", 5)
        kept = kept and passwords("--add example.com alice", ("A new master password: ", "nine blue cats swim"), ("The password: ", "geheim-Wort")) and wait_for("rdx> ", 15)
        kept = kept and run("passwords --get example.com", "geheim-Wort\r\n") and wait_for("rdx> ", 5)
        check("passwords: kept behind a master password, there while unlocked, not to be read in the file or on the screen",
              kept and run("grep -c geheim /.vault; grep -c alice /.vault; ls -l /.vault", "-rw-------") and wait_for("rdx> ", 5) and len(re.findall(r"\r\n0\r\n\[grep\.exe exited with code 1\]", log[at:])) == 2 and "nine blue" not in log[at:])
        shut = run("passwords --lock", "rdx> ") and passwords("--get example.com", ("Master password: ", "nine blue cats swam")) and wait_for("that is not the password", 10) and wait_for("rdx> ", 5)
        shut = shut and passwords("--get example.com", ("Master password: ", "nine blue cats swim")) and wait_for("geheim-Wort\r\n", 10) and wait_for("rdx> ", 5)
        run("passwords --lock; echo x >> /.vault", "rdx> ")
        shut = shut and passwords("--list", ("Master password: ", "nine blue cats swim")) and wait_for("the file was changed", 10) and wait_for("rdx> ", 5)
        check("...locked, only the right one opens them, and a changed file is noticed", shut)
        at = len(log)
        run("rm /.vault; passwords --make 24; passwords --make 24", "rdx> ")
        made = re.findall(r"\n([!-~]{24})\r", log[at:])
        check("...and new ones that nobody can guess", len(made) == 2 and made[0] != made[1])
        at = len(log)
        check("what takes the space: a folder's largest things first", run("mkdir sp; mkdir sp/in; cp /edit.exe sp/in/a.bin; echo x > sp/b.txt; space --list sp", "in 2 files") and wait_for("rdx> ", 5)
              and re.search(r"KB  in/\r?\n +2 bytes  b.txt", log[at:]) is not None)
        run("rm -r sp", "rdx> ")
        check("write + cat", run("write t.txt hello from rdx", "rdx> ") and run("cat t.txt", "hello from rdx"))
        check("timer ticks (sleep returns)", run("sleep 0.3", "rdx> ") and run("uptime", "ticks)"))
        check("preemptive tasks run to completion", run("spawn 2", "tick 5 of 5", 15))
        check("faulting task is killed, kernel survives",
              run("crash", "crashed in kernel mode: page fault") and run("echo still-alive", "still-alive\r\n"))
        check("ps works after reaping", run("ps", "sh.exe"))

        # ---- user mode: C programs loaded from \bin on the boot disk ----
        check("programs loaded from boot disk", run("ls", "hello.exe"))
        before = used_memory()
        check("hello.exe runs in ring 3 with arguments",
              run("hello one two", "argument 2: two") and wait_for("rdx> ", 5))
        check("primes.exe (heap + preemption) gets the right answer",
              run("primes 1000000", "78498 primes below 1000000", 30) and wait_for("rdx> ", 5))
        check("evil.exe cannot touch kernel memory",
              run("evil", "(evil.exe) crashed in user mode: page fault") and "protection is broken" not in log
              and run("echo kernel-ok", "kernel-ok\r\n"))

        # ---- crashes: stopped, and explained by a report in /crashes ----
        def crash_report(how):
            """Crash in this way and return the report (it is the only one there)."""
            if not (run("crashtest " + how, "a report in /crashes", 10) and wait_for("rdx> ", 5)):
                return ""
            for _ in range(20):
                if run("ls /crashes", "rdx> ") and "crashtest.txt" in log[log.rindex("ls /crashes"):]:
                    break
                time.sleep(0.2)
            time.sleep(0.3)
            name = re.findall(r"(\d{4}-\S+_crashtest\.txt)", log[log.rindex("ls /crashes"):])
            if not name:
                return ""
            run("cat /crashes/" + name[-1], "last messages", 10) and wait_for("rdx> ", 5)
            text = log[log.rindex("cat /crashes/"):]
            run("rm -r /crashes", "rdx> ")
            return text

        def in_order(text, *names):
            at = 0
            for name in names:
                at = text.find(name, at)
                if at < 0:
                    return False
            return True

        text = crash_report("null")
        check("a crash report says what happened and names the calls",
              "used something that was not there" in text and "In function: third_function" in text
              and in_order(text, "Calls,", "third_function", "second_function", "first_function", "main", "_start"))
        text = crash_report("stack")
        check("running out of stack is stopped and explained", "ran out of stack" in text and "calls_itself" in text)
        text = crash_report("smash")
        check("writing past the end of an array is found out", "past the end of a piece" in text and "writes_too_much" in text)
        check("data cannot be run as code (static, heap, stack)",
              all("not code" in crash_report(how) for how in ("data", "data heap", "data stack")) and "DATA RAN" not in log)
        check("code cannot be changed", "tried to change memory" in crash_report("code") and "CODE WAS" not in log)
        check("a crash in a thread is reported", in_order(crash_report("thread"), "third_function", "first_function", "thread_start"))
        check("dividing by zero is reported", "divided by zero" in crash_report("divide"))

        run("free", "rdx> ", 5)
        free_before = re.findall(r"memory +\d+ K +(\d+) K", log)[-1]
        check("memory comes when it is first touched, once, and all that was promised is there",
              run("lazytest", "all memory checks passed", 60) and wait_for("rdx> ", 5))
        run("sleep 1; free", "kernel ", 8)
        wait_for("rdx> ", 5)
        free_after = re.findall(r"memory +\d+ K +(\d+) K", log)[-1]
        check("and all of it is given back", abs(int(free_after) - int(free_before)) < 1024)
        check("the processors are shared by how much each program matters, and one that waited goes first",
              run("schedtest", "the processors are shared well", 40) and wait_for("rdx> ", 5))
        check("threads and programs sleep while they wait: locks, conditions, poll for a process",
              run("waittest", "all waiting checks passed", 30) and wait_for("rdx> ", 5))
        check("programs and threads start with clean floating point registers",
              run("fputest", "200 programs and 200 threads started with clean registers", 30) and wait_for("rdx> ", 5))
        # Whatever a program asks for, or is, the kernel goes on.
        check("random system calls do not harm the system", run("callstorm 15 1", " programs: RDX goes on", 60) and wait_for("rdx> ", 5)
              and "crashed in kernel mode" not in log[log.rindex("callstorm 15 1"):])
        check("damaged program files do not harm the system", run("callstorm programs 6 1", " started: RDX goes on", 40) and wait_for("rdx> ", 5))
        run("ps", "rdx> ")
        disk_thread = re.findall(r"(\d+) +\d+ +\w+ +\S+ +0 +[\d.]+ +disk", log)
        # ---- links, rights, owners
        run("mkdir /lk; cd /lk; mkdir real; echo inside > real/f; ln -s real way; ln -s way/f file; ln -s nowhere lost; ln -s b a; ln -s a b", "rdx/lk> ")
        check("links are followed, also one behind the other, and in the middle of a path",
              run("cat file way/f; ls way", "inside\r\ninside\r\nf\r\n") and wait_for("rdx/lk> ", 5))
        check("a file pattern goes through a link to a folder",
              run("echo */f", "real/f way/f\r\n") and wait_for("rdx/lk> ", 5))
        check("writing through a link changes what it leads to, and can make it",
              run("echo more >> file; echo new > lost; cat real/f nowhere; readlink lost", "inside\r\nmore\r\nnew\r\nnowhere\r\n") and wait_for("rdx/lk> ", 5))
        check("links in a circle are told apart from files that are not there",
              run("cp a c", "a") and run("chmod 600 a", "too many links") and wait_for("rdx/lk> ", 5))
        check("test, find and stat know links",
              run("test -L way && test -d way && ! test -L real && find . -type l | sort | tr '\\n' ' '; stat -c '%N %F' way", "./a ./b ./file ./lost ./way way -> real symbolic link") and wait_for("rdx/lk> ", 5))
        check("cp -r and tar keep links as links",
              run("cp -r /lk /lk2; readlink /lk2/way; tar -czf /lk.tgz real way file; mkdir /lk3; tar -xf /lk.tgz -C /lk3; readlink /lk3/file; cat /lk3/file", "real\r\nway/f\r\ninside\r\nmore\r\n") and wait_for("rdx/lk> ", 5))
        check("deleting a link leaves what it leads to alone",
              run("rm -r way; rm file; cat real/f; rm -r /lk2; cat real/f; ls | tr '\\n' ' '", "inside\r\nmore\r\ninside\r\nmore\r\na b lost nowhere real") and wait_for("rdx/lk> ", 5))
        check("rights and owners can be set and are shown",
              run("chmod u=rwx,g=rx,o= real/f; chown 7:8 real/f; stat -c '%a %A %U %g' real/f; chmod -R go-rwx real; stat -c %a real/f real; ls -l real", "750 -rwxr-x--- 7 8\r\n700\r\n700\r\n-rwx------ 7 ")
              and wait_for("rdx/lk> ", 5))
        run("cd /; rm -r /lk /lk3 /lk.tgz", "rdx> ")
        check("a part of the kernel cannot be ended by a program",
              bool(disk_thread) and run(f"kill.exe -9 {disk_thread[-1]}", "part of the kernel") and wait_for("rdx> ", 5))
        check("nice and renice", run("nice -n 7 nice", "7\r\n") and wait_for("rdx> ", 5) and run("nice -n -3 nice", "-3\r\n")
              and wait_for("rdx> ", 5) and run("sleep 9 & renice 5 $!", "0 before, 5 now") and wait_for("rdx> ", 5))
        # The kernel stopped at a program's memory, and only that program ends.
        if os.environ.get("RDX_CPU", "max") == "max":
            check("the processor keeps the kernel off the programs' memory",
                  run("cat /proc/cpu", "guards: smep smap umip") and wait_for("rdx> ", 5)
                  and run("panic read", "crashed in kernel mode: page fault (error 0x1)", 10) and wait_for("rdx> ", 5)
                  and run("panic run", "crashed in kernel mode: page fault (error 0x11)", 10) and wait_for("rdx> ", 5)
                  and run("echo still $((40+2))", "still 42") and wait_for("rdx> ", 5))
        else:
            print("SKIP  the processor keeps the kernel off the programs' memory (RDX_CPU is another processor)")
        # Where a program, its data, heap, stack, threads and shared memory are.
        places = []
        for _ in range(4):
            ok = run("where", "shared  ", 10) and wait_for("rdx> ", 5)
            places.append(dict(re.findall(r"(code|data|heap|stack|thread|shared) +([0-9a-f]+)", log[log.rindex("rdx> where"):])) if ok else {})
        check("each part of a program is somewhere else each time",
              all(len(p) == 6 for p in places) and all(len({p[k] for p in places}) == 4 for k in places[0]) and "WRONG: an address" not in log)
        check("every Chinese, Japanese and Korean letter can be drawn", run("fonttest", "missing: all good", 30) and wait_for("rdx> ", 5))
        ok = run("memtest", "memtest: ", 20) and wait_for("rdx> ", 10)
        check("programs can read, change, map and run code in each other", ok and "memtest: all good" in log)
        for _ in range(20):
            if run("ls /crashes", "rdx> ") and "memtest.txt" in log[log.rindex("ls /crashes"):]:
                break
            time.sleep(0.2)
        time.sleep(0.3)
        name = (re.findall(r"(\d{4}-\S+_memtest\.txt)", log[log.rindex("ls /crashes"):]) or ["none"])[-1]
        check("a program broken from outside says who had changed it",
              run("grep Changed /crashes/" + name, "memtest.exe (process ") and wait_for("rdx> ", 5))
        run("rm -r /crashes", "rdx> ")
        ok = run("crashtest memory", "then no more: there is not enough memory free", 60) and wait_for("rdx> ", 10)
        check("a program that takes all memory is refused more, and nothing else suffers", ok
              and run("hello", "Hello from ring 3", 10) and wait_for("rdx> ", 5) and run("crashtest memory", "then no more", 60) and wait_for("rdx> ", 10))
        check("poke lists a program's memory", run("poke sh", "KB in all") and wait_for("rdx> ", 5)
              and "KB  code" in log[log.rindex("poke sh"):])

        # Play guess.exe to the end with a binary search (keyboard input syscall).
        won = run("guess", "Guess 1: ")
        lo, hi = 1, 100
        for _ in range(8):
            if not won:
                break
            mid = (lo + hi) // 2
            mark = len(log)
            send(f"{mid}\r".encode())
            deadline = time.time() + 5
            while time.time() < deadline and not re.search("Too low|Too high|Correct", log[mark:]):
                wait_for("\n", 0.3)
            reply = log[mark:]
            if "Correct" in reply:
                break
            if "Too low" in reply:
                lo = mid + 1
            elif "Too high" in reply:
                hi = mid - 1
            else:
                won = False
        check("guess.exe is winnable (interactive input)", won and "Correct!" in log and wait_for("rdx> ", 5))
        check("guess.exe saved its score to a file", run("cat guess.best", "rdx> ") and run("guess", "Best so far"))

        send(b"\x03")
        check("Ctrl+C terminates the foreground program", wait_for("was terminated", 5))
        check("Windows-style junk is rejected cleanly",
              run("write fake.exe hello", "rdx> ") and run("fake", "not an executable"))

        # ---- editor: type two lines, go back up and insert at the start, save, quit ----
        send(b"edit note.txt\r")
        time.sleep(1.0)
        for chunk in [b"hello\rworld", b"\x80", b"\x84", b"X", b"\x13", b"\x11"]:  # up, home, X, ^S, ^Q
            send(chunk)
            time.sleep(0.4)
        check("edit.exe returns to the shell", wait_for("rdx> ", 10))
        check("edit.exe saved what was typed", run("cat note.txt", "Xhello\r\nworld\r\n"))

        # ---- RX scripting language ----
        check("rx runs demo.rx", run("rx demo", "Reversed:  XR snur XDR", 30)
              and "0 1 1 2 3 5 8 13 21 34 55 89" in log and "boot, heap, kernel, page, ring, task" in log
              and wait_for("checksum 599994", 60) and wait_for("rdx> ", 10))
        check("rx runs a script written inside RDX",
              run("write t.rx print(6 * 7, [1, \"two\"])", "rdx> ") and run("rx t.rx", "42 [1, \"two\"]\r\n"))
        check("rx reports runtime errors with a line number",
              run("write bad.rx print(1 / 0)", "rdx> ") and run("rx bad.rx", "bad.rx:1: division by zero"))
        check("rx reports syntax errors",
              run("write bad2.rx let x = = 2", "rdx> ") and run("rx bad2.rx", "bad2.rx:1: expected a value"))
        wait_for("rdx> ", 5)
        send(b"rx\r")
        repl_ok = wait_for("rx> ", 10)
        send(b"fn sq(n) { return n * n }\r")
        repl_ok = repl_ok and wait_for("rx> ", 5)
        send(b"sq(12) + 1\r")
        repl_ok = repl_ok and wait_for("145\r\n", 5)
        send(b"exit()\r")
        check("rx interactive prompt", repl_ok and wait_for("rdx> ", 5))
        send(b"rx worm\r")
        time.sleep(1.5)
        send(b"\x81")  # steer down
        time.sleep(0.5)
        send(b"q")
        check("rx runs worm.rx (full-screen game) until quit", wait_for("Game over. Final score:", 10)
              and wait_for("rdx> ", 5))

        # ---- pipes, redirection, shared memory, core utilities ----
        check("pipeline of two programs", run("seq 5 | wc -l", "5\r\n") and wait_for("rdx> ", 5))
        check("pipeline of four programs",
              run("ls | grep exe | sort -r | head -3", "zip.exe\r\nyes.exe\r\nxargs.exe\r\n") and wait_for("rdx> ", 5))
        check("output redirection, then reading it back through a pipe",
              run("echo one two three > words.txt", "rdx> ") and run("cat words.txt | rev", "eerht owt eno\r\n")
              and wait_for("rdx> ", 5))
        check("input redirection and append",
              run("echo more >> words.txt", "rdx> ") and run("wc -l < words.txt", "2\r\n") and wait_for("rdx> ", 5))
        check("an endless writer is stopped when the reader finishes",
              run("yes hi | head -2", "hi\r\nhi\r\n") and wait_for("rdx> ", 5)
              and run("ps", "sh.exe") and "yes.exe" not in log[log.rindex(" PID  TID"):])
        check("numeric sort, tail, tee, uniq",
              run("seq 20 | sort -rn | tail -2", "2\r\n1\r\n") and wait_for("rdx> ", 5)
              and run("seq 3 | tee copy.txt | wc -l", "3\r\n") and wait_for("rdx> ", 5)
              and run("cat copy.txt copy.txt | sort | uniq -c | head -1", "   2 1\r\n") and wait_for("rdx> ", 5))
        check("grep options and hexdump",
              run("grep -c e words.txt", "2\r\n") and wait_for("rdx> ", 5)
              and run("grep -vn one words.txt", "2:more\r\n") and wait_for("rdx> ", 5)
              and run("echo AB | hexdump", "41 42 0a") and wait_for("rdx> ", 5))
        check("shared memory + pipe + spawn + wait between two processes",
              run("shmdemo", "shared sum = 396 (expected 396), note = \"written by the child process\"")
              and "(exit code 0)" in log and wait_for("rdx> ", 5))
        check("unknown program in a pipeline is reported", run("nosuch | wc", "unknown command or program: nosuch"))

        # ---- directories: mkdir, cd, pwd, nested paths, rm -r ----
        check("mkdir and cd change the prompt",
              run("mkdir project", "rdx> ") and run("cd project", "rdx/project> "))
        check("pwd reports the path", run("pwd", "/project\r\n") and wait_for("rdx/project> ", 5))
        check("files live inside the directory",
              run("write hello.txt inside a folder", "rdx/project> ")
              and run("cat hello.txt", "inside a folder\r\n") and wait_for("rdx/project> ", 5))
        check("nested directories and relative paths",
              run("mkdir src", "rdx/project> ") and run("write src/main.c int main(void){}", "rdx/project> ")
              and run("ls", "src/") and run("cat src/main.c", "int main(void){}\r\n")
              and wait_for("rdx/project> ", 5))
        check("cd .. goes up, absolute paths work",
              run("cd ..", "rdx> ") and run("cat project/src/main.c", "int main(void){}\r\n")
              and run("ls -1 project", "hello.txt\r\nsrc/\r\n") and wait_for("rdx> ", 5))
        check("a program runs from a subdirectory and sees that directory",
              run("cd project", "rdx/project> ") and run("seq 3 > nums.txt", "rdx/project> ")
              and run("wc -l nums.txt", "3 nums.txt\r\n") and run("ls", "nums.txt")
              and wait_for("rdx/project> ", 5) and run("cd /", "rdx> "))
        check("find searches subdirectories",
              run("find folder", "project/hello.txt\r\n", 15) and wait_for("rdx> ", 5))
        check("tree prints the directory hierarchy",
              run("tree project", "1 directory", 10) and "|-- hello.txt" in log and "`-- src/" in log
              and "main.c" in log and wait_for("rdx> ", 5))
        check("ls of a path, and a trailing-slash directory marker",
              run("ls project", "src/") and wait_for("rdx> ", 5))
        check("rmdir refuses a non-empty directory",
              run("rmdir project", "not empty") and wait_for("rdx> ", 5))
        check("rm -r removes a directory tree",
              run("rm -r project", "rdx> ") and run("cat project/src/main.c", "no such file")
              and wait_for("rdx> ", 5))
        # ---- shell line editing: tab completion and command history ----
        send(b"prim\t")  # unique program name -> "primes "
        time.sleep(0.4)
        send(b"50\r")
        check("tab completes a command name", wait_for("primes below 50", 10) and wait_for("rdx> ", 5))
        send(b"cat readm\t")  # unique file name -> "readme.txt "
        time.sleep(0.4)
        send(b"\r")
        check("tab completes a file name", wait_for("Welcome to RDX", 10) and wait_for("rdx> ", 5))
        run("echo history_probe", "history_probe\r\n")
        wait_for("rdx> ", 5)
        run("pwd", "/\r\n")  # a different command in between
        wait_for("rdx> ", 5)
        mark = len(log)
        send(b"\x80\x80")  # Up twice: skip past pwd, back to the echo
        time.sleep(0.4)
        send(b"\r")
        check("up-arrow recalls an earlier command",
              wait_for("history_probe\r\n", 10) and "history_probe" in log[mark:] and wait_for("rdx> ", 5))

        check("Tab: an option says what it does, a folder's name with a space, only folders after cd",
              (send(b"ls -\t") or wait_for("-1  one on each line", 5)) and wait_for("the newest first", 5) and (send(b"1 readme.txt\r") or wait_for("\r\nreadme.txt\r\n", 5)) and prompt()
              and run("mkdir 'two words'; echo in''side > 'two words/a file.txt'", "rdx> ") and (send(b"cat two\ta\t") or time.sleep(0.4) or send(b"\r") or wait_for("\r\ninside\r\n", 5)) and prompt()
              and (send(b"cd two\t") or time.sleep(0.4) or send(b"\r") or wait_for("/two words> ", 5)) and run("cd ..; rm -r 'two words'", "rdx> "))
        check("Ctrl+R finds an old command, !! and !word bring it back, a guess can be taken",
              run("echo app''les and pears", "apples and pears\r\n") and prompt() and run("pwd", "/\r\n") and prompt()
              and (send(b"\x12les an") or time.sleep(0.4) or send(b"\r") or wait_for("\r\napples and pears\r\n", 5)) and prompt()
              and run("!! too", "\r\napples and pears too\r\n") and prompt() and run("!pw", "\r\n/\r\n") and prompt()
              and (send(b"echo ap") or time.sleep(0.4) or send(b"\x05") or time.sleep(0.2) or send(b" 3\r") or wait_for("\r\napples and pears too 3\r\n", 5)) and prompt()
              and run("!zzz", "there was no such command") and prompt())
        check("the keys for words and lines",
              (send(b"echo one two\x17three\r") or wait_for("\r\none three\r\n", 5)) and prompt()
              and (send(b"xx yy\x15echo four five\x01\x83\x83\x83\x83\x0b five\r") or wait_for("\r\nfive\r\n", 5)) and prompt())
        check("what is typed is kept for the next shell, but not what begins with a space",
              run(" echo sec''ret", "secret\r\n") and prompt() and run("sh", "rdx> ") and run("history 4", "echo five") and prompt() and run("history | grep -c sec", "\r\n0\r\n") and prompt()
              and run("exit", "rdx> ") and run("stat -c %a .history", "600\r\n") and prompt())
        check("the manual fits the programs' sources", manual_is_current())
        check("man shows what a program does, and finds pages by words",
              run("man seq", "print a run of numbers") and wait_for("-s TEXT", 5) and prompt() and run("man leapyears", "nothing about") and prompt()
              and run("man -k wildcards | cat; man -k checksum | cat", "sha256sum") and prompt())
        # (In a pseudo-terminal: there its screen comes over the serial line too.)
        check("less: a screen on, the end, finding, only some lines, and the shell in between",
              run("ptyrun", "rdx> ") and run("seq 1 500 > n.txt; less n.txt", "of 500 (") and all(send(keys) or wait_for(text, 5) for keys, text in (
                  (b" ", "n.txt  "), (b"G", "of 500 (end)"), (b"g", "n.txt  1-"), (b"/^12.$\r", "n.txt  118-"), (b"n", "n.txt  119-"), (b"&77\r", "of 5 (end)"), (b"&\r", "of 500 ("), (b"300g", "n.txt  300-")))
              and (send(b"\x1a") or wait_for("[1]+ stopped   less n.txt", 5)) and prompt() and run("fg", "n.txt  300-") and (send(b"q") or prompt())
              and run("less n.txt | tail -1; rm n.txt", "500\r\n") and prompt() and run("exit", "finished with code") and prompt())

        check("set up a directory to survive the reboot",
              run("mkdir saved_dir", "rdx> ") and run("write saved_dir/kept.txt directories persist", "rdx> ")
              and run("ln -s saved_dir saved_link; chmod 640 saved_dir/kept.txt; chown 5:6 saved_dir/kept.txt", "rdx> "))

        # Left/Right, Home/End and Delete edit in the middle of the line.
        send(b"echo acd\x82\x82b\x85e\r")  # Left Left, insert b, End, append e
        check("left/right arrows insert in the middle of a line", wait_for("abcde\r\n", 5) and wait_for("rdx> ", 5))
        send(b"Xecho home-del\x84\x88\r")  # Home, Delete removes the X
        check("Home and Delete edit the start of a line", wait_for("home-del\r\n", 5) and wait_for("rdx> ", 5))
        send(b"echo wrong\x15echo right-line\r")  # Ctrl+U wipes the line
        mark = len(log)
        check("Ctrl+U clears the line", wait_for("right-line\r\n", 5) and "wrong\r\n" not in log[mark:]
              and wait_for("rdx> ", 5))

        # ---- blocking: a waiting program is woken the moment its data arrives ----
        run("pingpong 500", "round trips in", 30)
        wait_for("rdx> ", 10)
        each = re.findall(r"\((\d+) microseconds each\)", log)
        check(f"pipe round trip wakes the other side at once ({each[-1] if each else '?'} us; a tick is 10000)",
              bool(each) and int(each[-1]) < 3000)
        # A snapshot can catch the shell in the instant it is woken to look at a
        # child that just finished, so allow a few tries.
        def shell_seen_waiting():
            # (into a file: in "ps | grep" the shell is still starting grep)
            run("ps > ps.txt; grep sh.exe ps.txt", " sh.exe")
            wait_for("rdx> ", 5)
            return re.search(r"waiting +- +3 +[\d.]+ +sh\.exe", log[log.rindex("grep sh.exe ps.txt"):]) is not None

        check("ps shows the shell (a ring 3 program) waiting, not polling",
              any(shell_seen_waiting() for _ in range(3)))

        # ---- signals: programs can catch Ctrl+C and kill ----
        mark = len(log)
        send(b"sigtest\r")
        caught = wait_for("ready", 10)
        for n in (1, 2, 3):
            send(b"\x03")
            caught = caught and wait_for(f"caught interrupt {n} of 3", 5)
        check("a program catches Ctrl+C and exits in its own time",
              caught and wait_for("sigtest finished cleanly", 5) and wait_for("rdx> ", 5)
              and "was terminated" not in log[mark:])
        mark = len(log)
        send(b"sigtest wait\r")
        caught = wait_for("ready", 10)
        send(b"\x03")
        caught = caught and wait_for("caught interrupt 1 of 3", 5)
        send(b"still here\r")  # the interrupted read() carries on
        caught = caught and wait_for("read: still here", 5)
        send(b"\x03")
        caught = caught and wait_for("caught interrupt 2 of 3", 5)
        send(b"\x03")
        check("a signal interrupts a program waiting for input, which then resumes",
              caught and wait_for("sigtest finished cleanly", 5) and wait_for("rdx> ", 5)
              and "was terminated" not in log[mark:])

        def background_sigtest():
            mark = len(log)
            send(b"sigtest &\r")
            ok = wait_for("ready", 10)
            found = re.findall(r"sigtest (\d+) ready", log[mark:])
            return (found[-1] if ok and found else "0"), mark

        pid, mark = background_sigtest()
        check("a program runs in the background while the shell stays usable",
              "running in the background as process " + pid in log[mark:]
              and run("echo shell-is-free", "shell-is-free\r\n") and wait_for("rdx> ", 5))
        check("kill asks a program to stop, and it cleans up",
              run(f"kill {pid}", "caught signal 15", 5) and wait_for("sigtest finished cleanly", 5))
        wait_for("rdx> ", 2)
        pid, mark = background_sigtest()
        run(f"kill -9 {pid}", "rdx> ", 5)
        time.sleep(0.5)
        run("ps", "sh.exe")
        check("kill -9 cannot be caught",
              "caught signal" not in log[mark:] and "sigtest" not in log[log.rindex(" PID  TID"):])
        pid, mark = background_sigtest()
        check("the kill program sends signals too (and to a pipeline)",
              run(f"kill.exe {pid} | cat", "caught signal 15", 5) and wait_for("sigtest finished cleanly", 5))
        wait_for("rdx> ", 2)

    if "desktop" in PARTS:
        if ALONE:
            start_qemu()
            check("boots to shell prompt", wait_for("rdx> ", 60))
        # ---- graphics: the screen, keyboard and mouse for one program ----
        check("a program can take over the display and draw",
              run("gfxtest", "pixel check ok", 15) and wait_for("rdx> ", 5))
        check("the console takes the screen back when a graphical program crashes",
              run("gfxtest crash", "crashed in user mode", 15) and wait_for("rdx> ", 5)
              and run("cat /proc/display", "in use by the text console") and wait_for("rdx> ", 5)
              and run("echo console-ok", "console-ok\r\n") and wait_for("rdx> ", 5))

        send(b"paint\r")
        time.sleep(1.5)
        mouse("mouse_move -300 -200", "mouse_move 50 80", "mouse_button 1",
              *["mouse_move 15 6"] * 10, "mouse_button 0", "mouse_move 20 20")
        send(b"s")  # keys go to the program that has the display
        time.sleep(1.0)
        send(b"q")
        check("the PS/2 mouse draws in paint (moves, clicks, drags)",
              wait_for("paint: 1 stroke(s)", 10) and wait_for("pointer ended at 560,360", 5) and wait_for("rdx> ", 5))
        check("paint saved its picture",
              run("ls -l paint.ppm", "paint.ppm") and wait_for("rdx> ", 5)
              and run("cat paint.ppm | head -1", "P6\r\n") and wait_for("rdx> ", 5))
        check("the image viewer reads the picture paint saved (PPM)",
              run("imgview --info paint.ppm", "decoded in", 15) and wait_for("rdx> ", 5)
              and "pixel 0,0 = ff ff ff ff" in log[log.rindex("imgview --info paint.ppm"):])
        check("the mouse is reported in /proc/display",
              run("cat /proc/display", "mouse:   working") and wait_for("rdx> ", 5))

        # ---- the desktop: window server, terminal window, apps ----
        check("the desktop starts and opens a terminal window",
              run("desktop terminal", "desktop: running on a", 15))
        time.sleep(2.5)
        # Keys now go to the desktop, which passes them to the focused window:
        # the terminal, whose shell writes these files.
        type_keys("echo typed-in-a-window > winfile.txt\r")
        type_keys("echo ")  # and the picker of emoji types into it, too
        tap("meta_l-dot")
        time.sleep(0.6)  # (QEMU lets the keys go one after the other)
        type_keys("tada\r")
        tap("esc")
        type_keys("> emo.txt\r")
        type_keys("desktop > second.txt\r")
        click_at(1100, 200)  # the background: no window has the keyboard...
        type_keys("m")        # ...so keys are shortcuts: m opens the monitor
        click_at(1100, 200)
        type_keys("f")        # and f the file manager
        time.sleep(1.5)
        click_at(135, 300)    # back into the terminal (the part not covered)
        type_keys("ps > ps-inside.txt\r")
        type_keys("open sleep 100000\r")  # a text program: gets a terminal window of its own
        time.sleep(1.5)
        click_at(135, 300)    # back into the first terminal
        type_keys("ps > ps-open.txt\r")
        click_at(755, 53)     # the first terminal's close box
        time.sleep(1.0)
        click_at(38, 783)     # the RDX button: the start menu...
        click_at(450, 730)    # ...the arrow beside Shut down in it...
        click_at(533, 667)    # ...and Log out in that menu
        check("logging out returns to the console",
              wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5))
        check("typing in the terminal window reaches its shell",
              run("cat winfile.txt", "typed-in-a-window\r\n") and wait_for("rdx> ", 5))
        check("Super+. finds an emoji by its name and types it", run("cat emo.txt", "\U0001f389\r\n") and wait_for("rdx> ", 5))
        check("a second desktop is refused (the name is taken)",
              run("cat second.txt", "already listening") and wait_for("rdx> ", 5))
        run("cat ps-open.txt", "rdx> ")
        wait_for("rdx> ", 5)
        opened = log[log.rindex("cat ps-open.txt"):]
        check("open gives a text program a terminal window of its own",
              opened.count("terminal.exe") == 2 and "sleep.exe" in opened)
        check("taskbar shortcuts started the monitor and the file manager",
              run("cat ps-inside.txt", "files.exe", 5) and "monitor.exe" in log[log.rindex("cat ps-inside.txt"):]
              and "terminal.exe" in log[log.rindex("cat ps-inside.txt"):] and wait_for("rdx> ", 5))
        run("ps", "sh.exe")
        wait_for("rdx> ", 5)
        listing = log[log.rindex(" PID  TID"):]
        check("closing windows and logging out leaves nothing running",
              not any(name in listing for name in ["terminal.exe", "desktop.exe", "monitor.exe", "files.exe", "sleep.exe"])
              and listing.count("sh.exe") == 1)
        # A second session: the file manager's own work, then the task manager.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("open files\r")
        time.sleep(1.0)
        for name in ["Kept", "Gone"]:
            type_keys("\x0e")               # Ctrl+N: a new folder; it is chosen once made
            type_keys("\x15" + name + "\r")  # (Ctrl+U clears the suggested name)
            send(b"\x88")                # Delete (the desktop takes key codes as they are): into the Trash
            if name == "Kept":
                time.sleep(0.8)
                type_keys("\x1a")           # Ctrl+Z: and back
        time.sleep(0.8)
        click_at(135, 300)                  # the terminal again
        type_keys("open monitor\r")
        time.sleep(1.5)
        click_at(214, 306)                  # sort by name: cron.exe, desktop.exe, files.exe, ...
        for key in [b"\x81", b"\x81", b"\x81", b"\x81", b"\x88"]:
            send(key)                       # (desktop.exe is there twice) down to files.exe, Delete: end it
            time.sleep(0.5)
        time.sleep(1.5)
        click_at(135, 300)
        type_keys("ps > ended.txt\r")
        type_keys("write note.c int a;\r")
        type_keys("open note.c\r")         # the text editor
        time.sleep(1.0)
        type_keys("// ")
        type_keys("\x11")                   # Ctrl+Q: asks about the change...
        type_keys("\r")                     # ...Enter: save it, then close
        time.sleep(0.5)
        click_at(38, 783)                   # the start menu: Documents, at the right,
        click_at(342, 410)                  # makes the folder the first time
        time.sleep(1.0)
        click_at(135, 300)
        type_keys("open notepad\r")
        time.sleep(1.0)
        type_keys("chosen")
        for name in ["first", "second"]:
            type_keys("\x13" if name == "first" else "\x0e")  # Ctrl+S, no name yet: the window that asks for one
            if name == "second":            # a new text, saved over the first: it asks
                type_keys("replaced")
                type_keys("\x13")
            time.sleep(1.0)
            type_keys("asked.txt\r")
            if name == "second":
                type_keys("\r")
            time.sleep(0.5)
        type_keys("!")                      # (the keyboard is the editor's again)
        type_keys("\x13")                   # Ctrl+S: it has a name now
        type_keys("\x11")
        click_at(38, 783)
        type_keys("log out\r")              # found by the search
        check("the start menu's search finds Log out", wait_for("desktop: logged out", 10))
        wait_for("rdx> ", 5)
        check("the window for saving a file: a name, a file there already, and back to the editor",
              run("cat /Documents/asked.txt", "replaced!") and wait_for("rdx> ", 5))
        check("the start menu's places: Documents is made when first opened",
              run("ls /", "Documents") and wait_for("rdx> ", 5) and run("rm -r /Documents", "rdx> "))
        check("Files: new folders, the Trash, and undo",
              run("ls /", "Kept") and wait_for("rdx> ", 5) and run("ls /Trash", "Gone") and wait_for("rdx> ", 5)
              and run("cat /Trash/.origins", "Gone\t/Gone") and wait_for("rdx> ", 5)
              and run("rm -r /Trash", "rdx> ") and run("rm -r /Kept", "rdx> "))
        check("open shows a file in the editor, which asks before losing changes",
              run("cat note.c", "// int a;") and wait_for("rdx> ", 5) and run("rm note.c", "rdx> "))
        run("cat ended.txt", "NAME")
        wait_for("rdx> ", 5)
        listing = log[log.rindex("cat ended.txt"):]
        check("the task manager ends a program, and only that one",
              "monitor.exe" in listing and "terminal.exe" in listing and "files.exe" not in listing)
        check("the console has the screen back", run("cat /proc/display", "in use by the text console")
              and wait_for("rdx> ", 5))
        check("/proc/boot shows how QEMU was started (text: no desktop at boot)",
              run("cat /proc/boot", "text\r\n") and wait_for("rdx> ", 5))
        check("notify says so when there is no desktop to show it",
              run("notify hello", "notify: the desktop is not running") and wait_for("rdx> ", 5))
        check("desktop --boot stays out of the way when started for the text console",
              run("desktop --boot", "rdx> ", 10) and "running on a" not in log[log.rindex("desktop --boot"):])
        check("the desktop's own programs are there (editor, calculator, settings)",
              all(run(f"ls | grep {name}", f"{name}.exe\r\n") and wait_for("rdx> ", 5)
                  for name in ["notepad", "calc", "settings", "paint"]))
        # Files: two folders beside each other, copying onto what is there, undo and again, many renamed at once.
        run("mkdir /fd; mkdir /fd/a; mkdir /fd/b; echo one > /fd/a/1.txt; echo two > /fd/a/2.txt; echo old > /fd/b/1.txt; echo inside > /q.txt; zip -q /fd/z.zip /q.txt; rm /q.txt", "rdx> ")
        run('desktop "files /fd/a"', "desktop: running on a", 15)
        time.sleep(2.0)
        tap("f3")
        type_keys("\x7f")                   # up, in the right one
        type_keys("b\r")
        type_keys("\t")                     # the left one
        type_keys("\x01")
        type_keys("\x03")
        type_keys("\t")
        type_keys("\x16")                   # paste: 1.txt is there already
        time.sleep(0.5)
        type_keys("b")                      # keep both
        time.sleep(0.5)
        type_keys("\x1a")                   # not at all...
        type_keys("\x19")                   # but yes
        type_keys("\x01")
        tap("f2")
        type_keys("\x15new #\r")
        type_keys("\x14")                   # a new tab, and it is closed again
        type_keys("\x17")
        type_keys("\x7f")                   # up; an archive there opens like a folder
        type_keys("z\r")
        time.sleep(0.8)
        type_keys("\x01")
        type_keys("\x03")
        type_keys("\x7f")                   # out of it again
        type_keys("a\r")
        type_keys("\x16")
        time.sleep(0.5)
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("Files: a copy keeps both of a name, is undone and done again, and three get new names at once",
              run("ls -1 /fd/b; cat /fd/b/*; ls -1 /fd/a; echo so", "so\r\n") and wait_for("rdx> ", 5)
              and "new 1.txt\r\nnew 2.txt\r\nnew 3.txt\r\n" in log[-300:] and all(w in log[-200:] for w in ("one\r\n", "two\r\n", "old\r\n", "1.txt\r\n2.txt\r\nq.txt\r\n"))
              and run("cat /fd/a/q.txt", "inside\r\n") and wait_for("rdx> ", 5))
        run("rm -r /fd /Trash", "rdx> ")
        # Build and run from the editor: an error leads to its line, and once that is right the program runs.
        run("mkdir /ed", "rdx> ")
        run(r"""printf '#include "rdx.h"\nint main(void) {\n    nonsense here;\n    file_write("/ed/ran.txt", "it runs", 7);\n    return 0;\n}\n' > /ed/p.c""", "rdx> ")
        run('desktop "notepad /ed/p.c"', "desktop: running on a", 15)
        time.sleep(2.0)
        tap("f5")
        time.sleep(3.0)
        tap("shift-end")
        type_keys("    int right;")
        tap("f5")
        time.sleep(3.0)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("text editor: F5 builds and runs a program, and an error leads to its line",
              run("cat /ed/ran.txt; echo ' <'; cat /ed/p.c; rm -r /ed; echo th''at is it", "that is it", 10) and wait_for("rdx> ", 5) and "it runs <\r\n" in log[-700:] and "{\r\n    int right;\r\n    file_write" in log[-700:])
        # The text editor: several cursors, tabs, looking through files, and what was not saved after it was stopped.
        run("mkdir /ed; echo find apple here > /ed/x.txt; echo no > /ed/y.txt; echo and Apple > /ed/z.txt", "rdx> ")
        run('desktop "notepad /ed/new.txt"', "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("one two one\rone")
        tap("ctrl-home")
        for _ in range(3):
            type_keys("\x04")               # the word, the next like it, and the third
        type_keys("1a")
        type_keys("\x7f")
        type_keys("\x13")
        tap("ctrl-shift-f")
        type_keys("apple\r")
        time.sleep(0.5)
        tap("f4")                           # the first found opens in a tab: write over what was found
        type_keys("pear")
        type_keys("\x13")
        tap("f4")
        type_keys("plum")
        type_keys("\x13")
        type_keys("\x14")                   # a third tab, never saved
        type_keys("precious")
        time.sleep(3.0)
        tap("ctrl-alt-t")
        time.sleep(1.5)
        type_keys("pkill -9 notepad; sleep 1; notepad &\r")
        time.sleep(3.0)
        type_keys("\x13")
        time.sleep(1.0)
        type_keys("/ed/back.txt\r")
        time.sleep(0.5)
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("text editor: three cursors write at once, what is found in files opens in tabs",
              run("cat /ed/new.txt; cat /ed/x.txt /ed/z.txt", "1 two 1\r\n1") and wait_for("rdx> ", 5)
              and "find pear here" in log and "and plum" in log)
        check("text editor: what was not saved is there again after it was killed, and the copy is gone",
              run("cat /ed/back.txt; ls -a /.recover | wc -l", "precious") and wait_for("rdx> ", 5))

        # The terminal: another tab begins in the same folder, one can be split,
        # Alt and an arrow go from part to part, text is found and copied.
        run("mkdir /tt", "rdx> ")
        run("desktop", "desktop: running on a", 15)
        tap("ctrl-alt-t")
        time.sleep(2.0)
        type_keys("cd /tt; echo first > a.txt; echo see /tt/a.txt\r")
        tap("ctrl-shift-t")
        time.sleep(1.5)
        type_keys("pwd > second.txt; tty >> second.txt\r")
        tap("ctrl-shift-d")
        time.sleep(1.5)
        type_keys("here=right; seq 300; pwd > third.txt\r")
        tap("alt-left")
        type_keys("echo left $here > left.txt\r")
        tap("alt-right")
        type_keys("echo on the $here > right.txt\r")
        tap("ctrl-shift-f")                 # (what is typed now is looked for, not run)
        type_keys("27\r\r")
        time.sleep(0.3)
        tap("esc")
        tap("shift-pgup")
        type_keys("exit\r")                 # this part goes, the other one has the whole tab
        time.sleep(1.0)
        type_keys("echo wide $(tty) >> left.txt; exit\r")
        time.sleep(1.0)
        type_keys("echo back in the first >> a.txt; ls\r")
        time.sleep(0.5)
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("terminal: tabs begin in the same folder, a split one has two shells, closing them goes back to the first",
              run("cat /tt/second.txt /tt/third.txt /tt/left.txt /tt/right.txt /tt/a.txt; rm -r /tt", "/tt\r\na terminal\r\n/tt\r\nleft\r\nwide a terminal\r\non the right\r\nfirst\r\nback in the first\r\n") and wait_for("rdx> ", 5))
        check("terminal: escape sequences do what they should, lines wrap anew at other widths",
              run("termtest", "terminal: all right", 20) and wait_for("rdx> ", 5))

        # Choosing text on a page, pasting and editing in a form, and the clipboard's looks and pictures.
        run("echo '<h1>Big</h1><p>one <b>two</b></p><p id=o>three</p><form><input oninput=\"o.textContent=value+1\"></form>' > /sel.html", "rdx> ")
        run('desktop "browser /sel.html"', "desktop: running on a", 15)
        time.sleep(3.0)
        type_keys("\x01")
        type_keys("\x03")
        type_keys("\t")                     # into the field: what was copied, and then in front of it
        type_keys("\x16")
        tap("home")
        type_keys("<\x1b")
        type_keys("\x01")
        type_keys("\x03")
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("browser: text is chosen and copied, plain and with its looks, pasted into a form and edited there",
              run("clip", "Big\r\none two\r\n<Big one two three1") and wait_for("rdx> ", 5)
              and run("clip --html", "<p>&lt;Big one two three1</p>") and "<h1>Big</h1>" in log[-300:] and "<p>one <b>two</b></p>" in log[-300:] and wait_for("rdx> ", 5))
        # Finding words on a page, showing it bigger, saving it, and making it simple to read.
        run('desktop "browser /reading.html"', "desktop: running on a", 15)
        time.sleep(3.0)
        tap("ctrl-f")
        time.sleep(0.5)
        type_keys("Pear\r\r\r\r\r")        # (four of them, one half in italics: once around, and the second)
        time.sleep(0.5)
        tap("esc")                          # (the one that was shown is chosen now)
        type_keys("\x03")
        time.sleep(0.5)
        tap("ctrl-alt-t")
        time.sleep(2.0)
        type_keys("clip > /found.txt; exit\r")
        time.sleep(1.5)
        tap("ctrl-equal")
        time.sleep(0.8)
        tap("ctrl-equal")
        time.sleep(0.8)
        tap("ctrl-s")
        time.sleep(1.5)
        tap("f9")
        time.sleep(1.5)
        type_keys("\x01")
        type_keys("\x03")
        time.sleep(0.3)
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("browser: Ctrl+F finds words, whatever their case and also across bold and italic parts",
              run("cat /found.txt; echo", "PEAR\r\n") and wait_for("rdx> ", 5))
        check("browser: a site is shown bigger and that is remembered; the page itself sees a smaller window",
              run("cat /.browser/zoom", "125 local\r\n") and wait_for("rdx> ", 5)
              and run("grep -o 'sizes [0-9. ]*' '/Downloads/Fruit_ a guide.html'", "sizes 646 1.25 ") and wait_for("rdx> ", 5))
        check("browser: a page is saved as it looks, without scripts, its pictures in it",
              run("grep -c '<script' '/Downloads/Fruit_ a guide.html' | cat; grep -c 'src=.data:image/png;base64,iVBOR' '/Downloads/Fruit_ a guide.html'", "0\r\n1\r\n") and wait_for("rdx> ", 5))
        check("browser: made simple to read: the text without what is around it",
              run("clip", "Fruit\r\n") and wait_for("rdx> ", 5) and "The last pear is down here" in log[-900:] and "Shop" not in log[-900:] and "always here" not in log[-900:])
        run("rm -r /.browser /Downloads", "rdx> ")
        check("clip: a picture goes on the clipboard and comes back the same",
              run("echo iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAIAAAASFvFNAAAAGElEQVR4nGP4z8DAAMGMTMy/fv9hYGAAADvIBfWrBuDPAAAAAElFTkSuQmCC | base64 -d > /p.png; clip /p.png; clip; clip -o /back.png; clip /back.png; clip -o /again.png; cmp /back.png /again.png && echo sa''me", "same\r\n")
              and "(a picture, 3 x 2:" in log[-400:] and wait_for("rdx> ", 5))
        # A video of a part of the screen, and one ended with the same keys that begin it.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("record --seconds 3 --part 0 0 401 300 /rec.mp4 > /rec.txt\r")
        time.sleep(1.5)
        click_at(135, 250)                  # (the pointer is in it, too)
        time.sleep(0.3)
        click_at(330, 200)
        time.sleep(3.0)
        type_keys("record /rec2.mp4 >> /rec.txt\r")
        time.sleep(2.0)
        tap("meta_l-shift-s")
        time.sleep(1.0)
        type_keys("exit\r")
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        said = run("cat /rec.txt; base64 /rec.mp4; rm /rec.mp4 /rec2.mp4; echo tha''ts all", "thats all\r\n", 60)
        video = log[log.rindex("cat /rec.txt"):]
        wait_for("rdx> ", 5)
        told = re.search(r"/rec\.mp4: (\d+)\.\d seconds, (\d+) pictures, (\d+) bytes", video)
        good = said and told is not None and int(told[1]) == 3 and int(told[2]) >= 2 and re.search(r"/rec2\.mp4: [1-4]\.\d seconds", video) is not None
        if good:
            data = base64.b64decode("".join(re.findall(r"^[A-Za-z0-9+/=]+\r?$", video[video.index("/rec2.mp4: "):], re.M)).replace("\r", ""))
            good = len(data) == int(told[3]) and data[4:8] == b"ftyp"
            recorded = os.path.join(ROOT, "build", f"recorded{TAG}.mp4")
            with open(recorded, "wb") as out:
                out.write(data)
            if good and shutil.which("ffmpeg"):  # (somebody else's decoder)
                seen = subprocess.run(["ffmpeg", "-v", "error", "-i", recorded, "-f", "framemd5", "-fps_mode", "passthrough", "-"], capture_output=True, text=True)
                pictures = [line.split(",") for line in seen.stdout.splitlines() if line and line[0] != "#"]
                good = not seen.stderr and len(pictures) == int(told[2]) and len({p[5] for p in pictures}) >= 2 and "400x300" in seen.stdout
        check("record: a video of a part of the screen, as others can play it; Super+Shift+S ends one", good)
        # Notifications that ask: a button, a line written back, one that is put away.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("notify --button Yes --button No 'Go on?\\nIt takes a while' > /said.txt\r")
        time.sleep(1.0)
        click_at(1062, 728)
        time.sleep(0.5)
        type_keys("notify --answer Reply 'From Kim\\nComing?' >> /said.txt\r")
        time.sleep(1.0)
        click_at(1040, 727)
        type_keys("at eight\r")
        time.sleep(0.5)
        type_keys("notify --button Fine put away >> /said.txt; echo code $? >> /said.txt\r")
        time.sleep(1.0)
        click_at(1210, 783)                 # the clock's panel: Clear
        time.sleep(0.5)
        click_at(1240, 650)
        time.sleep(0.5)
        tap("esc")
        click_at(135, 300)
        type_keys("exit\r")
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("notifications ask: a button, a line written back, put away without an answer",
              run("cat /said.txt; rm /said.txt", "No\r\nat eight\r\ncode 1\r\n") and wait_for("rdx> ", 5))
        # The keys that open things, and menus used from the keyboard.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        tap("meta_l-r")                     # the Run box: a line for the shell
        time.sleep(1.2)
        type_keys("echo typed in the box > /ran.txt\r")
        time.sleep(1.2)
        type_keys("x")                      # (its terminal waits for a key)
        tap("meta_l-r")                     # and what was run before is offered
        time.sleep(1.2)
        send(b"\x81")
        type_keys("; echo twice >> /ran.txt\r")
        time.sleep(1.2)
        type_keys("x")
        tap("meta_l-x")                     # the menu of tools: F is Files
        time.sleep(0.5)
        type_keys("f")
        tap("ctrl-alt-delete")              # and this one: T is the Task manager
        time.sleep(0.5)
        type_keys("t")
        tap("meta_l-f1")                    # Help
        time.sleep(1.5)
        click_at(135, 300)
        tap("ctrl-alt-t")
        time.sleep(1.5)
        type_keys("ps > opened.txt; exit\r")
        time.sleep(0.5)
        tap("ctrl-esc")
        time.sleep(0.5)
        type_keys("log out\r")
        check("Ctrl+Esc opens the start menu", wait_for("desktop: logged out", 10))
        wait_for("rdx> ", 5)
        check("the Run box runs a line for the shell, and offers it again",
              run("cat /ran.txt; rm /ran.txt", "typed in the box\r\ntwice\r\n") and wait_for("rdx> ", 5)
              and run("wc -l < /run-history.cfg", "2\r\n") and wait_for("rdx> ", 5))
        run("cat opened.txt; rm opened.txt", "NAME")
        wait_for("rdx> ", 5)
        listing = log[log.rindex("cat opened.txt"):]
        check("Super+X, Ctrl+Alt+Delete and Super+F1 open what they should",
              "files.exe" in listing and "monitor.exe" in listing and "help.exe" in listing)
        # A third: the desktop crashes, and a program stops answering.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("open notepad\r")
        time.sleep(1.0)
        type_keys("written before")
        click_at(135, 300)                  # the terminal
        type_keys("crashtest in desktop\r")
        check("the desktop comes back after it crashed", wait_for("desktop.exe) crashed in user mode", 10)
              and wait_for("desktop: running on a", 10))
        time.sleep(2.0)
        type_keys("echo typed-after > after.txt\r")  # (the terminal has the keyboard, as before)
        click_at(800, 560)                  # the editor, where it was
        type_keys(" and after")
        type_keys("\x13")
        time.sleep(1.0)
        type_keys("/kept.txt\r")
        time.sleep(0.5)
        click_at(135, 300)
        type_keys("open crashtest window\r")
        time.sleep(1.5)
        type_keys("x")                      # it stops answering
        time.sleep(6.0)
        click_at(135, 300)
        type_keys("ps > stuck.txt\r")
        type_keys("crashlog --stuck 99999 none\r")  # (the window that offers to end it goes away with the program)
        type_keys("ps > stuck2.txt\r")
        click_at(800, 560)                  # the editor: work that is not saved
        type_keys(" never saved")
        click_at(38, 783)
        type_keys("log out\r")
        time.sleep(1.0)
        mark = len(log)
        type_keys("c")                      # it asks; Cancel: then the desktop stays
        time.sleep(1.5)
        stayed = "logged out" not in log[mark:]
        click_at(135, 300)
        type_keys("echo still-here > still.txt\r")
        click_at(38, 783)
        type_keys("log out\r")
        time.sleep(1.0)
        type_keys("d")                      # Discard: then it goes on by itself
        check("logging out still works after that", wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5))
        check("work that is not saved holds up logging out until it is answered",
              stayed and run("cat still.txt", "still-here\r\n") and wait_for("rdx> ", 5))
        check("the programs that were open went on after the desktop's crash",
              run("cat after.txt", "typed-after") and wait_for("rdx> ", 5)
              and run("cat kept.txt", "written before and after") and wait_for("rdx> ", 5))
        check("the desktop's crash has a report that says who did it",
              run("ls /crashes", "_desktop.txt") and wait_for("rdx> ", 5))
        run("cat stuck2.txt", "NAME")
        wait_for("rdx> ", 5)
        listing = log[log.rindex("cat stuck2.txt"):]
        check("a stuck program does not hold up the others", "crashtest.exe" in listing and "crashlog.exe" not in listing)
        # ---- what games need: keys down and up, the mouse, the whole screen ----
        send(b"desktop gametest\r")
        check("a game's window opens", wait_for("gametest: ready", 20))
        time.sleep(1.0)
        mark = len(log)
        tap("w-d-ctrl", 400)
        ok = wait_for("gametest: key b2 up", 5) and wait_for("gametest: key 77 up", 5)
        got = re.findall(r"gametest: key (\w+) (down|up)", log[mark:])
        check("several keys at once are told as they go down and up",
              ok and sorted(got[:3]) == [("64", "down"), ("77", "down"), ("b2", "down")] and sorted(got[3:6]) == [("64", "up"), ("77", "up"), ("b2", "up")])
        tap("g")
        for _ in range(40):  # (QEMU holds some of them back)
            mouse("mouse_move 100 0")
        tap("m")
        check("a window that holds the mouse gets movement without end",
              wait_for(" in all", 5) and int(re.findall(r"moved (-?\d+) in all", log)[-1]) > 1500)  # (the screen has 1280)
        tap("g")
        tap("f")
        check("a window over the whole screen", wait_for("gametest: size 1280 x 800", 5))
        tap("p")
        time.sleep(2)
        tap("p")
        wait_for("pictures a second", 5)
        wait_for("pictures a second", 5)
        rate = int(re.findall(r"(\d+) pictures a second", log)[-1])
        check(f"whole pictures of the whole screen reach it often enough ({rate} a second)", rate >= 35)
        tap("f")
        check("and back in its window", wait_for("gametest: size 320 x 200", 5))
        tap("q")
        check("the game's window closes", wait_for("gametest: done", 5))
        click_at(38, 783)
        type_keys("log out\r")
        check("the desktop is left again", wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5))
        if ALONE:
            stop_qemu()

    if "apps" in PARTS:
        if ALONE:
            start_qemu(memory="768M")
            check("boots to shell prompt", wait_for("rdx> ", 60))
        # Drawing only what can be seen, by several processors, gives the same
        # picture as drawing everything (also as if the screen were 4K).
        # (Up to three times: ten other machines are at work on the same memory.)
        same, took = True, {}
        for _ in range(3):
            at = len(log)
            same = run("desktop --measure 3840x2160 files terminal calendar", "the same picture\r\n", 60) and wait_for("rdx> ", 20) and same
            now = {name.strip(): (int(a), int(b)) for name, a, b in re.findall(r"^([a-z][a-z, ]+?) +(\d+) +(\d+)\r?$", log[at:], re.M)}
            print("drawing at 4K, us (plain, now):", now)
            took = {name: min(now[name], took.get(name, now[name]), key=lambda t: t[1]) for name in now}
            if not same or (took.get("the whole screen", (0, 99999))[1] < 16667 and took.get("what is in a window", (0, 99999))[1] < 4000):
                break
        check("the desktop draws only what can be seen, and the picture is the same", same and len(took) == 4)
        check("...a whole 4K screen in less than a sixtieth of a second", took.get("the whole screen", (0, 99999))[1] < 16667)
        check("...and what is in a window in much less", took.get("what is in a window", (0, 99999))[1] < 4000)
        # Notes: written in the program, seen and ticked off on the desktop, and the other way round.
        # (The one on the desktop is from before there could be several.)
        run("mkdir -p ~/Documents; printf 'Shopping\\n[ ] milk\\n[ ] bread\\n' > '/Documents/Desktop note.txt'; echo 'gadgets=note 700 200' >> ~/desktop.cfg", "rdx> ")
        run("desktop notes", "desktop: running on a", 15)
        time.sleep(2.5)
        type_keys("\x0e")
        time.sleep(1.0)
        type_keys("Call Kim\r[] about tea\rand cake\r\rBye")
        time.sleep(2.0)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(719, 255)                  # the box before "milk"
        time.sleep(0.5)
        click_at(800, 300)                  # below the text: write on
        type_keys("eggs")
        time.sleep(0.3)
        tap("esc")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("notes: lines to tick off, one on the desktop, a name from the first line",
              run("cat '/Notes/Desktop note.txt'; echo; cat ~/Notes/Call*; rm -r ~/Notes", "Shopping\r\n[x] milk\r\n[ ] bread\r\neggs\r\nCall Kim\r\n[ ] about tea\r\n[ ] and cake\r\nBye")
              and wait_for("rdx> ", 5))
        # The spreadsheet by keyboard: typing, a formula pointed at with the arrows, filling down, taking back, saving.
        run('desktop "sheet /w.xlsx"', "desktop: running on a", 15)
        time.sleep(4.0)
        type_keys("5\r7\r9\r")
        tap("ctrl-home")
        tap("right")
        type_keys("=")
        tap("left")
        type_keys("*2\r")
        tap("up")
        for _ in range(2):
            tap("shift-down")
        tap("ctrl-d")
        time.sleep(0.3)
        tap("delete")
        tap("ctrl-z")
        time.sleep(0.3)
        tap("ctrl-s")
        time.sleep(1.5)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("spreadsheet by keyboard: a formula by pointing, filled down, taken back, saved",
              run("sheet --csv /w.xlsx", "9,18") and wait_for("rdx> ", 5) and "\n5,10\n7,14\n9,18\n" in log[-400:].replace("\r", ""))
        # The word processor by keyboard: a heading, bold letters, a list that ends, taking back, a table, saving.
        run('desktop "writer /w.docx"', "desktop: running on a", 15)
        time.sleep(4.0)
        tap("ctrl-1")
        type_keys("heading\r")
        tap("ctrl-b")
        type_keys("fat")
        tap("ctrl-b")
        type_keys(" thin\r- one\rtwo\r\rgone")
        time.sleep(0.3)
        tap("ctrl-z")
        time.sleep(0.3)
        type_keys("end\r")
        click_at(446, 86)
        time.sleep(0.5)
        tap("down")
        tap("ret")
        time.sleep(0.5)
        type_keys("a\tb\tc\td\te")
        time.sleep(0.3)
        tap("ctrl-s")
        time.sleep(1.5)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        check("word processor by keyboard: heading, bold, a list, taken back, a table with a new row, saved",
              run("writer --convert /w.docx /w.html; cat /w.html; echo 'THE' END", "THE END\r\n", 10) and wait_for("rdx> ", 5)
              and (lambda s: all(x in s for x in ("<h1>heading</h1>", "<p><b>fat</b> thin</p>", "<ul><li>one</li>", "<li>two</li>", "<p>end</p>", "<td><p>a</p>", "<td><p>e</p>")) and "gone" not in s and s.count("<tr>") == 3)(log[begin:]))
        # The games: how many ways to play there are, a mate to be found, a well-known deal; a game by mouse; 2048 kept.
        check("chess: 197281 ways for four half moves, 97862 for three with every special one; a mate that has to be waited for; FreeCell deal 1",
              run("chess --count 4", "\n197281\r\n", 30) and wait_for("rdx> ", 5)
              and run("chess --count 3 r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", "\n97862\r\n", 30) and wait_for("rdx> ", 5)
              and run("chess --best 2 kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1", "Ra6 (mate in 2)", 15) and wait_for("rdx> ", 5)
              and run("freecell --deal 1", "JD 2D 9H JC 5D 7H 7C 5H\r\nKD KC 9S 5S AD QC KH 3H") and wait_for("rdx> ", 5))
        run("echo 'chess=3 0 0' >> ~/desktop.cfg; echo '2048=8 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0 0' >> ~/desktop.cfg", "rdx> ", 5)
        run('desktop "chess"', "desktop: running on a", 15)
        time.sleep(4.0)
        click_at(438, 550)
        time.sleep(0.3)
        click_at(438, 422)
        time.sleep(4.0)
        tap("alt-f4")
        time.sleep(0.5)
        click_at(38, 783)
        type_keys("2048\r")
        time.sleep(2.5)
        tap("up")
        time.sleep(1.0)
        tap("alt-f4")
        time.sleep(0.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        check("chess by mouse: the computer answers, the game is kept; 2048: two of the same become one",
              run("cat ~/chess.pgn; grep 2048= ~/desktop.cfg; echo 'THE' END", "THE END\r\n") and wait_for("rdx> ", 5)
              and re.search(r"\n1\. e4 [KQRBN]?[a-h][1-8x]", log[begin:].replace("\r", "")) and re.search(r"2048=8 4 0 2 ", log[begin:]))
        # Photos: what a camera wrote, a corrected copy; in the window a favourite is turned and saved, the old one is in the Trash.
        check("photos: a picture held upright stands upright; a corrected copy has the right size and keeps its date",
              run("photos --info /held.jpg", "300 x 400\r\ntaken   2026-12-20 10:11:12\r\n") and wait_for("rdx> ", 5)
              and run("photos --edit /held.jpg /o.jpg turn=1 left=10 right=90 top=0 bottom=50 light=20 style=4; photos --info /o.jpg", "320 x 150\r\ntaken   2026-12-20 10:11:12\r\n", 10) and wait_for("rdx> ", 5))
        run("mkdir /Pictures; mkdir /Pictures/trip; cp /held.jpg /Pictures/trip/held.jpg", "rdx> ", 5)
        run('desktop "photos"', "desktop: running on a", 15)
        time.sleep(3.5)
        for key in ["right", "f", "ret", "e", "r", "ctrl-s"]:
            tap(key)
            time.sleep(0.8)
        time.sleep(3.0)
        tap("alt-f4")
        time.sleep(0.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("photos in its window: a favourite, turned and saved, with the old one in the Trash",
              run("photos --info /Pictures/trip/held.jpg", "400 x 300\r\ntaken   2026-12-20 10:11:12\r\n") and wait_for("rdx> ", 5)
              and run("photos --info /Trash/held.jpg", "300 x 400\r\n") and wait_for("rdx> ", 5)
              and run("cat /albums.cfg", "[Favourites]\r\n/Pictures/trip/held.jpg\r\n") and wait_for("rdx> ", 5))
        run("rm -r /Pictures /Trash /albums.cfg /.photos /o.jpg", "rdx> ", 5)
        # Keys of one's own: a command on Ctrl+Alt+K; Lock on Super+E takes them from Files.
        check("shortcuts can be changed: what had the keys has none, and those that cannot be are refused",
              run("keys --set Super+E @lock", '"Files" had these keys; now it has none.') and wait_for("rdx> ", 5)
              and run("keys --list", "none                 @files") and wait_for("Super+E              @lock", 5) and wait_for("rdx> ", 5)
              and run("keys --set Super+Shift+E @files; keys --set k calc", "Hold Super, or Ctrl and Alt together") and wait_for("rdx> ", 5)
              and run("keys --reset; keys --set Ctrl+Alt+K write /pressed.txt yes; cat /shortcuts.cfg", "Ctrl+Alt+K\twrite /pressed.txt yes\r\n") and wait_for("rdx> ", 5))
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.5)
        tap("ctrl-alt-k")
        time.sleep(2.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("a key of one's own starts its command", run("cat /pressed.txt", "\nyes") and wait_for("rdx> ", 5))
        run("keys --reset; rm /pressed.txt", "rdx> ", 5)
        # The Control panel: a picture of one's own as the background, another one on each desktop.
        run("mkdir /Pictures; cp /held.jpg /Pictures/a.jpg; cp /held.jpg /Pictures/b.jpg", "rdx> ", 5)
        run('desktop "control desktop"', "desktop: running on a", 15)
        time.sleep(3.0)
        click_at(854, 149)                  # Your own picture: the window to choose one
        time.sleep(1.5)
        type_keys("/Pictures/a.jpg\r")
        time.sleep(2.0)
        click_at(854, 149)                  # ...and now a menu; its last line
        time.sleep(1.0)
        tap("up")
        tap("ret")
        time.sleep(1.5)
        tap("ctrl-meta_l-right")
        time.sleep(1.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("a background of one's own by mouse, another one on each desktop",
              run("cat ~/desktop.cfg", "wallpaper=/Pictures/a.jpg") and wait_for("wallpaper_each=1", 3) and wait_for("rdx> ", 5))
        run("rm -r /Pictures; grep -v wallpaper ~/desktop.cfg > /d.cfg; cp /d.cfg ~/desktop.cfg; rm /d.cfg", "rdx> ", 5)
        # Windows share the desktop by themselves: alone the terminal has it all, with a second one half; then as before.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        type_keys("tty size > /t0.txt\r")
        tap("meta_l-y")
        time.sleep(1.5)
        type_keys("tty size > /t1.txt\r")
        tap("ctrl-alt-t")
        time.sleep(3.0)
        type_keys("tty size > /t2.txt\r")
        tap("meta_l-left")                  # to the first one
        time.sleep(0.5)
        type_keys("tty size > /t3.txt; echo first > /t4.txt\r")
        tap("meta_l-y")
        time.sleep(1.5)
        type_keys("tty size > /t5.txt\r")
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        run("cat /t0.txt /t1.txt /t2.txt /t3.txt /t5.txt; echo 'THE' END", "THE END\r\n", 5)
        wait_for("rdx> ", 5)
        sizes = re.findall(r"(\d+) (\d+)\r", log[begin:])
        check(f"windows that share the desktop by themselves, and go back ({' '.join('x'.join(s) for s in sizes)})",
              len(sizes) == 5 and sizes[0] == sizes[4] and int(sizes[1][0]) > 150 and 70 < int(sizes[2][0]) < 80 and sizes[2] == sizes[3])
        run("rm /t?.txt", "rdx> ", 5)
        # The window's menu: small in the corner and back; a program that always opens at its place.
        run("desktop terminal", "desktop: running on a", 15)
        time.sleep(2.0)
        def window_menu(ups):
            tap("alt-spc")
            time.sleep(0.5)
            for _ in range(ups):
                tap("up", 60)
            tap("ret")
            time.sleep(1.2)
        window_menu(6)                      # (from below: Close, three desktops, its place, the corner)
        type_keys("tty size > /t1.txt\r")
        window_menu(5)                      # always here, like this
        window_menu(6)                      # its own size again
        type_keys("tty size > /t2.txt\r")
        type_keys("exit\r")
        time.sleep(1.5)
        tap("ctrl-alt-t")
        time.sleep(3.0)
        type_keys("tty size > /t3.txt\r")
        window_menu(5)                      # forget it
        type_keys("exit\r")
        time.sleep(1.5)
        tap("ctrl-alt-t")
        time.sleep(3.0)
        type_keys("tty size > /t4.txt\r")
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        run("cat /t?.txt; echo 'THE' END", "THE END\r\n", 5)
        wait_for("rdx> ", 5)
        sizes = re.findall(r"(\d+) (\d+)\r", log[begin:])
        check(f"a window small in the corner and back, and one that always opens as it was told ({' '.join('x'.join(s) for s in sizes)})",
              len(sizes) == 4 and int(sizes[0][0]) < 45 and sizes[1] == sizes[3] == ("80", "25") and sizes[2] == sizes[0])
        run("rm /t?.txt", "rdx> ", 5)
        # How long programs were used, and a focus time that ends with a notification.
        run("usage --forget; usage --focus 1", "rdx> ", 5)
        kept = run("cat ~/desktop.cfg", "focus_until=", 5) and wait_for("rdx> ", 5)
        run("desktop calc", "desktop: running on a", 15)
        time.sleep(6.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        run("usage --list; usage --focus 0; echo 'THE' END", "THE END\r\n", 5)
        wait_for("rdx> ", 5)
        said = re.search(r"Today: (\d+) s\r\n  Calculator +(\d+) s", log[begin:])
        begin = len(log)
        run("cat ~/desktop.cfg; echo 'THE' END", "THE END\r\n", 5)
        wait_for("rdx> ", 5)
        check(f"how long a program was used is counted, and a focus time is kept and stopped ({said and said.group(0).split()[1]} s)",
              kept and said and 3 <= int(said.group(2)) <= 30 and "focus_until" not in log[begin:])
        # Paint: a filled ellipse on a layer of its own, saved with its layers, opened again.
        run("mkdir -p ~/Pictures; rm -f ~/Pictures/drawing.ora", "rdx> ", 5)
        run("desktop paint", "desktop: running on a", 15)
        time.sleep(5.0)
        tap("ctrl-shift-n")
        type_keys("o2")
        drag(400, 250, 600, 400)
        time.sleep(0.5)
        tap("ctrl-s")
        time.sleep(2.5)
        type_keys("\r")
        time.sleep(2.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        begin = len(log)
        run("paint --info ~/Pictures/drawing.ora; echo 'THE' END", "THE END\r\n", 8)
        wait_for("rdx> ", 5)
        said = re.search(r"(\d+) x (\d+), 2 layers\r\n  Paper: 100 %, Normal, 0 % empty\r\n  Layer 2: 100 %, Normal, (\d+) %", log[begin:])
        check(f"a drawing keeps its layers in its file ({said and said.group(0).split(chr(13))[0]})", said and 80 <= int(said.group(3)) < 100)
        # A background that moves; and one that does not.
        def two_looks():
            seen = []
            for n in "12":
                look = os.path.join(ROOT, "build", f"look{TAG}-{n}.ppm")
                mon.sendall(f'screendump "{look.replace(os.sep, "/")}"\n'.encode())
                time.sleep(1.5)
                with open(look, "rb") as f:
                    seen.append(f.read()[:1280 * 3 * 700])
                os.remove(look)
            return sum(a != b for a, b in zip(seen[0][::7], seen[1][::7]))
        moved = []
        for how in "03":
            run(f"grep -v ^living= ~/desktop.cfg > ~/d.new; echo living={how} >> ~/d.new; mv ~/d.new ~/desktop.cfg", "rdx> ", 5)
            run("desktop", "desktop: running on a", 15)
            time.sleep(3.0)
            moved.append(two_looks())
            click_at(38, 783)
            type_keys("log out\r")
            wait_for("desktop: logged out", 10)
            wait_for("rdx> ", 5)
        run("grep -v ^living= ~/desktop.cfg > ~/d.new; mv ~/d.new ~/desktop.cfg", "rdx> ", 5)
        check(f"snow falls over the background if asked for (dots that changed: {moved})", moved[0] == 0 and moved[1] > 500)
        # A taskbar that hides leaves its place to the windows, and comes at the lower edge.
        rows, left = [], []
        for hides in "012":  # (2: it is at the top)
            run(f"echo taskbar_{'top=1' if hides == '2' else 'hides=' + hides} >> ~/desktop.cfg", "rdx> ", 5)
            run("desktop terminal", "desktop: running on a", 15)
            time.sleep(2.0)
            tap("meta_l-up")
            time.sleep(1.0)
            type_keys("tty size > /tty.txt\r")
            time.sleep(1.0)
            click_at(38, 799 if hides == "1" else 16 if hides == "2" else 783)  # (the edge brings it, and the start button is there, too)
            type_keys("log out\r")
            left.append(wait_for("desktop: logged out", 10))
            wait_for("rdx> ", 5)
            begin = len(log)
            run("cat /tty.txt; echo 'THE' END", "THE END\r\n", 5)
            wait_for("rdx> ", 5)
            rows += [int(n) for n in re.findall(r"\d+ (\d+)\r", log[begin:])[:1]]
            run("grep -v taskbar_ ~/desktop.cfg > /d.cfg; cp /d.cfg ~/desktop.cfg; rm /d.cfg /tty.txt", "rdx> ", 5)
        check(f"a taskbar that hides leaves its place to the windows, and comes when the pointer is at the edge (rows: {rows})", len(rows) == 3 and rows[1] > rows[0])
        check("a taskbar at the top is no smaller a place for windows, and its start menu works", len(rows) == 3 and rows[2] == rows[0] and all(left))
        # Sound files of every kind: decoded, gone about in, found, played one after the other.
        check("MP3, FLAC, Ogg Vorbis and M4A are decoded, and gone about in to the sample",
              run("play -check snd1.mp3 snd2.flac snd3.ogg snd4.m4a snd5.mp3", "snd5.mp3: MP3, 26460 samples, loudness", 30) and wait_for("all right", 5) and wait_for("rdx> ", 5)
              and [int(n) for n in re.findall(r"samples, loudness (\d+): all right", log[-900:])][-5:] == SOUNDS_LOUD)
        at = len(log)
        run("play -speed 200 -to /quick.wav snd5.mp3; play -speed 50 -to /slow.wav snd5.mp3; play -check /quick.wav /slow.wav; rm /quick.wav /slow.wav", "slow.wav: WAV", 20)
        wait_for("all right", 5), wait_for("rdx> ", 5)
        long = [int(n) for n in re.findall(r"WAV, (\d+) samples, loudness", log[at:])]
        check(f"sound at another speed lasts as long as it should ({long} samples of 26460)", len(long) == 2 and 11000 < long[0] <= 13312 and 48000 < long[1] <= 53248)
        run("mkdir -p ~/Music/Kurz; cp snd1.mp3 snd2.flac snd3.ogg snd4.m4a ~/Music/Kurz; cp snd5.mp3 ~/Music", "rdx> ")
        check("the music player knows what songs there are",
              run("music --list", "Die Probe / Kurz / 1 / Eins  0:01\r\nDie Probe / Kurz / 2 / Zwei  0:01\r\nDie Probe / Kurz / 3 / Drei  0:01\r\nDie Probe / Kurz / 4 / Vier  0:01\r\nThe Others / ? / 5 / F\u00fcnf  0:01\r\n", 20))
        wait_for("rdx> ", 10)
        run('desktop "music /Music/Kurz"', "desktop: running on a", 15)
        time.sleep(9.0)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("a folder of songs is played to its end, and kept for the next time",
              run("cat ~/music-queue.cfg", "3 1\r\n/Music/Kurz/snd1.mp3\r\n/Music/Kurz/snd2.flac\r\n/Music/Kurz/snd3.ogg\r\n/Music/Kurz/snd4.m4a") and wait_for("rdx> ", 5))
        run("rm -r ~/Music ~/music.cfg ~/music-queue.cfg", "rdx> ")
        # PDF files: what is in them, locked and damaged ones, and how pages are drawn.
        check("a PDF file's title, contents and links",
              run("pdf --info book.pdf", "3 pages, 200 x 150 points\r\n  Title     A small book\r\n  Author    Nobody\r\n  One (page 1)\r\n    Elf \u263a (page 2)\r\n  The end (page 3)\r\n  page 1: https://example.com/book") and wait_for("rdx> ", 5))
        check("the text of PDF files, locked and damaged ones too",
              run("pdf --text book.pdf", "The first page\r\nof a small book\r\nSecond: a rabbit\r\nThird: the end, rabbit") and wait_for("rdx> ", 5)
              and run("pdf --text aes256.pdf", "it is locked") and wait_for("rdx> ", 5) and run("pdf --text -p secret aes256.pdf", "Text in here") and wait_for("rdx> ", 5)
              and run("pdf --info broken.pdf", "it is damaged") and wait_for("rdx> ", 5) and run("pdf --text broken.pdf", "Text in here") and wait_for("rdx> ", 5))
        run("pdf --page 1 pics.pdf /a.png; pdf --page 1 trans.pdf /b.png", "drawn in")
        check("PDF pages are drawn as they should be: pictures of all kinds, transparency",
              run("imgview --info /a.png", "checksum 69493e30") and wait_for("rdx> ", 5) and run("imgview --info /b.png", "checksum 916d2f24") and wait_for("rdx> ", 5))
        run("rm /a.png /b.png", "rdx> ")
        # Sums, whole numbers and units (the same as in the calculator's window and the search).
        sums = [('"2(3+4)^2 - 10%"', "88.2"), ('"0.1+0.2-0.3"', "0"), ('"sin 30 + sqrt 16"', "4.5"), ('"(-8)^(1/3)"', "-2"), ('"choose(49,6)"', "13983816"), ('"1/3"', "0.333333333333"),
                ('"5 km in miles"', "3.106855961 miles"), ('"100 f to c"', "37.77777778 \u00b0C"), ('--base 16 "ff and 3c << 4"', "C0"), ('--base 10 "1 << 63"', "-9223372036854775808")]
        check("wasm runs WebAssembly programs (WASI): arguments, files, clock, the way out barred",
              run('cd /; wasm wasi.wasm one "two three"; echo it said $?', "arguments: [one] [two three]\r\nthe file said: by WebAssembly\r\n[wasm.exe exited with code 7]\r\nit said 7") and wait_for("rdx> ", 5)
              and run("wasm --info wasi.wasm", "offers  function  _start()") and wait_for("rdx> ", 5)
              and run("wasm help.txt", "is not a WebAssembly program") and wait_for("rdx> ", 5))
        begin = len(log)
        ok = run("sheet --csv /formulas.xlsx; echo 'THE' END", "THE END\r\n", 60)
        given = [row[-1] if row else "" for row in csv.reader(log[begin:].replace("\r", "").rsplit("THE END", 1)[0].split("\n")) if row][-len(FORMULAS):]

        def same(a, b):
            try:
                return math.isclose(float(a), float(b), rel_tol=1e-9, abs_tol=1e-12)
            except ValueError:
                return a == b
        wrong = [(f, want, got) for (f, want), got in zip(FORMULAS, given) if not same(want, got)]
        check(f"spreadsheet: {len(FORMULAS)} formulas give what they should", ok and len(given) == len(FORMULAS) and not wrong)
        if wrong:
            print("  ", wrong[:5])
        begin = len(log)
        check("spreadsheet: a file of another program, saved and opened again; .csv both ways",
              run("sheet --csv /foreign.xlsx; sheet --convert /foreign.xlsx /own.xlsx; sheet --csv /own.xlsx; echo 'THE' END", "THE END\r\n", 20) and wait_for("rdx> ", 5)
              and log[begin:].replace("\r", "").count("\n".join(mktable.FOREIGN)) == 2
              and run("printf 'a;b\\n1,5;\"x;y\"\\n007;50%%\\n' > /t.csv; sheet --convert /t.csv /t.xlsx; sheet --csv /t.xlsx", '007,50%') and wait_for("rdx> ", 5)
              and run("sheet --calc '=SUM('", "sheet: The formula is not finished") and wait_for("rdx> ", 5))
        begin = len(log)
        check("word processor: a file of another program, saved and opened again; as PDF; a damaged one",
              run("writer --text /foreign.docx; writer --convert /foreign.docx /own.docx; writer --text /own.docx; echo 'THE' END", "THE END\r\n", 20) and wait_for("rdx> ", 5)
              and log[begin:].replace("\r", "").count("\n".join(mkdoc.FOREIGN)) == 2
              and run("writer --convert /own.docx /own.pdf; pdf --text /own.pdf", "in a control", 20) and wait_for("rdx> ", 5) and log[begin:].count("Report & more") == 3
              and run("head -c 900 /foreign.docx > /bad.docx; writer --text /bad.docx", "writer: /bad.docx: This is no document") and wait_for("rdx> ", 5))
        check("calc works out sums, whole numbers and units", all(run(f"calc {what}", f"\n{gives}\r\n") and wait_for("rdx> ", 5) for what, gives in sums)
              and run('calc "2+"', "calc: Something is missing at the end") and wait_for("rdx> ", 5))
        # The other way round: a text, a picture and a web page become PDF files.
        check("a text and a picture are printed into PDF files",
              run("printf 'One line\\n\\tG\u00f6teborg \u2713\\n' > /t.txt; pdf --make /t.txt /t.pdf", "/t.pdf: 1 page") and wait_for("rdx> ", 5)
              and run("pdf --text /t.pdf", "One line\r\nG\u00f6teborg \u2713\r\n") and wait_for("rdx> ", 5)
              and run("pdf --make /photo.jpg /j.pdf; pdf --page 1 /j.pdf /j.png", "drawn in") and wait_for("rdx> ", 5))
        check("a web page is printed: @media print, no line cut in two, its headings and links",
              run("browser --print /print.html /w.pdf; pdf --info /w.pdf", "3 pages, 595 x 842 points\r\n  Title     Printed page", 60)
              and wait_for("  On paper: Gr\u00f6\u00dfe (page 1)\r\n    Many lines (page 1)\r\n    The end (page 3)\r\n  page 1: https://example.com/x?a=1", 5) and wait_for("rdx> ", 5)
              and run("pdf --text --page 1 /w.pdf", "On paper: Gr\u00f6\u00dfe\r\nOnly on paper.\r\nWith a link.\r\nLight on dark\r\nOne Two\r\nMany lines\r\nParagraph 1 of all these.\r\nParagraph 2 of") and wait_for("rdx> ", 5))
        run("rm /t.txt /t.pdf /j.pdf /j.png /w.pdf", "rdx> ")
        run('desktop "notepad /print.html"', "desktop: running on a", 15)
        time.sleep(4.0)
        tap("ctrl-p")
        time.sleep(1.5)
        tap("ret")
        time.sleep(4.0)
        tap("alt-f4")                       # the PDF viewer, which shows it
        time.sleep(0.7)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        run('desktop "browser /print.html"', "desktop: running on a", 15)
        time.sleep(5.0)
        tap("ctrl-p")
        time.sleep(1.5)
        tap("ret")
        time.sleep(4.0)
        tap("alt-f4")
        time.sleep(0.7)
        tap("ctrl-s")
        time.sleep(2.0)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("Ctrl+P in the browser does, too, and Ctrl+S saves the page",
              run("pdf --info '/Documents/Printed page.pdf'; ls /Downloads", "3 pages, 595 x 842") and wait_for("Printed page", 5) and wait_for(".html", 5) and wait_for("rdx> ", 5))
        run("rm '/Documents/Printed page.pdf' '/Downloads/Printed page.html'", "rdx> ")
        check("Ctrl+P in the text editor makes a PDF file and shows it",
              run("cat ~/pdf.cfg; pdf --text ~/Documents/print.pdf", "1 /Documents/print.pdf") and wait_for("<!DOCTYPE html>", 5) and wait_for("rdx> ", 5))
        run("rm ~/pdf.cfg ~/Documents/print.pdf", "rdx> ")
        run('desktop "pdf /book.pdf"', "desktop: running on a", 15)
        time.sleep(5.0)
        tap("ctrl-f")
        type_keys("rabbit\r")
        time.sleep(1.5)
        tap("esc")
        tap("ctrl-a")
        tap("ctrl-c")
        time.sleep(1.5)
        tap("alt-f4")
        time.sleep(1.0)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("the PDF viewer finds words, copies text, and knows the page for the next time",
              run("clip; echo; cat ~/pdf.cfg", "The first page\r\nof a small book\r\nSecond: a rabbit\r\nThird: the end, rabbit\r\n2 /book.pdf") and wait_for("rdx> ", 5))
        run("rm ~/pdf.cfg", "rdx> ")
        # The calendar: repeats, a reminder from while nothing was on, a click on it, a new event.
        run("printf 'BEGIN:VCALENDAR\\nBEGIN:VEVENT\\nUID:a\\nDTSTART:20270104T180000\\nDURATION:PT1H30M\\nSUMMARY:Choir\\\\, new\\nRRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,TH;COUNT=4\\nEXDATE:20270107T180000\\nEND:VEVENT\\nEND:VCALENDAR\\n' > /c.ics", "rdx> ")
        run("agenda import /c.ics", "1 event taken in")
        good = run("agenda 2027-01-01 90", "Mon 2027-01-04  18:00-19:30  Choir, new\r\nMon 2027-01-18  18:00-19:30  Choir, new\r\nThu 2027-01-21  18:00-19:30  Choir, new\r\nrdx> ")
        run("agenda add 'today 00:00-00:30' Early; echo 1 > ~/.reminded; rm /c.ics", "rdx> ")
        run("desktop", "desktop: running on a", 15)
        time.sleep(3.0)
        click_at(1062, 690)                 # the reminder, beside its button
        time.sleep(2.5)
        type_keys("nTheatre\r")
        time.sleep(1.0)
        tap("alt-f4")
        time.sleep(0.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("calendar: every second week, a reminder that was missed, an event written in its window",
              good and run("agenda today 1", "00:00-00:30  Early\r\n") and wait_for("09:00-10:00  Theatre", 5) and wait_for("rdx> ", 5))
        # Contacts: somebody new, whose birthday is in the calendar.
        run("desktop contacts", "desktop: running on a", 15)
        time.sleep(2.5)
        type_keys("Kim Lee\t\t555 0101\t\tkim\t\tLeeds\t1990-02-03\r")
        time.sleep(1.0)
        tap("alt-f4")
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("contacts: somebody new, as others can read it, with a birthday in the calendar",
              run("cat ~/Contacts.vcf | tr -d '\\r'", "FN:Kim Lee\r\nN:Lee;Kim;;;\r\nTEL:555 0101\r\nEMAIL:kim\r\nADR:;;Leeds;;;;\r\nBDAY:1990-02-03\r\n")
              and run("agenda 2027-02-03 1; rm ~/Contacts.vcf ~/Calendar.ics", "All day      Kim Lee's birthday") and wait_for("rdx> ", 5))
        # What changes in a folder is told to those who watch it; the index of
        # words follows that, and the start menu and "search" ask it.
        run("mkdir -p /w/in; cd /w; changes -d -n 7 > /tmp/ch & sleep 300ms", "rdx> ")
        run("echo a > one; echo b >> one; mkdir in/deep; echo c > in/deep/two; mv one in/three; rm -r in; cd /; sleep 500ms", "rdx> ", 10)
        check("a folder is watched: new, changed, moved and deleted files, also deeper",
              run("cat /tmp/ch", "new     one\r\nchanged one\r\nnew     in/deep\r\nnew     in/deep/two\r\ngone    one\r\nnew     in/three\r\ngone    in\r\n") and wait_for("rdx> ", 5))
        run("mkdir -p /Documents; printf 'The Caf\\303\\251 by the harbour has a blue door.\\n' > /Documents/walk.txt; echo 'door, blue' > /Documents/list.txt; rm -r /w", "rdx> ")
        good = run("search blue door harbour", "/Documents/walk.txt\r\n    The Caf", 30) and wait_for("rdx> ", 5)
        good = good and run("search '\"blue door\"' | wc -l", "2\r\n", 15) and wait_for("rdx> ", 5) and run("search cafe harb | head -1", "/Documents/walk.txt", 15) and wait_for("rdx> ", 5)
        run("mv /Documents/walk.txt /Documents/stroll.txt; echo 'a purple window' > /Documents/list.txt; sleep 2", "rdx> ", 10)
        good = good and run("search harbour", "/Documents/stroll.txt", 15) and wait_for("rdx> ", 5) and run("search purple", "/Documents/list.txt", 15) and wait_for("rdx> ", 5)
        check("search: words in files, exact ones in quotes, after a file moved and one changed", good)
        run("desktop", "desktop: running on a", 15)
        time.sleep(2.0)
        click_at(38, 783)
        type_keys("harbour")
        time.sleep(1.5)
        type_keys("\r")
        time.sleep(2.5)
        type_keys("Yes. \x13")
        time.sleep(1.0)
        tap("alt-f4")
        time.sleep(0.5)
        click_at(38, 783)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("the start menu finds a file by a word in it, and opens it", run("cat /Documents/stroll.txt", "Yes. The Caf") and wait_for("rdx> ", 5))
        run("rm /Documents/stroll.txt /Documents/list.txt", "rdx> ")
        if ALONE:
            stop_qemu()

    if "browser" in PARTS:
        if ALONE:
            start_qemu()
            check("boots to shell prompt", wait_for("rdx> ", 60))
            run("browser --dump /home.html", "Links:", 15) and wait_for("rdx> ", 5)
            browser_before = used_memory()
        # ---- the browser, on pages stored on RDX ----
        check("the browser lays out a local page (headings, lists, links)",
              run("browser --dump /home.html", "Links:", 15) and "Title: RDX Browser" in log[log.rindex("browser --dump /home.html"):]
              and " * info.cern.ch[1] - the very first web site" in log[log.rindex("browser --dump /home.html"):]
              and wait_for("6. /help.html", 5) and wait_for("rdx> ", 5))
        check("the browser decodes entities and follows relative links",
              run("browser --dump help.html", "start page[1]", 15) and "cafe shows as cafe" in log[log.rindex("browser --dump help.html"):]
              and "&entities; and UTF-8" in log[log.rindex("browser --dump help.html"):]
              and wait_for("1. home.html", 5) and wait_for("rdx> ", 5))
        check("letters missing in a font come from others: one in /Fonts (PostScript, a collection), emoji",
              run("mkdir /Fonts; cp rdxtest.ttc /Fonts; browser --dump fonts.html", "FONTS TEST OK", 20) and wait_for("rdx> ", 5)
              and "Title: Fonts \u2013 \u65e5\u672c\u8a9e \ud55c\uad6d\uc5b4" in log[log.rindex("browser --dump fonts.html"):]
              and run("rm -r /Fonts", "rdx> "))
        check("with no network, the browser says why a page cannot be opened",
              run("browser --dump https://example.com/", "Could not find the address of example.com", 15)
              and wait_for("rdx> ", 5))

        # ---- the browser's CSS, and the cryptography under https ----
        run("browser --dump csstest.html", "Title: CSS test", 15)
        wait_for("rdx> ", 10)
        css = log[log.rindex("browser --dump csstest.html"):]
        check("CSS hides elements by class, id, style attribute and @media",
              "visible note" in css and "shown on screens" in css and "HIDDEN" not in css)
        check("CSS: of two equal rules the later wins", "the later rule wins" in css)
        check("CSS centres text and narrow columns",
              re.search(r"\n {40,}middle\r?\n", css) is not None
              and re.search(r"\n {30,}a narrow centred", css) is not None)
        check("CSS list-style: none drops the bullet",
              re.search(r"\n +no bullet here", css) is not None and "* no bullet" not in css and "* with a bullet" in css)

        # ---- the layout engine and JavaScript ----
        mark = len(log)
        run("browser --dump layout.html", "Links:", 20)
        wait_for("rdx> ", 10)
        page = log[mark:]
        check("layout: flexbox puts items side by side, grid makes columns, floats let text beside them",
              re.search(r"FLEX-ONE first column +FLEX-TWO second column +FLEX-THREE third", page) is not None
              and re.search(r"GRID-A +GRID-B +GRID-C", page) is not None
              and re.search(r"FLOAT-LEFT box\s+Text that flows beside", page) is not None)
        check("layout: tables, positioned boxes and form controls",
              re.search(r"alpha +TABLE-ONE", page) is not None and re.search(r"in the box +CORNER", page) is not None
              and "[hello]" in page and "[x]" in page and "[two]" in page and "[Go]" in page)
        check("JavaScript: the language, the DOM and CSS variables (48 checks in the page)",
              run("set BROWSER_CONSOLE=1", "rdx> ") and run("browser --dump jstest.html", "JS TEST OK (48 checks)", 30)
              and wait_for("rdx> ", 10))
        page = log[log.rindex("browser --dump jstest.html"):]
        check("scripts change the page: added list items, innerHTML, hidden elements, no <noscript>",
              "three (added by a script)" in page and "Written by JavaScript" in page and "THIS SHOULD BE HIDDEN" not in page
              and "NOSCRIPT CONTENT" not in page and "PASS event loop order" in page)
        check("handlers in attributes name the element's own properties alone, and can be called",
              run("browser --dump inline.html", "inline handlers: fine", 20) and wait_for("rdx> ", 10))
        check("frames and workers: an <iframe> runs its own page, postMessage both ways, a Worker from a blob: address",
              run("browser --dump frametest.html", "--- frame", 40) and wait_for("rdx> ", 10)
              and "FRAME REPLIED: hi parent 3" in log[log.rindex("browser --dump frametest.html"):]
              and "WORKER SAID 42 function" in log[log.rindex("browser --dump frametest.html"):]
              and "CHILD GOT: hello child" in log[log.rindex("browser --dump frametest.html"):])
        def boxes_of(text):
            found = {}
            for m in re.finditer(r"\[box\] \d+ (\S+) (-?\d+) (-?\d+) (-?\d+) (-?\d+) (\S+) (\S+)", text):
                tag, x, y, w, h, ident, cls = m.groups()
                found.setdefault(tag + "." + cls, (int(x), int(y), int(w), int(h)))
            return found
        run("set BROWSER_BOXES=1", "rdx> ") and run("set BROWSER_WIDTH=800", "rdx> ")
        grid_ok = run("browser --dump gridtest.html", "GRID TEST END", 20) and wait_for("rdx> ", 10)
        run("unset BROWSER_BOXES", "rdx> ") and run("unset BROWSER_WIDTH", "rdx> ")
        b = boxes_of(log[log.rindex("browser --dump gridtest.html"):])
        box, txt, lab, main = b.get("span.box"), b.get("span.txt"), b.get("label.lab"), b.get("div.m")
        check("fonts and grid: proportional text, grid lines and areas, max-content (as Chrome lays gridtest.html out)",
              grid_ok and box and txt and lab and main
              and txt[0] >= box[0] + 30 and abs(txt[1] - box[1]) <= 6  # the label's text beside its box
              and 150 <= lab[2] <= 180                                  # max-content: as wide as box + text (Chrome: 164)
              and main[0] == 170 and main[1] == 206)                    # grid-area: main, after a 150px column
        check("a page reads its address's query (local file, ?query, URLSearchParams)",
              run("browser --dump formresult.html?who=Ada", "You sent: name=Ada, news=no, colour=null", 20) and wait_for("rdx> ", 10))
        check("the garbage collector frees memory and keeps what is still used",
              run("browser --dump gctest.html", "GC TEST OK", 40) and wait_for("rdx> ", 10))
        check("a script that never ends is stopped, deep recursion is caught, and the page still shows",
              run("browser --dump jsbad.html", "after the bad scripts", 90) and wait_for("rdx> ", 10)
              and "the script ran too long and was stopped" in log[log.rindex("browser --dump jsbad.html"):]
              and "RangeError Maximum call stack size exceeded" in log[log.rindex("browser --dump jsbad.html"):])
        check("with scripts turned off, <noscript> shows instead",
              run("set BROWSER_NOJS=1", "rdx> ") and run("browser --dump jstest.html", "NOSCRIPT CONTENT", 20)
              and wait_for("rdx> ", 10) and "NOSCRIPT CONTENT" in log[log.rindex("browser --dump jstest.html"):]
              and run("unset BROWSER_NOJS", "rdx> ") and run("unset BROWSER_CONSOLE", "rdx> "))
        check("cryptography matches the standards' test vectors (SHA-256, HMAC, X25519, ChaCha20-Poly1305, AES-GCM)",
              run("tlstest", "CRYPTO OK", 30) and wait_for("rdx> ", 5))
        if HAVE_CERTS:
            digests = subprocess.run([sys.executable, "-c",
                                      "import hashlib,sys;d=open(sys.argv[1],'rb').read();"
                                      "print(hashlib.sha384(d).hexdigest(), hashlib.sha512(d).hexdigest())",
                                      os.path.join(CERTS, "sigdata.bin")], capture_output=True, text=True).stdout.split()
            check("SHA-384 and SHA-512 match Python's",
                  run("certcheck --hash sigdata.bin", digests[1]) and wait_for("rdx> ", 5) and digests[0] in log[-2000:])
            sigs_ok = True
            for cert, scheme, sig in [("leaf_rsa.pem", "rsa-sha256", "sig_pkcs1.bin"), ("leaf_rsa.pem", "rsa-pss-sha256", "sig_pss256.bin"),
                                      ("leaf_rsa.pem", "rsa-pss-sha384", "sig_pss384.bin"), ("leaf_ec.pem", "ecdsa-sha256", "sig_ec256.bin"),
                                      ("ca_ec.pem", "ecdsa-sha384", "sig_ec384.bin")]:
                sigs_ok = sigs_ok and run(f"certcheck --signature {cert} {scheme} sigdata.bin {sig}", "SIGNATURE OK", 20) \
                    and wait_for("rdx> ", 5)
            check("signatures made by openssl check out (RSA PKCS#1, RSA-PSS, ECDSA P-256 and P-384)", sigs_ok)
            check("a signature over changed data does not",
                  run("certcheck --signature leaf_ec.pem ecdsa-sha256 sigdata2.bin sig_ec256.bin", "SIGNATURE BAD", 20)
                  and wait_for("rdx> ", 5)
                  and run("certcheck --signature leaf_rsa.pem rsa-pss-sha256 sigdata2.bin sig_pss256.bin", "SIGNATURE BAD", 20)
                  and wait_for("rdx> ", 5))
            check("certificate chains: trusted roots, intermediates, wildcards and IP addresses",
                  run("certcheck chain_rsa.pem test.rdx", "TRUSTED for test.rdx: issued by RDX Test RSA Authority", 20)
                  and wait_for("rdx> ", 5)
                  and run("certcheck chain_ec.pem x.wild.rdx", "TRUSTED for x.wild.rdx", 20) and wait_for("rdx> ", 5)
                  and run("certcheck chain_ec.pem 10.0.2.2", "TRUSTED for 10.0.2.2", 20) and wait_for("rdx> ", 5))
            check("bad chains are refused, saying why",
                  run("certcheck chain_ec_nomid.pem test.rdx", "which this machine does not trust", 20) and wait_for("rdx> ", 5)
                  and run("certcheck other.pem test.rdx", "the certificate is for elsewhere.example, not this one", 20)
                  and wait_for("rdx> ", 5)
                  and run("certcheck chain_ec.pem a.b.wild.rdx", "not this one", 20) and wait_for("rdx> ", 5)
                  and run("certcheck self.pem test.rdx", "self-signed", 20) and wait_for("rdx> ", 5))
        check("JavaScript: the engine's own test page (strings, objects, classes, Proxy, typed arrays, regular expressions)",
              run("set BROWSER_CONSOLE=1", "rdx> ") and run("browser --dump engine.html", "ENGINE TEST OK", 40)
              and wait_for("rdx> ", 10) and run("unset BROWSER_CONSOLE", "rdx> "))
        if ALONE:
            browser_after = used_memory()
            check(f"the browser's memory is freed on exit ({browser_before} MiB before, {browser_after} MiB after)", abs(float(browser_before) - float(browser_after)) < 0.15)  # (as below)
            check("a kernel panic says so and stops the machine",
                  run("panic", "KERNEL PANIC", 10) and wait_for("panic requested by process", 5) and wait_for("System halted", 5))
            stop_qemu()

    if "core" in PARTS:
        # ---- poll and pseudo-terminals ----
        check("poll: time limits, wake-ups, hang-ups, many descriptors",
              run("polltest", "POLL OK", 20) and wait_for("rdx> ", 5))
        check("a shell runs inside a pseudo-terminal and thinks it is on a terminal",
              run("ptyrun", "pseudo-terminal", 10) and wait_for("rdx> ", 10)
              and run("tty", "a terminal\r\n") and wait_for("rdx> ", 5))
        check("pipes, directories and screen control work inside it",
              run("ls /proc | wc -l", "24\r\n") and wait_for("rdx> ", 5)
              and run("cd /proc", "rdx/proc> ") and run("cd /", "rdx> ")
              and run("top -n 1", "ptyrun.exe", 15) and wait_for("rdx> ", 5))
        send(b"sleep 100000\r")
        time.sleep(0.5)
        send(b"\x03")
        check("Ctrl+C reaches the program running inside the pseudo-terminal",
              wait_for("[sleep.exe was terminated]", 5) and wait_for("rdx> ", 5))
        send(b"sigtest\r")
        caught = wait_for("ready", 10)
        for n in (1, 2, 3):
            send(b"\x03")
            caught = caught and wait_for(f"caught interrupt {n} of 3", 5)
        check("signal handlers work inside it too", caught and wait_for("finished cleanly", 5) and wait_for("rdx> ", 5))
        check("exit inside it returns to the outer shell",
              run("exit", "[ptyrun: sh finished with code 0]", 10) and wait_for("rdx> ", 5)
              and run("ptyrun echo one-shot", "one-shot\r\n") and wait_for("rdx> ", 5))

        # ---- environment variables, PATH, scripts ----
        check("shell variables expand in commands",
              run("set GREETING=hello there", "rdx> ") and run("echo [$GREETING] [${GREETING}!]", "[hello there] [hello there!]\r\n")
              and wait_for("rdx> ", 5))
        check("programs inherit the environment",
              run("env GREETING", "hello there\r\n") and wait_for("rdx> ", 5)
              and run("env | grep PATH", "PATH=/:/Apps/bin\r\n") and wait_for("rdx> ", 5))
        check("$? holds the last exit code",
              run("env NO_SUCH_VARIABLE", "exited with code 1") and wait_for("rdx> ", 5)
              and run("echo status=$?", "status=1\r\n") and wait_for("rdx> ", 5))
        check("; && and || run one command after another, and quotes keep words together",
              run("echo one; echo two && echo three || echo four", "three\r\n") and wait_for("rdx> ", 5)
              and run("env NO_SUCH_VARIABLE && echo five || echo six=$?", "six=1\r\n") and wait_for("rdx> ", 5)
              and run("cd nowhere || echo seven", "seven\r\n") and wait_for("rdx> ", 5)
              and run('echo "a; b | c" > "two words"; cat "two words" && rm "two words"', "a; b | c") and wait_for("rdx> ", 5)
              and run("cat < \"two words\"", "no such file") and wait_for("rdx> ", 5)
              and "four" not in log[-900:].replace("echo four", "") and "five" not in log[-900:].replace("echo five", ""))
        check("unset removes a variable",
              run("unset GREETING", "rdx> ") and run("echo [$GREETING]", "[]\r\n") and wait_for("rdx> ", 5))
        check("PATH decides where programs are found",
              run("mkdir tools", "rdx> ") and run("cp hello.exe tools/greet.exe", "rdx> ")
              and run("greet", "unknown command or program: greet") and wait_for("rdx> ", 5)
              and run("set PATH=/:/tools", "rdx> ") and run("greet a", "argument 1: a") and wait_for("rdx> ", 5)
              and run("set PATH=/", "rdx> ") and run("rm -r tools", "rdx> "))
        check("source runs a file of commands",
              run("echo echo from-a-script > cmds.rc", "rdx> ") and run("echo '# a comment' >> cmds.rc", "rdx> ")
              and run("echo set SCRIPTED=yes >> cmds.rc", "rdx> ")
              and run("source cmds.rc", "from-a-script\r\n") and wait_for("rdx> ", 5)
              and run("echo scripted=$SCRIPTED", "scripted=yes\r\n") and wait_for("rdx> ", 5))
        check("the shipped startup.rc ran at boot", run("echo editor=$EDITOR", "editor=edit\r\n") and wait_for("rdx> ", 5))
        run("write startup.rc set BOOTVAR=set-at-boot", "rdx> ")  # for the reboot check

        # ---- clock, timestamps and system tools ----
        stamp = r"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d"
        run("date", "rdx> ")
        wait_for("rdx> ", 5)
        year = re.findall(r"date\r\n(\d{4})-\d\d-\d\d \d\d:\d\d:\d\d\r\n", log)
        check(f"the clock reads a sensible date ({year[-1] if year else '?'})",
              bool(year) and int(year[-1]) == time.gmtime().tm_year)
        run("date.exe -s | cat", "\r\n")
        wait_for("rdx> ", 5)
        seconds = re.findall(r"\r\n(\d{9,11})\r\n", log)
        check("programs get the time in seconds since 1970",
              bool(seconds) and abs(int(seconds[-1]) - time.time()) < 86400 * 2)
        run("ls -l note.txt", "1 file(s)")
        wait_for("rdx> ", 5)
        note_time = re.findall(r"(" + stamp + r")  note\.txt", log)
        check(f"files carry a modification time ({note_time[-1] if note_time else 'none'})", bool(note_time))
        check("system tools: uname, df, free, du, top",
              run("uname -a", f"x86_64, {CPUS} CPU core(s)") and wait_for("rdx> ", 5)
              and run("df", "KiB free") and wait_for("rdx> ", 5)
              and run("free", "the heap the kernel keeps") and wait_for("rdx> ", 5)
              and run("du saved_dir", "saved_dir\r\n") and wait_for("rdx> ", 5)
              and run("top -n 1", "top.exe", 15) and "CPU%" in log and wait_for("rdx> ", 5))


        # ---- c-comp: the C compiler that runs inside RDX ----
        check("c-comp compiles sample.c", run("c-comp sample.c", "sample.exe:", 60) and wait_for("rdx> ", 10))
        check("the compiled program runs", run("sample 7", "Longest: 7", 20) and "7 takes  16 steps" in log
              and wait_for("rdx> ", 10))
        check("c-comp passes its own test suite",
              run("c-comp ctest.c", "ctest.exe:", 60) and wait_for("rdx> ", 10)
              and run("ctest", "CHECKS PASSED", 30) and "FAILED" not in log and wait_for("rdx> ", 10))
        check("c-comp builds hello.c unchanged",
              run("c-comp t_hello.c", "t_hello.exe:", 60) and wait_for("rdx> ", 10)
              and run("t_hello x y", "argument 2: y", 20) and wait_for("rdx> ", 10))
        check("c-comp builds primes.c unchanged, right answer",
              run("c-comp t_primes.c", "t_primes.exe:", 60) and wait_for("rdx> ", 10)
              and run("t_primes 1000000", "78498 primes below 1000000", 60) and wait_for("rdx> ", 10))
        check("c-comp builds wc.c and uniq.c unchanged, and they work in a pipeline",
              run("c-comp t_wc.c", "t_wc.exe:", 60) and wait_for("rdx> ", 10)
              and run("c-comp t_uniq.c", "t_uniq.exe:", 60) and wait_for("rdx> ", 10)
              and run("seq 30 | cut -c1 | t_uniq | t_wc -l", "12\r\n", 20) and wait_for("rdx> ", 10))
        check("the C library under its usual names does what the C standard says",
              run("libctest", " right\r\n", 20) and "WRONG" not in log[log.rindex("libctest\r"):] and wait_for("atexit: last", 5) and wait_for("rdx> ", 10))

        def steady():
            run("gametest pace", " sleeps of 1 ms took", 20)
            wait_for(" ms", 5)
            took, late, naps = map(int, re.search(r"in (\d+) ms, the latest step by (\d+) us\s+pace: 100 sleeps of 1 ms took (\d+) ms", log[log.rindex("pace: 105"):]).groups())
            wait_for("rdx> ", 5)
            return took, late, naps
        took, late, naps = min(steady() for _ in range(3))
        check(f"35 steps a second without drift, and short sleeps are short ({took} ms for 3 s, latest {late} us, 100 x 1 ms in {naps} ms)",
              3000 <= took <= 3010 and naps < 200)
        check("c-comp reports errors with file and line",
              run("write bad.c int main(void) { return nope; }", "rdx> ")
              and run("c-comp bad.c", "bad.c:1: error: 'nope' is not declared") and wait_for("rdx> ", 10)
              and run("rm bad.c", "rdx> "))

        time.sleep(0.5)
        after = used_memory()
        check(f"process memory is freed on exit ({before} MiB before, {after} MiB after)", abs(float(before) - float(after)) < 0.15)  # (one 4 KiB page can tip the last digit)

        # ---- disk ----
        check("disk command reports the SATA disk", run("disk", "saves so far"))
        check("a big file (256 KiB) can be saved",
              run("rx", "rx> ") and run('let s = "0123456789abcdef"', "rx> ")
              and run("for i in 0..14 { s = s + s }", "rx> ", 30)
              and run('save("big.txt", s)', "1\r\n", 30) and run("exit()", "rdx> "))
        check("files are read and changed in pieces, and kept while open",
              run("filetest", "files in pieces: all well", 20) and wait_for("rdx> ", 5))
        check("mv renames, cp copies",
              run("write a.txt rename me", "rdx> ") and run("mv a.txt b.txt", "rdx> ")
              and run("cat a.txt", "no such file") and run("cp b.txt c.txt", "rdx> ")
              and run("cat b.txt", "rename me") and run("cat c.txt", "rename me")
              and run("mv -n b.txt c.txt; cat b.txt c.txt", "rename me\r\nrename me\r\n") and wait_for("rdx> ", 5)
              and run("echo newer > b.txt; mv b.txt c.txt; cat c.txt; cat b.txt", "newer\r\ncat: b.txt: no such") and wait_for("rdx> ", 5))
        check("mv moves whole directories, and into them",
              run("mkdir mvd", "rdx> ") and run("mkdir mvd/in", "rdx> ") and run("write mvd/in/f.txt deep inside", "rdx> ")
              and run("mv mvd mve", "rdx> ") and run("cat mve/in/f.txt", "deep inside\r\n") and wait_for("rdx> ", 5)
              and run("cat mvd/in/f.txt", "no such file") and wait_for("rdx> ", 5)
              and run("mv mve/in/f.txt /", "rdx> ") and run("cat /f.txt", "deep inside\r\n") and wait_for("rdx> ", 5)
              and run("mv mve mve/in/x", "into itself") and wait_for("rdx> ", 5)
              and run("rm -r mve", "rdx> ") and run("rm f.txt", "rdx> "))
        check("rm + ls", run("rm bad.rx", "rdx> ") and run("rm bad2.rx", "rdx> ") and run("ls", "note.txt"))

        # Real PS/2 key presses, including a shifted one, through the keyboard IRQ.
        time.sleep(0.3)
        for key in ["e", "c", "h", "o", "spc", "shift-k", "b", "ret"]:
            mon.sendall(f"sendkey {key}\n".encode())
            time.sleep(0.15)
        check("PS/2 keyboard input", wait_for("Kb\r\n", 5))

        if os.path.exists(SHOT):
            os.remove(SHOT)
        shot_arg = SHOT.replace("\\", "/")
        mon.sendall(f'screendump "{shot_arg}"\n'.encode())
        time.sleep(1.0)
        check("screenshot captured", os.path.exists(SHOT) and os.path.getsize(SHOT) > 1000)
        stop_qemu()

        # ================================================================ second boot
        mark = len(log)
        start_qemu()
        check("reboots to shell prompt", wait_for("rdx> ", 60))
        boot2 = log[mark:]
        restored = re.search(r"(\d+) saved file\(s\) restored", boot2)
        check(f"saved files restored after reboot ({restored.group(1) if restored else 'none'})",
              bool(restored) and int(restored.group(1)) >= 5)
        check("edited file survived the reboot", run("cat note.txt", "Xhello\r\nworld\r\n"))
        check("a directory and its file survived the reboot",
              run("ls saved_dir", "kept.txt\r\n") and wait_for("rdx> ", 5)
              and run("cat saved_dir/kept.txt", "directories persist\r\n") and wait_for("rdx> ", 5))
        check("a link, rights and an owner survived the reboot",
              run("cat saved_link/kept.txt; stat -c '%N %a %u %g' saved_link saved_dir/kept.txt", "directories persist\r\nsaved_link -> saved_dir 777 0 0\r\nsaved_dir/kept.txt 640 5 6\r\n") and wait_for("rdx> ", 5))
        check("program-written file survived (guess.best)", run("cat guess.best", "rdx> ") and "no such file" not in log[mark:])
        check("script survived and still runs", run("rx t.rx", "42 [1, \"two\"]\r\n"))
        check("deleted file stayed deleted", run("cat bad.rx", "no such file"))
        check("a program compiled before the reboot still runs", run("ctest", "CHECKS PASSED", 30) and wait_for("rdx> ", 10))
        check("big file survived intact",
              run("rx", "rx> ") and run('let s = read("big.txt")', "rx> ", 30)
              and run('[len(s), substr(s, 262128, 16)]', '[262144, "0123456789abcdef"]', 30)
              and run("exit()", "rdx> "))
        run("ls -l note.txt", "1 file(s)")
        wait_for("rdx> ", 5)
        after_reboot = re.findall(r"(" + stamp + r")  note\.txt", log[mark:])
        check("modification times survived the reboot", bool(note_time) and after_reboot == note_time[-1:])
        check("a startup.rc written by the user ran at boot",
              run("echo bootvar=$BOOTVAR", "bootvar=set-at-boot\r\n") and wait_for("rdx> ", 5))
        # Break the shell on purpose: a user file named sh.exe hides the real one.
        # init must notice it cannot run, and fall back to the kernel's own
        # rescue shell, from which it can be repaired.
        check("a broken sh.exe drops into the kernel's rescue shell",
              run("write sh.exe this is not a program", "rdx> ") and run("exit", "rescue shell", 15)
              and wait_for("rdx> ", 5) and run("echo rescued", "rescued\r\n") and wait_for("rdx> ", 5))
        check("the rescue shell can repair it",
              run("rm sh.exe", "rdx> ") and run("ls sh.exe", "sh.exe") and wait_for("rdx> ", 5))
        check("the kernel running out of stack is noticed at once, not later",
              run("panic stack", "a kernel thread ran out of stack", 10) and wait_for("System halted", 5))
        stop_qemu()
        mark = len(log)
        start_qemu()
        check("boots again after a panic", wait_for("rdx> ", 60))
        # Power off the proper way: through ACPI. QEMU itself then exits.
        send(b"shutdown\r")
        powered_off = wait_for("ACPI: powering off (S5", 10)
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            powered_off = False
        check("shutdown powers the machine off through ACPI", powered_off)
        stop_qemu()

    if "net" in PARTS:
        # ================================================================ third boot
        # A machine with a USB keyboard on a USB 3 controller and neither of the
        # usual reference clocks (no HPET, no legacy PIT).
        mark = len(log)
        start_qemu("q35,hpet=off,pit=off",
                   ["-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,id=kbd0", "-device", "usb-mouse",
                    "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{FORWARD_PORT}-:8080",
                    "-device", "e1000,netdev=net0",
                    "-audiodev", f"wav,id=snd,path={SOUND}", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd"])
        check("boots without HPET or PIT", wait_for("rdx> ", 60) and "calibrated against the ACPI timer" in log[mark:])
        check(f"all {CPUS} CPU cores start", f" {CPUS} CPU core(s) running" in log[mark:])
        # Check the GUEST's own clock, not host wall-clock: under host CPU load
        # QEMU runs slower than real time, which would wrongly fail a wall-clock
        # test even though the kernel's timer is perfectly accurate.
        def guest_uptime():
            mark = len(log)
            if not (run("uptime", "ticks)") and wait_for("rdx> ", 5)):
                return -1
            return int(re.findall(r"\((\d+) ticks\)", log[mark:])[-1])

        before_ticks = guest_uptime()
        slept = run("sleep 3", "rdx> ", 30)
        after_ticks = guest_uptime()
        elapsed_ticks = after_ticks - before_ticks
        check(f"timer is accurate without HPET or PIT (3 s sleep = {elapsed_ticks} ticks)",
              slept and before_ticks >= 0 and after_ticks >= 0 and 295 <= elapsed_ticks <= 320)

        def keys(sequence):
            for key in sequence:
                mon.sendall(f"sendkey {key}\n".encode())
                time.sleep(0.12)

        # ---- network: address by DHCP, then ping the virtual gateway ----
        check("network adapter found", "Intel Ethernet (device 100e)" in log[mark:])
        time.sleep(1.0)
        check("address obtained by DHCP", run("net", "packets:") and wait_for("rdx> ", 5)
              and "address:  10.0.2.15 (mask 255.255.255.0)" in log[mark:] and "gateway:  10.0.2.2" in log[mark:])
        check("ping gets four replies from the gateway", run("ping 10.0.2.2", "4 sent, 4 received", 15))
        check("an address nobody has is reported unreachable",
              run("ping 10.0.2.77", "4 sent, 0 received", 20) and "no route to 10.0.2.77" in log[mark:])

        # ---- TCP, UDP and name lookup, from programs ----
        check("TCP: fetch a small page from a web server (wget)",
              run(f"wget http://10.0.2.2:{WEB_PORT}/small.txt", "hello from the host\r\n", 20) and wait_for("rdx> ", 10))
        check("TCP: download 190 KiB intact",
              run(f"wget http://10.0.2.2:{WEB_PORT}/big.txt big.txt", f"saved {len(BIG_TEXT)} bytes as big.txt", 60)
              and wait_for("rdx> ", 10)
              and run("wc -l big.txt", "20000 big.txt\r\n") and wait_for("rdx> ", 10)
              and run("tail -1 big.txt", "line 19999\r\n") and wait_for("rdx> ", 10)
              and run("grep -c 7777 big.txt", "2\r\n") and wait_for("rdx> ", 10))
        check("TCP: send through a pipe and read the reply (nc)",
              run(f"echo ping pong | nc 10.0.2.2 {ECHO_PORT}", "you said: ping pong", 20) and wait_for("rdx> ", 10))
        check("TCP: a refused connection is reported, not hung",
              run("wget http://10.0.2.2:1/x", "could not connect", 30) and wait_for("rdx> ", 10))
        shop = test_packages()
        shop = {n: shop[n] for n in ("parrot-2.0.rdxapp", "seeds-1.5.rdxapp", "ticker.rdxapp")}
        SHOP["/index.rdxidx"] = mkpkg.index(shop, KEY_ONE, "The shop")
        SHOP.update({"/" + n: d for n, d in shop.items()})
        port = serve(http.server.ThreadingHTTPServer(("127.0.0.1", 0), ShopHandler))
        check("a package is installed by its address, also one that sends elsewhere",
              run(f"pkg install -y --trust {shop['ticker.rdxapp'][8:40].hex()} http://10.0.2.2:{port}/moved/ticker.rdxapp", "ticker 1.0 is installed", 20) and wait_for("rdx> ", 5))
        check("one is found by name in a source on the network, with what it needs",
              run(f"pkg source add http://10.0.2.2:{port}/; pkg install -y parrot", "parrot 2.0 is installed", 20) and wait_for("rdx> ", 5) and run("parrot; seeds", "parrot 2.0\r\nseeds 1.5\r\n") and wait_for("rdx> ", 5))
        SHOP["/index.rdxidx"] = mkpkg.index({}, KEY_ONE, "The shop", 1)
        check("an older list is not taken for the newest", run("pkg search parrot", "older than", 20) and wait_for("rdx> ", 5))
        run("pkg remove -y parrot seeds ticker; rm -r /Apps", "rdx> ")
        check("UDP: send a packet and get the reply",
              run(f"udpsend 10.0.2.2 {UDP_PORT} hello there", "replied (17 bytes): echo: hello there", 20)
              and wait_for("rdx> ", 10))
        browse_mark = len(log)
        # The browser's window: a bookmark, the pages visited, the tabs of last time.
        big, small = f"http://10.0.2.2:{WEB_PORT}/dir/page.html", f"http://10.0.2.2:{WEB_PORT}/small.txt"
        run(f'desktop "browser {big}"', "desktop: running on a", 15)
        time.sleep(4.0)
        tap("ctrl-d")
        tap("ctrl-t")
        time.sleep(1.0)                     # (this key and the text come in by different ways)
        type_keys(small + "\r")
        time.sleep(4.5)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("the browser keeps bookmarks, and the pages visited",
              run("cat /.browser/bookmarks", f"{big}\tHost page\r\n") and wait_for("rdx> ", 5)
              and run("cut -f2,3 /.browser/history", f"1\t{big}\r\n1\t{small}\r\n") and wait_for("rdx> ", 5))
        check("and which tabs were open", run("cat /.browser/tabs*", f"{big}\tHost page\r\n*{small}\t") and wait_for("rdx> ", 5))
        run("mv /.browser/tabs* /t.txt; sed -i 's/^\\*//; 1s/^/*/' /t.txt; cat /t.txt", f"*{big}")
        wait_for("rdx> ", 5)
        run('desktop "browser --tabs=/t.txt"', "desktop: running on a", 15)
        time.sleep(4.0)
        tap("ctrl-tab")
        time.sleep(5.0)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        check("tabs come back, each page when it is looked at",
              run("cut -f2,3 /.browser/history", f"2\t{big}\r\n2\t{small}\r\n") and wait_for("rdx> ", 5))
        # A private window leaves nothing behind: no visit, no tabs, no cookies, no stored page.
        def left_behind():
            at = len(log)
            run("ls -aR /.browser; cat /.browser/history /browser.cookies; echo 'THE' END", "THE END\r\n", 10)
            wait_for("rdx> ", 5)
            return log[at:]
        run("rm -f /browser.cookies; echo none > /browser.cookies", "rdx> ")
        before = left_behind()
        asked = len(FORUM_ASKED)
        run(f'desktop "browser --private http://10.0.2.2:{FORUM_PORT}/forum/start"', "desktop: running on a", 15)
        time.sleep(4.0)
        tap("ctrl-t")
        time.sleep(1.0)
        type_keys(f"http://10.0.2.2:{FORUM_PORT}/forum/\r")
        time.sleep(3.0)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        cookies = [c for path, c in FORUM_ASKED[asked:] if path == "/forum/"]
        check("a private window leaves nothing behind, and its tabs share their cookies",
              left_behind() == before and len(cookies) >= 2 and "s3cret" in cookies[-1])
        run("rm -f /browser.cookies", "rdx> ")
        # Each tab is a program of its own: one crashes and one hangs, the others go on.
        run("rm -f /.browser/bookmarks /.browser/tabs*", "rdx> ")
        run(f'desktop "browser {big}"', "desktop: running on a", 15)
        time.sleep(4.0)
        at = len(log)
        tap("ctrl-t")
        time.sleep(1.5)
        type_keys("rdx:crash\r")
        crashed = wait_for("crashed in user mode", 10)
        time.sleep(3.0)
        tap("ctrl-l")                       # (it says so, and can be used)
        time.sleep(0.5)
        type_keys(small + "\r")
        time.sleep(3.0)
        tap("ctrl-t")
        time.sleep(1.5)
        type_keys("rdx:hang\r")
        time.sleep(1.0)
        tap("ctrl-1")
        time.sleep(1.0)
        tap("ctrl-d")                       # (the first page still answers)
        time.sleep(0.5)
        tap("ctrl-3")
        time.sleep(0.5)
        type_keys("x")
        time.sleep(7.5)                     # ("This page does not answer")
        tap("ctrl-w")
        time.sleep(1.5)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        check("a tab that crashes or hangs leaves the browser and the other tabs alone",
              wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5) and crashed and log[at:].count("crashed in user mode") == 1
              and run("cat /.browser/tabs", f"{big}\tHost page\r\n*{small}\t") and wait_for("rdx> ", 5)
              and run("cat /.browser/bookmarks", f"{big}\tHost page\r\n") and wait_for("rdx> ", 5)
              and run("ps", "sh.exe") and wait_for("rdx> ", 5) and "browser.exe" not in log[log.rindex(" PID  TID"):])
        run("rm -r /.browser", "rdx> ")
        # Tabs have one jar of cookies, and a download goes on when its tab is closed.
        pages = f"http://10.0.2.2:{PAGES_PORT}"
        run("rm -rf /.browser /.browser.cookies /browser.cookies /Downloads", "rdx> ")
        run(f'desktop "browser {pages}/jar.html"', "desktop: running on a", 15)
        time.sleep(3.0)
        tap("ctrl-t")
        time.sleep(1.5)
        type_keys(f"{pages}/jar.html?2\r")
        time.sleep(2.0)
        tap("ctrl-t")
        time.sleep(1.5)
        type_keys(f"{pages}/slow.html\r")
        until = time.time() + 15
        while "/slow.bin" not in ASKED_AT and time.time() < until: # (the download takes five seconds from here)
            time.sleep(0.05)
        time.sleep(1.0)
        closed_at = time.time()
        tap("ctrl-w")
        time.sleep(6.5)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        there = check("tabs share their cookies; a closed tab's download comes nevertheless",
              wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5)
              and run("cut -f2 /.browser/tabs", "jar empty visible\r\njar seen=yes visible\r\n") and wait_for("rdx> ", 5)
              and run("wc -c /Downloads/slow.bin", "200000") and wait_for("rdx> ", 5)
              and run("cat /Downloads/made.txt; echo", "made here\r\n") and wait_for("rdx> ", 5))
        if not there:
            print("asked for:", {a: round(at - closed_at, 2) for a, at in ASKED_AT.items() if "slow" in a}, "seconds after closing")
            run("ls -l /Downloads; dmesg | tail -5; ps", "ps.exe")
            print(log[-1500:])
        run("rm -rf /.browser /Downloads", "rdx> ")
        # a script that runs for a minute (it is stopped after 8 s): an address typed meanwhile is gone to
        run(f'desktop "browser http://10.0.2.2:{PAGES_PORT}/busy.html?60000"', "desktop: running on a", 15)
        until = time.time() + 20
        while "/busy.html?60000" not in ASKED_AT and time.time() < until:
            time.sleep(0.05)
        time.sleep(2.0)
        tap("ctrl-l")
        time.sleep(0.5)
        type_keys(f"http://10.0.2.2:{PAGES_PORT}/holes.html?next\r")
        until = time.time() + 12
        while "/holes.html?next" not in ASKED_AT and time.time() < until:
            time.sleep(0.05)
        left = ASKED_AT.get("/holes.html?next", 1e12) - ASKED_AT.get("/busy.html?60000", 0)
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        # A login is offered to be kept, and filled in the next time.
        page = f"http://10.0.2.2:{PAGES_PORT}/login.html"
        run("rm /.vault", "rdx> ")
        run(f'desktop "browser {page}"', "desktop: running on a", 15)
        time.sleep(5.0)
        tap("tab")
        type_keys("alice\t")
        type_keys("open sesame 7\r")
        time.sleep(3.0)
        first = "/loggedin.html?user=alice&pw=open+sesame+7" in ASKED_AT
        type_keys("\r")                     # Keep it
        time.sleep(1.0)
        for _ in range(2):                  # (a master password, twice)
            type_keys("five wet horses sing\r")
            time.sleep(1.5)
        time.sleep(3.0)
        ASKED_AT.pop("/loggedin.html?user=alice&pw=open+sesame+7", None)
        tap("ctrl-l")
        time.sleep(0.5)
        type_keys(page + "?2\r")
        time.sleep(4.0)
        tap("ctrl-shift-l")
        time.sleep(1.5)
        type_keys("\r")
        time.sleep(3.0)
        again = "/loggedin.html?user=alice&pw=open+sesame+7" in ASKED_AT
        tap("meta_l")
        time.sleep(0.5)
        type_keys("log out\r")
        wait_for("desktop: logged out", 10)
        wait_for("rdx> ", 5)
        send(b"passwords --get 10.0.2.2 alice\r")
        asked = wait_for("Master password: ", 5)  # (logging out has locked them)
        send(b"five wet horses sing\r")
        check(f"the browser keeps a login and fills it in again ({first}, {again}, {asked})", first and again and asked and wait_for("open sesame 7\r\n", 10) and wait_for("rdx> ", 5))
        run("passwords --lock; rm /.vault", "rdx> ")
        run("rm -r /.browser", "rdx> ")
        check(f"while a script runs the window takes an address and leaves the page (after {left:.1f} s, not 8)", 2 < left < 7.5)
        ok = run(f"netbench 10.0.2.2 {WEB_PORT} /small.txt /big.txt", "KB/s", 60) and wait_for("rdx> ", 5)
        each = re.findall(r"a small page: (\d+) us each", log)
        check(f"the network card says when something came ({each[-1] if each else '?'} us for a small page)",
              ok and bool(each) and int(each[-1]) < 9000)
        check("the browser fetches a page over HTTP, following a redirect",
              run(f"browser --dump http://10.0.2.2:{WEB_PORT}/old", "Links:", 30) and wait_for("rdx> ", 10)
              and "Title: Host page" in log[browse_mark:] and "Served by the host" in log[browse_mark:])
        page_text = log[browse_mark:]
        check("it decodes the page, runs its script (document.write) and shows no code or styles",
              "Fish & chips - cafe bold" in page_text and "written by a script" in page_text
              and "document.write" not in page_text and "color:red" not in page_text)
        check("relative links are made absolute against the redirected address",
              f"1. http://10.0.2.2:{WEB_PORT}/dir/other.html" in page_text
              and f"2. http://10.0.2.2:{WEB_PORT}/top.html" in page_text)
        forum = f"http://10.0.2.2:{FORUM_PORT}/forum"
        mark = len(log)
        check("a forum login: a POST sets cookies on its redirect, a meta refresh follows, HttpOnly is hidden from scripts",
              run(f"browser --dump {forum}/start", "Connection:", 40) and wait_for("rdx> ", 10)
              and "Title: Welcome back, alice | js sees: prefs=dark" in log[mark:] and "(prefs=dark)" in log[mark:])
        mark = len(log)
        check("cookies with an expiry date outlast the browser, session ones do not",
              run(f"browser --dump {forum}/", "Connection:", 30) and wait_for("rdx> ", 10)
              and "Title: Hello guest | js sees: prefs=dark" in log[mark:]
              and run("cat browser.cookies", "prefs\tdark") and wait_for("rdx> ", 10) and "s3cret" not in log[mark:])
        mark = len(log)
        check("a 307 redirect repeats the POST; requests to one server share a kept-open connection",
              run(f"browser --dump {forum}/t307", "Connection:", 30) and wait_for("rdx> ", 10)
              and "Title: POST x=1" in log[mark:] and len(FORUM_CONNECTIONS) == 1)
        pages = f"http://10.0.2.2:{PAGES_PORT}"

        def page_says(name, what, before=""):
            """Does a page that checks itself say all is well?"""
            begin = len(log)
            ok = (not before or run(f"set {before}", "rdx> ")) and run(f"browser --dump {pages}/{name}", "Connection:", 60) and wait_for("rdx> ", 20)
            if before:
                run("unset " + before.split("=")[0], "rdx> ")
            return ok and what in log[begin:]

        check("canvas: shapes, colours, text, pictures, pixels, files, frames", page_says("canvas.html", "all canvas checks passed"))
        check("WebGL: shaders, textures, framebuffers, instances, feedback, lost contexts", page_says("webgl.html", "All 39 checks of WebGL are right."))
        check("WebAssembly: modules, calls both ways, memories, tables, errors, streams", page_says("wasm.html", "all WebAssembly checks passed"))
        check("numbers to the last bit, typed arrays, JSON to the letter", page_says("numbers.html", "all number checks passed"))
        check("custom elements, shadow trees, templates, MutationObserver", page_says("elements.html", "all element checks passed"))
        check("layers: z-index, fixed and sticky, scrolling boxes, flex columns, what is under a point",
              page_says("layers.html", "all layer checks passed"))
        check("style sheets that come, change and go: only what they apply to is worked out again, and right",
              page_says("sheets.html", "all sheet checks passed", "CSS_CHECK=1") and not re.search(r"\[css-check\].* [1-9]\d* wrong", log[-60000:]))
        run("rm -rf ~/.browser/storage ~/.browser/sites", "rdx> ", 5)
        visits = [page_says("storage.html", f"storage right, visit {n}, cookie yes") for n in (1, 2, 3)]
        # Cookies and storage only until the browser closes, none at all; no scripts.
        run("mkdir -p ~/.browser; echo '0 0 1 10.0.2.2' > ~/.browser/sites", "rdx> ", 5)
        visits += [page_says("storage.html", "storage right, visit 1, cookie yes")]
        run("echo '0 0 2 10.0.2.2' > ~/.browser/sites", "rdx> ", 5)
        visits += [page_says("storage.html", "storage right, visit 1, cookie no")]
        run("echo '1 1 0 10.0.2.2' > ~/.browser/sites", "rdx> ", 5)
        visits += [page_says("storage.html", "no scripts here")]
        run("rm ~/.browser/sites", "rdx> ", 5)
        visits += [page_says("storage.html", "storage right, visit 4, cookie yes")]
        check(f"what sites store lasts, and each site may do what its settings say ({visits})", all(visits))
        check("a class, place or :has() far above changes: what depends on it is worked out again, and right",
              page_says("restyle.html", "75 of 75 right", "CSS_CHECK=1") and not re.search(r"\[css-check\].* [1-9]\d* wrong", log[-60000:]))
        check("WebP pictures (lossy, lossless, transparent) and pictures scripts make outside the page", page_says("webp.html", "all webp checks passed", "BROWSER_IMAGES=1"))
        check("pictures, style sheets and fonts come behind the page's back: each asked for once, load events, loading=lazy",
              page_says(f"coming.html?{NET_PORT}", "all coming checks passed", "BROWSER_IMAGES=2"))
        check("requests sent on to elsewhere get there while the page works out addresses of its own; addresses of any length",
              page_says(f"sentonto.html?{NET_PORT}", "all addresses right"))
        check("odd input does not break a page", page_says("odd.html", "nothing odd breaks the page"))
        check("a page can send itself to an address of 1800 letters", page_says("long.html", "the long address is whole"))
        check("a page that cannot be opened shows its address as text, whatever is in it",
              run("browser --dump 'http://10.0.2.2:1/<b>x</b><script>document.title=1</script>'", "Address: http://10.0.2.2:1/<b>x</b><script>", 60) and wait_for("rdx> ", 5))
        check("documents made by scripts are real ones; performance.mark and measure", page_says("docimpl.html", "all document checks passed"))
        check("aspect-ratio: boxes, pictures and frames get the side that is not given", page_says("aspect.html", "all shape checks passed"))
        check("array holes as in the standard; bound constructors", page_says("holes.html", "holes ok") and page_says("bind.html", "bind ok"))
        check("fetch and XMLHttpRequest in the background: CORS, preflights, credentials, abort, streams, script order",
              page_says(f"net.html?{NET_PORT}", "all network checks passed", "BROWSER_WAIT=30000"))
        check("WebSocket and EventSource: messages both ways, pieces, long ones, closing, broken rules, protocols",
              page_says(f"socket.html?10.0.2.2:{SOCKET_PORT}", "All 35 checks of WebSocket are right.", "BROWSER_WAIT=30000"))
        mark_ws = len(log)
        check("ws: a message to a server and its answer, also encrypted",
              run(f"ws -n 1 ws://10.0.2.2:{SOCKET_PORT}/echo 'there and back'", "connected", 20) and wait_for("rdx> ", 10) and "\nthere and back" in log[mark_ws:].replace("\r", "")
              and run(f"ws -n 9 ws://10.0.2.2:{SOCKET_PORT}/no x", "the server answered 403", 20) and wait_for("rdx> ", 10)
              and (not SOCKET_TLS_PORT or run(f"ws -q -n 1 wss://10.0.2.2:{SOCKET_TLS_PORT}/echo 'under lock and key'", "\nunder lock and key", 30) and wait_for("rdx> ", 10)))
        check("the cache on the disk: how long, asked whether still right, no-store, Vary; it outlasts the browser",
              page_says(f"cache.html?{NET_PORT}", "all cache checks passed", "BROWSER_WAIT=30000")
              and page_says(f"cache.html?{NET_PORT}", "from before: 1 of 1,0", "BROWSER_WAIT=30000"))
        check("a picture whose connection breaks is asked for once more",
              run("set BROWSER_IMAGES=1", "rdx> ") and run(f"browser --dump http://10.0.2.2:{WEB_PORT}/pictures.html", "PICTURES", 30)
              and wait_for("rdx> ", 20) and run("unset BROWSER_IMAGES", "rdx> ") and FLAKY == {"/flaky1.png": 2, "/flaky2.png": 2})
        if HTTPS_PORT:
            mark_tls = len(log)
            check("https: the browser fetches a page over TLS 1.3 (redirect included)",
                  run(f"browser --dump https://10.0.2.2:{HTTPS_PORT}/old", "Links:", 30) and wait_for("rdx> ", 10)
                  and "Served by the host" in log[mark_tls:] and "encrypted (TLS 1.3" in log[mark_tls:]
                  and "identity verified by RDX Test RSA Authority" in log[mark_tls:]
                  and f"1. https://10.0.2.2:{HTTPS_PORT}/dir/other.html" in log[mark_tls:])
            mark_tls = len(log)
            check("https: an EC certificate through an intermediate authority is verified (ECDSA)",
                  run(f"wget https://10.0.2.2:{HTTPS_EC_PORT}/big.txt ec.txt", "saved", 30) and wait_for("rdx> ", 10)
                  and "identity verified by RDX Test Intermediate" in log[mark_tls:])
            retry_ok = True
            for port in (HTTPS_P256_PORT, HTTPS_P384_PORT):
                mark_tls = len(log)
                retry_ok = retry_ok and run(f"wget https://10.0.2.2:{port}/big.txt retry.txt", "saved", 30) \
                    and wait_for("rdx> ", 10) and "encrypted (TLS 1.3" in log[mark_tls:] \
                    and "identity verified by" in log[mark_tls:] and f"saved {len(BIG_TEXT)} bytes" in log[mark_tls:]
            check("https: servers that want a P-256 or P-384 key instead get one (HelloRetryRequest)", retry_ok)
            tls12_ok = True
            for port, cipher, name, who in [(HTTPS_12_PORT, "aes", "AES-128-GCM", "RDX Test RSA Authority"),
                                            (HTTPS_12_EC_PORT, "chacha", "ChaCha20-Poly1305", "RDX Test Intermediate")]:
                mark_tls = len(log)
                tls12_ok = tls12_ok and run(f"set TLS_CIPHERS={cipher}", "rdx> ") \
                    and run(f"wget https://10.0.2.2:{port}/big.txt t12.txt", "saved", 60) and wait_for("rdx> ", 10) \
                    and f"TLS 1.2, {name}), identity verified by {who}" in log[mark_tls:] \
                    and f"saved {len(BIG_TEXT)} bytes" in log[mark_tls:] \
                    and run("tail -1 t12.txt", "line 19999\r\n") and wait_for("rdx> ", 10)
            run("unset TLS_CIPHERS", "rdx> ")
            check("TLS 1.2: RSA and ECDSA servers, AES-GCM and ChaCha20, verified, downloads intact", tls12_ok)
            mark_tls = len(log)
            check("https: a self-signed certificate is refused, and the browser explains",
                  run(f"wget https://10.0.2.2:{HTTPS_BAD_PORT}/big.txt bad.txt", "untrusted certificate: the certificate is self-signed", 30)
                  and wait_for("rdx> ", 10)
                  and run(f"browser --dump https://10.0.2.2:{HTTPS_BAD_PORT}/", "Go on anyway (not safe)", 30)
                  and wait_for("rdx> ", 10))
            mark_tls = len(log)
            check("TLS_INSECURE=1 connects anyway, and says the identity is not verified",
                  run("set TLS_INSECURE=1", "rdx> ")
                  and run(f"wget https://10.0.2.2:{HTTPS_BAD_PORT}/big.txt bad.txt", "saved", 30) and wait_for("rdx> ", 10)
                  and "site identity NOT verified: the certificate is self-signed" in log[mark_tls:]
                  and run("unset TLS_INSECURE", "rdx> "))
            for cipher, name in [("aes", "AES-128-GCM"), ("chacha", "ChaCha20-Poly1305")]:
                mark_tls = len(log)
                check(f"https with {name}: a 190 KiB download arrives intact",
                      run(f"set TLS_CIPHERS={cipher}", "rdx> ")
                      and run(f"wget https://10.0.2.2:{HTTPS_PORT}/big.txt big2.txt", "saved", 60) and wait_for("rdx> ", 10)
                      and name in log[mark_tls:] and f"saved {len(BIG_TEXT)} bytes" in log[mark_tls:]
                      and run("tail -1 big2.txt", "line 19999\r\n") and wait_for("rdx> ", 10))
            run("unset TLS_CIPHERS", "rdx> ")
        else:
            print("SKIP  https against a local server (openssl not found)")
        check("404 from the server is reported",
              run(f"wget http://10.0.2.2:{WEB_PORT}/missing out.txt", "404", 20) and wait_for("rdx> ", 10))

        # RDX as the server: start its web server and connect in from this PC.
        send(b"httpd\r")
        serving = wait_for("serving files at http://10.0.2.15:8080/", 10)

        def fetch(path):
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{FORWARD_PORT}{path}", timeout=30) as response:
                    return response.read()
            except Exception as error:  # noqa: BLE001
                return repr(error).encode()

        check("TCP server: RDX accepts a connection and serves a file",
              serving and b"Welcome to RDX" in fetch("/readme.txt"))
        check("TCP server: RDX sends 190 KiB intact", fetch("/big.txt") == BIG_TEXT)
        check("TCP server: file listing and 404", b"hello.exe" in fetch("/") and b"404" in fetch("/nope"))
        check("TCP server: several connections one after another",
              all(b"Welcome to RDX" in fetch("/readme.txt") for _ in range(5)))
        send(b"\x03")
        stop_mark = len(log)
        check("the server shuts down cleanly on Ctrl+C",
              wait_for("httpd: shutting down", 10) and wait_for("rdx> ", 10) and "was terminated" not in log[stop_mark:])
        time.sleep(3.5)  # (what is over is remembered for two seconds)
        run("net", "packets:")
        wait_for("rdx> ", 5)
        check("no sockets left open afterwards", "socket:" not in log[log.rindex("adapter:"):])

        # Name lookup needs a real DNS server, i.e. this PC being online.
        check("name lookup of a literal address", run("nslookup 10.0.2.2", "10.0.2.2 has address 10.0.2.2")
              and wait_for("rdx> ", 10))
        lookup_mark = len(log)
        run("nslookup example.com", "example.com", 15)
        wait_for("rdx> ", 10)
        if "example.com has address" in log[lookup_mark:]:
            check("name lookup over DNS (example.com)", True)
            check("fetch a real web page by name",
                  run("wget http://example.com/", "Example Domain", 30) and wait_for("rdx> ", 15))
            check("fetch a real web page over https",
                  run("browser --dump https://example.com/", "Title: Example Domain", 30) and wait_for("rdx> ", 15))
        else:
            print("SKIP  name lookup over DNS (this PC appears to be offline)")

        # ---- the Control panel's kernel side: devices, settings, a fixed address ----
        mark = len(log)
        check("lspci lists the devices and the drivers RDX runs them with",
              run("lspci", "e1000") and wait_for("rdx> ", 5) and "SATA controller" in log[mark:] and "xhci" in log[mark:])
        mark = len(log)
        check("/proc/settings lists the settings and refuses a wrong value",
              run("cat /proc/settings", "net.mode=dhcp") and wait_for("rdx> ", 5)
              and run("write /proc/settings net.mode=bogus", "dhcp or fixed") and wait_for("rdx> ", 5)
              and run("write /proc/settings no.such=1", "no setting by that name") and wait_for("rdx> ", 5))
        mark = len(log)
        # (The kernel's message may come before or after the prompt, hence the echo.)
        check("a fixed address set through /proc/settings is used, then DHCP again",
              run("write /proc/settings net.address=10.0.2.77", "rdx> ")
              and run("write /proc/settings net.mode=fixed", "fixed address 10.0.2.77", 10) and run("echo synced", "synced\r\n") and wait_for("rdx> ", 5)
              and run("cat /proc/netinfo", "mode=fixed") and wait_for("rdx> ", 5)
              and "address=10.0.2.77" in log[mark:]
              and run("ping 10.0.2.2", "4 sent, 4 received", 15) and wait_for("rdx> ", 5)
              and run("cat /system.cfg", "net.mode=fixed") and wait_for("rdx> ", 5)
              and run("write /proc/settings net.mode=dhcp", "address 10.0.2.15 via DHCP", 20) and run("echo synced", "synced\r\n") and wait_for("rdx> ", 5)
              and run("cat /proc/netinfo", "mode=dhcp") and wait_for("rdx> ", 5))
        mark = len(log)
        check("key repeat and pointer speed are settings, checked and kept",
              run("write /proc/settings input.repeat_delay=5", "200 to 1000") and wait_for("rdx> ", 5)
              and run("write /proc/settings input.repeat_rate=12", "rdx> ")
              and run("write /proc/settings input.pointer_speed=150", "rdx> ")
              and run("cat /proc/settings", "input.pointer_speed=150") and wait_for("rdx> ", 5)
              and "input.repeat_rate=12" in log[mark:]
              and run("cat /system.cfg", "input.repeat_rate=12") and wait_for("rdx> ", 5))
        mark = len(log)
        check("the time zone moves the time date shows, not UTC",
              run("write /proc/settings clock.zone=90", "rdx> ")
              and run("date", "UTC+01:30") and wait_for("rdx> ", 5)
              and run("date -u", " UTC\r\n") and wait_for("rdx> ", 5)
              and run("write /proc/settings clock.zone=900", "-720 to 840") and wait_for("rdx> ", 5))
        mark = len(log)
        check("timesync sets the clock from a time server (NTP)",
              run(f"timesync 10.0.2.2:{NTP_PORT}", "timesync: 2030-01-01 01:30:", 30) and wait_for("rdx> ", 5)
              and run("date -u", "2030-01-01 00:00:") and wait_for("rdx> ", 5)
              and run("timesync 10.0.2.2:1", "did not answer", 30) and wait_for("rdx> ", 5))
        mark = len(log)
        check("/proc/disks says what is on each disk; keyboard layouts are a setting",
              run("cat /proc/disks", "RDX disk") and wait_for("rdx> ", 5)
              and "in use" in log[mark:] and "MBR, 1 partition(s): FAT" in log[mark:]
              and run("write /proc/settings input.layout=qwerty", "there is no such keyboard layout") and wait_for("rdx> ", 5)
              and run("write /proc/settings input.layout=de", "rdx> ")
              and run("cat /proc/settings", "input.layout=de") and wait_for("rdx> ", 5)
              and run("write /proc/settings input.layout=us", "rdx> ")
              and run("write /proc/settings disk.eject=1", "no USB disk is in use") and wait_for("rdx> ", 5))
        check("other keyboard layouts on a USB keyboard: letters, dead keys, AltGr, Super+Space", layouts_typed())
        mark = len(log)
        check("display modes are listed; a mode for the next boot is checked and kept",
              run("cat /proc/displaymodes", "current") and wait_for("rdx> ", 5)
              and "640x480" in log[mark:]
              and run("write /proc/settings display.mode=123x45", "auto or one of /proc/displaymodes") and wait_for("rdx> ", 5)
              and run("write /proc/settings display.mode=800x600", "rdx> ")
              and run("cat /proc/settings", "display.mode=800x600") and wait_for("rdx> ", 5)
              and b"display=800x600\n" in open(DISK, "rb").read(512)
              and run("write /proc/settings display.mode=auto", "rdx> "))
        mark = len(log)
        check("the kernel log keeps start-up, network and crash reports (dmesg)",
              run("dmesg filesystem", "[ ok ] filesystem") and wait_for("rdx> ", 5)
              and run("dmesg net]", "[net] address 10.0.2.15 via DHCP") and wait_for("rdx> ", 5)
              and run("evil", "crashed in user mode") and wait_for("rdx> ", 10)
              and run("dmesg crash", "[crash] task") and wait_for("rdx> ", 5))
        # Back to the real time and settings, for what comes after.
        run(f"write /proc/settings clock.set={int(time.time())}", "rdx> ")
        run("write /proc/settings clock.zone=0", "rdx> ")
        run("write /proc/settings input.repeat_rate=25", "rdx> ")
        run("write /proc/settings input.pointer_speed=100", "rdx> ")

        # ---- multi-core: threads in parallel, and everything else still right ----
        count = 50000 * max(2, int(CPUS))
        threads_ok = run("threads", f"shared counter: {count} (expected {count}) OK", 60) and wait_for("rdx> ", 10)
        speedup = re.findall(r"speed-up: ([\d.]+)x", log[mark:])
        check(f"threads run in parallel on {CPUS} cores (speed-up {speedup[-1] if speedup else '?'}x)",
              threads_ok and bool(speedup) and float(speedup[-1]) >= (2.0 if int(CPUS) >= 4 else 0.7))
        check("many threads on few cores still give the right answer",
              run("threads 16", "shared counter: 800000 (expected 800000) OK", 60) and "MISMATCH" not in log
              and wait_for("rdx> ", 10))
        check("compiler and its test suite work on 4 cores",
              run("c-comp ctest.c", "ctest.exe:", 60) and wait_for("rdx> ", 10)
              and run("ctest", "CHECKS PASSED", 30) and wait_for("rdx> ", 10))
        check("pipelines and shared memory on 4 cores",
              run("seq 3000 | sort -rn | head -1", "3000\r\n", 30) and wait_for("rdx> ", 10)
              and run("yes | head -500 | wc -l", "500\r\n", 30) and wait_for("rdx> ", 10)
              and run("shmdemo", "shared sum = 396 (expected 396)") and wait_for("rdx> ", 10))
        check("kernel tasks and a crashing program on 4 cores",
              run("spawn 6", "tick 5 of 5", 20) and run("evil", "crashed in user mode") and wait_for("rdx> ", 10)
              and run("rx demo", "checksum 599994", 60) and wait_for("rdx> ", 10))
        time.sleep(6)  # let the remaining workers finish
        run("ps", "sh.exe")
        check("no tasks left over afterwards", "worker" not in log[log.rindex(" PID  TID"):])

        time.sleep(1.5)  # the USB driver finds the keyboard in the background
        check("USB keyboard detected", run("usb", "keyboard ready"))
        check("USB mouse detected", run("usb", "mouse ready") and wait_for("rdx> ", 5))
        send(b"paint\r")
        time.sleep(1.5)
        for command in ["mouse_move 100 50", "mouse_button 1", "mouse_move 60 60", "mouse_move 60 60", "mouse_button 0"]:
            mon.sendall(command.encode() + b"\n")
            time.sleep(0.08)
        time.sleep(0.5)
        send(b"q")
        check("the USB mouse draws in paint",
              wait_for("paint: 1 stroke(s)", 10) and wait_for("pointer ended at 860,570", 5)
              and wait_for("rdx> ", 5))
        keys(["e", "c", "h", "o", "spc", "shift-u", "s", "b", "minus", "shift-1", "ret"])
        check("USB keyboard types (with shift)", wait_for("Usb-!\r\n", 5))
        # Left arrow then typing inserts nothing special in the shell, so test the
        # navigation keys where they matter: in the editor.
        send(b"edit usb.txt\r")
        time.sleep(1.0)
        keys(["b", "left", "a", "end", "c", "ctrl-s", "ctrl-q"])
        check("USB arrow keys and Ctrl work in the editor", wait_for("rdx> ", 10) and run("cat usb.txt", "abc\r\n"))

        # Pull the keyboard out and plug a different one in, while running.
        mon.sendall(b"device_del kbd0\n")
        time.sleep(2.0)
        check("unplugging is noticed", run("usb", "unplugged"))
        mon.sendall(b"device_add usb-kbd,id=kbd1,bus=xhci.0\n")
        time.sleep(3.0)
        keys(["e", "c", "h", "o", "spc", "shift-p", "l", "u", "g", "ret"])
        check("a keyboard plugged in later works", wait_for("Plug\r\n", 5))
        check("blocking wake-ups across 4 cores",
              run("pingpong 2000", "round trips in", 30) and wait_for("rdx> ", 10)
              and int(re.findall(r"\((\d+) microseconds each\)", log)[-1]) < 3000)
        # ---- sound: a tone, and what the card made of it ----
        check("the sound card is found", run("cat /proc/sound", "Intel HD Audio, codec") and wait_for("rdx> ", 5))
        check("volume sets the volume", run("volume 100", "volume 100%") and wait_for("rdx> ", 5)
              and run("cat /proc/settings", "sound.volume=100") and wait_for("rdx> ", 5))
        check("play plays a tone, for as long as it lasts", run("play -tone 440 1000", "rdx> ", 15) and "no sound" not in log[-200:])
        # Every program has a volume of its own, and what is played can be
        # recorded: at half volume a quarter as strong (12,000 of 32,768 is 36 %).
        run("play -tone 440 6000 &", "rdx> ")
        time.sleep(0.7)
        check("what is played can be recorded, and a program has its own volume",
              run("recorder --seconds 1 --playing /p.flac", "1.0 seconds, at most 36% loud") and wait_for("rdx> ", 5)
              and run("volume play 50", "volume of play 50%") and wait_for("rdx> ", 5)
              and run("recorder --seconds 1 --playing /p.wav", "1.0 seconds, at most 9% loud") and wait_for("rdx> ", 5)
              and run("cat /proc/sound", "program\tplay\t50\t0") and wait_for("rdx> ", 5)
              and run("cat /proc/settings", "sound.programs=play:50") and wait_for("rdx> ", 5)
              and run("play -check /p.flac /p.wav", "48000 samples") and wait_for("48000 samples", 5) and wait_for("rdx> ", 5) and log[mark:].count("all right") >= 2)
        run("volume play 100; rm /p.flac /p.wav", "rdx> ")
        wait_for("rdx> ", 8)
        check("without a microphone the recorder says so", run("recorder --seconds 1 /m.flac", "RDX finds no microphone") and wait_for("rdx> ", 5))
        time.sleep(3)
        run("play -tone 440 1000", "rdx> ", 15)  # (listened to below, once the machine is off)
        # Restart through ACPI. QEMU was started with -no-reboot, so it exits
        # instead of actually booting again.
        send(b"reboot\r")
        restarted = wait_for("ACPI: restarting through the reset register", 10)
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            restarted = False
        check("reboot restarts the machine through ACPI", restarted)
        # What the card made of the tone (the recording is complete once QEMU is gone).
        stop_qemu()
        with open(SOUND, "rb") as f:
            data = f.read()
        data = data[data.find(b"data") + 8:]
        left = [int.from_bytes(data[k:k + 2], "little", signed=True) for k in range(0, len(data) - 3, 4)]
        heard = [k for k, v in enumerate(left) if abs(v) > 200]
        # (The last sound there: a notification before it has made one, too.)
        begins = [b for a, b in zip([-99999] + heard, heard) if b - a > 11025]
        tone = left[begins[-1]:heard[-1] + 1] if heard else []
        pitch = sum(1 for a, b in zip(tone, tone[1:]) if a < 0 <= b) * 44100 / max(len(tone), 1)
        check(f"it sounded right: {pitch:.0f} Hz for {len(tone) / 44100:.2f} s", 425 < pitch < 455 and 0.9 < len(tone) / 44100 < 1.15)

    if "inputs" in PARTS:
        # ================================================================ a microphone
        # A pretend one: QEMU's sound library reads what it "hears" from a file.
        heard_from = os.path.join(ROOT, "build", f"heard{TAG}.raw")
        with open(heard_from, "wb") as f:
            wave = array.array("h", (int(10000 * math.sin(2 * math.pi * 600 * k / 44100)) for k in range(441) for _ in range(2)))
            f.write(wave.tobytes() * 6000)
        os.environ.update(SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILEIN=heard_from, SDL_DISKAUDIOFILE=os.devnull)
        start_qemu(extra=["-audiodev", "sdl,id=snd,in.frequency=44100,out.frequency=44100", "-device", "ich9-intel-hda", "-device", "hda-duplex,audiodev=snd"])
        wait_for("rdx> ", 60)
        mark = len(log)
        check("the microphone is found and recorded",
              run("cat /proc/sound", "1 output(s), microphone") and wait_for("microphone\ton", 5) and wait_for("rdx> ", 5)
              and run("recorder --seconds 2 /m.flac", "2.0 seconds, at most 30% loud", 20) and wait_for("rdx> ", 5)
              and run("play -check /m.flac", "96000 samples") and wait_for("all right", 5) and wait_for("rdx> ", 5))
        check("switched off, programs hear nothing",
              run("setting sound.microphone=0; recorder --seconds 1 /m.flac; setting sound.microphone=1", "1.0 seconds, at most 0% loud", 20) and wait_for("rdx> ", 5))
        run("recorder --seconds 9 /m.flac &", "rdx> ")
        time.sleep(1)
        check("who records is to be seen", run("cat /proc/sound", "recording\trecorder\tmicrophone") and wait_for("rdx> ", 5)
              and run("pkill recorder; sleep 2; cat /proc/sound", "microphone\ton") and wait_for("rdx> ", 5) and "recording" not in log[log.rindex("microphone\ton"):])
        stop_qemu()
        os.remove(heard_from)

    if "usb" in PARTS:
        # ================================================================ USB storage
        # No SATA disk this time: files are saved to a USB flash drive instead,
        # and must still be there after a reboot.
        usb_image = os.path.join(ROOT, "build", f"test-usb{TAG}.img")
        with open(usb_image, "wb") as f:
            f.write(b"RDXDISK1")
            f.truncate(32 * 1024 * 1024)
        stick = ["-device", "qemu-xhci", "-drive", f"if=none,id=stick,format=raw,file=blkdebug::{usb_image}",
                 "-device", "usb-storage,drive=stick"]

        mark = len(log)
        start_qemu(extra=stick, sata_disk=False)
        check("boots with only a USB drive", wait_for("rdx> ", 60))
        time.sleep(2.0)
        time.sleep(1.0)
        run("account add anna", "rdx> ")
        stop_qemu()
        start_qemu(extra=stick, sata_disk=False)
        check("accounts on a USB drive count from the first moment", wait_for("who is there?", 60) and "rdx> " not in log[log.rindex("BdsDxe"):])
        send(b"anna\r")
        wait_for("rdx/home/anna> ", 10)
        send(b"sudo account remove anna --files\r")
        wait_for("(y/n)? ", 10)
        run("y", "no account any more")
        wait_for("> ", 5)
        run("sync", "> ")
        stop_qemu()
        start_qemu(extra=stick, sata_disk=False)
        wait_for("rdx> ", 60)
        check("USB drive is mounted as the RDX disk", run("disk", "USB disk") and wait_for("rdx> ", 5))
        check("files can be written while it is attached",
              run("echo kept on a usb stick > stick.txt", "rdx> ") and run("seq 500 > numbers.txt", "rdx> "))
        mark = len(log)
        check("/proc/usbdevices and /proc/disks list the drive",
              run("cat /proc/usbdevices", "drive") and wait_for("rdx> ", 5)
              and "\tdrive\t" in log[mark:]
              and run("cat /proc/disks", "USB port") and wait_for("rdx> ", 5) and "in use\tRDX disk" in log[mark:])
        # The drive takes 7 seconds over its next flush, as a busy flash
        # drive may: ejecting has to wait for it.
        mon.sendall(b'qemu-io stick "break flush_to_disk slow"\n')
        time.sleep(0.3)
        run("echo the last words > last.txt", "rdx> ")
        threading.Timer(7, lambda: mon.sendall(b'qemu-io stick "resume slow"\n')).start()
        asked = time.time()
        mark = len(log)
        check("ejecting waits for a slow drive, saves the files, then stops using it",
              run("write /proc/settings disk.eject=1", "safe to unplug", 30) and wait_for("rdx> ", 5)
              and time.time() - asked > 5
              and run("cat /proc/disks", "ejected") and wait_for("rdx> ", 5)
              and run("disk", "No RDX disk") and wait_for("rdx> ", 5)
              and run("echo too late > late.txt", "rdx> "))
        time.sleep(2.0)
        stop_qemu()

        mark = len(log)
        start_qemu(extra=stick, sata_disk=False)
        check("reboots with the USB drive", wait_for("rdx> ", 60))
        time.sleep(2.0)
        check("files saved on the USB drive survived the reboot",
              run("usb", "6 saved file(s) restored") and wait_for("rdx> ", 5)
              and run("ls /etc", "security.log") and wait_for("rdx> ", 5)  # (the sixth: sudo was used)
              and run("cat last.txt", "the last words\r\n") and wait_for("rdx> ", 5)
              and run("cat stick.txt", "kept on a usb stick\r\n") and wait_for("rdx> ", 5)
              and run("wc -l numbers.txt", "500 numbers.txt\r\n") and wait_for("rdx> ", 5)
              and run("cat late.txt", "rdx> ") and "too late" not in log[log.rindex("cat late.txt"):])
        stop_qemu()
    if "disk" in PARTS:
        # ================================================================ the disk itself
        import random
        import struct

        def make_sparse(path, size):
            if os.name == "nt":
                subprocess.run(["fsutil", "sparse", "setflag", path], capture_output=True)
            with open(path, "r+b") as f:  # (truncate would fill it with zeros on Windows)
                f.seek(size - 1)
                f.write(b"\0")

        def room_taken(path):
            """Bytes the file really takes on this computer."""
            if os.name != "nt":
                return os.stat(path).st_blocks * 512
            import ctypes
            high = ctypes.c_ulong()
            size = ctypes.windll.kernel32.GetCompressedFileSizeW
            size.restype = ctypes.c_ulong
            low = size(ctypes.c_wchar_p(path), ctypes.byref(high))
            return (high.value << 32) + low

        def fnv(data):
            h = 0xCBF29CE484222325
            for b in data:
                h = (h ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
            return h

        def old_disk(path, files, slot, size=16 << 20):
            """A disk as RDX wrote them before RDXFS, its files in one of the two slots."""
            data = b"".join(struct.pack("<H", len(n)) + n.encode() + struct.pack("<I", len(d)) + d for n, d in files.items())
            slot_sectors = (size // 512 - 16) // 2
            with open(path, "wb") as f:
                f.write(b"RDXDISK1")
                f.seek(64)
                f.write(b"display=1024x768\n")
                f.seek(512 * (1 + slot))
                f.write(b"RDXSNAP1" + struct.pack("<QQQ", 41 + slot, len(data), fnv(data)))
                f.seek(512 * (16 + slot * slot_sectors))
                f.write(data)
                f.truncate(size)

        def sector0():
            with open(DISK, "rb") as f:
                return f.read(512)

        time_entry = b"".join(struct.pack("<H", len(n)) + n + struct.pack("<Q", 1700000000) for n in (b"old/deep/one.txt", b"two.txt"))
        for slot in (0, 1):
            files = {"old/deep/one.txt": b"kept from the old disk\n", "two.txt": b"two\n" * 5000, "old/": b"", "old/deep/": b"", "empty dir/": b"",
                     "\x01mtimes": time_entry}
            old_disk(DISK, files, slot)
            start_qemu()
            check(f"a disk in the old format is moved over (newest copy in half {slot + 1})",
                  wait_for("rdx> ", 60) and "2 saved file(s) restored from SATA disk" in log[-6000:]
                  and run("cat old/deep/one.txt", "kept from the old disk\r\n") and wait_for("rdx> ", 5)
                  and run("wc -l two.txt", "5000 two.txt\r\n") and wait_for("rdx> ", 5)
                  and run("ls -l two.txt", "2023-11-1") and wait_for("rdx> ", 5)
                  and run("ls", "empty dir/") and wait_for("rdx> ", 5)
                  and run("dmesg | grep moved", "read back and compared") and wait_for("rdx> ", 5)
                  and run("fsck", "Everything is in order", 20) and wait_for("rdx> ", 5))
            first = sector0()
            check("its note for the boot code is still there", first[:8] == b"RDXDISK2" and first[64:81] == b"display=1024x768\n")
            stop_qemu()

        # tools/disk.ps1: a full disk in the old format is made bigger, then moved.
        if os.name == "nt":
            def disk_tool(*args):
                return subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(ROOT, "tools", "disk.ps1"), *args],
                                      capture_output=True, text=True)
            aside = [DISK + ".smaller", DISK[:-4] + "-before-rdxfs.img"]
            for path in aside:
                if os.path.exists(path):
                    os.remove(path)
            old_disk(DISK, {"old/": b"", "old/full.txt": b"0123456\n" * 990000}, 1)
            with open(DISK, "rb") as f:
                was = f.read()
            kept = disk_tool("keep", DISK).returncode == 0 and open(aside[1], "rb").read() == was
            grown = disk_tool("bigger", DISK, "8").returncode == 0 and os.path.getsize(DISK) == 8 << 30 and open(aside[0], "rb").read() == was
            mark = len(log)
            start_qemu()
            check("a full disk in the old format is kept, made bigger and moved over",
                  kept and grown and wait_for("rdx> ", 90) and run("wc old/full.txt", "990000 lines, 990000 words, 7920000 bytes", 30) and wait_for("rdx> ", 5)
                  and run("disk", "saves so far") and wait_for("rdx> ", 5)
                  and int((re.findall(r"of (\d+) KiB available", log[mark:]) or [0])[-1]) > 8000000
                  and run("fsck", "Everything is in order", 60) and wait_for("rdx> ", 5))
            stop_qemu()
            for path in aside + [DISK]:
                os.remove(path)
            check("a new disk is made with 8 GB, and used",
                  disk_tool("new", DISK, "8").returncode == 0 and os.path.getsize(DISK) == 8 << 30)
            start_qemu()
            check("files survive on it",
                  wait_for("rdx> ", 60) and run("echo on the new disk > new.txt", "rdx> ") and run("sync", "rdx> ") and run("cat new.txt", "on the new disk\r\n"))
            stop_qemu()
            check(f"it takes little room here ({room_taken(DISK) >> 20} MB)", room_taken(DISK) < 64 << 20)
            old_disk(DISK, files, 1)
            start_qemu()
            wait_for("rdx> ", 60)
            stop_qemu()

        # The same disk, made bigger while RDX was off.
        make_sparse(DISK, 1 << 30)
        start_qemu()
        mark = len(log)
        check("a disk that was made bigger is used in full, and keeps its files",
              wait_for("rdx> ", 60) and run("disk", "saves so far") and wait_for("rdx> ", 5)
              and int((re.findall(r"of (\d+) KiB available", log[mark:]) or [0])[-1]) > 900000
              and run("cat old/deep/one.txt", "kept from the old disk\r\n") and wait_for("rdx> ", 5))
        check("a file bigger than what memory has for files is written, copied and read back",
              run("filetest make big.bin 150", "made 150 MB", 90) and wait_for("rdx> ", 5)
              and run("cat big.bin > big2.bin", "rdx> ", 90)
              and run("filetest check big2.bin 150", "150 MB are right", 60) and wait_for("rdx> ", 5))
        print("     " + "; ".join(re.findall(r"1\d\d MB[^\r\n]*a second", log[mark:])))
        check("deleting it makes room again",
              run("rm big.bin", "rdx> ") and run("rm big2.bin", "rdx> ") and run("sync", "rdx> ") and run("sync", "rdx> ")
              and run("fsck", "Everything is in order", 30) and wait_for("rdx> ", 5))
        used = re.findall(r"directories in (\d+) MiB", log[mark:])
        check(f"so little of the disk is in use ({used[-1] if used else '?'} MiB)", bool(used) and int(used[-1]) < 24)

        # PLAN.md's check of the whole wave (RDX_BIG=1; it needs 7 GB here).
        if os.environ.get("RDX_BIG"):
            stop_qemu()
            make_sparse(DISK, 8 << 30)
            start_qemu(memory="512M")
            mark = len(log)
            check("a 3 GB file is written, copied and read back with 512 MB of memory",
                  wait_for("rdx> ", 60) and run("filetest make huge.bin 3072", "made 3072 MB", 600) and wait_for("rdx> ", 5)
                  and run("cp huge.bin huge2.bin", "rdx> ", 600) and run("rm huge.bin", "rdx> ", 60) and run("mem", "rdx> ")
                  and run("filetest check huge2.bin 3072", "3072 MB are right", 600) and wait_for("rdx> ", 5)
                  and run("fsck", "Everything is in order", 600) and wait_for("rdx> ", 5))
            print("     " + "; ".join(re.findall(r"3072 MB[^\r\n]*a second", log[mark:])))
            run("rm huge2.bin", "rdx> ", 60)
            run("sync", "rdx> ", 60)

        # Power cuts: the machine is stopped dead while it writes.
        cuts = int(os.environ.get("RDX_CUTS", "4"))
        whole = 0
        for cut in range(cuts):
            send(b"filetest churn\r")
            if not wait_for("round 20\r", 30):
                break
            time.sleep(random.random() * 2)
            proc.kill()
            proc.wait()
            serial.close()
            mon.close()
            time.sleep(0.3)
            start_qemu()
            if not (wait_for("rdx> ", 60) and run("filetest whole", "all whole", 15) and wait_for("rdx> ", 5)
                    and run("dmesg | grep properly", "it was checked and is in order") and wait_for("rdx> ", 5)):
                break
            whole += 1
        check(f"after {whole} of {cuts} power cuts in the middle of writing everything is whole", whole == cuts)

        # What is written from scratch becomes a file when the program ends:
        # shutting down ends it in time for that.
        send(b"filetest slow unfinished.txt &\r")
        wait_for("rdx> ", 5)
        # Damage: in a file's contents it is noticed, in the bitmap it is mended.
        run(" echo a line with a mark in it: QQXXQQ > marked.txt", "rdx> ")  # (the blank: not into the history, where the mark would be found too)
        run("seq 3000 >> marked.txt", "rdx> ")
        run("sync", "rdx> ")
        send(b"shutdown\r")
        check("shutting down saves the files first", wait_for("The files are saved.", 20))
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            pass
        stop_qemu()
        with open(DISK, "r+b") as f:
            head = f.read(24 << 20)
            f.seek(4096)
            log_len = struct.unpack_from("<Q", head, 4096 + 40 + 24)[0]  # (the first group's bitmap)
            at = head.rfind(b"QQXXQQ")
            f.seek(at)
            f.write(b"QQYXQQ")
            f.seek(log_len * 4096 + 2000)
            byte = f.read(1)
            f.seek(log_len * 4096 + 2000)
            f.write(bytes([byte[0] ^ 0x10]))
            # (The last save is done again at the start: were the bitmap in
            # it, that would mend it. So the log is made empty.)
            f.seek(struct.unpack_from("<Q", head, 4096 + 40 + 80)[0] * 4096)
            f.write(bytes(4096))
        mark = len(log)
        start_qemu()
        check("damage in a file is an error, not wrong contents",
              at > 0 and wait_for("rdx> ", 60) and run("cat marked.txt", "the disk is damaged there") and wait_for("rdx> ", 5))
        check("what a program was writing when the machine was shut down is there",
              run("head -n 1 unfinished.txt", "until the end\r\n") and wait_for("rdx> ", 5) and run("rm unfinished.txt", "rdx> "))
        check("a disk that was closed properly is not checked at the start", run("dmesg | grep properly | wc -l", "0\r\n") and wait_for("rdx> ", 5))
        check("fsck finds the damage",
              run("fsck", "problem(s):", 20) and wait_for("of file", 5) and wait_for("fsck repair", 5) and wait_for("rdx> ", 5))
        check("a damaged bitmap was made anew by the first save", run("dmesg | grep bitmap", "1 damaged bitmap(s), which say what is free, were made anew") and wait_for("rdx> ", 5))
        check("fsck repair puts it in order",
              run("fsck repair", "Repaired.", 30) and wait_for("rdx> ", 5)
              and run("cat old/deep/one.txt", "kept from the old disk\r\n") and wait_for("rdx> ", 5)
              and run("rm marked.txt", "rdx> ") and run("fsck", "Everything is in order", 20) and wait_for("rdx> ", 5)
              and run("echo after the repair > after.txt", "rdx> ") and run("cat after.txt", "after the repair\r\n") and wait_for("rdx> ", 5))
        stop_qemu()

    # The game data is not part of RDX (see user/doom/README): without it
    # there is nothing to play.
    if "doom" in PARTS and not os.path.exists(os.path.join(ESP, "bin", "freedoom1.wad.gz")):
        print("SKIP  Doom (no games/freedoom1.wad.gz)")
    elif "doom" in PARTS:
        with open(os.path.join(ESP, "bin", "oneroom.wad"), "wb") as f:
            f.write(doomlevel.wad(doomlevel.level()))
        doom_machine = dict(extra=["-smp", os.environ.get("DOOM_CPUS", CPUS), "-audiodev", f"wav,id=snd,path={SOUND}",
                                   "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd"], memory="512M")

        def leave_desktop():
            click_at(38, 783)
            type_keys("log out\r")
            return wait_for("desktop: logged out", 10) and wait_for("rdx> ", 5)

        start_qemu(**doom_machine)
        check("boots with the game data", wait_for("rdx> ", 60))
        # How Freedoom 0.13.0's demos come out. They are right: each player who
        # dies does so within about a second of the end of their recorded input
        # (whoever recorded it stopped playing then). A game that had gone astray
        # would have them die at any other time.
        outcomes = [("E1M6 after 7117 steps: at -1548 -1503, health 0, killed 86 of 192", {0: 7042}),
                    ("E2M4 after 7089 steps: at 936 -426, health 0, killed 40 of 158", {0: 6729}),
                    ("E3M9 after 6042 steps: at 4531 -1281, health 0, killed 26 of 160", {2: 5605}),
                    ("E4M6 after 3136 steps: at -987 477, health 0, killed 29 of 319", {1: 2456})]
        for demo, (outcome, deaths) in enumerate(outcomes, 1):
            mark = len(log)
            send(f'desktop "doom -nogui -timedemo demo{demo}"\r'.encode())
            ok = wait_for("doom: result " + outcome, 90) and wait_for("of the time at work", 10)
            died = {int(p): int(s) for p, s in re.findall(r"player (\d) died at step (\d+)", log[mark:])}
            speed = re.findall(r"doom: (\d+) pictures in (\d+) ms", log)[-1:]
            check(f"demo {demo} plays to its end as it was recorded ({int(speed[0][0]) * 1000 // max(int(speed[0][1]), 1) if speed else 0} pictures a second)", ok and died == deaths)
            leave_desktop()

        # A level from its start to its exit, by keys alone: one room, with the
        # switch at the far end.
        send(b'desktop "doom /oneroom.wad -nogui -warp 1 1 -skill 3"\r')
        ok = wait_for("doom: playing E1M1, skill 3, health 100", 30)
        time.sleep(1.5)
        tap("f11")  # the whole screen
        mon.sendall(b"sendkey w 2500\n")
        time.sleep(3)
        tap("e")
        check("a level is finished by keys: walk to the switch and use it", ok and wait_for("doom: level finished", 10))
        time.sleep(2)
        tap("e")  # (past the counting...
        time.sleep(1)
        tap("e")
        time.sleep(1)
        tap("e")  # ...and on)
        check("and the next one begins", wait_for("doom: playing E1M2, skill 3, health 100", 20))
        time.sleep(2)
        tap("minus")  # a setting: a smaller picture
        tap("f2")
        tap("ret")
        for ch in "kept":
            tap(ch)
        tap("ret")
        time.sleep(1.5)
        tap("f10")
        tap("y")
        ok = wait_for("of the time at work", 10)
        speed = re.findall(r"doom: (\d+) pictures in (\d+) ms, (\d+)% of", log)[-1]
        rate = int(speed[0]) * 1000 / int(speed[1])
        check(f"35 pictures a second over the whole screen ({rate:.1f}, busy {speed[2]}% of the time)", ok and rate > 33.5)
        check("the desktop is left after the game", leave_desktop())
        stop_qemu()

        start_qemu(**doom_machine)
        check("starts again", wait_for("rdx> ", 60))
        check("the settings were kept", run("cat /Games/Doom/default.cfg | grep screenblocks", "screenblocks") and wait_for("9\r\n", 5) and wait_for("rdx> ", 5))
        send(b'desktop "doom /oneroom.wad -nogui -loadgame 0"\r')
        check("the saved game is loaded after a restart", wait_for("doom: playing E1M2, skill 3, health 100", 30))
        time.sleep(1)
        tap("f10")
        tap("y")
        wait_for("of the time at work", 10)
        leave_desktop()
        stop_qemu()

    if "accounts" in PARTS:
        # ================================================================ who may do what
        def make_disk():
            with open(DISK, "wb") as f:
                f.write(b"RDXDISK1")
                f.truncate(16 * 1024 * 1024)

        def enter(name, password=None):
            """Log in over the text console."""
            send(name.encode() + b"\r")
            if password is not None:
                if not wait_for("Password: ", 5):
                    return False
                send(password.encode() + b"\r")
            return wait_for("rdx", 15) and wait_for("> ", 5)

        def leave():
            send(b"exit\r")
            return wait_for("Name: ", 20)

        def typed(command, *answers, expect="> ", timeout=20):
            """A command that asks for passwords."""
            send(command.encode() + b"\r")
            for answer in answers:
                if not wait_for(": ", 10):
                    return False
                send(answer.encode() + b"\r")
            return wait_for(expect, timeout)

        make_disk()
        start_qemu()
        check("starts without accounts: nobody is asked", wait_for("rdx> ", 60) and run("whoami", "system\r\n") and wait_for("rdx> ", 5))
        check("Argon2id gives the known answer", run("argon2 password somesalt 19456 3 1 24", "d0ec04424efee441faeee113dc280c89f67b028f4c8fe05a", 20) and wait_for("rdx> ", 5))
        run("write notes.txt old-notes", "rdx> ")
        check("a first account is made, with a password", typed('account add anna --full "Anna Berg" --password --take', "first-word", "first-word", expect="as an administrator")
              and wait_for("rdx> ", 5))
        check("the files that were in / are in its home now", run("cat /home/anna/notes.txt", "old-notes") and wait_for("rdx> ", 5)
              and run("ls -l /home/anna/notes.txt", "anna") and wait_for("rdx> ", 5))
        check("a second one, and a guest", typed("account add ben --password", "ben-word", "ben-word", expect="ben has an account now")
              and wait_for("rdx> ", 5) and run("account guest on", "Guest has an account now") and wait_for("rdx> ", 5))
        run("sync", "rdx> ")
        stop_qemu()

        start_qemu()
        check("with accounts, RDX asks who is there", wait_for("Name: ", 60))
        send(b"anna\r")
        wait_for("Password: ", 5)
        send(b"wrong\r")
        check("a wrong password lets nobody in", wait_for("That is not right.", 10) and wait_for("Name: ", 5))
        check("the right one does", enter("anna", "first-word"))
        check("the session is the account's, at home", run("id", "uid=1000(anna) gid=100(users)") and wait_for("> ", 5) and run("pwd", "/home/anna\r\n") and wait_for("> ", 5))
        check("the password is not to be seen on the console", "first-word" not in log[log.rindex("who is there?"):])
        check("the system's files cannot be changed", run("write /etc/accounts x", "not allowed") and wait_for("> ", 5) and run("rm /startup.rc", "not allowed") and wait_for("> ", 5)
              and run("cat /etc/passwords", "not allowed") and wait_for("> ", 5) and run("write /new.txt x", "not allowed") and wait_for("> ", 5)
              and run("setting net.mode=dhcp", "not allowed") and wait_for("> ", 5) and run("account guest off", "only the system") and wait_for("> ", 5))
        check("a program can be installed for oneself alone, without asking anybody",
              run("mkdir w; cp /true.exe w/mine.exe; echo name=mine > w/app.cfg; echo version=1 >> w/app.cfg; pkg build w; pkg install -y mine-1.rdxapp", "mine 1 is installed", 20) and wait_for("> ", 5)
              and run("which mine; ls -l .pkgkey", "/home/anna/Apps/bin/mine.exe") and wait_for("-rw-------", 5) and wait_for("> ", 5))
        check("services can be looked at, but only the system changes them", run("service on httpd", "only the system can do that") and wait_for("> ", 5) and run("service", "timesync") and wait_for("> ", 5))
        check("sudo asks for the password, and refuses a wrong one", typed("sudo whoami", "nonsense", "\x03", expect="was terminated"))
        wait_for("> ", 5)
        check("with the right one, the program runs as the system", typed("sudo whoami", "first-word", expect="system\r\n") and wait_for("> ", 5))
        check("a task she set is done with her rights, also one that was missed while the machine was off",
              run("tasks add 'daily 0:00' 'id > mine.txt; echo x > /etc/hers'", "The next time") and wait_for("> ", 5)
              and typed("sudo sh -c 'service stop cron; sleep 1; echo 1000000000 > /etc/tasks.last; service start cron'", "first-word", expect="> ")
              and run("sleep 3; cat mine.txt; ls /etc/hers", "uid=1000(anna) gid=100(users)", 10) and wait_for("> ", 5) and run("tasks log", "not allowed") and wait_for("> ", 5))
        run("tasks remove 1; rm mine.txt tasks.cfg tasks.log", "> ")
        # Watching everything tells her nothing of what she may not see.
        run(" changes -d -n 5 / > seen & sleep 300ms", "> ")  # (blanks in front: or her history is what changes)
        typed(" sudo sh -c 'mkdir /tmp/shared; echo x > /home/ben/surprise-party; mkdir /home/ben/hidden; echo y > /tmp/shared/open'", "first-word", expect="> ")
        check("somebody who watches all folders hears only of what they may see",
              run(" sleep 500ms; echo z > last; sleep 500ms; cat seen; echo th''at is it", "th" + "at is it", 10) and wait_for("> ", 5)
              and "new     tmp/shared\r\nnew     tmp/shared/open\r\nnew     home/anna/last\r\n" in log and "new     home/ben" not in log)
        check("...and cannot watch a folder that is closed to them", run("changes /home/ben", "not allowed") and wait_for("> ", 5))
        run("rm last seen", "> ")
        check("a copy of sudo is no sudo", run("cp /sudo.exe mine.exe", "> ") and run("./mine.exe whoami", "not the sudo that came with RDX") and wait_for("> ", 5))

        check("installed for everybody with sudo, it is everybody's",
              typed(f"sudo pkg install -y --trust {test_packages()['parrot-1.0.rdxapp'][8:40].hex()} /parrot-1.0.rdxapp", "first-word", expect="parrot 1.0 is installed") and wait_for("> ", 5)
              and run("parrot", "parrot 1.0\r\n") and wait_for("> ", 5) and run("pkg list; rm /Apps/parrot/parrot.sh", "not allowed") and wait_for("> ", 5))

        # Everything a guest could try against Anna's files and programs.
        run("write secret.txt the-owl-flies", "> ")
        run("cp /hello.exe tool.exe", "> ")
        run("mkdir inner", "> ")
        run("write inner/deep.txt the-owl-flies", "> ")
        run("write /tmp/annas.txt the-owl-flies", "> ")
        run("chmod 600 /tmp/annas.txt", "> ")
        run("set OWL=the-owl-flies", "> ")
        run("sleep 900 &", "> ")
        run("ps", "sleep.exe")
        wait_for("> ", 5)
        victim = re.findall(r"^ *(\d+) +\d+ .*sleep\.exe", log, re.M)[-1]
        run("ls -lR /home/anna /tmp", "> ")
        run("sleep 300ms", "> ")

        def as_it_is():
            mark = len(log)
            run("sha256sum secret.txt tool.exe inner/deep.txt /tmp/annas.txt; ls -l secret.txt tool.exe inner /tmp/annas.txt; stat /home/anna /tmp", "Change:", 10)
            wait_for("Change:", 5)
            wait_for("> ", 5)
            return log[mark:].replace("\r", "")

        before = as_it_is()
        check("no system call lets a guest at another's files or programs",
              typed(f"sudo trespass guest the-owl-flies {victim} /home/anna/secret.txt /home/anna/tool.exe /home/anna/inner /home/anna /tmp/annas.txt", "first-word", expect="let somebody in", timeout=200)
              and ": 0 let somebody in" in log[-400:] and wait_for("> ", 5))
        after = as_it_is()
        # (/tmp itself changes: the guest's own files came and went)
        check("... or change them", before.split("File: /tmp")[0] == after.split("File: /tmp")[0] and "the-owl" not in after)
        check("... or stop them", run("ps | grep sleep", f"{victim} ") and wait_for("> ", 5))
        check("the same test finds what is open", run("chmod 644 /tmp/annas.txt", "> ")
              and typed(f"sudo trespass guest the-owl-flies {victim} /tmp/annas.txt", "first-word", expect="let somebody in", timeout=200) and ": 0 let somebody in" not in log[-400:] and wait_for("> ", 5))
        check("a password can be changed", typed("passwd", "first-word", "second-word", "second-word", expect="is changed") and wait_for("> ", 5))
        check("logging out asks who is there again", leave())

        check("another account cannot look into the first one's home", enter("ben", "ben-word") and run("ls /home/anna", "not allowed") and wait_for("> ", 5)
              and run("cat /home/anna/secret.txt", "not allowed") and wait_for("> ", 5) and run("cd /home/anna", "not allowed") and wait_for("> ", 5)
              and run("rm /tmp/annas.txt", "not allowed") and wait_for("> ", 5))
        check("programs installed for everybody are there, those of others are not", run("parrot", "parrot 1.0\r\n") and wait_for("> ", 5) and run("mine", "unknown command") and wait_for("> ", 5))
        check("and has none of its programs left over", not run("ps", "sleep.exe", 2))
        check("without being an administrator, sudo asks for one's password", typed("sudo whoami", "second-word", expect="system\r\n") and "Password of Anna Berg" in log[-300:] and wait_for("> ", 5))
        leave()
        check("a guest needs no password, and sudo refuses them", enter("guest") and run("sudo whoami", "a guest cannot") and wait_for("> ", 5) and run("write left.txt here", "> ") and run("cat left.txt", "here") and wait_for("> ", 5))
        check("the guest's files are gone after the visit", leave() and enter("guest") and run("ls", "Documents/") and wait_for("> ", 5) and run("cat left.txt", "no such file") and wait_for("> ", 5))
        leave()
        stop_qemu()

        start_qemu()
        check("the changed password holds after a restart", wait_for("Name: ", 60) and enter("anna", "second-word") and run("cat secret.txt", "the-owl-flies") and wait_for("> ", 5))
        check("accounts can be removed again", typed("sudo account remove ben --files", "second-word", expect="has no account any more") and wait_for("> ", 5)
              and typed("sudo account remove anna", "second-word", expect="only administrator") and wait_for("> ", 5))
        run("cat /etc/passwords; cat /home/ben/x", "> ")
        at = len(log)
        seen = typed("sudo security anna", "second-word", expect="refused: /etc/passwords (cat.exe)") and wait_for("> ", 5)
        said = [" logged in", " wrong password at sudo", " password changed", " allowed: sudo whoami", " accounts: remove ben --files"]
        check("the security log has the logins, sudo, passwords, accounts and what was refused; only the system reads it",
              seen and all(f" anna{s}\r\n" in log[at:] for s in said) and "second-word" not in log[at:]
              and run("security", "only the system") and wait_for("> ", 5) and run("cat /etc/security.log", "not allowed") and wait_for("> ", 5) and run("cat /proc/refused", "only the system") and wait_for("> ", 5))
        stop_qemu()

        # The power goes in the middle of upgrades: one version or the other is there, whole.
        make_disk()
        start_qemu()
        wait_for("rdx> ", 60)
        key = test_packages()["parrot-1.0.rdxapp"][8:40].hex()
        run(f"pkg install -y --trust {key} big-1.rdxapp", "is installed")
        whole, seen = wait_for("rdx> ", 5), []
        for ms in CUTS:
            send(b"while true; do pkg install -y big-2.rdxapp; pkg install -y --force big-1.rdxapp; done\r")
            wait_for("in place of 2", 10)  # (the upgrades are going on)
            time.sleep(ms / 1000)
            proc.kill()
            proc.wait()
            serial.close()
            mon.close()
            time.sleep(0.5)
            start_qemu()
            whole = whole and wait_for("rdx> ", 60)
            run("sleep 500ms; big", "big ")
            wait_for("rdx> ", 5)
            now = re.findall(r"big ([12])\r\n", log[log.rindex("; big"):])
            seen.append(now[0] if now else "?")
            whole = whole and len(now) == 1 and run("pkg check", "all 42 files are as they were") and wait_for("rdx> ", 5)
            whole = whole and run("ls -a /Apps", "bin/") and "-big" not in log[log.rindex("ls -a /Apps"):] and wait_for("rdx> ", 5)
        print("versions after the cuts:", *seen)
        check("the power failing during an upgrade leaves one whole version, which starts", whole)
        stop_qemu()

    if "line" in PARTS and not shutil.which("cargo"):
        print("SKIP  the bad line (no cargo to build tools/nettest)")
    elif "line" in PARTS:
        # ---- TCP by itself, over pretended lines; then RDX at the end of a
        # cable whose other end is tools/nettest: it loses 2 % of the packets
        # and gives addresses for a few seconds only.
        built = subprocess.run(["cargo", "build", "--release", "--target", "x86_64-pc-windows-msvc"], cwd=os.path.join(ROOT, "tools", "nettest"),
                               env=dict(os.environ, CARGO_TARGET_DIR=os.path.join(ROOT, "build", "nettest")), capture_output=True, text=True)
        nettest = os.path.join(ROOT, "build", "nettest", "x86_64-pc-windows-msvc", "release", "nettest.exe")
        check("tools/nettest builds", built.returncode == 0)
        tried = subprocess.run([nettest, "150", "1"], capture_output=True, text=True)
        check("TCP: 150 conversations over bad lines, lines used well, random segments", tried.returncode == 0)
        if tried.returncode:
            print(tried.stdout[-1500:], tried.stderr[-1500:])
        LINE, OURS = SERIAL_PORT + 1000, SERIAL_PORT + 1001
        cable = ["-netdev", f"dgram,id=net0,local.type=inet,local.host=127.0.0.1,local.port={OURS},remote.type=inet,remote.host=127.0.0.1,remote.port={LINE}",
                 "-device", "e1000e,netdev=net0"]
        said = os.path.join(ROOT, "build", "line.txt")

        def other_end(loss, lease):
            out = open(said, "w")
            return subprocess.Popen([nettest, "line", str(LINE), str(OURS), str(loss), str(lease)], stdout=out, stderr=out)

        def heard(what):
            with open(said) as f:
                return f.read().count(what)

        def speed(command):
            at = len(log)
            ok = run(command, "KB/s", 90) and wait_for("rdx> ", 5) and "NOT" not in log[at:]
            return int(re.findall(r"(\d+) KB/s", log[at:])[-1]) if ok else 0

        end = other_end(0, 3600)
        try:
            start_qemu(extra=cable)
            check("a machine at the end of a cable gets its address", wait_for("rdx> ", 60) and any(run("sleep 2; net", "DNS: ", 12) and wait_for("rdx> ", 5) and "10.9.0.2,10.9.0.3" in log[-900:] and "10.9.0.50" in log[-900:] for _ in range(5)))
            down, up = speed("netbench 10.9.0.1 80 /100 /50000000"), speed("netbench -u 10.9.0.1 9 50000")
            end.kill()
            end = other_end(200, 8)
            down2 = up2 = 0
            for _ in range(3):              # (which packets get lost matters much for a few seconds)
                now = speed("netbench 10.9.0.1 80 /100 /50000000"), speed("netbench -u 10.9.0.1 9 50000")
                print("with losses:", now)
                down2, up2 = max(down2, now[0]), max(up2, now[1])
                if down and up and down2 >= down * 0.4 and up2 >= up * 0.4:
                    break
            check(f"2 % of the packets lost: {down2} of {down} KB/s in, {up2} of {up} KB/s out", down and up and down2 >= down * 0.4 and up2 >= up * 0.4)
            # (Nothing gets lost from here on: who was asked how often is counted.)
            end.kill()
            end = other_end(0, 8)
            at = len(log)
            found = run("time nslookup far.test", "far.test has address 10.9.0.1", 10) and wait_for("rdx> ", 5)
            if not found:                   # (seen once in 45 runs: what was heard, for next time)
                with open(said) as f:
                    print("the servers heard:", f.read()[-600:].split("\n"), "RDX said:", log[at:])
            check("a name is found though the first name server is silent", found)
            asked, silent = heard("dns 3 far.test."), heard("dns 2 far.test.")
            check("it is remembered", run("nslookup FAR.test", "address 10.9.0.1", 10) and wait_for("rdx> ", 5) and heard("dns 3 far.test.") == asked)
            check("...for as long as it is good, and then the server that answered is asked", run("sleep 6", "rdx> ", 12) and run("nslookup far.test", "address 10.9.0.1", 10)
                  and wait_for("rdx> ", 5) and heard("dns 3 far.test.") == asked + 1 and heard("dns 2 far.test.") == silent)
            check("a name that does not exist", run("nslookup nowhere.test", "no address found", 10) and wait_for("rdx> ", 5))
            run("mkdir -p /etc", "rdx> ")
            run("echo '10.9.0.77 printer.test Printer  # by hand' > /etc/hosts", "rdx> ")
            check("/etc/hosts: names kept by hand", run("nslookup PRINTER", "address 10.9.0.77") and wait_for("rdx> ", 5))
            run("rm /etc/hosts", "rdx> ")
            at = len(log)
            check("traceroute shows the routers on the way, and answers come at once", run("traceroute 172.16.5.5", "  3  172.16.5.5", 20) and wait_for("rdx> ", 5) and "  1  10.9.0.1" in log[at:] and "  2  10.8.0.1" in log[at:]
                  and "*" not in log[at:] and all(int(n) < 200 for n in re.findall(r"(\d+) ms", log[at:])))
            at = len(log)
            run("packets -n 6 > /p.txt &", "rdx> ")
            run("sleep 1; ping 10.9.0.1", "4 sent, 4 received", 15)
            check("the packet log says what goes over the line", wait_for("rdx> ", 5) and run("cat /p.txt", "10.9.0.1 > 10.9.0.50  I am here (ping)") and wait_for("rdx> ", 5) and "are you there? (ping)" in log[at:])
            end.kill()
            end = other_end(0, 8)
            run("setting net.renew=1", "rdx> ")
            check("an address for 8 seconds is kept for longer", wait_for("via DHCP", 10) and wait_for("is ours for longer", 10) and heard("dhcp extend") >= 1 and heard("dhcp discover") == 1)
            end.kill()
            check("without the server it is given up when its time is over", wait_for("too late to keep", 15))
            end = other_end(0, 3600)
            check("...and got again when the server is back", wait_for("via DHCP", 15))
            stop_qemu()
        finally:
            end.kill()
except Exception as e:  # noqa: BLE001
    check(f"harness error: {e!r}", False)
finally:
    time.sleep(0.3)
    if proc is not None and proc.poll() is None:
        proc.kill()

with open(os.path.join(ROOT, "build", f"serial{TAG}.log"), "w", encoding="utf-8", newline="") as f:
    f.write(log)

if os.path.exists(SHOT):
    try:
        from PIL import Image
        Image.open(SHOT).save(os.path.join(ROOT, "build", f"screenshot{TAG}.png"))
    except Exception:  # noqa: BLE001
        pass

print(f"\n{len(failures)} failure(s). Serial log: build/serial{TAG}.log")
sys.exit(1 if failures else 0)
