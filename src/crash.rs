//! What a program was doing when it crashed.
//!
//! The exception handler puts the registers and the top of the stack aside
//! here before the program is ended. A kernel thread then starts the program
//! `crashlog`, which reads them from /proc/crash-N, works out the names of
//! the functions, writes a report to /crashes and shows it on the desktop.
//!
//! Recording happens inside an exception: nothing here allocates until the
//! report is asked for, and the last few crashes have fixed places.

use alloc::format;
use alloc::string::String;
use alloc::vec;
use core::fmt::Write;
use core::sync::atomic::{AtomicU32, Ordering};

use crate::arch::Frame;
use crate::memory::{self, PAGE};
use crate::pipe::Fd;
use crate::sync::IrqLock;
use crate::{clock, exec, fs, sched};

const KEEP: usize = 4;
const STACK_MOST: usize = 32 * 1024;
const TEXT_MOST: usize = 256;

/// The program that writes the reports: when it crashes itself, that is that.
const REPORTER: &str = "crashlog.exe";
/// The exit code of a program that crashed (as Unix shells show it).
pub const EXIT_CODE: i64 = 139;

struct Text {
    bytes: [u8; TEXT_MOST],
    len: usize,
}

impl Text {
    const NONE: Text = Text { bytes: [0; TEXT_MOST], len: 0 };

    fn set(&mut self, text: &str) {
        self.len = text.len().min(TEXT_MOST);
        self.bytes[..self.len].copy_from_slice(&text.as_bytes()[..self.len]);
    }

    fn get(&self) -> String {
        String::from_utf8_lossy(&self.bytes[..self.len]).into_owned()
    }
}

struct Crash {
    number: u32, // 0: none
    pid: u32,
    user: u32,
    time: u64,
    address: u64,
    /// Where the program was put.
    base: u64,
    frame: Frame,
    file: Text,
    command: Text,
    changed_by: Text,
    stack: [u8; STACK_MOST],
    stack_len: usize,
}

const EMPTY: Crash = Crash {
    number: 0,
    pid: 0,
    user: 0,
    time: 0,
    address: 0,
    base: 0,
    frame: Frame::ZERO,
    file: Text::NONE,
    command: Text::NONE,
    changed_by: Text::NONE,
    stack: [0; STACK_MOST],
    stack_len: 0,
};

static CRASHES: IrqLock<[Crash; KEEP]> = IrqLock::new([EMPTY; KEEP]);
/// How many there have been.
static COUNT: AtomicU32 = AtomicU32::new(0);

/// Put a crash of the running program aside. `address` is what a page fault
/// was about. Only for faults in user mode (the program holds no locks).
/// False if the program asked not to be reported (CRASH_REPORT=no).
pub fn record(frame: &Frame, address: u64) -> bool {
    let Some(process) = sched::current_process() else { return true };
    if process.file == REPORTER {
        return true;
    }
    // A program that crashes on purpose, over and over, asks for no reports.
    if exec::env_get(&process.env.lock(), "CRASH_REPORT") == Some("no") {
        return false;
    }
    let mut crashes = CRASHES.lock();
    let number = COUNT.load(Ordering::Relaxed) + 1;
    let c = &mut crashes[number as usize % KEEP];
    c.number = number;
    c.pid = sched::current_pid();
    c.user = process.user.load(Ordering::Relaxed);
    c.time = clock::now();
    c.address = address;
    c.base = process.layout.image;
    c.frame = *frame;
    c.file.set(&process.file);
    c.command.set(&process.command);
    c.changed_by.set(&process.changed_by.lock());
    // The stack, as far up as it goes.
    c.stack_len = 0;
    let mut at = frame.rsp;
    while c.stack_len < STACK_MOST {
        let n = ((PAGE - at % PAGE) as usize).min(STACK_MOST - c.stack_len);
        let len = c.stack_len;
        if !memory::copy_from(process.space, at, &mut c.stack[len..len + n]) {
            break;
        }
        c.stack_len += n;
        at += n as u64;
    }
    COUNT.store(number, Ordering::Release);
    true
}

/// The text of /proc/crash-N.
pub fn describe(number: u32) -> Option<String> {
    let crashes = CRASHES.lock();
    let c = crashes.iter().find(|c| number != 0 && c.number == number)?;
    let me = sched::who().0;
    if me != 0 && c.user != me {
        return None; // (what was in its memory is nobody else's business)
    }
    let f = &c.frame;
    let mut text = format!(
        "pid {}\nuser {}\ntime {}\nfile {}\ncommand {}\nchanged {}\nvector {}\nerror {:x}\naddress {:x}\nbase {:x}\nrip {:x}\nrsp {:x}\nrflags {:x}\n",
        c.pid, c.user, c.time, c.file.get(), c.command.get(), c.changed_by.get(), f.vector, f.error, c.address, c.base, f.rip, f.rsp, f.rflags
    );
    let registers = [
        ("rax", f.rax), ("rcx", f.rcx), ("rdx", f.rdx), ("rbx", f.rbx), ("rbp", f.rbp), ("rsi", f.rsi), ("rdi", f.rdi),
        ("r8", f.r8), ("r9", f.r9), ("r10", f.r10), ("r11", f.r11), ("r12", f.r12), ("r13", f.r13), ("r14", f.r14), ("r15", f.r15),
    ];
    for (name, value) in registers {
        let _ = writeln!(text, "{} {:x}", name, value);
    }
    text.push_str("stack ");
    for b in &c.stack[..c.stack_len] {
        const HEX: &[u8; 16] = b"0123456789abcdef";
        text.push(HEX[(b >> 4) as usize] as char);
        text.push(HEX[(b & 15) as usize] as char);
    }
    text.push('\n');
    Some(text)
}

/// The kernel thread that starts `crashlog` for each new crash.
pub fn reporter() {
    let mut told = 0;
    loop {
        let seen = sched::events();
        let count = COUNT.load(Ordering::Acquire);
        if told == count {
            sched::wait_for(sched::Wait::Exit, seen);
            continue;
        }
        told = if count - told > KEEP as u32 { count - KEEP as u32 + 1 } else { told + 1 };
        // (Looked for on the boot disk only: not in a folder a program chose.)
        let Some(image) = fs::read(REPORTER) else { continue };
        let env = vec![(String::from("PATH"), String::from(exec::DEFAULT_PATH)), (String::from("HOME"), String::from("/"))];
        let fds = vec![Some(Fd::Console), Some(Fd::Console), Some(Fd::Console)];
        let _ = exec::spawn(REPORTER, &image, &format!("crashlog {}", told), fds, String::new(), env);
    }
}
