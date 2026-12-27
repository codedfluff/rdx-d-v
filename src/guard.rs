//! What was refused, and what was changed of the settings since RDX was
//! started: /proc/refused, for the system only (the program `security` shows
//! it together with /etc/security.log, where the logins are).
//!
//! A line is "unix-time count user kind program what": kind is `file` (a file
//! somebody has no right to), or `setting` (one was changed). The same thing
//! again only counts one more. The last 300 are kept.

use alloc::collections::VecDeque;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec::Vec;

use crate::sync::IrqLock;
use crate::{clock, sched};

const KEPT: usize = 300;

struct Event {
    time: u64,
    count: u64,
    user: u32,
    kind: &'static str,
    program: String,
    what: String,
}

static EVENTS: IrqLock<VecDeque<Event>> = IrqLock::new(VecDeque::new());

pub fn note(kind: &'static str, what: &str) {
    let Some(process) = sched::current_process() else { return };
    let origin = process.origin.load(core::sync::atomic::Ordering::Relaxed);
    let user = if kind == "file" { sched::who().0 } else { origin };
    // (made before the lock is taken: nothing is allocated with it held but the room in the list)
    let clean = |text: &str| text.chars().map(|c| if c.is_control() || c == ' ' { '?' } else { c }).collect::<String>();
    let (program, what, time) = (clean(&process.file), what.chars().map(|c| if c.is_control() { '?' } else { c }).collect::<String>(), clock::now());
    let mut events = EVENTS.lock();
    if let Some(at) = events.iter().rposition(|e| e.user == user && e.kind == kind && e.program == program && e.what == what) {
        if let Some(mut e) = events.remove(at) {
            e.count += 1;
            e.time = time;
            events.push_back(e);
        }
        return;
    }
    let oldest = if events.len() >= KEPT { events.pop_front() } else { None };
    events.push_back(Event { time, count: 1, user, kind, program, what });
    drop(events);
    drop(oldest);
}

pub fn list() -> Vec<String> {
    EVENTS.lock().iter().map(|e| format!("{} {} {} {} {} {}", e.time, e.count, e.user, e.kind, if e.program.is_empty() { "?" } else { &e.program }, e.what)).collect()
}

/// For a refusal: the path the program named last.
pub fn refused(reason: &str) {
    if reason.starts_with("you are not allowed") {
        if let Some(process) = sched::current_process() {
            let path = process.last_path.lock().to_string();
            note("file", &format!("/{}", path));
        }
    }
}
