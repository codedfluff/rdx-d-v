//! Programs working on each other's memory: reading and changing it, asking
//! for more in another program, changing what a piece of it may be used for,
//! having it in one's own address space, and starting a thread over there.
//!
//! RDX leaves this to whoever uses the machine. What is protected is the
//! kernel, not the program: one that is changed into something broken
//! crashes, with a report that says who had changed it.

use alloc::format;
use alloc::sync::Arc;

use crate::memory::{self, PAGE};
use crate::sched::{self, Process};

pub const WRITE: u64 = 1;
pub const RUN: u64 = 2;

/// The most memory one program may have of others in its own space at a time.
const VIEW_MOST: u64 = 256 * 1024 * 1024;

type Answer = Result<u64, &'static str>;

/// The program with this ID; 0 is the caller itself. Of the caller's own user
/// (the system: anybody's).
fn program(pid: u64) -> Result<Arc<Process>, &'static str> {
    let program = if pid == 0 { sched::current_process() } else { sched::process(pid as u32) }.ok_or("no such program")?;
    if sched::may_touch(&program) { Ok(program) } else { Err("that is somebody else's program") }
}

/// Note in `target` that the caller changed it (for its crash report).
fn note_change(target: &Arc<Process>) {
    let Some(me) = sched::current_process() else { return };
    if !Arc::ptr_eq(&me, target) {
        *target.changed_by.lock() = format!("{} (process {})", me.file, sched::current_pid());
    }
}

/// Copy between the caller's memory at `mine` and the program's at `address`.
pub fn copy(pid: u64, address: u64, mine: u64, len: u64, write: bool) -> Answer {
    let target = program(pid)?;
    let me = sched::current_process().ok_or("no such program")?;
    // Page by page, both sides through the kernel's own view of memory.
    // Writing goes past read-only: the pages are the program's own copies.
    let mut done = 0;
    while done < len {
        let (theirs, ours) = (address.wrapping_add(done), mine.wrapping_add(done));
        let n = memory::copy_across(target.space, theirs, me.space, ours, len - done, write).ok_or("that address is not in use there")?;
        done += n;
    }
    if write {
        note_change(&target);
    }
    Ok(len)
}

/// Memory in the program for the caller to use. Returns its address there.
pub fn give(pid: u64, len: u64, rights: u64) -> Answer {
    let target = program(pid)?;
    let len = len.div_ceil(PAGE) * PAGE;
    if len == 0 || len > VIEW_MOST {
        return Err("a piece can be 1 byte to 256 MiB");
    }
    if !memory::room_for(len, false) {
        return Err("there is not enough memory free");
    }
    let address = place(&target, len)?;
    if !memory::promise_user(target.space, address, address + len, true) {
        return Err("out of memory");
    }
    memory::protect_user(target.space, address, len, rights & WRITE != 0, rights & RUN != 0);
    Ok(address)
}

/// Room in the part of the address space where shared memory goes.
fn place(process: &Process, len: u64) -> Answer {
    use core::sync::atomic::Ordering;
    let end = process.layout.shared + crate::shm::MAP_ROOM;
    let next = |at: u64| at.checked_add(len + PAGE).filter(|to| *to <= end);
    process.shm_next.try_update(Ordering::Relaxed, Ordering::Relaxed, next).map_err(|_| "no room in the address space")
}

pub fn protect(pid: u64, address: u64, len: u64, rights: u64) -> Answer {
    let target = program(pid)?;
    if len == 0 || len > memory::USER_END - memory::USER_BASE || !memory::protect_user(target.space, address, len, rights & WRITE != 0, rights & RUN != 0) {
        return Err("that memory is not in use there");
    }
    note_change(&target);
    memory::flush_everywhere();
    Ok(0)
}

/// The program's memory in the caller's own address space: the same memory,
/// so that a change on either side is there on the other at once. The
/// program's memory is kept for as long as it is looked at, even after it
/// has ended.
pub fn view(pid: u64, address: u64, len: u64) -> Answer {
    let target = program(pid)?;
    let me = sched::current_process().ok_or("no such program")?;
    if Arc::ptr_eq(&me, &target) {
        return Err("that is the program's own memory already");
    }
    let first = address & !(PAGE - 1);
    let end = address.checked_add(len).filter(|_| len > 0).ok_or("nothing to show")?;
    let pages = (end - first).div_ceil(PAGE);
    let mut views = me.views.lock();
    if pages * PAGE > VIEW_MOST || views.iter().map(|v| v.pages).sum::<u64>() + pages > VIEW_MOST / PAGE {
        return Err("at most 256 MiB can be shown at a time");
    }
    for i in 0..pages {
        if memory::reach(target.space, first + i * PAGE).is_none() {
            return Err("that address is not in use there");
        }
        if memory::is_shared(target.space, first + i * PAGE) {
            return Err("that is shared memory: open it by its name");
        }
    }
    let base = place(&me, pages * PAGE)?;
    let mut mapped = 0;
    while mapped < pages {
        let frame = memory::reach(target.space, first + mapped * PAGE).map(|p| p & !(PAGE - 1));
        if !frame.map_or(false, |frame| memory::map_view_page(me.space, base + mapped * PAGE, frame)) {
            break;
        }
        mapped += 1;
    }
    note_change(&target);
    views.push(View { base, pages: mapped, of: target });
    drop(views);
    if mapped < pages {
        let _ = unview(base);
        return Err("out of memory");
    }
    Ok(base + (address - first))
}

/// A piece of another program's memory in this one's address space.
pub struct View {
    base: u64,
    pages: u64,
    of: Arc<Process>,
}

pub fn unview(address: u64) -> Answer {
    let me = sched::current_process().ok_or("no such program")?;
    let view = {
        let mut views = me.views.lock();
        let at = views.iter().position(|v| v.base == address & !(PAGE - 1)).ok_or("nothing is shown at that address")?;
        views.remove(at)
    };
    for i in 0..view.pages {
        memory::unmap_shared_page(me.space, view.base + i * PAGE);
    }
    // Another of its threads may be using the old mapping at this moment on
    // another processor: that is over once every one of them has flushed.
    memory::flush_everywhere();
    sched::let_go_later(view.of);
    Ok(0)
}

/// Start a thread in the program at `entry`, with one argument.
pub fn thread(pid: u64, entry: u64, arg: u64) -> Answer {
    let target = program(pid)?;
    // (Also in the caller itself: with an address that cannot be one, the
    // processor would complain on the way out of the kernel.)
    memory::reach(target.space, entry).ok_or("that address is not in use there")?;
    if pid == 0 {
        return sched::spawn_thread(entry, arg, 0).map(|id| id as u64).ok_or("too many threads");
    }
    note_change(&target);
    sched::spawn_thread_in(target, pid as u32, entry, arg, 0).map(|id| id as u64).ok_or("too many threads")
}

/// The first piece of memory in use at or after `from`: address, length and
/// rights, as 24 bytes.
/// Where a program was put: the address its file's first byte belongs to.
pub fn base(pid: u64) -> Answer {
    Ok(program(pid)?.layout.image)
}

pub fn region(pid: u64, from: u64) -> Result<[u8; 24], &'static str> {
    let target = program(pid)?;
    let (start, len, writable, code) = memory::next_region(target.space, from).ok_or("no more memory")?;
    let rights = if writable { WRITE } else { 0 } | if code { RUN } else { 0 };
    let mut out = [0u8; 24];
    out[..8].copy_from_slice(&start.to_le_bytes());
    out[8..16].copy_from_slice(&len.to_le_bytes());
    out[16..].copy_from_slice(&rights.to_le_bytes());
    Ok(out)
}
