//! Shared memory: named blocks of memory that several processes can map
//! into their own address spaces and then read and write directly, with no
//! system call per access.
//!
//! An object lives until it is unlinked by name *and* the last process using
//! it has gone. Its contents are not saved across reboots.
//!
//! The large files of the boot disk are there from the start, as "boot:" and
//! their name, to be read only: the very memory they were loaded into, so
//! that a font of 20 MB is in memory once and not once in each program.

use alloc::collections::BTreeMap;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;

use crate::memory::{self, PAGE};
use crate::sync::IrqLock;

/// How much of a process's address space shared mappings may use (from
/// Layout::shared on).
pub const MAP_ROOM: u64 = 4 << 30;
pub const MUST_EXIST: u64 = 1 << 62;
const MAX_SIZE: u64 = 64 * 1024 * 1024;

pub struct Shm {
    frames: Vec<u64>,
    /// Whose it is: others cannot open it.
    user: u32,
    /// A file of the boot disk: only read, and never given back.
    fixed: bool,
}

impl Shm {
    pub fn size(&self) -> u64 {
        self.frames.len() as u64 * PAGE
    }
}

impl Drop for Shm {
    fn drop(&mut self) {
        if self.fixed {
            return;
        }
        for &frame in &self.frames {
            memory::free_frame(frame);
        }
    }
}

static OBJECTS: IrqLock<BTreeMap<String, Arc<Shm>>> = IrqLock::new(BTreeMap::new());

static BOOT_FILES: IrqLock<BTreeMap<String, Arc<Shm>>> = IrqLock::new(BTreeMap::new());

/// Memory at `at` (whole pages) that holds a file of the boot disk for good.
pub fn add_boot_file(name: &str, at: u64, size: u64) {
    let frames = (0..size.div_ceil(PAGE)).map(|i| at + i * PAGE).collect();
    BOOT_FILES.lock().insert(String::from(name), Arc::new(Shm { frames, user: 0, fixed: true }));
}

/// Find the object called `name`, creating it (zero-filled, `size` bytes
/// rounded up to whole pages) if it does not exist yet; with MUST_EXIST in
/// the size only one that is there.
pub fn open(name: &str, size: u64) -> Option<Arc<Shm>> {
    let must_exist = size & MUST_EXIST != 0;
    let size = size & !MUST_EXIST;
    if let Some(file) = name.strip_prefix("boot:") {
        return BOOT_FILES.lock().get(file).filter(|o| size <= o.size()).cloned();
    }
    let mut objects = OBJECTS.lock();
    if let Some(existing) = objects.get(name) {
        // (One that is smaller than asked for would be used past its end.)
        let me = crate::sched::who().0;
        return (size <= existing.size() && (me == 0 || existing.user == 0 || existing.user == me)).then(|| existing.clone());
    }
    if must_exist || size == 0 || size > MAX_SIZE {
        return None;
    }
    if !memory::room_for(size, true) {
        return None;
    }
    let mut frames = Vec::new();
    for _ in 0..size.div_ceil(PAGE) {
        match memory::try_alloc_zeroed_frame() {
            Some(frame) => frames.push(frame),
            None => {
                frames.into_iter().for_each(memory::free_frame);
                return None;
            }
        }
    }
    let object = Arc::new(Shm { frames, user: crate::sched::who().0, fixed: false });
    objects.insert(String::from(name), object.clone());
    Some(object)
}

/// Forget the name. Processes that already have the object keep it.
pub fn unlink(name: &str) -> bool {
    let me = crate::sched::who().0;
    let mut objects = OBJECTS.lock();
    objects.get(name).is_some_and(|o| me == 0 || o.user == me) && objects.remove(name).is_some()
}

/// Undo `map`.
pub fn unmap(object: &Shm, space: u64, address: u64) {
    for i in 0..object.frames.len() as u64 {
        memory::unmap_shared_page(space, address + i * PAGE);
    }
}

/// Map an object into the address space `space` at `address`; `start` is
/// where its shared mappings start.
pub fn map(object: &Shm, space: u64, start: u64, address: u64) -> bool {
    if address < start || address + object.size() > start + MAP_ROOM {
        return false;
    }
    object.frames.iter().enumerate().all(|(i, &frame)| memory::map_shared_page(space, address + i as u64 * PAGE, frame, object.fixed))
}
