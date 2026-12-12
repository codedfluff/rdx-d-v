//! The kernel's log: its own messages, kept in memory for /proc/log, the
//! `dmesg` program and the Log viewer.
//!
//! What goes in: everything printed while the system starts (until the
//! first program runs), then the kernel's own reports: "[net] ...",
//! "[usb] ...", "[settings] ...", tasks that crashed, and so on (see
//! `serial::log`). What programs print does not. Each line starts with the
//! time since boot, "[   12.345]".
//!
//! The log is a fixed 64 KiB ring (it works before the heap does); when it
//! is full the oldest lines go.

use core::fmt;
use core::sync::atomic::{AtomicBool, Ordering};

use alloc::string::String;

use crate::arch;
use crate::sync::IrqLock;

const SIZE: usize = 64 * 1024;

struct Ring {
    buf: [u8; SIZE],
    /// Where the oldest byte is, and how many there are.
    start: usize,
    len: usize,
    /// The next byte starts a line (and so gets a time first).
    line_start: bool,
    /// Bytes dropped from the front over time.
    dropped: u64,
}

impl Ring {
    fn push(&mut self, b: u8) {
        if self.len < SIZE {
            self.buf[(self.start + self.len) % SIZE] = b;
            self.len += 1;
        } else {
            self.buf[self.start] = b;
            self.start = (self.start + 1) % SIZE;
            self.dropped += 1;
        }
    }

    fn stamp(&mut self) {
        let ms = arch::ticks() * 1000 / arch::TICK_HZ;
        let mut digits = [b' '; 16];
        // "[" seconds (at least 5 wide) "." milliseconds "] "
        let mut text = [0u8; 24];
        let mut n = 0;
        let mut s = ms / 1000;
        let mut i = digits.len();
        loop {
            i -= 1;
            digits[i] = b'0' + (s % 10) as u8;
            s /= 10;
            if s == 0 {
                break;
            }
        }
        let start = i.min(digits.len() - 5);
        text[n] = b'[';
        n += 1;
        for &d in &digits[start..] {
            text[n] = d;
            n += 1;
        }
        let frac = ms % 1000;
        for d in [b'.', b'0' + (frac / 100) as u8, b'0' + (frac / 10 % 10) as u8, b'0' + (frac % 10) as u8, b']', b' '] {
            text[n] = d;
            n += 1;
        }
        for &b in &text[..n] {
            self.push(b);
        }
    }
}

static LOG: IrqLock<Ring> = IrqLock::new(Ring { buf: [0; SIZE], start: 0, len: 0, line_start: true, dropped: 0 });
static STARTING: AtomicBool = AtomicBool::new(true);

/// Add text to the log.
pub fn write(text: &str) {
    let mut ring = LOG.lock();
    for b in text.bytes() {
        if b == b'\r' {
            continue;
        }
        if ring.line_start {
            ring.stamp();
        }
        ring.push(b);
        ring.line_start = b == b'\n';
    }
}

struct Writer;

impl fmt::Write for Writer {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        write(s);
        Ok(())
    }
}

/// Add formatted text to the log (no heap needed).
pub fn write_fmt(args: fmt::Arguments) {
    let _ = fmt::Write::write_fmt(&mut Writer, args);
}

/// The console's output, while the system is starting.
pub fn console(args: fmt::Arguments) {
    if STARTING.load(Ordering::Relaxed) {
        write_fmt(args);
    }
}

/// The first program is about to run: from now on the console is theirs.
pub fn started() {
    write("(start-up finished; from here on, the kernel's own reports)\n");
    STARTING.store(false, Ordering::Relaxed);
}

/// The whole log as text (whole lines only, oldest first).
pub fn contents() -> String {
    let ring = LOG.lock();
    let mut bytes = alloc::vec::Vec::with_capacity(ring.len + 64);
    for i in 0..ring.len {
        bytes.push(ring.buf[(ring.start + i) % SIZE]);
    }
    let dropped = ring.dropped;
    drop(ring);
    let mut text = String::new();
    let mut body = &bytes[..];
    if dropped > 0 {
        // The first line lost its beginning: skip it.
        if let Some(p) = body.iter().position(|&b| b == b'\n') {
            body = &body[p + 1..];
        }
        text.push_str(&alloc::format!("(older messages were dropped: {} bytes)\n", dropped));
    }
    text.push_str(&String::from_utf8_lossy(body));
    text
}
