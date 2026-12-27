//! Shared input queue, fed by the PS/2 keyboard IRQ and by the serial port.
//!
//! What waits here are bytes: characters as UTF-8, and keys such as the
//! arrows as single bytes 0x80 to 0xAF. These cannot be mistaken for each
//! other: in UTF-8 such a byte only ever comes after one from 0xC2 up.
//! Programs with the display get numbers instead: the character's, or
//! SPECIAL and the byte.

use crate::arch;
use crate::sched::{self, Wait};
use crate::sync::IrqLock;

const SIZE: usize = 256;

struct Ring {
    buf: [u8; SIZE],
    head: usize,
    tail: usize,
}

static QUEUE: IrqLock<Ring> = IrqLock::new(Ring { buf: [0; SIZE], head: 0, tail: 0 });

/// Added to the byte of an arrow and the like: beyond all characters.
pub const SPECIAL: u32 = 0x11_0000;

/// The number for programs with the display.
pub fn code(b: u8) -> u32 {
    if b >= 0x80 { SPECIAL | b as u32 } else { b as u32 }
}

/// An ASCII character, or a key's byte.
pub fn push(b: u8) {
    key(code(b));
}

/// A key: a character's number, or SPECIAL and a byte.
pub fn key(code: u32) {
    // A graphical program that has taken over the display gets every key.
    if crate::display::key(code) {
        return;
    }
    let mut utf8 = [0u8; 4];
    let bytes: &[u8] = match char::from_u32(code) {
        Some(c) => c.encode_utf8(&mut utf8).as_bytes(),
        None => {
            utf8[0] = code as u8;
            &utf8[..1]
        }
    };
    let b = bytes[0];
    // Ctrl+C goes to the kernel, not the queue, when a program has the
    // keyboard: it interrupts that program. Ctrl+Z stops it for now.
    if b == 0x03 && sched::interrupt_foreground() || b == 0x1A && sched::stop_foreground() {
        return;
    }
    {
        let mut q = QUEUE.lock();
        let used = (q.head + SIZE - q.tail) % SIZE;
        if used + bytes.len() < SIZE {
            for &b in bytes {
                let head = q.head;
                q.buf[head] = b;
                q.head = (head + 1) % SIZE;
            }
        }
    }
    sched::wake(Wait::Input);
}

/// Bytes that come one by one (from the serial port, or from the queue),
/// put together to keys.
pub struct Decoder {
    code: u32,
    missing: u8,
}

impl Decoder {
    pub const fn new() -> Decoder {
        Decoder { code: 0, missing: 0 }
    }

    /// The key that is complete with this byte.
    pub fn take(&mut self, b: u8) -> Option<u32> {
        if self.missing > 0 && b & 0xC0 == 0x80 {
            self.code = self.code << 6 | (b & 0x3F) as u32;
            self.missing -= 1;
            if self.missing > 0 {
                return None;
            }
            return Some(char::from_u32(self.code).map_or(0xFFFD, |c| c as u32));
        }
        self.missing = 0;
        match b {
            0..0x80 => return Some(b as u32),
            0x80..0xC0 => return Some(SPECIAL | b as u32),
            0xC2..0xE0 => (self.code, self.missing) = (b as u32 & 0x1F, 1),
            0xE0..0xF0 => (self.code, self.missing) = (b as u32 & 0x0F, 2),
            0xF0..0xF5 => (self.code, self.missing) = (b as u32 & 0x07, 3),
            _ => return Some(0xFFFD),
        }
        None
    }
}

/// Wait for a whole key.
pub fn read_key() -> u32 {
    let mut decoder = Decoder::new();
    loop {
        if let Some(code) = decoder.take(read()) {
            return code;
        }
    }
}

/// Is there a key waiting?
pub fn available() -> bool {
    let q = QUEUE.lock();
    q.head != q.tail
}

pub fn pop() -> Option<u8> {
    let mut q = QUEUE.lock();
    if q.head == q.tail {
        return None;
    }
    let b = q.buf[q.tail];
    q.tail = (q.tail + 1) % SIZE;
    Some(b)
}

/// Put a byte back at the front of the queue, to be read again next.
pub fn unpop(b: u8) {
    let mut q = QUEUE.lock();
    let tail = (q.tail + SIZE - 1) % SIZE;
    if tail != q.head {
        q.buf[tail] = b;
        q.tail = tail;
    }
}

/// Block until a byte of input arrives. A task is taken off the CPU until
/// a key is pushed; outside the scheduler we just halt until the next
/// interrupt.
pub fn read() -> u8 {
    loop {
        let seen = sched::events();
        if let Some(b) = pop() {
            return b;
        }
        if sched::current_is_idle() {
            arch::hlt();
        } else {
            sched::wait_for(Wait::Input, seen);
        }
    }
}
