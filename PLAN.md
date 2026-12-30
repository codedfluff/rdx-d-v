# The big plan: what Windows and Linux have, and RDX needs

`ROADMAP.md` tells what was built and how. This file is the work list from
here on: what a grown-up OS has that RDX lacks, in the order to build it.

Marks: [ ] to do, [~] partly done, [x] done and tested. Sizes: **S** small,
**M** medium, **L** large, **XL** a project of its own.

## Where RDX stands

| | Windows / Linux | RDX today | Wave |
|---|---|---|---|
| Files on disk | Huge disks, only what is needed is read | Its own filesystem (RDXFS) with a journal, checksums and a page cache; one disk, no other formats yet | 2 |
| Memory protection | Data cannot run as code, random addresses, kernel kept out of program memory | Programs are apart from each other and the kernel, but none of these three | 1 |
| Memory | Files mapped, shared pages, swap | A heap that grows, shared memory blocks; no mapping, no swap | 3 |
| Programs | Priorities, limits, services that restart | Fair turns for all; nothing restarts by itself | 3 |
| People | Accounts, permissions, administrator | One user who may do everything | 4 |
| Shell | Scripts with if/for/functions, `*.txt` | Scripts as in a POSIX shell, about 120 tools; no job control or history search yet | 5 |
| Text | Every language | Programs draw and type ASCII; only the browser knows Unicode | 6 |
| Network | IPv4 and IPv6, firewall, sharing | IPv4, TCP, UDP, TLS 1.3; early packets are dropped, no congestion control | 7 |
| Software | Package manager, signed updates | Programs are fixed when RDX is built | 8 |
| Desktop | Decades of comfort | Glass, search, snapping, overview, themes done; see wave 9 for the rest | 9 |
| Apps | Mail, office, PDF, archives | About 80 small programs, a browser, a media player | 10 |
| Hardware | Nearly everything | SATA, Intel network, HD Audio, USB keyboard/mouse/drives | 12 |
| Developing | Compilers, debuggers | A small C compiler, an editor with colours | 13 |

## Rules while working

1. Build and test in the scratch copy: RDX may be running from `build/`.
2. A step is **done** when its own check passes, the full `tools/smoke.py`
   passes, anything visible has been looked at in a screenshot, and it is
   ticked here, committed and pushed.
3. Every step adds a check to `tools/smoke.py` or a page to `tools/webtests`,
   so it stays working.
4. Only disks marked as RDX's own are ever written. **Never** change
   `build/disk.img` while testing; tests use scratch disks.
5. A new disk format keeps the old one readable, and keeps the old data until
   the new copy has been read back and compared.
6. Kernel changes are tried with 1, 4 and 8 processors (`RDX_CPUS=8 python tools/smoke.py`).
7. Speed is measured before and after; a step that makes RDX slower is not done.
8. Stuck on a step after three honest tries: write down why here, go on with
   the next, come back later.
9. Ask first: downloading other people's code, anything that touches a real
   PC's disks, anything that costs money or needs an account.

---

## Wave 1: it does not fall over

*Goal: a crash is contained, explained and recovered from.*

- [x] 1.1 Crash window: which program, what happened in plain words, "Open again", details to copy (S)
- [x] 1.2 Crash reports kept in `/crashes`: registers, a list of calls with function names, the last log lines (M)
- [x] 1.3 The build writes a symbol file per program, so addresses become names (S)
- [x] 1.4 The desktop itself comes back after a crash, with the programs still open (M)
- [x] 1.5 Browser: a tab that crashes shows "this page crashed", other tabs live on (one process per tab) (L)
- [x] 1.6 "Not responding": a stuck window is greyed and can be ended (S)
- [x] 1.7 Memory running low: a warning, then ending the biggest program is offered (never done unasked: there may be work in it); never a frozen machine (M)
- [x] 1.8 Data cannot run as code (NX), code cannot be written (M)
- [x] 1.9 The kernel cannot run or touch program memory by accident (SMEP, SMAP): all system calls copy through checked helpers (L)
- [x] 1.10 Programs, their stacks and heaps at random addresses (ASLR) (M)
- [x] 1.11 Guard pages under every kernel and thread stack; stack protector in programs (S)
- [x] 1.12 Random-input tests for each parser: PNG, JPEG, fonts, SVG, HTML, CSS, JS, MP4, certificates, each system call (L)
- [ ] 1.13 A soak test: open, use and close every program for an hour; memory must return to where it was (M)

- [x] 1.15 Programs may work on each other's memory: read, change, share, allocate, start threads there; what breaks from it crashes alone, and its report names who did it (M)

**Check:** `crash`, `evil` and a program filling all memory leave the desktop usable; the random-input tests run clean.

## Wave 2: a real filesystem

*Goal: big disks, big files, instant saves. The biggest gap of all.*

- [x] 2.1 RDXFS: blocks, directories as trees, files in extents, checksums; written up in `docs/rdxfs.md` first (L)
- [x] 2.2 A journal, so that power loss at any moment leaves a sound disk; tested by cutting power at hundreds of random writes (L)
- [x] 2.3 A page cache: only what is used is in memory; written back in the background; `sync` (L)
- [x] 2.4 Files opened and read in pieces everywhere (seek, append, cut short), up to terabytes; the 64 MiB limit goes (M)
- [x] 2.5 Moving over from the snapshot format, by rule 5, with the old disk kept (M)
- [x] 2.6 `build.cmd` makes a larger disk (a sparse 8 GB file) for new set-ups; "Make this disk bigger" for old ones (S)
- [x] 2.7 Owner, group and permissions on each file (used in wave 4); symbolic links (M)
- [ ] 2.8 Mounting: several disks in one tree, `/disks/NAME`, `mount`, `umount` (M)
- [ ] 2.9 GPT partitions; FAT32 and exFAT, reading first, then writing on USB sticks only when the user says so (L)
- [ ] 2.10 ext4 and NTFS, reading only (L each)
- [ ] 2.11 ISO files opened like folders (S)
- [x] 2.12 `fsck`: check and repair, run after an unclean stop (M)
- [x] 2.13 Programs are told when a folder changes (file watching); Files updates by itself (M)
- [ ] 2.14 Restore points: snapshots of the whole tree, cheap because blocks are shared; earlier versions of a file in Files (L)
- [ ] 2.15 Locks on files, so two programs do not spoil one another's work (S)

**Check:** a 3 GB file is copied on a machine with 512 MB of memory; 500 power cuts, no damage.

## Wave 3: processes and memory like the big ones

- [x] 3.1 Pages given when first touched, for heaps and stacks (M)
- [ ] 3.2 `mmap`: files and plain memory; programs loaded this way and shared between copies (L)
- [ ] 3.3 Copy on write; `fork` for programs carried over from Unix (L)
- [ ] 3.4 Swap: compressed in memory first, then on the RDX disk (L)
- [x] 3.5 Priorities: what the user looks at first, background work last; `nice` (M)
- [ ] 3.6 Limits per program: memory, processor, open files (M)
- [x] 3.7 Waiting without polling: a futex, and one call that waits for files, sockets, timers, processes and windows (M)
- [x] 3.8 All network and local calls sleep until woken instead of retrying (M)
- [x] 3.9 Timers finer than 10 ms; no ticking when idle, so that an idle RDX uses next to no processor (M)
- [x] 3.10 Services: described in files, started in order, restarted when they die, `service` and a Control panel page (M)
- [x] 3.11 Tasks at set times (cron) (S)
- [ ] 3.12 Shared libraries: one copy of `gui`, `ui` and `tls` for all programs (L)
- [x] 3.13 Clean shutdown: programs are asked to save, files are written, then off (S)
- [ ] 3.14 Faster start: measure each boot step, do the slow ones side by side (M)

**Check:** the browser scrolls smoothly while `primes` keeps every core busy; idle use under 1 % of one core.

## Wave 4: people and safety

- [x] 4.1 Accounts: a login screen with pictures, home folders `/home/NAME`, a guest (L)
- [x] 4.2 Passwords stored with a slow salted hash (Argon2id) (M)
- [x] 4.3 File permissions enforced in the kernel; `chmod`, `chown`, a Permissions page in Files (M)
- [x] 4.4 An administrator prompt for system changes, on a dimmed screen other programs cannot draw on or type into; `sudo` (M)
- [ ] 4.5 App permissions: files, network, screen, microphone, asked for at first use, listed in the Control panel (L)
- [ ] 4.6 Sandboxes: a program can give up rights for good; the browser's pages, image and video decoders use it (M)
- [ ] 4.7 Firewall: rules per program and port, asks when a program starts to listen (M)
- [x] 4.8 A key store for passwords and certificates, opened by login; the browser saves passwords in it (M). Opened by a master password of its own, not by the login: without accounts there is no login to open it with. No certificates (nothing here has any of its own yet)
- [ ] 4.9 Encrypted home folders (AES-XTS), later the whole disk (L)
- [x] 4.10 A security log: logins, refused access, changes of settings (S)
- [ ] 4.11 Switch user without closing programs (M)

**Check:** a guest cannot read another's files, by any system call, tried by a test that goes through them all.

## Wave 5: shell and tools

- [x] 5.1 Wildcards `*`, `?`, `[a-z]`, `{a,b}`, `~` (S)
- [x] 5.2 `if`, `for`, `while`, `case`, functions, `$(...)`, `$((1+2))`, arguments, single quotes, here-documents (L)
- [x] 5.3 Command lines of any length (now 250 characters) (S)
- [x] 5.4 Job control: Ctrl+Z, `jobs`, `fg`, `bg` (M)
- [x] 5.5 History kept across restarts, Ctrl+R search, grey suggestions, colours as you type, Tab for options (M)
- [x] 5.6 Aliases, `~/.shrc`, a prompt you can change (S)
- [x] 5.7 `2>`, `2>&1`, `|&` (S)
- [~] 5.8 (all but `lsof`) Missing tools: `ln`, `chmod`, `stat`, `file`, `diff`, `patch`, `cut`, `tr`, `sed`, `awk`, `xargs`, `basename`, `dirname`, `test`, `expr`, `bc`, `cal`, `which`, `time`, `watch`, `timeout`, `split`, `cmp`, `sha256sum`, `base64`, `strings`, `mktemp`, `nice`, `pgrep`, `pkill`, `lsof` (L together)
- [x] 5.9 `tar`, `zip`, `unzip`, `gzip` (M)
- [x] 5.10 A `less` with search, and `man` pages for every program, also as a help app (M)
- [x] 5.11 Terminal: tabs, split panes, a long history to scroll and search, links to click, all the usual escape codes (M)
- [ ] 5.12 `ssh` and `scp`, and an SSH server (off unless switched on) (L)
- [ ] 5.13 An editor for the terminal with vi keys (M)

**Check:** a set of 100 shell scripts gives the same output as under a POSIX shell.

## Wave 6: every language, everyone

- [x] 6.1 UTF-8 in all programs, file names and the terminal (L)
- [x] 6.2 Text drawing shared with the browser: any font, missing letters taken from another font, emoji (L)
- [ ] 6.3 Arabic and Hebrew right to left; joined letters; Indic scripts (L)
- [x] 6.4 Keyboards: more layouts with accents and dead keys, AltGr, a switcher by the clock (M)
- [ ] 6.5 Typing Chinese, Japanese and Korean (L)
- [x] 6.6 An emoji and symbol picker (Super+.) (S)
- [ ] 6.7 RDX itself in other languages; dates, numbers and money by region (M)
- [ ] 6.8 A tree that describes what is on screen, and a screen reader using it (L)
- [ ] 6.9 Every program usable by keyboard alone; high contrast; sticky and slow keys; less movement (M)
- [ ] 6.10 Spelling checks in every text box (M)

**Check:** a file named `žluťoučký_日本語_🎉.txt` can be made, renamed, searched, edited and shown everywhere.

## Wave 7: network

- [x] 7.1 TCP: early packets kept, congestion control (CUBIC), selective acknowledgements; measured on a line with 2 % loss (L)
- [x] 7.2 DHCP renewal, a DNS cache, several DNS servers, `/etc/hosts` (S)
- [ ] 7.3 IPv6 (L)
- [ ] 7.4 Encrypted DNS (over HTTPS), as a choice (S)
- [x] 7.5 `netstat`, `traceroute`, a packet log with a window, a speed graph per program (M)
- [ ] 7.6 HTTP/2 everywhere it is offered, then HTTP/3 with QUIC (L, XL)
- [x] 7.7 WebSocket for programs and pages, if any part is missing (S)
- [ ] 7.8 Shared folders: SMB client (Windows shares), then a server (L each)
- [ ] 7.9 Other machines found by name (mDNS) (M)
- [ ] 7.10 VPN with WireGuard (L)
- [ ] 7.11 Remote desktop: see and use RDX from another machine (VNC), off by default (M)
- [ ] 7.12 Loopback and several adapters at once (M) (loopback is there; one adapter at a time)

**Check:** downloads as fast as the host's line allows, and half that at 2 % loss.

## Wave 8: getting and keeping software

- [x] 8.1 The `.rdxapp` package: program, icon, help, permissions, version, signature (M)
- [x] 8.2 `pkg install`, `remove`, `list`, `upgrade`, `search`, with needed packages (M)
- [ ] 8.3 An app store window, from a signed list at an address of the user's choosing (M)
- [x] 8.4 Uninstall page in the Control panel, with sizes (S)
- [ ] 8.5 System updates: signed, two copies of the system, back to the old one if the new does not start (L)
- [ ] 8.6 The existing programs split into "system" and "can be removed" (S)
- [ ] 8.7 Backup and restore of a home folder, to a USB drive or a share (M)
- [ ] 8.8 Recovery screen at start: safe mode, restore point, check the disk, reset (M)

**Check:** an update cut off halfway starts the old version; a changed package is refused.

## Wave 9: the desktop, finished

- [x] 9.1 Every window drawn at once by several processors, only what changed; 60 pictures a second at 4K (L)
- [ ] 9.2 Several screens, each with its size, scale and place (L)
- [ ] 9.3 Sharp scaling from 100 to 300 %, per program (M)
- [x] 9.4 The first-start tour and a help app (S)
- [x] 9.5 Notifications grouped by program, with buttons and answers; a calendar in the clock's panel (M)
- [x] 9.6 Search inside files: an index kept up to date by 2.13 (L)
- [x] 9.7 Clipboard: pictures and formatted text, history kept, pinned entries (M)
- [x] 9.8 Screenshot tool: part, window, delay, draw on it; screen recording to video (M)
- [x] 9.9 Pointer themes and pointers for sizing, text and links (S)
- [x] 9.10 Slide show, a different picture per desktop, living backgrounds (S)
- [ ] 9.11 Taskbar at any side, small icons, hides by itself (S) (hiding, icons without titles, and the top of the screen are there; left and right are not)
- [x] 9.12 Tiling mode, as in i3 and Hyprland, per desktop (M)
- [x] 9.13 Shortcuts you can change; a list of them on Super+/ (M)
- [x] 9.14 Sheets that slide down for "Save?", a common colour and font chooser, a print window (M)
- [x] 9.15 Undo in Files; copying with pause, speed graph and "replace or keep both?" (M)
- [x] 9.16 Files: tabs, two panes, tags, picture and document previews, bulk rename (M)
- [x] 9.17 Picture in picture, always on top, window rules (S)
- [ ] 9.18 Touch and touchpad gestures (M)
- [x] 9.19 Focus time, and how long each program was used (S)
- [x] 9.20 Run box (Super+R), Super+X menu, Super+I settings, Super+L lock: every well-known key does what people expect (S)

**Check:** a person who knows Windows finds each of 40 everyday tasks without help.

## Wave 10: apps

- [x] 10.1 Archives opened like folders in Files (M)
- [x] 10.2 Text editor: tabs, find in files, several cursors, automatic recovery (M)
- [x] 10.3 PDF viewer; printing to PDF from every program (L)
- [x] 10.4 Word processor: formatted text, pictures, `.docx` in and out (XL)
- [x] 10.5 Spreadsheet: formulas, charts, `.csv` and `.xlsx` (XL)
- [ ] 10.6 Mail: IMAP and SMTP, several accounts (L)
- [x] 10.7 Calendar and contacts, with reminders (M)
- [x] 10.8 Photos: library, crop, colours, albums (M)
- [x] 10.9 Paint: layers, shapes, text, selections, transparency (M)
- [x] 10.10 Music: library, playlists, covers, equalizer; MP3, FLAC, Ogg Vorbis (L)
- [ ] 10.11 Video: subtitles (done: .srt and .vtt files beside the video), speed (done: 50 to 200 per cent, voices keep their pitch, in the browser's videos too), more formats (VP9, AV1) (L)
- [x] 10.12 Sound recorder; a mixer with a slider per program (M)
- [x] 10.13 Notes with check lists; sticky notes on the desktop (S)
- [x] 10.14 Calculator: scientific, programmer's, graphs, units (S)
- [x] 10.15 Password manager on top of 4.8 (M)
- [x] 10.16 Disk manager: what takes the space, health, formatting of marked RDX disks (M)
- [x] 10.17 Games: Snake, Minesweeper with sizes, Chess, 2048, FreeCell (S each)
- [ ] 10.18 3D: a software OpenGL subset with a demo and a game (L)
- [ ] 10.19 Opus sound (M). Its code tables have to come from the standard's text (RFC 6716)

**Check:** each app opens, edits, saves and reopens its files, tested by a script.

## Wave 11: the browser

- [x] 11.1 The last long pauses on heavy pages (L). Done another way than planned: scripts are still read and run where they were, but the window is looked after meanwhile
- [ ] 11.2 A bytecode engine for JavaScript, then a compiler for hot functions (XL)
- [x] 11.3 New style sheets add to the rules instead of reading all again (M)
- [x] 11.4 A cache on disk for pages, pictures and scripts (M)
- [x] 11.5 Bookmarks, history, address suggestions, tabs back after a restart (M)
- [x] 11.6 Find in page, zoom, reader view, save page (M)
- [x] 11.7 Private windows, settings per site, clearing of data (M)
- [ ] 11.8 Developer tools: elements, console, network, script stepping (L)
- [x] 11.9 Canvas complete, WebGL in software, WebAssembly (XL)
- [ ] 11.10 Media in pages with sound and video in step (L)
- [ ] 11.11 Service workers, IndexedDB, notifications, clipboard, drag and drop (L)
- [ ] 11.12 test262 from 86 % to 95 %; a chosen set of web-platform tests (L)
- [ ] 11.13 Extensions; a content blocker built in (L)
- [ ] 11.14 Twenty well-known sites compared with a big browser by picture, every week (M)

**Check:** the 20 sites open without a pause over 100 ms and look right.

## Wave 12: hardware

- [ ] 12.1 virtio: disk, network, graphics, for speed in virtual machines (M each)
- [ ] 12.2 NVMe disks (M)
- [ ] 12.3 Interrupts by message (MSI-X) for all drivers, instead of polling (M)
- [ ] 12.4 USB: hubs, headsets, gamepads, webcams, network sticks, printers (L)
- [ ] 12.5 Network cards: Realtek 8139/8168, Intel e1000e/igc (L)
- [ ] 12.6 ACPI's AML: battery, lid, brightness, temperature, fans (XL)
- [ ] 12.7 Sleep and wake; processor speeds and deep idle (L)
- [ ] 12.8 Laptop touchpads and keyboards over I2C-HID (L)
- [ ] 12.9 Bluetooth: mouse, keyboard, sound (XL)
- [ ] 12.10 Wi-Fi for one common chip (XL; needs the maker's firmware file: ask first)
- [ ] 12.11 Graphics: modes and a second screen on Intel chips; 3D much later (XL)
- [ ] 12.12 Printing over the network (IPP) (M)
- [ ] 12.13 Kernel drivers that can be loaded, or run as programs that can be restarted (L)
- [ ] 12.14 RDX on a USB stick for real PCs, touching no other disk; a list of tested machines (M; the user tries it)
- [ ] 12.15 An installer beside another system (L; only after 2.2, 2.12 and 12.14, and only with the user's yes)

**Check:** smoke passes with each virtual device; real PCs are the user's to try.

## Wave 13: made for making things

- [ ] 13.1 A full C library (stdio, math, locale, time, pthreads, sockets with the usual names) (L)
- [ ] 13.2 `c-comp`: all of C11, faster output, several files, libraries, assembler, linker (XL)
- [ ] 13.3 `make` and `git` (L each)
- [x] 13.4 Build and run from the editor, click an error to go there (M)
- [ ] 13.5 Debugger: breakpoints, stepping, variables (L)
- [ ] 13.6 Profiler with a flame graph; `strace` (M)
- [ ] 13.7 A scripting language with windows and files: grow `rx`, or carry over Lua (M)
- [ ] 13.8 Known programs carried over, each asked for first: SQLite, Lua, zlib (M each); Doom has wave 14
- [ ] 13.9 Linux programs run directly: static ones, then with libraries (XL)
- [ ] 13.10 RDX builds RDX's programs, then its kernel (XL)
- [ ] 13.11 Help for programmers: every call, with examples that run (M)
- [ ] 13.12 Tests on each push (GitHub Actions) (M)

**Check:** a program is written, built, debugged and packaged without leaving RDX.

## Wave 14: it runs Doom

If it has a screen and does not run Doom, it does not count as a computer.
"Runs" means a person can play all of it, not that a title picture appears.

- [x] 14.1 Keys as they go down and up, several at once, for programs in windows and with the whole screen (now they only get typed characters): walk, turn and shoot together (M)
- [x] 14.2 The mouse kept by a window: movement without end, pointer hidden, Esc gives it back (S)
- [x] 14.3 The C library parts it needs: files read at a place in them, `sscanf`, `qsort`, `atexit` and the like, a header with the usual names (13.1 begins here) (M)
- [x] 14.4 A timer good for 35 steps a second without drift (with 3.9), and pictures that never tear (S)
- [x] 14.5 Doom itself: the published source (GPL), kept in its own folder with its licence, with only the screen, keys, sound and clock written for RDX. **Asked for first**: the download, and which version (M)
- [x] 14.6 The game data: the free Freedoom levels, or the user's own `DOOM.WAD` dropped into Files. **Asked for first** (S)
- [x] 14.7 A window that can be any size, sharp and in the right shape; F11 for the whole screen (S)
- [x] 14.8 Sound effects: 8 at once, louder when near, from the correct side (S)
- [x] 14.9 Music: the game's scores played by a synthesizer of our own (M)
- [x] 14.10 Saved games and settings that are there after a restart (S)
- [ ] 14.11 Two players over the network, on two machines running RDX (M)
- [x] 14.12 An icon, a place in the start menu, a file type for `.wad`, a page in Help (S)

**Check:** the game's own recorded demos play to the end with the same result as on other systems (that proves all of the game's rules, step by step); 35 pictures a second at 1280x800 with a core to spare; a level finished by keys sent from a test; saved, restarted, loaded, still there; an hour of demos leaves memory where it was.

---

## Order of work

Waves 1 and 2 come first: nearly everything else stands on them. After that
the waves are mixed, so that each stretch has something to see as well:

1. **Solid:** 1.1-1.4, 1.6-1.8, 1.11 (done)
2. **Disk:** 2.1-2.6, 2.12, then 3.13 (done)
3. **Doom:** 14.1-14.10, 14.12 (with 3.9) (done)
4. **Handy:** 5.1-5.3, 5.6-5.9, 9.4, 9.20, 11.5 (done but for `lsof` of 5.8)
5. **Quick:** 3.1, 3.5, 3.7-3.9, 11.1, 11.3, 11.4
6. **Safe:** 1.9, 1.10, 1.12, 2.7, 4.1-4.4 (done)
7. **World:** 6.1, 6.2, 6.4, 6.6, 7.1, 7.2
8. **Software:** 8.1, 8.2, 8.4, 3.10 (done)
9. **Pleasant:** 9.1, 9.5-9.8, 9.15, 9.16, 10.1, 10.2, 10.7, 10.13 (done)
10. The rest, by what is most missed in daily use: 11.6, 1.5, 5.4, 5.5, 5.11, 10.10, 10.3, 10.12, 10.14, 11.9, then the others.

## Log

One line per finished stretch: date, what, numbers, what was not tested.

- 2026-12-26: plan written.
- 2026-12-26: 1.1, 1.2, 1.3, 1.8, 1.11, 1.15 (part of Solid): full smoke passes with 1 and 4 processors, the network part also with 8; `primes` and `pingpong` as fast as before. Not tried on a real PC.
- 2026-12-26: **Solid finished** with 1.4, 1.6, 1.7: the desktop is back within a second of a crash, windows and unsaved text as they were, a locked screen still locked; a stuck window is greyed after 5 s; with all 512 MB taken new programs still open. Not tested: a real PC, a crash of the desktop while the browser plays a video.
- 2026-12-26: **Disk finished** (2.1-2.6, 2.12, 3.13): 3 GB written, copied and read back with 512 MB of memory (98 MB/s written, 260 MB/s read, in QEMU); 1,504 + 1,200 power cuts on a pretended disk that loses and reorders writes (`tools/fstest`), 318 more while moving over from the old format, no damage; 500 of 500 sudden stops of the whole machine in QEMU while it wrote, every file whole; a copy of a real old disk moved over with all files, as it was and made 8 GB. Smoke has a sixth part, `disk` (`RDX_CUTS=500`, `RDX_BIG=1` for the long runs). Repairing brings back what can still be read, not everything. Not tested: a real PC, disks over 8 GB, a program that ignores being asked to end.
- 2026-12-26: **Doom finished** (14.1-14.10, 14.12, 3.9): the four recorded demos of Freedoom play to their ends (95-157 pictures a second when not held back), a level is finished by keys sent from a test, 35 pictures a second over the whole screen with the processor busy 9 % of the time; an hour of demos: memory 300.8 MiB at its start and at its end, no gaps in the sound, still answers. A demo that ends as recorded shows that the rules are followed, but the same demos were not played by another Doom for comparison: nothing from the downloads was run on the PC. Not there: two players, `-merge`, most of DEHACKED (only texts and frames). Not tested: a real PC, real loudspeakers, the original `DOOM.WAD`.
- 2026-12-26: 5.1, 5.2, 5.3, 5.6, 5.7, 5.9 and nearly all of 5.8 (part of Handy): 137 shell scripts print in RDX exactly what they print under dash with the GNU tools (`tools/shtests`). `sleep` counts seconds now, `mv` replaces a file in one step (1,504 more pretended power cuts, no damage), `setjmp` is in the C library. `bc`, `zip`, `watch`, `cal` and `file` were only checked by a few examples each.
- 2026-12-26: **Handy finished** but for `ln`, `chmod`, `nice` and `lsof` of 5.8, with 9.4, 9.20 and 11.5: a tour at the first start, Help, the Run box, menus by keyboard (Super+X, Ctrl+Alt+Delete), bookmarks, the pages visited, suggestions under the address bar, and tabs that come back after a restart. Smoke passes in 165 s (it was 143 s). The tour, clicks on suggestions and the page of bookmarks were looked at in pictures and have no check in smoke. Not tested: several browser windows changing bookmarks at the same time, a history of thousands of pages, a real PC.
- 2026-12-26: **Correction:** until today most parts of the smoke test ran with one processor whatever was asked for; only the network part (and Doom) had four. What the lines above say about 4 and 8 processors holds for those parts only. `RDX_CPUS` now sets it for every part (4 if it is not set), and each part checks that they all run.
- 2026-12-26: 3.1 and 3.5 (part of Quick): memory comes when it is first touched (64 MiB asked for: 20 us, was 10 ms; a program from start to end 25 us, was 44, with one processor). With 24 busy programs, one that waits gets its turn within 0.2 ms, was up to 105 ms. Measured in QEMU only. With several processors, waking one that has nothing to do costs about 50 us there (`pingpong`), before and after; not improved yet.
- 2026-12-26: 3.7 and 3.8 (part of Quick): the network card interrupts now (by message, or by its old line) where it was asked every 10 ms: a small page from the PC takes 1.8 ms, was 12 to 17; a big file 64 to 147 MB/s, was 16. `poll` wakes only those it concerns and can wait for a process; locks between threads sleep (`word_wait`, `cond_wait`). Measured in QEMU with its two Intel cards, against a server on the same PC: over a real line the line decides. Not tried on a real card.
- 2026-12-26: 11.4 (part of Quick): the browser keeps pages, style sheets, scripts and pictures on the disk by the rules of HTTP (max-age, ETag, no-store, Vary), 192 MB at most, for each site its own. A page with 40 scripts from a server that takes 40 ms to answer: 0.36 s the first time (as without the cache), 0.06 s after that. Reloading asks the servers; forgetting the history empties it. Not tried: a cache that is full for real, two browsers at once, permanent redirects (they are not kept).
- 2026-12-26: 11.3 (part of Quick): each style sheet keeps its rules; one that comes, changes or goes is read alone, and only elements its rules apply to are worked out again (held against working out all: 231 times, 0 wrong). 100 new sheets one by one on a page with 3000 rules and 3000 elements: 172 ms, was 443; 1000 times insertRule 53 ms, was 4106. getComputedStyle knows margins, paddings, borders, variables and more (it said 0px).
- 2026-12-26: found by a check that failed once: since the first commit new programs started with the floating point registers of whoever had used the memory before, so sin, exp and the like could be wrong right after a start. They start clean now, signal handlers too (fputest).
- 2026-12-26: 11.1, and with it **Quick finished**: while a script runs or is read, and while a page comes, the window scrolls, takes an address and leaves the page. Pictures, late style sheets and fonts come in the background, each asked for once, and are decoded on other threads; `<link>` has load events, `loading=lazy` waits. A changed class, place or `:has()` works out only what rules with it are about. Longest time without looking at mouse and keys: Roblox 2385 ms before, under 100 now; Wikipedia (36,000 nodes) 942, now 108; YouTube search 1470, now 132 (collecting garbage among a million objects); GitHub under 100. The page is done after 13 s (was 17), 4.4 (9) and 8 (11). Those times are from the browser running on the PC itself, not in RDX. A leak found on the way: what arrays hold did not count towards the next garbage collection, a simple loop could take 700 MB. Not done: clicks in the page and its own scripts still wait for the script that runs; a script Roblox has takes 1.3 s, why was not looked at. Not tried on a real PC.
- 2026-12-26: 1.9 and 1.10 (part of Safe): the processor stops the kernel when it reads or runs a program's memory other than through the checked copies (SMEP, SMAP, UMIP; QEMU has them with `-cpu max`, which `run.cmd` uses now); `panic read` and `panic run` try it: only that program ends. Every program, its heap, its stacks and its shared memory are somewhere else at each start (`where`; about 20 bits for the program, more for the stack); programs made by `c-comp` in RDX stay at their address, only the rest moves. A program that edits another asks with `proc_base` where it is. Starting programs and system calls take as long as before. Not tried on a real processor.
- 2026-12-26: found by a check that failed once with 8 processors: the browser worked out addresses in buffers its download threads shared. Of 150 requests that were sent on to another address while the page worked out its own, 6 to 16 went to a wrong one (`sentonto.html`; none now). It had been there since pictures and scripts are fetched by several threads. The same buffers were written past their end by an address with more than 1,023 characters after the `?`. GIF pictures decoded at the same time shared a table, and `document.cookie` did not take the lock the downloads take: both fixed, both found by reading, without a test of their own.
- 2026-12-26: 1.12 (part of Safe): random input for what reads things from outside. `tools/fuzz/run.py` (on the PC, with libFuzzer) for pictures, inflate, brotli, certificates, MP4, H.264, AAC, shell patterns, HTML, CSS, scripts (read only, and run), regular expressions, SVG and fonts; `callstorm` (in RDX) for system calls and, as `callstorm programs`, for damaged program files. Found and fixed: a kernel panic when `pty_open` failed in a program that was being ended on another processor; a fault in the kernel when a program asked for a thread of its own at an impossible address; `kill` could end the kernel's own disk, network and USB threads for good; the browser crashed on a lone `\\` in a script, `minmax(100px)`, numbers like 1e400, `<:`, SVG text that is not UTF-8, page addresses longer than its buffers (all are 2,048 now), and stopped on `<use>`s that contain themselves, some fonts and boxes with giant borders; a JPEG table was read past its end; the page about an address that cannot be opened showed the address as HTML. About 6 million system calls and 440,000 damaged programs at the end without harm. The inputs that broke something are kept in `tools/fuzz/found` and tried by the smoke test (part `inputs`). Not tried: random network packets, damaged disks beyond `tools/fstest`, USB devices that lie.
- 2026-12-26: 2.7 (part of Safe): symbolic links, and an owner, a group and rights for each file, kept on the disk (nothing enforces the rights yet: that is 4.3). `ln -s`, `readlink`, `chmod`, `chown`; `ls -l`, `stat`, `find -type l`, `test -L`, `cp -r`, `tar`, `tree` and Files know links (Files makes them, too). 400 pretended power cuts with links on the disk, no damage; 2 million random system calls on 4 processors. `tar` does not unpack through a link. The shell took the command `[` for a file pattern and read the folder each time: 20,000 tests take 0.03 s, it was 5.1. Random input found a pattern with `\1` that took grep 7 s; the limit is for the whole line now (47 ms). There are no hard links: a file has one name.
- 2026-12-26: 4.1-4.4, and with it **Safe finished**: accounts. Without them everything is as before; the first one is made in the Control panel (Accounts) or with `account add`, and takes along the files that are there. From then on RDX asks at the start who is there (pictures and a password, or names on the text console), and programs work for that person: the kernel looks at the rights of files at every call, and at whose program, shared memory, server or crash report something is. Homes are in `/home`, closed to others; a guest has no password and an empty home each time. `sudo`, `passwd` and the lock screen ask on a screen of their own: the program that had it is given a page that leads nowhere and gets no keys. Passwords are kept as Argon2id (19 MiB, three times over; equal to OpenSSL's in 60 combinations). `trespass` tries 81 system calls, all but ending itself, power, crashing on purpose and the screen, with another's files, folders and program at each place: nothing given, changed or stopped, and it does find a file left open to all. It cuts off calls that take over 2.5 s (10 wait by nature). Found on the way: a user number over 32 bits would have ended the system's programs (`callstorm`); accounts on a USB drive were looked for before the drive was there. 1.8 million random calls on 4 processors. Good to know: the disk is not encrypted, so who can take it out can read it; a program can still paint a window that looks like the password question; a program needs no right to be run, only to be read; settings files lie visibly in the home. The graphical login, lock screen, `sudo` and the page in the Control panel were looked at in pictures, the smoke test (part `accounts`) uses the text console. Not tried: a real PC.
- 2026-12-26: 7.1 and 7.2 (part of World): TCP written anew (`src/tcp.rs`): what comes early is kept, the other side is told of it (SACK), losses are found from what arrived later, CUBIC decides how much is on its way, packets that were only overtaken do not count as lost. `tools/nettest` tries it on the PC over pretended lines (8,000 conversations with up to 15 % loss, delays, doubles, without SACK or window scaling; 80,000 connections given random packets; found on the way: one packet with a wild number would have stopped the kernel, in the new code only) and is the other end of a cable for RDX in QEMU: with 2 % loss 65 % of the speed without (goal: half). Over QEMU's own network downloads went from 69 to 228 MB/s, a small page from 5 to 1.7 ms. On long lines CUBIC itself is the limit: 100 Mbit/s, 20 ms and 2 % loss give 0.8 MB/s. The address is asked for again in good time and given up when its time is over; up to three name servers, taken in turn when one is silent; names are remembered as long as their servers say (256 of them); `/etc/hosts`. First sequence numbers, ports and the numbers of name questions can no longer be guessed. Packets wait for a hardware address and for room in the adapter instead of being dropped. Not tried: a real network card, a real bad line, a real router's DHCP.
- 2026-12-26: 6.1, 6.2, 6.4, 6.6, and with 7.1 and 7.2 **World finished**. Text is UTF-8 in the shell, the text tools (which go by characters now), file names, the terminal, the text console and every window. A letter the font lacks is taken from another one: those that come with RDX, then `/Fonts` and `Fonts` in one's own folder (TrueType, PostScript outlines, collections); one that no font has is a box with its number. 699 emoji in colour, drawn for RDX by `tools/genemoji.py`, with flags and skin colours. Forty keyboard layouts with dead keys and AltGr, Super+Space (in the kernel, so on the login and password screens and the text console, too), letters by the clock, a page in the Control panel. Super+. finds emoji and symbols by name. The file `žluťoučký_日本語_🎉.txt` is made, found, renamed, searched and copied by the smoke test; that both editors save it was looked at in pictures. Smoke passes with 1, 4 and 8 processors; 310,000 broken fonts and 150,000 broken patterns without harm. Speed on a file of 2.4 MB: grep, sed and awk as before, `tr` 15 ms (was 3), `cut` 25 ms (was 15), `sort` 36 ms (was 30). Not there: a font with Chinese, Japanese or Korean letters (they are boxes until one is put into `/Fonts`), typing those (6.5), right to left (6.3). Not tried: a real PC, a real keyboard of another country.
- 2026-12-26: 8.1, 8.2, 8.4 and 3.10: **Software finished**. A program can be one signed file, `.rdxapp` (Ed25519; 420 signatures compared with a plain reference and with OpenSSL). Opening it shows what it is and who signed it; `pkg` installs, removes, upgrades and finds packages, with what they need, from files, folders and web addresses. A changed file, another signer, an older version or list, a name RDX itself uses, and files that would leave the package's folder are refused. 18 power cuts spread over an upgrade: one whole version was there each time, and started. Programs go to `/Apps` for everybody or to `Apps` in one's own folder. What a package says it uses (`asks=`) is only shown: nothing holds it to that before 4.5. Services are described in files, started in order, started again when they die (also the program that looks after them), and have a page in the Control panel. Found on the way: `poll` ignored everything after 64 entries; the buttons of "Easier to see" had gone nowhere since the page for keyboard layouts came. Not tested: a real web shop of packages, and power cuts of a real computer.
- 2026-12-26: 9.15, 9.16 and 10.1 (part of Pleasant): Files copies in the background, with a window that shows the speed, waits when told to, and asks "Replace it, Keep both, Skip it" (what is replaced goes to the Trash). Forty steps back with Ctrl+Z and forward with Ctrl+Y, copies and new folders too. Tabs, two folders beside each other (F3), a look into the chosen file at the right (Alt+P: pictures and text), files marked with one of seven colours, many renamed by a pattern. Zip and tar archives open like folders (what is changed in there does not go back), and what is chosen can be packed into one. Found on the way: renaming a file to a name that was there already had replaced the other one without a word. No previews of documents yet (10.3).
- 2026-12-26: 10.2 (part of Pleasant): the text editor has tabs, up to 401 cursors that write at once, looks through all files of a folder while the window goes on working, and keeps what is not saved in ~/.recover, where the next text editor finds it after a crash or a power cut.
- 2026-12-27: 9.7 (part of Pleasant): the clipboard takes pictures and formatted text (as simple HTML) beside plain text; Super+V keeps the last 14, pictures with a small view, and what is pinned stays after logging out. `clip` does it from the command line. Text on web pages can be chosen by dragging, a double click or Ctrl+A and copied with its looks (there was no way at all before); fields in forms have a caret, a selection, and take pasted text (one could only write at the end); pages may copy after a click, not read. Paint marks, moves, copies and pastes parts, draws arrows and writes text; a screenshot is on the clipboard, too. Nothing in RDX shows formatted text yet but the browser (notes: 10.13). Large pictures in Paint cannot be scrolled yet.
- 2026-12-27: found while doing 9.7: three commits of 2026-12-26 (1352708, b8baab4, 40938f7) had changed the browser's built-in script only in the generated `js_prelude.c`, not in `prelude*.js`; running `tools/genprelude.py` would have undone them. The sources are brought up to it again (a few comments are lost), and the smoke test compares the two.
- 2026-12-27: found by the smoke test with one processor: on a full disk a program could wait for ever. What a file without a name had held is only cleared away while saving, the disk's thread only saved when something had changed, and whoever wrote waited for the room. (In every version with the new file system; it took a full disk and nothing to save.) A check fills the disk again and again now.
- 2026-12-27: 9.8 (part of Pleasant): Super+Shift+S opens a bar: a part, a window or the whole screen, right away or in 3, 5 or 10 seconds, as a picture or a video. The notification has a button that opens the picture in Paint. `record` writes H.264 in an MP4 file (its own encoder: unchanged blocks are skipped, others are guessed from what was there or from their neighbours); the encoder was tried with 16 videos of the desktop and of noise, and ffmpeg shows exactly what it says for each. 60 pictures of 1280x800 with a moving window: 217 KB, 34 ms on the PC. A red dot in the taskbar shows the time and ends it. No sound; a video that is cut off by a power loss is not there at all.
- 2026-12-27: 9.5 (part of Pleasant): notifications can have up to three buttons and a line to write back in (`gui_ask`, `notify --button Yes --button No`, `--answer`); what was chosen goes to the program that asked. The clock's panel has them by program, the newest of each or all, 24 at the most (before: the last 6), under the calendar that was there already. An alarm can be stopped or put off for 5 minutes from its notification. Looking up a name no longer gives up by the time alone, but only after each server was asked twice: in one of about 45 test runs a lookup failed, for a reason that was not found (38 more runs were fine); the test now writes down what the servers heard.
- 2026-12-27: 10.13 (part of Pleasant): Notes: text files in ~/Notes, with lines to tick off, colours and a search; up to 16 of them as sticky notes on the desktop, written, ticked, moved and made larger there; the one note there was becomes the first of them. A shared box for several lines of text (textbox.c) with selection, clipboard and taking back.
- 2026-12-27: 10.7 (part of Pleasant): Calendar (month, week, repeats, reminders, .ics) and Contacts (.vcf; birthdays are in the calendar), `agenda` in the terminal. The desktop gives the reminders, those missed while the computer was off, too (at most two days old), marks days in the clock's panel and lists today. 120 events with many kinds of repeats agree with a Python program on all 9,211 days of four years; that found one mistake (days left out were not counted in "9 times"). The readers of both files are in the fuzzer: 1.8 million tries at the end with nothing found; before that it found four small ones (a second reminder changed places with the first at every saving). Not done: an event of a series moved to another time in another calendar shows at both times; time zones named in a file are taken as the time here; "in 10 minutes" is forgotten when logging out; nothing is sent to or fetched from calendars on the network; files from real phones were not at hand.
- 2026-12-27: 2.13 (part of Pleasant): file_watch: a program gets a pipe on which the kernel says what is new, changed or gone in a folder (and in those in it), only what its user may see; one that does not keep up is told to look again. Files uses it instead of looking every 1.5 seconds; `changes` shows it in the terminal. A file that was renamed while a program has it open is reported under its old name.
- 2026-12-27: 9.6 (part of Pleasant): `indexer`, one for each user, keeps the words of all text files in the home folder (~/.index, readable by nobody else) and follows what changes; the start menu, Files and `search` ask it. RDX's own sources, 720 files: 0.1 s of a processor to read, 0.8 MB, 20 to 150 ms for an answer; 17 words found in the same files as by grep, except in fonts and other files that are no text. The saved index is in the fuzzer (290,000 tries; it found one overflow with file names of wrong letters before). Not done: what is in PDF, Word and packed files; more than 300,000 files or 16 million words in files are not taken in; 30,000 new files (65 MB of text) are known after 17 seconds, 5.6 of them work for one processor, and then an answer takes 0.09 s; hundreds of thousands were not tried.
- 2026-12-27: Two network checks of the smoke test failed now and then though nothing was wrong: one counted packets on a line that loses some on purpose, the other measured the speed on such a line once.
- 2026-12-27: 9.1 (the last of Pleasant): the desktop keeps up to 12 separate areas that changed instead of one box around them all, draws nothing that is hidden behind a window's contents, and has up to three helper threads for blending. `desktop --measure [3840x2160] PROGRAMS` compares it with drawing everything. As if on a 4K screen (into memory, not a real 4K display), 4 processors: the whole screen 5.7 ms (6.5 before, a sixtieth of a second is 16.7) on a PC with nothing else to do; 7 to 22 ms, before as well as now, while ten other virtual machines are busy, as it is the memory that limits it, the pointer and the taskbar 0.3 ms (6.3), what is in a window 0.16 ms (about 5.5 before an old mistake was mended: the frame of a window whose left edge was not in the area was worked out for every dot in it). The helpers make blending three times as fast; plain copying is limited by the memory and hardly gains. Comparing each picture with a complete one during the desktop tests found two old mistakes: the start button stayed lit, and a line of a notification's shadow stayed on the taskbar. Not done: menus of a window that hangs over the edge of the screen are cut off there; small window previews do not follow what the window shows.
- 2026-12-27: 11.6: Ctrl+F finds words on the page (any case, across bold and italic parts, F3 for the next), Ctrl and +, - or the wheel show a site bigger or smaller, remembered for each site (the page is laid out for a smaller window and drawn bigger, letters stay sharp, scripts see devicePixelRatio), F9 shows only the text and its pictures, Ctrl+S saves the page without scripts as one file with its style sheets and pictures in it. Printing waits for 10.3. Not done: finding inside frames; background pictures and fonts of a saved page stay on the net; tried on pages of our own, not yet on big sites. Also: the shadows of windows, menus and cards follow their round corners (small squares of unshaded background showed there; the user saw it).
- 2026-12-27: 1.5: each tab of the browser is a program of its own (`user/web/tabs.c`). One keeps the window and the strip of tabs and stands between the desktop and the others; a tab that crashes says so and can load its page again, one that does not answer for six seconds can be waited for or stopped, the others are not touched. Cookies are in memory the tabs share; tabs of last time take no memory until they are looked at; a download goes on when its tab is closed. New: `rdx:crash` and `rdx:hang` to try it. Lost with a crash: the page's back list, and what was typed. Tabs are not locked in: a program for a page may still do all its user may. Also: messages between programs and the desktop are 128 bytes now; with 120 a program that no longer read them could, once 546 waited, have stopped the desktop itself (found by reading, not seen happening). A script that clicks a link, a radio button or a button that sends a form now does what a person's click does (only checkboxes did): pages that save files that way work.
- 2026-12-27: 5.4, 5.5 and 5.10: Ctrl+Z stops a program with all it started (the kernel keeps programs in jobs and can stop them; a program behind that wants to read what is typed waits for its turn), `jobs`, `fg`, `bg`, `kill %1`. The shell keeps its history in ~/.history, finds in it with Ctrl+R, shows in grey how a line went on last time, colours the line while it is typed, and Tab offers options with what they do. `man`, `less` (finds, filters) and the Help app show a page for each program: tools/genmanual.py makes them from the comments at the top of the sources. Seen in screenshots; not tried: stopping a program with a window by hand.
- 2026-12-27: 5.11: the terminal anew: tabs, panes side by side with a border to move, 10000 lines that are found in (Ctrl+Shift+F) and wrap anew when the window changes, addresses and file names to click, all usual escape sequences, 85 MB of text a second into the screen (without drawing); `termtest` checks it, tools/fuzz has it (167,000 tries, nothing). On the way: one `pkill` could end the services five times in a row, after which the kernel gave up on them for good; QEMU's `sendkey` lets go of Alt later than the tests thought. Not tried: programs of other systems (there is no ssh yet).
- 2026-12-27: found by a check that failed only now and then: with a damaged bitmap (which blocks are free) nothing could be saved any more, and `fsck repair` refused as well; the journal mostly mended it by chance before anybody saw. Bitmaps are now made anew from the tree at the next save (host test: 20 disks with every bitmap damaged, nothing lost).
- 2026-12-27: 10.10: Music, with decoders of its own for MP3, FLAC and Ogg Vorbis. Held against ffmpeg with 32 files: FLAC the same to the bit, the others at most 0.08 of 32,768 off on average; going to a place in a song is exact to the sample. What comes out of the (pretended) sound card while an album plays is the original, 0.06 % off, songs joined without a gap (they had one of 17 samples at first). 118,000 random files without a fault. Not there: Opus (10.19), covers from the net, changing what is written in a file about the song. Not tested: thousands of songs, real loudspeakers, a real PC.
- 2026-12-27: 10.3: a PDF viewer with a renderer of its own (all usual fonts, pictures, shadings, blend modes, passwords up to AES-256, damaged files), search, copying, contents, links. Held against Windows' renderer with 25 real manuals (about 125 pages): 24 nearly the same, 5 to 30 ms a page. 143,090 broken files tried, nothing found at the end. Printing makes PDF files, with letters as letters: Ctrl+P in the browser (@media print, no line cut in two), text editor, Pictures, Paint, Notes, Help, kernel log and terminal; `pdf --make`, `browser --print`. Found on the way: the browser's Ctrl+S always said that the page could not be saved although it was; two `document.write` in one script came out in the wrong order. Not there: JPEG 2000 and JBIG2 pictures, filling in forms. Not tried: shadings of type 1 and 4 and AES-256 against another program.
- 2026-12-27: 10.12: a sound recorder (microphone, or what the computer plays; FLAC files, held against ffmpeg to the bit) and a volume for every program, with a slider and a level in the panel over the speaker; a sign in the taskbar while a program hears the microphone, and a switch that keeps it from all. The driver records now, too: tried with QEMU's pretended microphone (a file), whose tone came through without a gap; no real microphone was ever used. The screen recorder still has no sound.
- 2026-12-27: 10.14: the calculator anew: sums as one writes them, whole numbers in four bases with their bits, graphs with zeros and turning points, units; `calc` in a terminal; the start menu's search uses the same code. 6,000 random sums held against Python: 25 differ, all of them sines and the like of numbers beyond 100,000, where the last digit of the number decides.
- 2026-12-27: found by a check that failed only now and then: on a machine with 256 MB and three tabs open the browser ran no script at all, not even a line, as it kept 48 MB free; on small machines it is a tenth of the memory now.
- 2026-12-27: numbers in scripts and programs: read, written and computed right to the last bit; typed arrays share real bytes; JSON to the letter (test262: Number 97.6 %, Math 96 %, typed arrays 95.9 %, JSON 86.6 %).
- 2026-12-27: 11.9, first part, canvas: all of the 2D context with a drawing library of its own (`draw2d.c`): transforms, clips, gradients, patterns, shadows, all 26 ways to mix, text, pictures, pixels, files, OffscreenCanvas on the page. 48 scenes held against another browser: colours within 2 levels, mixed colours at soft edges within 23. 60 pictures a second in QEMU. Not there: `filter`, JPEG files, canvases in workers.
- 2026-12-27: 11.9, second part, WebAssembly: an engine of its own (`webasm.c`; version 2 without vectors), for pages and as the command `wasm` (WASI). Held against node: every instruction with 136,225 calls, 380 random programs, 2,000 damaged modules: the same everywhere. It interprets: 4 to 26 times slower than node's machine code. Not there: vectors (SIMD), threads, exceptions, tail calls.
- 2026-12-27: 11.9, third part, WebGL 1 and 2 without a graphics card: a compiler for shaders (`glsl.c`, versions 1.00 and 3.00, 64 pixels at once), OpenGL ES 2 and 3 on all processors (`softgl.c`), and what pages see of it (`web/js_webgl.c`). 60-odd scenes held against another browser: the same within rounding, but for texels hit exactly on their border; 17,000 random calls: 71 answered differently (corner cases). Found on the way: use of freed objects (fixed), two new fuzz targets (`gl`, `glsl`). Speed in QEMU at 800x600 with 4 processors: a textured picture 6 ms, 51,200 triangles 13 ms; with one processor 26 and 24 ms. Not there: antialiasing, compressed textures, the events for a lost context, contexts in workers. Not tried: a real site or a 3D library.
- 2026-12-27: 7.7, WebSocket: all of it was missing. A library (`websocket.h`), the command `ws`, and in pages `WebSocket` and `EventSource`. 35 checks against a server of our own pass here and in another browser; 736,000 damaged streams: nothing found. Not there: compressed messages (permessage-deflate). Not tried: a real chat.
- 2026-12-27: 10.5, the spreadsheet `sheet`: about 200 functions, number formats, several sheets, charts (columns, bars, lines, pie, points), sorting, filling, printing, .xlsx and .csv both ways. 293 checks on the PC, 217 of them in RDX as well; a chain of 100,000 formulas takes 16 ms, 3,000 look-ups in 100,000 rows about a second (on the PC). Not there: filters, pivot tables, colours that depend on values, macros. Not tried: Excel or LibreOffice opening our files (neither is on this PC), and files they wrote.
- 2026-12-27, 10.4 the word processor (`writer`): pages as they are printed, kinds of paragraphs, fonts, colours, lists, tables, pictures, links, find and replace, header, footer, page numbers; .docx, .html, .txt both ways, PDF out. 1,500 rounds of 60 random changes each, taken back and done again exactly and unchanged after a trip through a .docx; 429 pages laid out in 27 ms, a typed letter 0.1 ms, 738 kB saved in 0.2 s and opened in 0.04 s (on the PC); 38,955 fuzz tries found nothing. Not tested: files Word or LibreOffice wrote and our files opened there (neither is on this PC); footnotes, comments, columns, text boxes and charts are not known (it says so before saving over a file); no spelling check. On the way: the spreadsheet, too, now writes a file beside the old one before it takes its place.
- 2026-12-27, 10.17 games: Chess (own rules and opponent, six strengths, hints, PGN and FEN on the clipboard), FreeCell with the well-known numbered deals, Snake, 2048 (Mines had its sizes already). The chess rules give the known number of ways to play for six hard positions (up to 4.9 million each); 111,454 moves by chance written, read and hashed right; it finds its mates. How strong it is against other programs was not measured; no clock, no opening book.
- 2026-12-27, 3.11 tasks at set times: the service `cron` and the command `tasks` ("daily 7:30", "every 15m", "weekdays 8:00", or five fields); everybody's run with their own rights, what was missed while the machine was off is done once after the start. 42 times checked. Not tried: the change to summer time; there is no window for them yet.
- 2026-12-27, 10.8 Photos: all pictures by month (small ones made by two threads and kept), albums, favourites, slide show; crop with shapes, straighten, nine corrections, eight styles, "By itself"; saving puts the old picture in the Trash. A JPEG writer (as good as libjpeg at the same size: 25 comparisons), the camera's details read and kept, pictures held upright now stand upright in every program. 60 sequences of turning, mirroring and cropping exact to the pixel; 146,000 fuzz tries, nothing found. Not there: pictures over 16 million pixels (many phones), raw files, HEIC, red eyes, a map of the places; thousands of pictures were not tried.
- 2026-12-27, 9.13 shortcuts: twenty things the desktop does can be put on other keys, and any program, file or address on keys of its own (`keys`, from the list on Super+/, the Control panel or the start menu). Fixed stay the arrows, numbers, Super+Space, Alt+Tab, Alt+F4, Escape and Ctrl+Alt+Delete. Not tried: other keyboard layouts than the US one.
- 2026-12-27, part of 9.11: the taskbar can hide by itself (windows then have the whole screen; it comes at the lower edge and with its menus) and can show only icons. Other sides of the screen: still open, many places count on the bottom.
- 2026-12-27, part of 9.10: a background of one's own can go through its folder (every minute to every day) and be another one on each desktop; read by a thread, made smaller with the mean of its pixels. Found on the way: the button "Your own picture" of the Control panel had done nothing since 2026-12-25 (its number was taken for a search result), and menus opened by the left button closed when the mouse moved before it was let go. Both fixed.
- 2026-12-27, 9.9, 9.12, 9.17: the pointer has shapes (text, hand, cross, move, not allowed, sizes) that programs ask for (`gui_pointer`) and web pages set (`cursor`), and three colours. Windows share a desktop by themselves (Super+Y, for each desktop; Super+arrows go between them, with Shift they change places, dragging one onto another too, the edge beside the first one sets its share, Super+G lets one float). Window menu: always above the others; small in the corner; always open here, like this. Looked at in screenshots; dragging tiles and their edges by mouse was not tried.
- 2026-12-27, a script's time limit in the browser is 30 s instead of 8: it is measured by the clock, so a busy computer could stop honest scripts. (Written here before as the reason why the style-sheet page was cut off in the test with 8 processors: that was wrong, see the next line.) A tab is a process of its own and can be stopped by hand after 6 s.
- 2026-12-27, the style-sheet page that was cut off in the test with 8 processors ran out of memory. Text that scripts replace was kept until the page was laid out again, up to 20,000 pieces however long: a sheet that grew by 1,000 rules one at a time left 35 MB behind. Now what stands in `<style>` and `<script>` goes at once, everything else is limited to 4 MB; garbage is collected sooner on small machines, and once more before a script is stopped. The page passes with 200 MB of memory (before: not always with 256); with 170 MB it still does not.
- 2026-12-27, 10.9: Paint is new. Layers with eight ways of mixing, transparency, soft brushes, fill and fade, shapes, text, choosing (box, oval, freely, alike), moving and resizing what is chosen, corrections with a live preview, any zoom, 100 steps back. Files: .ora (keeps layers), .png with transparency, .jpg. Tested with 11,794 random runs. Not tried: .ora files from Krita and GIMP, pictures over 16 million pixels (refused), dropping files.
- 2026-12-27, part of 9.14: one colour chooser for Paint, Writer and the spreadsheet (`gui_choose_color`).
- 2026-12-27, 9.19: "Time and focus" counts which program is in front (60 days, only on this computer, can be off) and keeps notifications back for a set time.
- 2026-12-27, part of 11.7: private browser windows (`browser --private`, Ctrl+Shift+N) that write no cookies, history, cache or list of tabs.
- 2026-12-27, 11.7 done: `rdx:site/HOST` (right click, "Settings for this site") lets a site run no scripts, load no pictures, keep cookies and storage only until the browser closes or not at all, and forgets what it kept; the page of bookmarks and history clears everything. With it came storage that lasts: `localStorage` had ended with each page, so sites forgot everything with every click; now it is kept for each site (5 MB), `sessionStorage` for each tab, and pages inside pages from elsewhere have a store of their own for each site. Not there: the `storage` event between tabs, IndexedDB.
- 2026-12-27, 9.10 done: "Moving light", "Stars" and "Snow" (Control panel, Desktop). Only what no window covers is drawn; 8 % of one processor at 1280x800 in QEMU, at most an eighth of one.
- 2026-12-27, found by the test with one processor: a program could wait for ever when it opened a second window. A window's pixels are memory with a name; a program that learnt late of a new size opened the old name again, which made it anew, and it stayed after logging out. A larger window with the same number then got none, and nobody told the program. Now programs can only open what the desktop made, old names are cleared away, and a window that cannot be had is an answer, not silence. `ps -l` says what each task waits for (made to find this). The test saves a picture of the screen (`build/fail-PART-N.ppm`) when a check fails.
- 2026-12-27, 10.16: "Disk space" (`space`): every file as a rectangle as large as it is, folders to go into, the largest first in a list, into the Trash, and the disk's check. Formatting other disks is left out on purpose: RDX writes only to disks that are its own already, and `setup` prepares those.
- 2026-12-27, 7.5 and part of 7.12: this computer can talk to itself (127.0.0.1, `localhost`, its own address), also without a network card: 440 MB/s and 0.6 ms for a small page. `netstat`, `traceroute`, `packets` (in words, or as a .pcap file; only for the system), and the window "Network activity" with the speed of each program. Found with it: `ping` handed its packet to the card without telling it, so it left up to a second late and the times shown were wrong. Connections that are over no longer count against the most there may be.
- 2026-12-27, 9.14 done: questions slide down inside the window they are about (`gui_sheet`: Writer, spreadsheet, Paint, text editor; it had been written four times), and a window to choose a font in (Writer, Ctrl+D).
- 2026-12-27, part of 9.11: the taskbar can be at the top of the screen (Control panel, Desktop); menus, small pictures, the overview, windows side by side and icons go by it. Left and right would need buttons and a clock drawn upright: not done.
- 2026-12-27, 4.8 and 10.15: "Passwords" and `~/.vault`: sealed with ChaCha20-Poly1305, the key from a master password (Argon2id, 64 MiB). A small keeper holds the key until the screen is locked, one logs out, or a quarter of an hour goes by. The browser offers to keep a login once the next page shows that it worked, and fills it in: by itself over https, else with Ctrl+Shift+L. New passwords, import of other browsers' .csv files, a copied password leaves the clipboard after 30 seconds and never enters its history. It does not guard against a bad program running as the same person while it is unlocked (that needs 4.5).
- 2026-12-27, 4.10: `/etc/security.log` (logins, wrong passwords, sudo, passwords and accounts changed) and `/proc/refused` (files somebody had no right to, settings of the system changed; only since the start), both for the system only and shown by `sudo security`. No window for it. A program's refusals other than files (ending somebody else's program, reading its memory) are not in it.
- 2026-12-27, 13.4: F5 (or "Run") in the text editor saves a C, shell or rx program and runs it; what it says is listed below the text, an error of `c-comp` or `rx` leads to its line, F5 again stops it with all it started. A program run this way has nothing to read from (no input).
- 2026-12-27: found by the check for 13.4: `c-comp` looked for `clib.c` in the current folder, so C could only be compiled in `/`. It takes it from `/` now, wherever one is.
- 2026-12-30: a font for Chinese, Japanese and Korean comes with RDX (Noto Sans CJK, 19.5 MB, SIL Open Font License; fonts in `/Fonts` still go first). Large files of the boot disk can be opened as shared memory, only to be read (`boot:` and the name), so the font is in memory once for all programs, the system's too. `\bin` can hold 2048 files (was 512). Found by looking at a page with it: a line of a letter that became level when it was rounded made the program that drew it crash (browser, PDF viewer, everything); `fonttest` draws all 38,926 letters. Not there: Chinese and Korean shapes of the characters that are written differently in Japan (they are the Japanese ones), bold (the regular one stands in), typing them (6.5).
