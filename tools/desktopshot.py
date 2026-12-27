"""Boot RDX as a person would (into the desktop), drive it with a USB tablet
and the keyboard through QEMU's QMP, and save screenshots.

Usage: python tools/desktopshot.py OUT_PREFIX step...

Steps:
  wait SECONDS          let it run
  shot NAME             save OUT_PREFIX-NAME.png
  move X Y              move the pointer (screen pixels)
  click X Y             left click there
  rclick X Y            right click there
  keydown NAME / keyup NAME   hold a key down / let it go (e.g. alt, for alt+tab)
  wheel X Y STEPS       turn the wheel there (STEPS > 0 scrolls down)
  dclick X Y            double click
  drag X1 Y1 X2 Y2      press at one place, release at the other
  key NAME              a key, by QEMU name: ret, esc, a, shift-a, ctrl-s, ...
  type TEXT             type letters, digits, spaces and . / - _ = + * ( ) : ?

The serial log (the kernel's and the shell's messages) is printed at the
end. Uses a scratch disk (build/shot-disk.img), made new each time unless
SHOT_KEEP_DISK is set (to boot again with what the last run saved, e.g.
after its "Restart", which ends the run). Env: SHOT_MEM (default 1G);
SHOT_NET=1 adds an e1000 network adapter on QEMU's user network;
SHOT_SOUND=FILE.wav a sound card whose output is kept in that file.
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import time

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ESP = os.path.join(ROOT, "build", "esp")
# SHOT_ID=1, 2...: a machine of its own (disk, ports, boot files), so that
# several can run at the same time.
ID = int(os.environ.get("SHOT_ID", "0"))
DISK = os.path.join(ROOT, "build", f"shot-disk{ID or ''}.img")
SERIAL_PORT, QMP_PORT = 45570 + 100 * ID, 45571 + 100 * ID
shutil.rmtree(os.path.join(ROOT, "build", f"shot-esp{ID}"), ignore_errors=True)
ESP = shutil.copytree(ESP, os.path.join(ROOT, "build", f"shot-esp{ID}"))
if not os.environ.get("SHOT_TOUR"):  # (SHOT_TOUR=1: the welcome window of a first start, too)
    with open(os.path.join(ESP, "bin", "desktop.cfg"), "w", newline="\n") as f:
        f.write("toured=1\n")

qemu = shutil.which("qemu-system-x86_64") or r"C:\Program Files\qemu\qemu-system-x86_64.exe"
ovmf = os.path.join(os.path.dirname(qemu), "share", "edk2-x86_64-code.fd")

if not (os.environ.get("SHOT_KEEP_DISK") and os.path.exists(DISK)):
    with open(DISK, "wb") as f:
        f.write(b"RDXDISK1")
        f.truncate(int(os.environ.get("SHOT_DISK", "16")) * 1024 * 1024)

prefix = sys.argv[1]
if os.path.dirname(prefix):
    os.makedirs(os.path.dirname(prefix), exist_ok=True)
steps = sys.argv[2:]

proc = subprocess.Popen([
    qemu, "-machine", "q35", "-cpu", "max", "-m", os.environ.get("SHOT_MEM", "1G"), "-smp", os.environ.get("RDX_CPUS", "2"),
    ] + (["-vga", "none", "-device", "VGA,edid=on,vgamem_mb=64,xres=%s,yres=%s" % tuple(os.environ["SHOT_SCREEN"].split("x"))] if os.environ.get("SHOT_SCREEN") else []) + sum([["-accel", a] for a in os.environ.get("RDX_ACCEL", "whpx,tcg").split(",")], []) + [
    "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf}",
    "-drive", f"format=raw,file=fat:rw:{ESP}",
    ] + (
    # SHOT_USB=1: the RDX disk is a USB drive (with a USB keyboard too).
    ["-device", "qemu-xhci", "-device", "usb-tablet", "-device", "usb-kbd",
     "-drive", f"if=none,id=stick,format=raw,file={DISK}", "-device", "usb-storage,drive=stick"]
    if os.environ.get("SHOT_USB") else
    ["-drive", f"format=raw,file={DISK}", "-device", "qemu-xhci", "-device", "usb-tablet"]
    ) + (["-netdev", "user,id=net0", "-device", "e1000,netdev=net0"] if os.environ.get("SHOT_NET") else ["-net", "none"]) + [
    ] + (["-audiodev", f"wav,id=snd,out.frequency=48000,path={os.environ['SHOT_SOUND']}", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd"]
         if os.environ.get("SHOT_SOUND") else []) + [
    "-no-reboot", "-display", "none",
    "-serial", f"tcp:127.0.0.1:{SERIAL_PORT},server=on,wait=off",
    "-qmp", f"tcp:127.0.0.1:{QMP_PORT},server=on,wait=off",
])


def connect(port):
    for _ in range(100):
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=2)
        except OSError:
            time.sleep(0.1)
    raise SystemExit(f"cannot connect to port {port}")


serial = connect(SERIAL_PORT)
serial.setblocking(False)
qmp = connect(QMP_PORT)
qmp_file = qmp.makefile("rwb")
log = b""


def drain_serial():
    global log
    try:
        while True:
            data = serial.recv(65536)
            if not data:
                break
            log += data
    except (BlockingIOError, socket.timeout, OSError):
        pass


def qmp_cmd(name, args=None):
    msg = {"execute": name}
    if args is not None:
        msg["arguments"] = args
    qmp_file.write(json.dumps(msg).encode() + b"\n")
    qmp_file.flush()
    while True:
        line = qmp_file.readline()
        if not line:
            raise SystemExit("QMP closed")
        reply = json.loads(line)
        if "return" in reply or "error" in reply:
            if "error" in reply:
                print("QMP error:", reply["error"])
            return reply


qmp_file.readline()  # the greeting
qmp_cmd("qmp_capabilities")

screen_w, screen_h = 1280, 800


def shot(name):
    global screen_w, screen_h
    ppm = os.path.abspath(f"{prefix}-{name}.ppm")
    if os.path.exists(ppm):
        os.remove(ppm)
    qmp_cmd("screendump", {"filename": ppm})
    for _ in range(50):
        if os.path.exists(ppm) and os.path.getsize(ppm) > 1000:
            break
        time.sleep(0.1)
    time.sleep(0.2)
    img = Image.open(ppm)
    screen_w, screen_h = img.size
    img.save(f"{prefix}-{name}.png")
    os.remove(ppm)
    print(f"saved {prefix}-{name}.png ({screen_w}x{screen_h})")


def move(x, y, buttons=None):
    events = [
        {"type": "abs", "data": {"axis": "x", "value": int(x * 32767 / max(1, screen_w - 1))}},
        {"type": "abs", "data": {"axis": "y", "value": int(y * 32767 / max(1, screen_h - 1))}},
    ]
    qmp_cmd("input-send-event", {"events": events})
    time.sleep(0.05)


def button(down, which="left"):
    qmp_cmd("input-send-event", {"events": [{"type": "btn", "data": {"down": down, "button": which}}]})
    time.sleep(0.08)


def key(name):
    parts = name.split("-")
    keys = [{"type": "qcode", "data": p} for p in parts]
    qmp_cmd("send-key", {"keys": keys})
    time.sleep(0.08)


TYPE_NAMES = {" ": "spc", ".": "dot", "/": "slash", "-": "minus", "_": "shift-minus", "=": "equal",
              "+": "shift-equal", "*": "shift-8", "(": "shift-9", ")": "shift-0", ",": "comma", ":": "shift-semicolon", ";": "semicolon", "?": "shift-slash", "\n": "ret"}

shot_needed_for_size = True
try:
    for step in steps:
        parts = step.split(" ", 1)
        cmd, rest = parts[0], parts[1] if len(parts) > 1 else ""
        args = rest.split()
        if cmd == "wait":
            end = time.time() + float(args[0])
            while time.time() < end:
                drain_serial()
                time.sleep(0.1)
        elif cmd == "shot":
            shot(args[0])
        elif cmd == "text":  # any letters: they come over the serial port
            serial.sendall(rest.encode())
            time.sleep(0.3)
        elif cmd == "wheel":  # wheel X Y STEPS (> 0: scroll down)
            move(int(args[0]), int(args[1]))
            steps = int(args[2])
            for _ in range(abs(steps)):
                button(True, "wheel-down" if steps > 0 else "wheel-up")
                button(False, "wheel-down" if steps > 0 else "wheel-up")
        elif cmd in ("keydown", "keyup"):  # hold a key (e.g. alt) across other steps
            qmp_cmd("input-send-event", {"events": [{"type": "key", "data": {"down": cmd == "keydown", "key": {"type": "qcode", "data": args[0]}}}]})
            time.sleep(0.1)
        elif cmd in ("down", "up"):  # hold the left button across other steps
            button(cmd == "down")
            time.sleep(0.2)
        elif cmd == "rclick":
            move(int(args[0]), int(args[1]))
            button(True, "right")
            button(False, "right")
        elif cmd in ("move", "click", "dclick", "drag"):
            nums = [int(a) for a in args]
            move(nums[0], nums[1])
            if cmd in ("click", "dclick"):
                for _ in range(2 if cmd == "dclick" else 1):
                    button(True)
                    button(False)
            elif cmd == "drag":
                button(True)
                steps_n = 8
                for i in range(1, steps_n + 1):
                    move(nums[0] + (nums[2] - nums[0]) * i // steps_n, nums[1] + (nums[3] - nums[1]) * i // steps_n)
                button(False)
            time.sleep(0.2)
        elif cmd == "key":
            key(args[0])
            time.sleep(0.1)
        elif cmd == "type":
            for ch in rest:
                if ch.isalpha():
                    key(("shift-" + ch.lower()) if ch.isupper() else ch)
                elif ch.isdigit():
                    key(ch)
                elif ch in TYPE_NAMES:
                    key(TYPE_NAMES[ch])
        else:
            print("unknown step:", step)
        drain_serial()
finally:
    drain_serial()
    proc.kill()
    text = log.decode("utf-8", "replace")
    print("---- serial ----")
    print(text[-6000:])
