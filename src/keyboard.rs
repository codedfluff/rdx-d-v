//! PS/2 keyboard: scancode set 1 -> ASCII. Also the keyboard layouts,
//! which the USB keyboard driver uses too.

use core::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, AtomicU8, Ordering};

use crate::arch::{inb, outb};
use crate::input;

const LOWER: &[u8; 58] = b"\0\x1b1234567890-=\x08\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
const UPPER: &[u8; 58] = b"\0\x1b!@#$%^&*()_+\x08\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

pub const KEY_UP: u8 = 0x80;
pub const KEY_DOWN: u8 = 0x81;
pub const KEY_LEFT: u8 = 0x82;
pub const KEY_RIGHT: u8 = 0x83;
pub const KEY_HOME: u8 = 0x84;
pub const KEY_END: u8 = 0x85;
pub const KEY_PAGE_UP: u8 = 0x86;
pub const KEY_PAGE_DOWN: u8 = 0x87;
pub const KEY_DELETE: u8 = 0x88;
/// Alt+Tab (and Tab again while Alt is held): switch windows.
pub const KEY_SWITCH: u8 = 0x89;
/// Alt let go after Alt+Tab: the switch is chosen.
pub const KEY_SWITCH_DONE: u8 = 0x8A;
/// Shift+Alt+Tab: switch windows, going backwards.
pub const KEY_SWITCH_BACK: u8 = 0x8B;
// Keys only a graphical program (the desktop) is given: the text console
// has no use for them.
/// The Super (Windows) key pressed and let go by itself.
pub const KEY_SUPER: u8 = 0x8C;
pub const KEY_PRINT: u8 = 0x8D;
pub const KEY_INSERT: u8 = 0x8E;
pub const KEY_VOLUME_UP: u8 = 0x90;
pub const KEY_VOLUME_DOWN: u8 = 0x91;
pub const KEY_VOLUME_MUTE: u8 = 0x92;
/// F1; F2 to F12 follow.
pub const KEY_F1: u8 = 0xA0;

pub const MOD_SHIFT: u8 = 1;
pub const MOD_CTRL: u8 = 2;
pub const MOD_ALT: u8 = 4;
pub const MOD_SUPER: u8 = 8;

/// Modifier keys held: on the PS/2 keyboard, on USB ones, and what the
/// graphical program was last told.
static PS2_MODS: AtomicU8 = AtomicU8::new(0);
static USB_MODS: AtomicU8 = AtomicU8::new(0);
static TOLD_MODS: AtomicU8 = AtomicU8::new(0);
/// Super went down, and nothing else has been pressed since.
static SUPER_ALONE: AtomicBool = AtomicBool::new(false);

fn mods_changed() {
    let mods = PS2_MODS.load(Ordering::Relaxed) | USB_MODS.load(Ordering::Relaxed);
    let before = TOLD_MODS.swap(mods, Ordering::Relaxed);
    if mods == before {
        return;
    }
    crate::display::modifiers(mods);
    if mods & !before == MOD_SUPER {
        SUPER_ALONE.store(mods == MOD_SUPER, Ordering::Relaxed);
    } else if before & !mods == MOD_SUPER {
        if SUPER_ALONE.swap(false, Ordering::Relaxed) {
            graphical_key(KEY_SUPER);
        }
    } else {
        SUPER_ALONE.store(false, Ordering::Relaxed);
    }
}

fn ps2_mod(which: u8, held: bool) {
    if held {
        PS2_MODS.fetch_or(which, Ordering::Relaxed);
    } else {
        PS2_MODS.fetch_and(!which, Ordering::Relaxed);
    }
    mods_changed();
}

/// The modifier byte of a USB keyboard's report.
pub fn usb_mods(report: u8) {
    let either = |bits: u8, m: u8| if report & bits != 0 { m } else { 0 };
    let mods = either(0x22, MOD_SHIFT) | either(0x11, MOD_CTRL) | either(0x44, MOD_ALT) | either(0x88, MOD_SUPER);
    USB_MODS.store(mods, Ordering::Relaxed);
    mods_changed();
}

/// Some key went down: Super is part of a combination.
pub fn pressed() {
    SUPER_ALONE.store(false, Ordering::Relaxed);
}

// Keys as such, for programs that need to know when each goes down and up
// (games). A key is named by what it types on a US keyboard, by the numbers
// above, or by these:
pub const RAW_SHIFT: u8 = 0xB0; // then the right one; and so for the next three
pub const RAW_CTRL: u8 = 0xB2;
pub const RAW_ALT: u8 = 0xB4;
pub const RAW_SUPER: u8 = 0xB6;
pub const RAW_CAPS: u8 = 0xB8;
/// The keypad: 0 to 9, then Enter + - * / .
pub const RAW_PAD: u8 = 0xC0;

const NONE_HELD: AtomicU64 = AtomicU64::new(0);
static HELD: [AtomicU64; 4] = [NONE_HELD; 4];

/// A key went down or up. (A keyboard that repeats a key says "down" again.)
pub fn raw(key: u8, down: bool) {
    if key == 0 {
        return;
    }
    let (word, bit) = (&HELD[key as usize / 64], 1u64 << (key % 64));
    let before = if down { word.fetch_or(bit, Ordering::Relaxed) } else { word.fetch_and(!bit, Ordering::Relaxed) };
    if (before & bit != 0) != down {
        let types = if key == ISO_KEY || (b' '..0x7F).contains(&key) { character(key, false, false, false, false) } else { 0 };
        crate::display::raw_key(key, down, types);
    }
}

/// The keypad's keys, from scancode 0x47 on.
const PAD: &[u8; 13] = b"789-456+1230.";

fn pad_key(ch: u8) -> u8 {
    RAW_PAD + match ch {
        b'0'..=b'9' => ch - b'0',
        b'\n' => 10,
        b'+' => 11,
        b'-' => 12,
        b'*' => 13,
        b'/' => 14,
        _ => 15,
    }
}

/// The key a PS/2 scancode (without its top bit) stands for.
fn ps2_key(code: u8, extended: bool) -> u8 {
    if extended {
        return match code {
            0x1C => pad_key(b'\n'),
            0x35 => pad_key(b'/'),
            0x1D => RAW_CTRL + 1,
            0x38 => RAW_ALT + 1,
            0x5B | 0x5C => RAW_SUPER + code - 0x5B,
            0x37 => KEY_PRINT,
            0x52 => KEY_INSERT,
            0x48 => KEY_UP,
            0x50 => KEY_DOWN,
            0x4B => KEY_LEFT,
            0x4D => KEY_RIGHT,
            0x47 => KEY_HOME,
            0x4F => KEY_END,
            0x49 => KEY_PAGE_UP,
            0x51 => KEY_PAGE_DOWN,
            0x53 => KEY_DELETE,
            _ => 0,
        };
    }
    match code {
        0x2A => RAW_SHIFT,
        0x36 => RAW_SHIFT + 1,
        0x1D => RAW_CTRL,
        0x38 => RAW_ALT,
        0x3A => RAW_CAPS,
        0x37 => pad_key(b'*'),
        0x47..=0x53 => pad_key(PAD[code as usize - 0x47]),
        0x56 => ISO_KEY,
        0x3B..=0x44 => KEY_F1 + code - 0x3B,
        0x57 | 0x58 => KEY_F1 + 10 + code - 0x57,
        _ => LOWER.get(code as usize).copied().unwrap_or(0),
    }
}

/// The key a USB keyboard's usage number stands for.
pub fn usb_key(usage: u8) -> u8 {
    const NAMES: &[u8; 53] = b"abcdefghijklmnopqrstuvwxyz1234567890\n\x1b\x08\t -=[]\\\\;'`,./";
    match usage {
        4..=56 => NAMES[usage as usize - 4],
        57 => RAW_CAPS,
        58..=69 => KEY_F1 + usage - 58,
        70 => KEY_PRINT,
        73 => KEY_INSERT,
        74 => KEY_HOME,
        75 => KEY_PAGE_UP,
        76 => KEY_DELETE,
        77 => KEY_END,
        78 => KEY_PAGE_DOWN,
        79 => KEY_RIGHT,
        80 => KEY_LEFT,
        81 => KEY_DOWN,
        82 => KEY_UP,
        84 => pad_key(b'/'),
        85 => pad_key(b'*'),
        86 => pad_key(b'-'),
        87 => pad_key(b'+'),
        88 => pad_key(b'\n'),
        89..=97 => pad_key(b'1' + usage - 89),
        98 => pad_key(b'0'),
        99 => pad_key(b'.'),
        100 => ISO_KEY,
        _ => 0,
    }
}

/// The key each bit of a USB report's first byte stands for.
pub const USB_MOD_KEYS: [u8; 8] =
    [RAW_CTRL, RAW_SHIFT, RAW_ALT, RAW_SUPER, RAW_CTRL + 1, RAW_SHIFT + 1, RAW_ALT + 1, RAW_SUPER + 1];

/// A key for the graphical program, if one has the screen.
pub fn graphical_key(key: u8) {
    crate::display::key(key);
}

static SHIFT: AtomicBool = AtomicBool::new(false);
static CAPS: AtomicBool = AtomicBool::new(false);
static CTRL: AtomicBool = AtomicBool::new(false);
static EXTENDED: AtomicBool = AtomicBool::new(false);
static ALT: AtomicBool = AtomicBool::new(false);
static SWITCHING: AtomicBool = AtomicBool::new(false);

/// Alt went down or up (from this driver and the USB keyboard's).
pub fn alt(held: bool) {
    ALT.store(held, Ordering::Relaxed);
    if !held && SWITCHING.swap(false, Ordering::Relaxed) {
        input::push(KEY_SWITCH_DONE);
    }
}

/// Tab with Alt held (and Shift too when `back`).
pub fn alt_tab(back: bool) {
    SWITCHING.store(true, Ordering::Relaxed);
    input::push(if back { KEY_SWITCH_BACK } else { KEY_SWITCH });
}

static PRESENT: AtomicBool = AtomicBool::new(false);
/// Right Alt, which is AltGr on most keyboards outside the US.
static ALTGR: AtomicBool = AtomicBool::new(false);

// ---------------------------------------------------------------- layouts
//
// A key is named by what it types on a US keyboard without Shift; the
// extra key next to left Shift on ISO (European) keyboards, which US
// keyboards lack, is ISO_KEY. A layout lists the keys that differ from US:
// (key, plain, with Shift, with AltGr). 0 means nothing: characters
// outside ASCII (like the German umlauts or the pound sign) are left out
// until the font has them.

/// The key between left Shift and Z on ISO keyboards.
pub const ISO_KEY: u8 = 1;

/// The layout names, as /proc/settings takes them (input.layout).
pub const LAYOUTS: &[&str] = &["us", "uk", "de", "fr", "dvorak"];
static LAYOUT: AtomicU8 = AtomicU8::new(0);

type Keys = &'static [(u8, u8, u8, u8)];

const UK: Keys = &[
    (b'2', b'2', b'"', 0),
    (b'3', b'3', 0, 0),
    (b'\'', b'\'', b'@', 0),
    (b'\\', b'#', b'~', 0),
    (ISO_KEY, b'\\', b'|', 0),
    (b'`', b'`', 0, b'|'),
];

const GERMAN: Keys = &[
    (b'y', b'z', b'Z', 0),
    (b'z', b'y', b'Y', 0),
    (b'q', b'q', b'Q', b'@'),
    (b'2', b'2', b'"', 0),
    (b'3', b'3', 0, 0),
    (b'6', b'6', b'&', 0),
    (b'7', b'7', b'/', b'{'),
    (b'8', b'8', b'(', b'['),
    (b'9', b'9', b')', b']'),
    (b'0', b'0', b'=', b'}'),
    (b'-', 0, b'?', b'\\'),
    (b'=', 0, b'`', 0),
    (b'[', 0, 0, 0),
    (b']', b'+', b'*', b'~'),
    (b';', 0, 0, 0),
    (b'\'', 0, 0, 0),
    (b'`', b'^', 0, 0),
    (b'\\', b'#', b'\'', 0),
    (b',', b',', b';', 0),
    (b'.', b'.', b':', 0),
    (b'/', b'-', b'_', 0),
    (ISO_KEY, b'<', b'>', b'|'),
];

const FRENCH: Keys = &[
    (b'q', b'a', b'A', 0),
    (b'w', b'z', b'Z', 0),
    (b'a', b'q', b'Q', 0),
    (b'z', b'w', b'W', 0),
    (b';', b'm', b'M', 0),
    (b'm', b',', b'?', 0),
    (b',', b';', b'.', 0),
    (b'.', b':', b'/', 0),
    (b'/', b'!', 0, 0),
    (b'1', b'&', b'1', 0),
    (b'2', 0, b'2', b'~'),
    (b'3', b'"', b'3', b'#'),
    (b'4', b'\'', b'4', b'{'),
    (b'5', b'(', b'5', b'['),
    (b'6', b'-', b'6', b'|'),
    (b'7', 0, b'7', b'`'),
    (b'8', b'_', b'8', b'\\'),
    (b'9', 0, b'9', b'^'),
    (b'0', 0, b'0', b'@'),
    (b'-', b')', 0, b']'),
    (b'=', b'=', b'+', b'}'),
    (b'[', b'^', 0, 0),
    (b']', b'$', 0, 0),
    (b'\'', 0, b'%', 0),
    (b'\\', b'*', 0, 0),
    (b'`', 0, 0, 0),
    (ISO_KEY, b'<', b'>', 0),
];

const DVORAK: Keys = &[
    (b'-', b'[', b'{', 0),
    (b'=', b']', b'}', 0),
    (b'q', b'\'', b'"', 0),
    (b'w', b',', b'<', 0),
    (b'e', b'.', b'>', 0),
    (b'r', b'p', b'P', 0),
    (b't', b'y', b'Y', 0),
    (b'y', b'f', b'F', 0),
    (b'u', b'g', b'G', 0),
    (b'i', b'c', b'C', 0),
    (b'o', b'r', b'R', 0),
    (b'p', b'l', b'L', 0),
    (b'[', b'/', b'?', 0),
    (b']', b'=', b'+', 0),
    (b's', b'o', b'O', 0),
    (b'd', b'e', b'E', 0),
    (b'f', b'u', b'U', 0),
    (b'g', b'i', b'I', 0),
    (b'h', b'd', b'D', 0),
    (b'j', b'h', b'H', 0),
    (b'k', b't', b'T', 0),
    (b'l', b'n', b'N', 0),
    (b';', b's', b'S', 0),
    (b'\'', b'-', b'_', 0),
    (b'z', b';', b':', 0),
    (b'x', b'q', b'Q', 0),
    (b'c', b'j', b'J', 0),
    (b'v', b'k', b'K', 0),
    (b'b', b'x', b'X', 0),
    (b'n', b'b', b'B', 0),
    (b',', b'w', b'W', 0),
    (b'.', b'v', b'V', 0),
    (b'/', b'z', b'Z', 0),
];

/// Use a layout from LAYOUTS (false if there is none by that name).
pub fn set_layout(name: &str) -> bool {
    match LAYOUTS.iter().position(|&l| l == name) {
        Some(i) => {
            LAYOUT.store(i as u8, Ordering::Relaxed);
            true
        }
        None => false,
    }
}

/// What a key types on a US keyboard with Shift.
fn us_shifted(key: u8) -> u8 {
    match LOWER.iter().position(|&c| c == key) {
        Some(i) if key >= b' ' => UPPER[i],
        _ => match key {
            ISO_KEY => b'|', // (US has no such key; it types what \ does)
            _ => key,
        },
    }
}

/// The character a printable key types, in the layout in use. `key` is the
/// key's US name (see above); 0 means it types nothing.
pub fn character(key: u8, shift: bool, altgr: bool, caps: bool, ctrl: bool) -> u8 {
    let keys: Keys = match LAYOUT.load(Ordering::Relaxed) {
        1 => UK,
        2 => GERMAN,
        3 => FRENCH,
        4 => DVORAK,
        _ => &[],
    };
    let (plain, shifted, alt) = match keys.iter().find(|k| k.0 == key) {
        Some(&(_, p, s, a)) => (p, s, a),
        None if key == ISO_KEY => (b'\\', b'|', 0),
        None => (key, us_shifted(key), 0),
    };
    // With AltGr only the AltGr characters (a US keyboard has none, so
    // there right Alt is plain Alt and the key types as usual).
    let mut ch = if altgr && !keys.is_empty() {
        alt
    } else if shift {
        shifted
    } else {
        plain
    };
    if caps && plain.is_ascii_alphabetic() && ch.is_ascii_alphabetic() {
        ch ^= 0x20;
    }
    if ctrl && ch.is_ascii_alphabetic() {
        ch &= 0x1F; // Ctrl+C -> 0x03, etc.
    }
    ch
}

/// Is right Alt (AltGr) held? (Set by this driver; the USB driver reads
/// its own reports.)
fn altgr() -> bool {
    ALTGR.load(Ordering::Relaxed)
}

/// Key repeat: how long a key is held before it repeats, and then how
/// often (milliseconds). The USB keyboard driver repeats in software with
/// these; a PS/2 keyboard repeats by itself, and is told them.
static REPEAT_DELAY_MS: AtomicU32 = AtomicU32::new(400);
static REPEAT_EVERY_MS: AtomicU32 = AtomicU32::new(40);

/// (delay, interval) in milliseconds.
pub fn repeat_timing() -> (u32, u32) {
    (REPEAT_DELAY_MS.load(Ordering::Relaxed), REPEAT_EVERY_MS.load(Ordering::Relaxed))
}

/// Set key repeat: wait `delay_ms`, then `rate` characters a second.
pub fn set_repeat(delay_ms: u32, rate: u32) {
    let rate = rate.clamp(2, 30);
    REPEAT_DELAY_MS.store(delay_ms.clamp(200, 1000), Ordering::Relaxed);
    REPEAT_EVERY_MS.store(1000 / rate, Ordering::Relaxed);
    if PRESENT.load(Ordering::Relaxed) {
        // PS/2 "set typematic": bits 5-6 the delay (250, 500, 750 or 1000
        // ms), bits 0-4 the rate, as a period of (8 + A) * 2^B * 4.17 ms.
        let delay_bits = ((delay_ms.clamp(250, 1000) + 125) / 250 - 1) as u8;
        let mut best = 0u8;
        let mut best_error = u32::MAX;
        for code in 0..32u8 {
            let period_us = (8 + (code & 7) as u32) * (1 << ((code >> 3) & 3)) * 4170;
            let error = (1_000_000 / period_us).abs_diff(rate);
            if error < best_error {
                best = code;
                best_error = error;
            }
        }
        send(0xF3);
        send(delay_bits << 5 | best);
    }
}

/// A byte for the keyboard itself (its answer, 0xFA, is skipped by poll).
fn send(byte: u8) {
    for _ in 0..100_000 {
        if inb(0x64) & 0x02 == 0 {
            break; // the controller can take a byte
        }
    }
    outb(0x60, byte);
}

/// Returns true if the machine has a PS/2 controller.
pub fn init() -> bool {
    // With no controller the status port floats and reads as all ones.
    if inb(0x64) == 0xFF {
        return false;
    }
    // Throw away anything the firmware left in the controller's buffer.
    for _ in 0..16 {
        if inb(0x64) & 1 == 0 {
            break;
        }
        inb(0x60);
    }
    PRESENT.store(true, Ordering::Relaxed);
    true
}

/// Take whatever the controller has for us. Called from the keyboard
/// interrupt and from every timer tick, so it works with or without IRQ 1.
pub fn poll() {
    if !PRESENT.load(Ordering::Relaxed) {
        return;
    }
    for _ in 0..8 {
        let status = inb(0x64);
        if status & 0x01 == 0 {
            break;
        }
        let data = inb(0x60);
        if status & 0x20 == 0 {
            handle_scancode(data);
        } else {
            crate::mouse::byte(data); // bit 5 set: the byte is from the mouse
        }
    }
}

/// Shared with the USB keyboard driver: is Caps Lock on?
pub fn caps_lock() -> &'static AtomicBool {
    &CAPS
}

fn handle_scancode(code: u8) {
    if code == 0xFA {
        return; // the keyboard acknowledging a command (see `send`)
    }
    if code == 0xE0 {
        EXTENDED.store(true, Ordering::Relaxed);
        return;
    }
    let extended = EXTENDED.swap(false, Ordering::Relaxed);
    if !(extended && matches!(code & 0x7F, 0x2A | 0x36)) {
        raw(ps2_key(code & 0x7F, extended), code & 0x80 == 0);
    }
    if extended {
        // Extended keys: right ctrl, and the navigation cluster, which is
        // delivered to programs as single bytes 0x80..0x88.
        if code & 0x7F == 0x1D {
            CTRL.store(code & 0x80 == 0, Ordering::Relaxed);
            ps2_mod(MOD_CTRL, code & 0x80 == 0);
        } else if matches!(code & 0x7F, 0x5B | 0x5C) {
            ps2_mod(MOD_SUPER, code & 0x80 == 0);
        } else if code & 0x7F == 0x38 {
            ps2_mod(MOD_ALT, code & 0x80 == 0);
            ALTGR.store(code & 0x80 == 0, Ordering::Relaxed);
            alt(code & 0x80 == 0); // right Alt (AltGr)
        } else if code & 0x80 == 0 {
            if code != 0x2A && code != 0x36 {
                pressed(); // (those two are shifts the keyboard makes up)
            }
            let extra = match code {
                0x37 => KEY_PRINT,
                0x52 => KEY_INSERT,
                0x20 => KEY_VOLUME_MUTE,
                0x2E => KEY_VOLUME_DOWN,
                0x30 => KEY_VOLUME_UP,
                _ => 0,
            };
            if extra != 0 {
                graphical_key(extra);
            }
            let key = match code {
                0x48 => KEY_UP,
                0x50 => KEY_DOWN,
                0x4B => KEY_LEFT,
                0x4D => KEY_RIGHT,
                0x47 => KEY_HOME,
                0x4F => KEY_END,
                0x49 => KEY_PAGE_UP,
                0x51 => KEY_PAGE_DOWN,
                0x53 => KEY_DELETE,
                0x1C => b'\n', // the keypad's Enter and /
                0x35 => b'/',
                _ => 0,
            };
            if key != 0 {
                input::push(key);
            }
        }
        return;
    }

    let released = code & 0x80 != 0;
    let key = code & 0x7F;
    match key {
        0x2A | 0x36 => ps2_mod(MOD_SHIFT, !released),
        0x1D => ps2_mod(MOD_CTRL, !released),
        0x38 => ps2_mod(MOD_ALT, !released),
        _ if !released => pressed(),
        _ => {}
    }
    match key {
        0x2A | 0x36 => SHIFT.store(!released, Ordering::Relaxed),
        0x1D => CTRL.store(!released, Ordering::Relaxed),
        0x38 => alt(!released),
        0x0F if !released && ALT.load(Ordering::Relaxed) => alt_tab(SHIFT.load(Ordering::Relaxed)),
        0x3A if !released => {
            CAPS.fetch_xor(true, Ordering::Relaxed);
        }
        _ if released => {}
        0x3B..=0x44 => graphical_key(KEY_F1 + key - 0x3B),
        0x57 | 0x58 => graphical_key(KEY_F1 + 10 + key - 0x57),
        0x47..=0x53 => input::push(PAD[key as usize - 0x47]),
        // Keys that type characters: through the layout.
        0x56 | 0x02..=0x0D | 0x10..=0x1B | 0x1E..=0x29 | 0x2B..=0x35 | 0x39 => {
            let name = if key == 0x56 { ISO_KEY } else { LOWER[key as usize] };
            let ch = character(name, SHIFT.load(Ordering::Relaxed), altgr(), CAPS.load(Ordering::Relaxed), CTRL.load(Ordering::Relaxed));
            if ch != 0 {
                input::push(ch);
            }
        }
        _ if (key as usize) < LOWER.len() => {
            let shift = SHIFT.load(Ordering::Relaxed);
            let mut ch = if shift { UPPER[key as usize] } else { LOWER[key as usize] };
            if CAPS.load(Ordering::Relaxed) && ch.is_ascii_alphabetic() {
                ch ^= 0x20;
            }
            if CTRL.load(Ordering::Relaxed) && ch.is_ascii_alphabetic() {
                ch &= 0x1F; // Ctrl+C -> 0x03, etc.
            }
            if ch != 0 {
                input::push(ch);
            }
        }
        _ => {}
    }
}
