# RDX

A hobby operating system for x86-64 PCs, written from scratch. The kernel is
Rust and boots straight from UEFI; the programs that run on it are C, built
against RDX's own small C library. It runs in QEMU (and the code is written
with real hardware in mind).

What's in it:

- **Kernel:** paging, a preemptive scheduler on multiple cores, user processes
  in ring 3, pipes, pseudo-terminals, shared memory, and a filesystem kept in
  memory and saved to a data disk.
- **Drivers:** PS/2 and USB (xHCI) keyboards, mouse/tablet, AHCI disks, an
  e1000 network card, ACPI and the framebuffer.
- **Networking:** TCP (CUBIC, SACK) and UDP, DHCP, DNS and `/etc/hosts`. `wget`, `nc`, `ping` and a small web
  server are included.
- **TLS:** TLS 1.3 and 1.2 with certificate checking (`user/tls.c`,
  `user/x509.c`).
- **Shell:** scripts as in any POSIX shell (`if`, `for`, `case`, functions,
  `$(...)`, wildcards, here-documents), aliases, `/.shrc`, and about 120
  command-line programs, `sed`, `awk`, `diff`, `tar` and `zip` among them.
  `tools/shtests` compares them with a real shell on the PC.
  Ctrl+Z, `jobs`, `fg` and `bg`; a history that is kept and can be searched
  (Ctrl+R), suggestions in grey, colours while typing, and Tab, which also
  knows the programs' options. `man` has a page for each program.
- **Desktop:** RDX boots into a graphical desktop with:
  - a look of glass, shadows, icons and smooth text (`user/ui.h`, for any
    program to use); a picture `/Icons/NAME.png` gives a program its own icon;
  - a two-column start menu, desktop icons (drag them anywhere), a taskbar and
    a clock, hover details nearly everywhere, and right-click menus on the desktop, icons, title bars and
    taskbar buttons;
  - search in the start menu (press the Super/Windows key and type): programs,
    Control panel pages, files by their names and by the words in them, sums such as `12*7.5`, and Lock, Log out,
    Restart and Shut down;
  - windows that snap to halves and quarters of the screen (drag to an edge,
    or Super+arrows), four virtual desktops, Alt+Tab with pictures of the
    windows; a taskbar with pinned programs (right-click to pin), one button
    for all windows of a program, and pictures of them to click. Super+/ lists every shortcut;
  - a short tour at the first start, a Help program (Super+F1), a Run box
    (Super+R) and a menu of tools (Super+X);
  - network, volume and calendar panels by the clock, with past
    notifications (programs call `gui_notify`; scripts run `notify <text>`);
  - screenshots with Print Screen (Alt: the window, Super+Shift+S: a region),
    saved as PNG in `/Pictures`;
  - Files: copy, cut, paste, drag and drop, rename, a Trash that remembers
    where things came from, undo (Ctrl+Z), search, sorting, and an icon view
    with small pictures of pictures;
  - a system monitor (Ctrl+Shift+Esc) with the processor time, memory and
    threads of each program, and a button to end one;
  - shortcuts to your own files and folders on the desktop ("Put on the
    desktop" in Files; right-click an icon to remove it);
  - accounts, if you want them (Control panel > Accounts): a login
    screen, a home folder for each person that nobody else can open, a
    guest, and an administrator's password for changes to the system
    (`sudo`), asked for on a screen no other program can use;
  - a lock screen (start menu > the arrow by Shut down > Lock), with an optional password and
    locking after a few idle minutes, both set in Settings. With a
    password set, the desktop also starts locked. Only a salted hash of
    the password is kept. The lock guards the desktop, not the disk: the
    files on it are not encrypted;
  - windows that can be moved, resized, maximized and minimized, and
    scrolled with the mouse wheel;
  - a clipboard shared by all programs (select and copy in the terminal and
    the text editor), a terminal with tabs, split
    panes, 10000 lines to scroll and search, links to click and the usual
    escape sequences (colours, other screen, scroll regions, mouse);
  - in the text editor: undo and redo, find (Ctrl+F, then Ctrl+G for the
    next match) and replace all (Ctrl+R), go to a line (Ctrl+L), and line
    numbers and colours for C, JavaScript, Rust, rx, Python and shell files;
  - an image viewer for PNG, JPEG, GIF, BMP and PPM with zoom and panning;
  - a Control panel with a search box for settings: system information with live graphs; the network
    (adapter, DHCP or a fixed address, renew, traffic, a connection test);
    every PCI device and the driver running it; USB devices, with Eject for
    a USB RDX disk; every disk and what is on it; the screen mode (from
    the modes the firmware offers, used from the next start); power (shut
    down, restart, lock, the screen going black when idle); mouse and keyboard
    (forty layouts, with accents, dead keys and AltGr; key repeat, pointer,
    double-click and wheel speed); date and time (time
    zone, 12/24-hour clock, setting the time, internet time over NTP); and
    the desktop's settings (wallpaper, start-up, lock screen);
  - text in any script, as UTF-8, in every program, in file names and on the
    text console. Letters the font in use lacks are taken from others:
    RDX comes with Latin, Greek and Cyrillic, Chinese, Japanese and Korean,
    a few more scripts and 699 emoji. For others, copy a font (`.ttf`,
    `.otf` or `.ttc`) into `/Fonts`, or into `Fonts` in your own folder;
  - several keyboard layouts at once: Super+Space goes from one to the next,
    and the taskbar shows which it is (also on the login screen);
  - emoji and symbols to pick from, by name or by looking: Super+.;
  - themes: nine colours for windows and buttons, light or dark, glass of any
    of those colours and as clear as you like, all saved as one small file
    (Control panel, Themes; dark is also in the quick settings, Super+A).
    Every program follows them, and websites with dark colours are shown dark;
  - gadgets on the desktop: a clock, a meter for processors and memory, a
    calendar and a note to write on (right-click the desktop; drag them);
  - windows that fade in, shrink into the taskbar and come back out of it
    (a switch in Control panel, Themes);
  - windows that share a desktop by themselves (Super+Y), always above the others,
    small in the corner, or always opening at the same place (the window's menu);
  - ways to share the screen: rest on a window's maximise button (or Super+Z),
    pick a place, and the free places offer your other windows;
  - the windows that were open come back after a restart, where they were;
  - work that is not saved stops a restart or shutdown, and Paint asks before
    it closes;
  - what takes the space on the disk, as a map; which program uses the network, and how much;
  - backgrounds that move: drifting light, stars, snow;
  - how long each program was used, and focus time without notifications;
  - "Open with" in Files, once or always for that kind of file;
  - larger text, icons and pointer, and a magnifier for the whole screen
    (Super and + or -; Control panel, Easier to see);
  - files can be dragged from window to window, onto programs, the taskbar,
    the Trash and the desktop (Ctrl copies; resting on a taskbar button
    brings its window up; Esc lets go);
  - apps: terminal, file manager, web browser, text editor, Paint (layers, mixing, shapes, text, transparency; .ora, .png, .jpg),
    calculator (sums as written, whole numbers for programmers, graphs, units), a word processor (.docx, tables, pictures, PDF), a spreadsheet (200 functions, charts, .xlsx and .csv), sound recorder, photos (by month, albums, crop, colours), Mines, Solitaire, FreeCell, Chess, Snake, 2048, Blocks, Doom, a clock with alarms, a music player (library, playlists, covers, equalizer; MP3, FLAC, Ogg Vorbis, M4A), a PDF viewer (own renderer: search, copying, contents, links, locked files), a media player, system
    monitor and image viewer.
- **Sound:** an Intel HD Audio driver with a mixer, so several programs can
  play at once, each with a volume of its own; recording from the microphone
  (a sign in the taskbar shows who listens; `run.cmd mic` gives the virtual
  machine yours) or of what is played; `play file.wav`, `volume 50`,
  `volume music 50`, `recorder --seconds 5 a.flac`. Tested in QEMU, not yet
  on a real machine.
- **Settings for programs and scripts:** `cat /proc/settings` lists the
  kernel's settings, and writing `name=value` to it changes one (for
  example `write /proc/settings net.mode=dhcp`). They are kept in
  `/system.cfg`. `lspci` lists the PCI devices; `timesync` sets the clock
  from an internet time server; `date -u` shows UTC; `dmesg` (or
  `/proc/log`, or the Kernel log window) shows what the kernel reported
  since it started, including programs that crashed. See [ROADMAP.md](ROADMAP.md)
  for what is planned next.
- **Packages and services:** a program can be put into one signed file
  (`.rdxapp`) and installed by opening it, or by name from a folder or a web
  address with `pkg`; nothing is installed from a file that was changed, or
  over one that somebody else signed. `python tools/mkpkg.py` makes such
  files on the PC. `service` runs programs in the background and starts them
  again when they die (`user/programs/services.c` says how they are described).
- **Languages:** a small scripting language (`rx`) and a C compiler that runs
  inside RDX (`c-comp`).
- **Web browser** (`user/programs/browser.c` and `user/web/`):
  - HTML parsing and the CSS cascade;
  - layout: block, inline, flex, grid and tables;
  - TrueType, OpenType and web fonts (WOFF, WOFF2), emoji in colour;
  - backgrounds, gradients, rounded corners and shadows;
  - a JavaScript engine with a DOM, `fetch`, iframes and workers; WebAssembly;
  - canvas, and WebGL 1 and 2 drawn by the processors (`user/softgl.c`): no
    graphics card is needed;
  - tabs, each a program of its own: one that crashes or hangs leaves the
    others alone; they come back after a restart; bookmarks (Ctrl+D), the pages
    visited (Ctrl+Shift+O), and suggestions while typing an address;
  - finding words on the page (Ctrl+F), zoom remembered for each site, pages
    made simple to read (F9) or saved with their pictures (Ctrl+S).

## Building and running

Windows is needed for the build scripts. Install:

- [Rust](https://rustup.rs), then `rustup target add x86_64-unknown-uefi`
- LLVM (clang and lld-link): `winget install LLVM.LLVM`
- QEMU, which includes the UEFI firmware: `winget install SoftwareFreedomConservancy.QEMU`
- Python 3, only for the tests and tools

Then:

```
build.cmd        builds everything into build\
run.cmd          builds and boots RDX in QEMU
run.cmd nobuild  boots the last build
run.cmd big      gives it 4 GB of memory and 8 cores (instead of 2 GB and 4)
run.cmd bigger   makes its disk bigger first (8 GB, or: run.cmd bigger 20)
```

RDX starts the desktop when it boots. Use **RDX → Log out** for the text
console; there, type `help` for the commands, or `desktop` to go back.
To boot to the text console instead, untick the option in Settings, or
start QEMU with `-fw_cfg name=opt/rdx/boot,string=text`. Files you create
are saved to `build\disk.img`, in RDX's own filesystem
([docs/rdxfs.md](docs/rdxfs.md)); `fsck` looks it over. RDX only ever
writes to a disk whose first sector starts with `RDXDISK1` or `RDXDISK2`,
so it leaves other disks alone.

## Tests

```
python tools/smoke.py
```

This boots RDX several times in QEMU and checks around 200 things: the
shell, the filesystem, processes, networking, TLS, the desktop and the
browser. Its parts run at the same time, in about a minute and a half;
`--part browser` (or `core`, `net`, `usb`, `desktop`, `disk`, `doom`, `inputs`, `accounts`, `line`, `apps`) runs one, `--serial` runs them one
after the other. To run a few commands in a fresh VM:

```
python tools/try.py "ls" "cat /proc/version"
```

`tools/fuzz/run.py` feeds the parsers (pictures, fonts, pages, scripts,
videos, certificates ...) random input on this PC, with LLVM's libFuzzer:
`--seconds 600 image font` for some of them, `--found` for everything that
broke one once. In RDX, `callstorm` makes random system calls, and
`callstorm programs` starts damaged program files.

`tools/test262.py` runs a sample of [test262](https://github.com/tc39/test262),
the JavaScript standard's own tests, in a build of the browser that runs on
Windows (`tools/host/hostrun.py`).

`tools/layoutdiff.py` compares how RDX and headless Chrome lay out a page,
element by element. `tools/desktopshot.py` boots into the desktop, clicks
and types through QEMU, and saves screenshots:

```
python tools/desktopshot.py shots/run "wait 14" "shot boot" "key t" "wait 3" "shot terminal"
```

The filesystem is also tested on its own, with random work and power cuts
on a pretended disk (from `tools/fstest`; the numbers are cuts and a seed):

```
cargo run --release --target x86_64-pc-windows-msvc -- 300 1
```

TCP, too, over pretended lines that lose, delay and double packets (from
`tools/nettest`; the numbers are conversations and a seed):

```
cargo run --release --target x86_64-pc-windows-msvc -- 400 1
```

## Layout

```
src/            the kernel (Rust)
user/           the C library and shared code (gui, images, inflate, brotli, tls, x509)
user/programs/  every program; each .c file becomes a .exe
user/web/       the browser engine: HTML, CSS, layout, painting, fonts, JavaScript
user/files/     copied onto the boot disk: start page, scripts, fonts, CA certificates
tools/          test scripts and generators
tools/webtests/ pages for the browser tests
```

## Third-party data

These files in `user/files` come from other projects, under their own licences:

- the Liberation fonts (SIL Open Font License; `liberation-license.txt`)
- DejaVu Sans (`dejavu-license.txt`)
- Noto Sans CJK (SIL Open Font License; `noto-license.txt`)
- the Brotli dictionary (MIT; `brotli-license.txt`)
- `roots.pem`, Mozilla's CA certificate list (MPL 2.0)

`user/doom` is id Software's Doom by way of doomgeneric, a separate program under the GPL
version 2 (`user/doom/LICENSE`; what was changed for RDX is in `user/doom/README`). The game data
is not in this repository: put `freedoom1.wad.gz` and `freedoom2.wad.gz` (Freedoom, packed with
gzip) into `games` before building, or copy your own `DOOM.WAD` into `/Games` on RDX.

Everything else was written for RDX, the emoji font (`tools/genemoji.py`) too. The font
`tools/webtests/rdxtest.ttc`, for tests only, is made of a few letters of Liberation Sans and is
under the same licence.
