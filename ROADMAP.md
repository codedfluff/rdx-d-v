# RDX roadmap

What is planned, roughly in order. Sizes: **S** one batch of work, **M** one
or two, **L** several, **XL** a big project. Each step is tested (screenshots
of the desktop, then the full `tools/smoke.py`) before it is committed.

Status marks: [x] done, [~] in progress, [ ] planned.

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
| **Storage** | Each disk: model, size, used and free with a bar; the RDX disk's files; set up a new RDX disk (only disks marked RDXDISK1 are ever written) | `/proc/disk` detail; GPT partition reading | CP-3 |
| **Keyboard layout** | US, UK, German, French, Dvorak (characters outside ASCII wait for a bigger font) | layout tables for PS/2 and USB | CP-3 |
| **Display** | Current mode, the modes the firmware offers, the mode to use at the next boot; text size | modes recorded at boot; the choice kept where the boot code can read it (a UEFI variable) | CP-4 |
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
- [ ] **CP-3**: USB, Storage, keyboard layouts.
- [ ] **CP-4**: Display modes, Power.

## 2. Developer features

- [ ] Kernel log: messages kept in a ring buffer, `/proc/log`, `dmesg`, and a viewer window (S)
- [ ] Crash reports: a window with the program, the fault, its registers and address (S-M)
- [ ] Task manager: end a task, memory and CPU per process, threads, graphs (S)
- [ ] Code mode in the text editor: line numbers, syntax colours for C and rx, go to line, tabs (M)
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

- [ ] Sound: Intel HD Audio, a volume control, a WAV player (L)
- [ ] virtio network and disk, for speed in virtual machines (M each)
- [ ] Realtek RTL8139 and RTL8169 network cards (M-L)
- [ ] Newer Intel network cards, e1000e (L)
- [ ] USB hubs and gamepads (M)
- [ ] GPT partitions, FAT32 reading and writing (M-L)
- [ ] IPv6, DHCP lease renewal, a DNS cache (M-L)
- Not planned: Wi-Fi (vendor firmware, a driver per chip and WPA2 make it
  XL), GPU acceleration.

## 4. Desktop and everyday apps

- [ ] Files: copy, cut, paste, rename, new folder, Trash, search, sorting, icon view (M)
- [ ] Start menu search and recent files (S)
- [ ] Status area by the clock: network, volume, past notifications (M)
- [ ] Screenshots with Print Screen, saved as PNG (S)
- [ ] Smooth (anti-aliased) fonts across the desktop (M-L)
- [ ] Light and dark themes, accent colours (S-M)
- [ ] Browser: tabs, bookmarks, history, downloads (M)
- [ ] Calendar, clock with alarms and timers, sticky notes (S each)
- [ ] Original games: a card game, snake, a falling-blocks game (S each)
- [ ] zip and tar (M); PDF viewer and a spreadsheet (L each)

## 5. System and security

- [ ] User accounts: a login screen, home folders, file permissions (L)
- [ ] Firewall for incoming connections (M)
- [ ] App permissions, like the browser's rule that pages cannot read files (L)
- [ ] Updates over HTTPS with a signature check (L)
- [ ] Disk encryption (XL): until then the lock screen guards the desktop, not the files
- [ ] Accessibility: large text, high contrast, keyboard control of every window (M)
