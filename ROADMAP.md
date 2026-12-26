# RDX roadmap

What is planned, roughly in order. Sizes: **S** one batch of work, **M** one
or two, **L** several, **XL** a big project. Each step is tested (screenshots
of the desktop, then the full `tools/smoke.py`) before it is committed.

Status marks: [x] done, [~] in progress, [ ] planned.

What comes next, in order, is in [PLAN.md](PLAN.md); this file keeps how the
finished parts were built.

## 1. Control panel

One app, `control`, with a page per topic down the left side. It takes over
from Settings (`settings` opens it at the Desktop page).

### How the kernel side works

- **`/proc/settings`** lists the kernel's settings as `name=value` lines.
  Writing `name=value` lines to it changes them: the kernel checks each one,
  applies it at once and keeps it in `/system.cfg` on the RDX disk, which it
  reads again at boot. A few names are actions rather than settings
  (`net.renew`, `clock.set`) and are not kept.
- **New read-only files**: `/proc/pci` (every PCI device), and more detail in
  `/proc/net`, `/proc/usb` and `/proc/disk`, in forms a program can read
  line by line.
- Settings that only the desktop uses (double-click speed, 12/24-hour clock)
  stay in `/desktop.cfg`.

### Pages

| Page | Contents | Kernel work | Step |
|---|---|---|---|
| **System** | RDX version, processors, memory with a bar, uptime, display, disk; CPU and memory history graphs | - | CP-1 |
| **Network** | Adapter, MAC address, link up/down; how the address is got (DHCP or fixed), address, mask, gateway, DNS; packets and bytes in/out; Renew DHCP; fixed address form; Test connection (gateway ping, DNS lookup, internet ping) | counters, fixed-address mode, renew, settings kept across boots | CP-1 |
| **Devices** | Every PCI device: slot, vendor and device names, kind (network, storage, USB, display, bridge...), the driver running it or "no driver" | `/proc/pci`, a small table of names | CP-1 |
| **Desktop** | Background, start-up, lock screen (moved from Settings) | - | CP-1 |
| **Mouse and keyboard** | Key repeat delay and rate (with a box to try them), pointer speed (PS/2 mice; tablets are absolute), double-click speed, wheel speed | repeat timing for USB and PS/2 keyboards, pointer speed | CP-2 |
| **Date and time** | Time zone, 12/24-hour clock, set the date and time, Sync with an internet time server (NTP) | zone offset, setting the clock (until the next boot: the hardware clock is left alone, as other systems on the PC may keep it their own way), an NTP client over UDP | CP-2 |
| **USB** | The devices found on each port: kind, speed, maker; Eject for flash drives | more detail in `/proc/usb`, a safe eject | CP-3 |
| **Storage** | Each disk: model, size, used and free with a bar; the RDX disk's files; set up a new RDX disk (only disks marked RDXDISK1 or RDXDISK2 are ever written) | `/proc/disk` detail; GPT partition reading | CP-3 |
| **Keyboard layout** | US, UK, German, French, Dvorak (characters outside ASCII wait for a bigger font) | layout tables for PS/2 and USB | CP-3 |
| **Display** | Current mode, the modes the firmware offers, the mode to use at the next boot; text size | modes recorded at boot; the choice kept where the boot code can read it (the RDX disk's first sector) | CP-4 |
| **Power** | Shut down, restart, idle lock; battery on laptops | battery needs ACPI's AML interpreter (XL), so later | CP-4 |

### Steps

- [x] **CP-1**: `/proc/settings` and `/system.cfg`; network counters, fixed
  address, renew; `/proc/pci` with names; the Control panel app with System,
  Network, Devices and Desktop pages; Settings opens it.
- [x] **CP-2**: `input.repeat_delay`, `input.repeat_rate`,
  `input.pointer_speed`, `clock.zone` and `clock.set` in `/proc/settings`;
  `timesync` (NTP) and `date -u`; the desktop clock in the time zone, 12 or
  24-hour; double-click and wheel speed; the Mouse and keyboard and Date and
  time pages.
- [x] **CP-3**: `/proc/usbdevices` (with the names devices give
  themselves) and `/proc/disks` (what is on each disk: RDX, GPT or MBR
  partitions, read only); `disk.eject` saves and stops using a USB RDX disk;
  `input.layout` (US, UK, German, French, Dvorak; ASCII characters only) for
  PS/2 and USB keyboards; the USB and Storage pages and the layout chooser.
  Setting up a new RDX disk from RDX itself is left out: it would mean
  writing to a disk without the signature.
- [x] **CP-4**: the boot code lists the firmware's screen modes
  (`/proc/displaymodes`) and switches to the one asked for; `display.mode`
  keeps the choice in the RDX disk's first sector (read by the boot code
  through UEFI Block I/O, read only; no UEFI variables are written). The
  Display page; the Power page (shut down, restart, lock through the desktop,
  the screen going black when idle). Text size and the battery are still to
  do (the battery needs an AML interpreter).

## 2. Developer features

- [x] Kernel log: messages kept in a ring buffer, `/proc/log`, `dmesg`, and a viewer window (S)
  (start-up output, then `[net]`, `[usb]`, `[settings]`, `[disk]` and
  `[crash]` reports; `logview`, also from the Control panel's System page)
- [ ] Crash reports: a window with the program, the fault, its registers and address (S-M)
- [x] Task manager: end a task, memory and CPU per process, threads, graphs (S)
- [x] Code mode in the text editor: line numbers, syntax colours, go to line (M)
- [ ] Text editor: several files in tabs (S-M)
- [ ] Build and run: compile with `c-comp` from the editor, click an error to go to its line (M)
- [ ] Terminal: tabs, split panes, themes, copy on select (M)
- [ ] Network tools: open connections, a log of RDX's own packets, ping graph, HTTP tester (M)
- [ ] Web server panel for `httpd` (S)
- [ ] Hex viewer and text compare (S)
- [ ] SDK help app for `rdx.h` and `gui.h` (S)
- [ ] App installer: programs from an HTTPS address with a checksum check, uninstall (M-L)
- [ ] Profiler: sample where programs spend time (L)
- [ ] Debugger: breakpoints, stepping, registers and memory (L-XL)

## 3. Drivers and hardware

- [x] Sound: Intel HD Audio, a volume control, a WAV player (L)
- [ ] virtio network and disk, for speed in virtual machines (M each)
- [ ] Realtek RTL8139 and RTL8169 network cards (M-L)
- [ ] Newer Intel network cards, e1000e (L)
- [ ] USB hubs and gamepads (M)
- [ ] GPT partitions, FAT32 reading and writing (M-L)
- [ ] IPv6, DHCP lease renewal, a DNS cache (M-L)
- Not planned: Wi-Fi (vendor firmware, a driver per chip and WPA2 make it
  XL), GPU acceleration.

## 4. The desktop

The look: glass, soft shadows, real icons and smooth text, in the spirit of
Windows 7, with the good parts of Linux desktops (virtual desktops, tiling
keys, search that does everything). The big plan, in waves; each wave leaves
RDX better by itself.

### Wave 1: the desktop itself

- [x] Smooth text, icons and glass for every program to draw with (`user/ui.h`) (M)
- [x] Two-column start menu: programs with icons, "All programs", places, search, power menu (M)
- [x] Start menu search: programs, settings, files, sums, Lock / Log out / Restart / Shut down (S)
- [x] Icons on the desktop, taskbar, title bars, Alt+Tab and menus; `/Icons/NAME.png` replaces any of them (M)
- [x] Hover details: icons, files (size, date), tray, clock, title buttons, menu entries (S)
- [x] Notifications with an icon, title and a close cross; they wait while pointed at and open what they are about (S)
- [x] Status area by the clock: network, volume, past notifications (M)
- [x] Screenshots with Print Screen, saved as PNG (S)
- [x] Your name on the start menu and lock screen (S)

### Wave 2: every program gets the new look

- [~] Shared controls in `ui.h`: buttons, text boxes, tick boxes, sliders, meters, picks in lists, scroll bars, cards, hover details done; menus (`gui_menu`) done; tabs to do (M)
- [x] Files: the new icons and text, hover details, thumbnails of pictures, a details strip, an address bar with clickable folders (M)
- [x] Control panel: icons per page, the new controls, a search box, a Sound page (M)
- [x] Task manager, calculator, paint (tools, undo, PNG), mines (best times), log and picture viewer (goes through a folder, turns) (M)
- [x] Text editor: smooth letters of any size, undo buttons, a scroll bar to drag (S-M)
- [x] Browser: tabs, and the toolbar in the same style, with Forward, Home, a padlock, and where links lead (S-M)
- [x] Terminal: smooth monospaced text, any size (Ctrl with + and -) (S-M)
- [~] Hover inside programs: `gui_want_hover` and `ui_tip`; used by every program but the terminal (S)
- [x] One set of Open and Save windows for all programs: `gui_choose_file` in `gui.h`; the text editor, Paint and the picture viewer use it (M)

### Wave 3: a better taskbar and start menu

- [x] Pinned programs on the taskbar; Super+1 to 9 opens or switches to them (S-M)
- [x] Windows of one program grouped under one button, all their pictures on hover, close from the picture (M)
- [x] Right-click lists: new window, pin, recent files, close all (M)
- [x] Progress shown on the taskbar button (`gui_progress`): copying, downloads (S)
- [x] Recent files and most used programs in the start menu; pin and unpin there (S-M)
- [~] Answers for units, dates and time zones done; search inside files to do (M)
- [x] Peek: resting on "Show the desktop" makes the windows see-through (S)
- [x] Quick settings panel: volume, network, night light, do not disturb (S-M)

### Wave 4: making it yours

- [x] Themes: glass colour, light and dark, accent colour, saved as one file (`user/theme.c`) (M)
- [~] Your own picture as background done (picture viewer or Control panel); slide shows, and a picture for your name to do (S-M)
- [x] Sounds for notifications, warnings and the start, with a switch (S)
- [x] Small gadgets on the desktop: clock, processor meter, notes, calendar (M)
- [x] Windows that fade and slide when opened, minimised and closed, with a switch (M)
- [x] Night light (warmer colours in the evening) (S)
- [x] Larger text, icons and pointer, and a magnifier (M)
- [ ] Mouse pointer themes, and pointers for sizing and text (S)

### Wave 5: getting work done

- [~] Clipboard history (Super+V) for text and files done; pictures to do (S-M)
- [x] Drag files between windows, onto programs and onto the taskbar (M)
- [x] Snap layouts: thirds and quarters, and an offer of what goes beside (M)
- [x] An overview of every window and desktop (Super+Tab); drag a window onto a desktop (M)
- [x] Windows and desktops back as they were after a restart (M)
- [ ] Do not disturb, and notifications grouped by program with buttons (S-M)
- [x] Choose which program opens which kind of file ("Open with") (S)
- [ ] A welcome tour at the first start, and a help program (S-M)

## 5. Everyday apps

- [x] Files: copy, cut, paste, rename, new folder, Trash, search, sorting, icon view (M)
- [~] Browser: YouTube's home and search pages load; videos there wait for a sign-in YouTube asks for (L)
- [~] Browser: downloads with progress done; bookmarks, history to do (M)
- [x] Video and sound together, tried inside RDX: the media player plays MP4 (M)
- [~] Media player done (WAV, MP4, M4A; a folder is its playlist); a sound recorder needs microphone input (M)
- [ ] Picture viewer: zoom, turn, next and previous, crop (S-M)
- [ ] Paint: layers of undo, shapes, text, picking colours, PNG (M)
- [~] Clock with world time, alarms, timer and stopwatch done; calendar, sticky notes to do (S each)
- [~] Solitaire and Blocks done; snake to do (S each)
- [ ] zip and tar, opened like folders in Files (M)
- [ ] Mail reader (L); PDF viewer and a spreadsheet (L each)

## 6. System and security

- [ ] User accounts: a login screen, home folders, file permissions (L)
- [ ] Firewall for incoming connections (M)
- [ ] App permissions, like the browser's rule that pages cannot read files (L)
- [ ] Restore points: go back to how files and settings were (L)
- [ ] Updates over HTTPS with a signature check (L)
- [ ] Disk encryption (XL): until then the lock screen guards the desktop, not the files
- [ ] Accessibility: large text, high contrast, a magnifier, keyboard control of every window (M)
- [ ] Several windows drawn at once by all processors, for big screens (M-L)
