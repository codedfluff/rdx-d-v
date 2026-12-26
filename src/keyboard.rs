//! PS/2 keyboard: scancode set 1 -> keys and characters. Also how the
//! keyboard layouts (layouts.rs) are used, by the USB keyboard driver too:
//! AltGr, and dead keys, which wait for the letter their accent goes on.

use alloc::string::String;
use core::sync::atomic::{AtomicBool, AtomicU16, AtomicU32, AtomicU64, AtomicU8, Ordering};

use crate::arch::{inb, outb};
use crate::input;
use crate::layouts::{COMPOSED, LAYOUTS};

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
/// Another keyboard layout is in use (Super+Space).
pub const KEY_LAYOUT: u8 = 0x93;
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

/// Which bits of it mean Alt: not the right one where that is AltGr.
pub fn alt_bits() -> u8 {
    if has_altgr() { 0x04 } else { 0x44 }
}

/// The modifier byte of a USB keyboard's report.
pub fn usb_mods(report: u8) {
    let either = |bits: u8, m: u8| if report & bits != 0 { m } else { 0 };
    let mods = either(0x22, MOD_SHIFT) | either(0x11, MOD_CTRL) | either(alt_bits(), MOD_ALT) | either(0x88, MOD_SUPER);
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
        let types = if key == ISO_KEY || key == ABNT_KEY || (b' '..0x7F).contains(&key) { character(key, false, false, false) } else { 0 };
        let types = if is_dead(types) { spacing(types) } else { types };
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
        0x73 => ABNT_KEY,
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
        0x87 => ABNT_KEY,
        _ => 0,
    }
}

/// The key each bit of a USB report's first byte stands for.
pub const USB_MOD_KEYS: [u8; 8] =
    [RAW_CTRL, RAW_SHIFT, RAW_ALT, RAW_SUPER, RAW_CTRL + 1, RAW_SHIFT + 1, RAW_ALT + 1, RAW_SUPER + 1];

/// A key for the graphical program, if one has the screen.
pub fn graphical_key(key: u8) {
    crate::display::key(input::code(key));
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
// A key is named by what it types on a US keyboard without Shift. Two keys
// that US keyboards lack have names of their own.

/// The key between left Shift and Z on ISO (European) keyboards.
pub const ISO_KEY: u8 = 1;
/// The key before right Shift on Brazilian ones.
pub const ABNT_KEY: u8 = 2;

static LAYOUT: AtomicU8 = AtomicU8::new(0);
/// The accent that waits for its letter (a combining character), or 0.
static DEAD: AtomicU16 = AtomicU16::new(0);

/// The layouts that Super+Space goes through (by number), and how many.
const NO_LAYOUT: AtomicU8 = AtomicU8::new(0);
pub const RING_MAX: usize = 8;
static RING: [AtomicU8; RING_MAX] = [NO_LAYOUT; RING_MAX];
static RING_LEN: AtomicU8 = AtomicU8::new(0);

/// `names`: with commas between them.
pub fn set_ring(names: &str) {
    let mut n = 0;
    for i in names.split(',').filter_map(|name| LAYOUTS.iter().position(|l| l.name == name)).take(RING_MAX) {
        RING[n].store(i as u8, Ordering::Relaxed);
        n += 1;
    }
    RING_LEN.store(n as u8, Ordering::Relaxed);
}

/// The name of the layout in use.
pub fn layout_name() -> &'static str {
    LAYOUTS[LAYOUT.load(Ordering::Relaxed) as usize].name
}

/// Super+Space. (Here and not in the desktop: it has to work where a
/// password is asked and on the text console, too.)
fn next_layout() {
    let n = RING_LEN.load(Ordering::Relaxed) as usize;
    if n < 2 {
        return;
    }
    let now = LAYOUT.load(Ordering::Relaxed);
    let at = (0..n).find(|&i| RING[i].load(Ordering::Relaxed) == now).map_or(0, |i| (i + 1) % n);
    LAYOUT.store(RING[at].load(Ordering::Relaxed), Ordering::Relaxed);
    DEAD.store(0, Ordering::Relaxed);
    graphical_key(KEY_LAYOUT);
}

/// Use a layout by its name (false if there is none).
pub fn set_layout(name: &str) -> bool {
    match LAYOUTS.iter().position(|l| l.name == name) {
        Some(i) => {
            LAYOUT.store(i as u8, Ordering::Relaxed);
            DEAD.store(0, Ordering::Relaxed);
            true
        }
        None => false,
    }
}

pub fn is_layout(name: &str) -> bool {
    LAYOUTS.iter().any(|l| l.name == name)
}

/// The text of /proc/layouts: name, short name, title.
pub fn list_layouts() -> String {
    let mut text = String::new();
    for l in LAYOUTS {
        text.push_str(&alloc::format!("{}\t{}\t{}\n", l.name, l.short, l.title));
    }
    text
}

fn is_dead(code: u16) -> bool {
    (0x300..0x370).contains(&code)
}

/// An accent by itself.
fn spacing(accent: u16) -> u16 {
    if LAYOUTS[LAYOUT.load(Ordering::Relaxed) as usize].name == "intl" {
        match accent {
            0x301 => return b'\'' as u16, // (this layout has no other quotes)
            0x308 => return b'"' as u16,
            _ => {}
        }
    }
    match accent {
        0x300 => b'`' as u16,
        0x301 => 0xB4,
        0x302 => b'^' as u16,
        0x303 => b'~' as u16,
        0x304 => 0xAF,
        0x306 => 0x2D8,
        0x307 => 0x2D9,
        0x308 => 0xA8,
        0x30A => 0xB0,
        0x30B => 0x2DD,
        0x30C => 0x2C7,
        0x327 => 0xB8,
        0x328 => 0x2DB,
        0x344 => 0x385,
        _ => 0,
    }
}

/// Does right Alt choose a third character on the keys? (It is just Alt
/// where it does not.)
fn has_altgr() -> bool {
    LAYOUTS[LAYOUT.load(Ordering::Relaxed) as usize].keys.iter().any(|k| k.2[2] != 0)
}

/// The character a printable key types, in the layout in use (a combining
/// one: a dead key). 0 means it types nothing.
fn character(key: u8, shift: bool, altgr: bool, caps: bool) -> u16 {
    let keys = LAYOUTS[LAYOUT.load(Ordering::Relaxed) as usize].keys;
    let Some(&(_, letter, types)) = keys.iter().find(|k| k.0 == key) else {
        return match key {
            ISO_KEY => b'\\' as u16 + if shift { b'|' as u16 - b'\\' as u16 } else { 0 },
            ABNT_KEY => 0,
            _ => key as u16,
        };
    };
    let shift = shift != (caps && letter);
    if altgr && keys.iter().any(|k| k.2[2] != 0) { types[2 + shift as usize] } else { types[shift as usize] }
}

/// A key that types a character went down: hand on what it types. Returns
/// what to repeat while it is held (0: nothing).
pub fn type_key(key: u8, shift: bool, altgr: bool, caps: bool, ctrl: bool) -> u32 {
    let mut code = character(key, shift, altgr, caps);
    let mods = TOLD_MODS.load(Ordering::Relaxed);
    if mods & MOD_SUPER != 0 && key == b' ' {
        next_layout();
        return 0;
    }
    if mods & (MOD_SUPER | MOD_ALT) != 0 && code >= 128 {
        // Not text: a combination, named by the US keyboard's letters.
        let capital = shift && key.is_ascii_alphabetic();
        code = if key < b' ' { 0 } else if capital { key.to_ascii_uppercase() as u16 } else { key as u16 };
    }
    if ctrl {
        // Ctrl+C -> 0x03, etc.: by the letter on the key, and where that is
        // not a Latin one, by the one a US keyboard has there.
        let plain = character(key, false, false, false);
        let letter = if plain < 128 { plain as u8 } else { key };
        if letter.is_ascii_alphabetic() {
            input::push(letter & 0x1F);
            return (letter & 0x1F) as u32;
        }
    }
    if code == 0 {
        return 0;
    }
    let accent = DEAD.swap(0, Ordering::Relaxed);
    if accent == 0 {
        if is_dead(code) {
            DEAD.store(code, Ordering::Relaxed);
            return 0;
        }
        input::key(code as u32);
        return code as u32;
    }
    if code == b' ' as u16 || code == accent {
        input::key(spacing(accent) as u32);
        return 0;
    }
    if let Some(&(.., made)) = COMPOSED.iter().find(|c| c.0 == accent && c.1 == code) {
        input::key(made as u32);
        return 0;
    }
    input::key(spacing(accent) as u32); // (they do not go together)
    if is_dead(code) {
        DEAD.store(code, Ordering::Relaxed);
        return 0;
    }
    input::key(code as u32);
    code as u32
}

/// A key that types nothing was pressed: an accent no longer waits.
/// Returns whether one did.
pub fn forget_accent() -> bool {
    DEAD.swap(0, Ordering::Relaxed) != 0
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
            let down = code & 0x80 == 0;
            ALTGR.store(down, Ordering::Relaxed);
            if !down || !has_altgr() {
                ps2_mod(MOD_ALT, down);
                alt(down);
            }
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
                forget_accent();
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
        0x56 | 0x73 | 0x02..=0x0D | 0x10..=0x1B | 0x1E..=0x29 | 0x2B..=0x35 | 0x39 => {
            let name = match key {
                0x56 => ISO_KEY,
                0x73 => ABNT_KEY,
                _ => LOWER[key as usize],
            };
            type_key(name, SHIFT.load(Ordering::Relaxed), altgr(), CAPS.load(Ordering::Relaxed), CTRL.load(Ordering::Relaxed));
        }
        _ if (key as usize) < LOWER.len() => {
            let ch = if SHIFT.load(Ordering::Relaxed) { UPPER[key as usize] } else { LOWER[key as usize] };
            // (Backspace takes back an accent that waits)
            if ch != 0 && !(forget_accent() && ch == 0x08) {
                input::push(ch);
            }
        }
        _ => {}
    }
}
