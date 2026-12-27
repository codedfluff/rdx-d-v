//! Telling programs when something changes in a folder.
//!
//! A program that watches a folder gets a pipe (see `open`), and the kernel
//! writes a line into it for every change: a sign and the path from that
//! folder on.
//!
//!   +name   there is something with this name now (it may have been moved here)
//!   *name   its contents or its rights changed
//!   -name   it is gone (a folder: with everything in it)
//!   !       more happened than can be said: look at everything again
//!
//! The lines say where to look, not what is there: by the time one is read
//! more may have happened. A reader that does not keep up never holds up
//! those who change files; it gets a `!` once it reads again.
//!
//! fs.rs decides who gets to know what (`State::tell`) while it holds its
//! lock; the lines go out after that (`deliver`).

use alloc::collections::VecDeque;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

use crate::pipe::{Fd, Pipe};
use crate::sync::IrqLock;

pub struct Watch {
    /// The folder.
    pub key: String,
    /// Also what is in the folders in it.
    pub deep: bool,
    /// Who looks: they are told only of what they could see for themselves.
    pub who: (u32, u32),
    pipe: Arc<Pipe>,
    /// Something could not be written: a `!` is due.
    missed: AtomicBool,
}

/// How many there can be, and how many for one user.
const MOST: usize = 256;
const MOST_EACH: usize = 64;

static WATCHES: IrqLock<Vec<Arc<Watch>>> = IrqLock::new(Vec::new());
static COUNT: AtomicUsize = AtomicUsize::new(0);
static NEWS: IrqLock<VecDeque<(Arc<Watch>, String)>> = IrqLock::new(VecDeque::new());
static ANY_NEWS: AtomicBool = AtomicBool::new(false);

/// Watch a folder; whether they may look at it has been seen to.
pub fn open(key: &str, deep: bool, who: (u32, u32)) -> Result<Fd, &'static str> {
    let mut all = WATCHES.lock();
    all.retain(|w| w.pipe.is_read());
    COUNT.store(all.len(), Ordering::Relaxed);
    if all.len() >= MOST || all.iter().filter(|w| w.who.0 == who.0).count() >= MOST_EACH {
        return Err("too many folders are being watched");
    }
    let (reader, pipe) = Pipe::for_news();
    all.push(Arc::new(Watch { key: String::from(key), deep, who, pipe, missed: AtomicBool::new(false) }));
    COUNT.store(all.len(), Ordering::Relaxed);
    Ok(reader)
}

/// The path from the folder `top` on, if `key` is something in it.
pub fn within<'a>(top: &str, key: &'a str) -> Option<&'a str> {
    let rest = if top.is_empty() { key } else { key.strip_prefix(top)?.strip_prefix('/')? };
    (!rest.is_empty()).then_some(rest)
}

/// Who is to hear of a change at `key`: those who watch the folder it is in
/// (or one further up), and those whose folder it is, or is in it.
pub fn concerned(key: &str) -> Vec<Arc<Watch>> {
    if COUNT.load(Ordering::Relaxed) == 0 {
        return Vec::new();
    }
    let hears = |w: &Watch| match within(&w.key, key) {
        Some(rest) => w.deep || !rest.contains('/'),
        None => w.key == key || within(key, &w.key).is_some(),
    };
    WATCHES.lock().iter().filter(|w| hears(w) && w.pipe.is_read()).cloned().collect()
}

/// Keep a line for `deliver`.
pub fn queue(w: Arc<Watch>, line: String) {
    NEWS.lock().push_back((w, line));
    ANY_NEWS.store(true, Ordering::Release);
}

/// Everything may be different (another disk, a repair).
pub fn all_changed() {
    let all: Vec<_> = WATCHES.lock().clone();
    for w in all {
        queue(w, String::from("!\n"));
    }
}

/// Send what is waiting. (Not while the files are locked.)
pub fn deliver() {
    if !ANY_NEWS.swap(false, Ordering::Acquire) {
        return;
    }
    loop {
        let Some((w, line)) = NEWS.lock().pop_front() else { return };
        // (Room for the `!` stays.)
        if w.missed.load(Ordering::Relaxed) && w.pipe.tell(b"!\n", 0) {
            w.missed.store(false, Ordering::Relaxed);
        }
        if w.missed.load(Ordering::Relaxed) || !w.pipe.tell(line.as_bytes(), 2) {
            // It is said now if there is room, or with the next change; the
            // reader finds the pipe full of lines until then.
            let said = w.pipe.tell(b"!\n", 0);
            w.missed.store(!said, Ordering::Relaxed);
        }
    }
}
