//! The filesystem as the rest of the kernel and programs see it.
//!
//! Your files are in a `rdxfs::Volume`: on the RDX disk if there is one (of
//! which only what is used is in memory), otherwise in memory only. Next to
//! it are the *boot files*: programs and scripts read from \bin on the boot
//! disk. They are loaded from there on every boot, are not saved, and all
//! live in the root directory. A file of yours with the same name wins.
//!
//! Paths are hierarchical, like `/docs/notes.txt`. Internally a path is
//! handed around as a normalised *key*: no leading slash, no `.` or `..`,
//! the root directory being the empty string.
//!
//! One thread owns the disk and calls `tend`: for a SATA disk one of its own
//! (see `start`), for a USB drive the USB driver's. Everybody else works on
//! what is in memory, in `run`. When something has to come from the disk
//! first, a kernel thread sleeps until it is there; a program's system call
//! returns with `take_waiting` set, and syscall.rs runs it again later.

use alloc::borrow::Cow;
use alloc::boxed::Box;
use alloc::collections::{BTreeMap, VecDeque};
use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicBool, AtomicU64, Ordering};

use crate::disk::{self, Prepared};
use crate::rdxfs::{self, BlockDevice, Bytes, Error, Inode, Volume, BLOCK, DIR, FILE, LINK, ROOT};
use crate::sched::{self, Wait};
use crate::sync::IrqLock;
use crate::uefi::BootInfo;
use crate::{arch, clock, memory, procfs, watch};

/// The disk the volume is on.
#[derive(Clone)]
struct Disk {
    /// "SATA" or "USB".
    kind: &'static str,
    model: String,
    bytes: u64,
    /// It was unplugged without a word. What was changed since the last save
    /// is kept, in case it comes back.
    lost: bool,
}

/// A file someone has closed.
struct Closed {
    generation: u64,
    file: u64,
    /// It was written from scratch: now it takes this name.
    key: Option<String>,
    /// For whom (folders on the way are theirs).
    who: (u32, u32),
}

struct State {
    v: Volume,
    /// Who asks: their rights count (user 0, the system, may do everything).
    asks: (u32, u32),
    disk: Option<Disk>,
    boot: BTreeMap<String, Bytes>,
    boot_time: u64,
    /// Counts the volumes there have been. File numbers belong to one of
    /// them; `moved` has the new ones of files that were open meanwhile.
    generation: u64,
    moved: BTreeMap<(u64, u64), u64>,
    closed: VecDeque<Closed>,
    /// Nothing may look at or change files right now (they are being moved,
    /// or repaired).
    frozen: bool,
    /// When the oldest change not saved yet was made (0: there is none).
    first_change: u64,
    /// The last save failed: why, and when to try again.
    failed: Option<&'static str>,
    retry_at: u64,
    /// The disk's thread has been told that there is something to do.
    kicked: bool,
    /// Better words for the error a function returns.
    why: Option<&'static str>,
    /// The last directory listed: programs ask for it entry by entry.
    listed: Option<(String, (u64, u64, u64), Arc<Vec<Entry>>)>,
    boot_changes: u64,
    /// Who waits for a save, and for which one.
    syncs: BTreeMap<u32, u64>,
    note: Option<Vec<u8>>,
    /// A check of the disk was asked for (true: and to repair it).
    job: Option<bool>,
    report: String,
    stop: Stop,
}

#[derive(Clone, Copy, PartialEq)]
enum Stop {
    No,
    Asked,
    Done,
    Failed(&'static str),
}

static STATE: IrqLock<Option<State>> = IrqLock::new(None);

/// The SATA disk, until its thread runs (see `start`).
static DEVICE: IrqLock<Option<Box<dyn BlockDevice + Send>>> = IrqLock::new(None);

const GONE: &str = "the RDX disk is not there any more";
const NO_MEMORY: &str = "there is not enough memory";

// ---------------------------------------------------------------- waiting for the disk

/// What a system call gets as its error when it has to be run again.
const WAITING: &str = "waiting for the disk";

static ASKED: [AtomicBool; arch::MAX_CPUS] = [const { AtomicBool::new(false) }; arch::MAX_CPUS];

/// Did the system call running on this processor find that it has to wait for
/// the disk? Whatever it returned then means nothing. (Interrupts are off
/// in system calls, so the processor stays the same.)
pub fn waiting() -> bool {
    ASKED[arch::cpu_id()].load(Ordering::Relaxed)
}

pub fn take_waiting() -> bool {
    ASKED[arch::cpu_id()].swap(false, Ordering::Relaxed)
}

fn words(e: Error) -> &'static str {
    match e {
        Error::Full => "the disk is full",
        Error::Damaged => "the disk is damaged there (run fsck)",
        Error::Missing => "no such file or directory",
        Error::Exists => "something with that name already exists",
        Error::NotEmpty => "the directory is not empty (use rm -r)",
        Error::BadName => "that is not a usable name",
        Error::Miss | Error::Busy => "the disk did not answer",
    }
}

fn run<T>(f: impl FnMut(&mut State) -> Result<T, Error>) -> Result<T, &'static str> {
    run_as(false, f)
}

/// Do something with the files. `here`: even in a program's system call,
/// wait right here for the disk instead of having the call run again (for
/// what cannot be done twice).
fn run_as<T>(here: bool, mut f: impl FnMut(&mut State) -> Result<T, Error>) -> Result<T, &'static str> {
    let who = if here { SYSTEM } else { sched::who() };
    loop {
        let seen = sched::events();
        let mut kick = false;
        {
            let mut guard = STATE.lock();
            let Some(s) = guard.as_mut() else { return Err("there are no files yet") };
            s.why = None;
            s.v.who = who;
            s.asks = who;
            let result = if s.frozen { Err(Error::Busy) } else { s.finish().and_then(|_| f(s)) };
            match result {
                Ok(value) => {
                    s.settle();
                    drop(guard);
                    watch::deliver();
                    return Ok(value);
                }
                Err(e @ (Error::Miss | Error::Busy)) => {
                    if s.disk.as_ref().is_some_and(|d| d.lost) {
                        s.v.wants.clear();
                        return Err(GONE);
                    }
                    if !s.frozen && s.disk.is_none() {
                        return Err(NO_MEMORY);
                    }
                    if let (Error::Busy, Some(why), false) = (e, s.failed, s.frozen) {
                        return Err(why);
                    }
                    kick |= !core::mem::replace(&mut s.kicked, true);
                }
                Err(e) => return Err(s.why.take().unwrap_or(words(e))),
            }
        }
        // Before the disk has a thread, do its work here.
        let device = DEVICE.lock().take();
        if let Some(mut device) = device {
            tend(&mut *device);
            *DEVICE.lock() = Some(device);
            continue;
        }
        if kick {
            sched::wake(Wait::DiskWork);
        }
        if !sched::is_user() {
            sched::wait_for(Wait::Disk, seen);
        } else if here {
            sched::sleep_ms(10);
        } else {
            ASKED[arch::cpu_id()].store(true, Ordering::Relaxed);
            return Err(WAITING);
        }
    }
}

// ---------------------------------------------------------------- paths

/// Combine a working directory (a key) with a path (absolute or relative)
/// and return the normalised key it names. `.` and `..` are resolved;
/// `..` at the root stays at the root.
pub fn resolve(cwd: &str, path: &str) -> String {
    let mut parts: Vec<&str> = if path.starts_with('/') {
        Vec::new()
    } else {
        cwd.split('/').filter(|c| !c.is_empty()).collect()
    };
    for component in path.split('/') {
        match component {
            "" | "." => {}
            ".." => {
                parts.pop();
            }
            name => parts.push(name),
        }
    }
    parts.join("/")
}

/// The display form of a key: the root is `/`, everything else is `/key`.
pub fn display_path(key: &str) -> String {
    let mut s = String::from("/");
    s.push_str(key);
    s
}

/// The parent directory of a key, and the final component.
fn split_parent(key: &str) -> (&str, &str) {
    match key.rfind('/') {
        Some(i) => (&key[..i], &key[i + 1..]),
        None => ("", key),
    }
}

/// Can this key be used for a new file or directory?
fn valid_key(key: &str) -> bool {
    !key.is_empty() && key.split('/').all(rdxfs::good_name)
}

/// Is this key /proc or something inside it? Nothing there can be changed.
fn in_proc(key: &str) -> bool {
    key == procfs::DIR || procfs::entry(key).is_some()
}

const PROC_READ_ONLY: &str = "/proc is maintained by the kernel and cannot be changed";

/// The key a path really leads to: links on the way are followed (`..` was
/// taken out before that: it means the folder a path was written through,
/// not the one a link led to). With `last` also one at its end.
fn follow(key: &str, last: bool) -> Result<Cow<'_, str>, &'static str> {
    follow_as(false, key, last)
}

fn follow_as(here: bool, key: &str, last: bool) -> Result<Cow<'_, str>, &'static str> {
    if key.is_empty() || in_proc(key) {
        return Ok(Cow::Borrowed(key));
    }
    Ok(run_as(here, |s| s.real(key, last))?.map_or(Cow::Borrowed(key), Cow::Owned))
}

// ---------------------------------------------------------------- the state

/// User 0 and its group: the system itself, and everybody while there are no accounts.
const SYSTEM: (u32, u32) = (0, 0);
const DENIED: &str = "you are not allowed to do that (see its rights: ls -l)";
const READ: u16 = 4;
const WRITE: u16 = 2;
/// (For a directory: go through it.)
const PASS: u16 = 1;
/// In a directory with this bit (/tmp) everybody can take away only what is theirs.
const STICKY: u16 = 0o1000;

/// What a key names.
enum Found {
    Nothing,
    Boot(Bytes),
    File(u64),
    Dir(u64),
    /// (Only where links are not followed.)
    Link(u64),
}

impl State {
    fn new(boot: BTreeMap<String, Bytes>) -> State {
        State {
            v: State::nowhere(),
            asks: SYSTEM,
            disk: None,
            boot,
            boot_time: clock::now(),
            generation: 0,
            moved: BTreeMap::new(),
            closed: VecDeque::new(),
            frozen: false,
            first_change: 0,
            failed: None,
            retry_at: 0,
            kicked: false,
            why: None,
            listed: None,
            boot_changes: 0,
            syncs: BTreeMap::new(),
            note: None,
            job: None,
            report: String::from("The disk has not been checked since RDX was started.\n"),
            stop: Stop::No,
        }
    }

    /// A volume in memory only. (How much really fits is up to `room`.)
    fn nowhere() -> Volume {
        Volume::in_memory(memory::heap_state().0 as u64 / BLOCK as u64 + 1024)
    }

    fn fail<T>(&mut self, why: &'static str) -> Result<T, Error> {
        self.why = Some(why);
        Err(Error::Missing)
    }

    /// Has whoever asks these rights to a file or directory?
    fn may(&mut self, file: u64, want: u16) -> Result<(), Error> {
        if self.asks.0 == 0 {
            return Ok(());
        }
        let i = self.v.inode(file)?;
        let shift = if i.owner == self.asks.0 { 6 } else if i.group == self.asks.1 { 3 } else { 0 };
        if i.mode >> shift & want == want { Ok(()) } else { self.fail(DENIED) }
    }

    /// Could `who` see for themselves what is at `key`, coming from the
    /// folder `top`?
    fn may_see(&mut self, who: (u32, u32), top: &str, key: &str) -> Result<bool, Error> {
        if who.0 == 0 {
            return Ok(true);
        }
        let parent = split_parent(key).0;
        let mut folder = top;
        loop {
            let Some((dir, DIR)) = self.v.walk(folder)? else { return Err(Error::Missing) };
            let i = self.v.inode(dir)?;
            let shift = if i.owner == who.0 { 6 } else if i.group == who.1 { 3 } else { 0 };
            if i.mode >> shift & (READ | PASS) != READ | PASS {
                return Ok(false);
            }
            let Some(rest) = watch::within(folder, parent) else { return Ok(true) };
            let here = parent.len() - rest.len();
            folder = &parent[..rest.find('/').map_or(parent.len(), |n| here + n)];
        }
    }

    /// Something changed at this key: tell those who watch. (`+` it is there
    /// now, `*` it is different, `-` it is gone. They hear of it once the
    /// files are not locked any more.)
    fn tell(&mut self, what: char, key: &str) {
        for w in watch::concerned(key) {
            let line = match watch::within(&w.key, key) {
                Some(rest) => match self.may_see(w.who, &w.key, key) {
                    Ok(true) => format!("{}{}\n", what, rest),
                    Ok(false) => continue,
                    // (It would take the disk to find out.)
                    Err(_) => String::from("!\n"),
                },
                None => String::from("!\n"),
            };
            watch::queue(w, line);
        }
    }

    /// May they make something at this key (and the folders on the way that
    /// are missing)?
    fn may_make(&mut self, key: &str) -> Result<(), Error> {
        if self.asks.0 == 0 {
            return Ok(());
        }
        let mut dir = ROOT;
        for part in split_parent(key).0.split('/').filter(|p| !p.is_empty()) {
            match self.v.find(dir, part)? {
                Some((next, DIR)) => dir = next,
                _ => break,
            }
        }
        self.may(dir, WRITE)
    }

    /// May they take this away from there?
    fn may_take(&mut self, dir: u64, name: &str) -> Result<(), Error> {
        if self.asks.0 == 0 {
            return Ok(());
        }
        self.may(dir, WRITE)?;
        let folder = self.v.inode(dir)?;
        if folder.mode & STICKY == 0 || folder.owner == self.asks.0 {
            return Ok(());
        }
        match self.v.find(dir, name)? {
            Some((file, _)) if self.v.inode(file)?.owner != self.asks.0 => self.fail(DENIED),
            _ => Ok(()),
        }
    }

    /// May they take away everything in this directory, however deep?
    fn may_clear(&mut self, dir: u64) -> Result<(), Error> {
        if self.asks.0 == 0 {
            return Ok(());
        }
        let mut folders = alloc::vec![dir];
        while let Some(dir) = folders.pop() {
            let inside = self.v.list(dir)?;
            for n in &inside {
                self.may_take(dir, &n.name)?;
                if n.kind == DIR {
                    self.may(n.file, READ | PASS)?;
                    folders.push(n.file);
                }
            }
        }
        Ok(())
    }

    /// Is it theirs?
    fn may_govern(&mut self, file: u64) -> Result<(), Error> {
        if self.asks.0 == 0 || self.v.inode(file)?.owner == self.asks.0 { Ok(()) } else { self.fail(DENIED) }
    }

    fn find(&mut self, key: &str) -> Result<Found, Error> {
        if let Some((file, kind)) = self.v.walk(key)? {
            return Ok(match kind {
                DIR => Found::Dir(file),
                LINK => Found::Link(file),
                _ => Found::File(file),
            });
        }
        Ok(self.boot.get(key).map_or(Found::Nothing, |data| Found::Boot(data.clone())))
    }

    /// The key without the links in it, if there are any.
    fn real(&mut self, key: &str, last: bool) -> Result<Option<String>, Error> {
        let mut now: Option<String> = None;
        'again: for _ in 0..40 {
            let path = now.as_deref().unwrap_or(key);
            let (mut dir, mut at) = (ROOT, 0);
            while at < path.len() {
                let end = path[at..].find('/').map_or(path.len(), |n| at + n);
                self.may(dir, PASS)?;
                match self.v.find(dir, &path[at..end])? {
                    Some((next, DIR)) => dir = next,
                    Some((link, LINK)) if last || end < path.len() => {
                        let target = self.v.target(link)?;
                        let next = resolve(&path[..at], &target);
                        now = Some(if end < path.len() { resolve(&next, &path[end + 1..]) } else { next });
                        continue 'again;
                    }
                    _ => return Ok(now),
                }
                at = end + 1;
            }
            return Ok(now);
        }
        self.fail("there are too many links on the way (or they lead in a circle)")
    }

    /// The directory at this key, made if it is not there.
    fn folder(&mut self, key: &str) -> Result<u64, Error> {
        let mut at = ROOT;
        let mut end = 0;
        for part in key.split('/') {
            end += part.len();
            if !part.is_empty() {
                at = match self.v.find(at, part)? {
                    Some((dir, DIR)) => dir,
                    Some(_) => return self.fail("a file has the name of a directory on the way"),
                    None => {
                        let dir = self.v.create(at, part, DIR, clock::now())?;
                        self.tell('+', &key[..end]);
                        dir
                    }
                };
            }
            end += 1;
        }
        Ok(at)
    }

    /// The directory at this key, if it is there.
    fn existing_folder(&mut self, key: &str, why: &'static str) -> Result<u64, Error> {
        match self.v.walk(key)? {
            Some((dir, DIR)) => Ok(dir),
            _ => self.fail(why),
        }
    }

    fn forget_boot(&mut self, key: &str) -> bool {
        let was = self.boot.remove(key).is_some();
        self.boot_changes += was as u64;
        was
    }

    /// The number a file has now that had this one in that volume.
    fn number(&mut self, generation: u64, file: u64) -> Result<u64, Error> {
        let (mut generation, mut file) = (generation, file);
        while generation != self.generation {
            match self.moved.get(&(generation, file)) {
                Some(&now) => file = now,
                None => return self.fail(GONE),
            }
            generation += 1;
        }
        Ok(file)
    }

    /// Finish what closing files left to do.
    fn finish(&mut self) -> Result<(), Error> {
        while let Some(c) = self.closed.front() {
            let (generation, file, key) = (c.generation, c.file, c.key.clone());
            // (Whether they may was looked at when they opened it.)
            let before = (self.asks, core::mem::replace(&mut self.v.who, c.who));
            self.asks = SYSTEM;
            let named = self.finish_one(generation, file, key);
            (self.asks, self.v.who) = before;
            named?;
            self.closed.pop_front();
        }
        Ok(())
    }

    fn finish_one(&mut self, generation: u64, file: u64, key: Option<String>) -> Result<(), Error> {
        {
            if let Ok(file) = self.number(generation, file) {
                if let Some(key) = key {
                    match self.name_it(&key, file) {
                        Err(e @ (Error::Miss | Error::Busy)) => return Err(e),
                        Err(e) => {
                            let why = self.why.take().unwrap_or(words(e));
                            crate::klog::write_fmt(format_args!("[files] /{} was not written: {}\n", key, why));
                        }
                        Ok(()) => {}
                    }
                }
                self.v.close(file);
            }
        }
        Ok(())
    }

    fn name_it(&mut self, key: &str, file: u64) -> Result<(), Error> {
        let what = match self.find(key)? {
            Found::Dir(_) => return self.fail("a directory with that name already exists"),
            Found::Nothing => '+',
            _ => '*',
        };
        let (parent, name) = split_parent(key);
        let dir = self.folder(parent)?;
        self.v.replace(dir, name, file, clock::now())?;
        self.forget_boot(key);
        self.tell(what, key);
        Ok(())
    }

    /// How much of the disk may be kept in memory: what nothing else needs.
    fn limit(&self) -> u64 {
        let (size, used) = memory::heap_state();
        let cached = self.v.cached_bytes();
        let spare = (size - size / 6).saturating_sub(used) as u64;
        (cached + spare).min(size as u64 / 2).max(1 << 20)
    }

    /// Is there memory for `len` bytes more of changed contents?
    fn room(&mut self, len: u64) -> Result<(), Error> {
        let need = (len + len / 8 + 65536) as usize;
        if self.disk.is_none() {
            return if memory::heap_has_room(need) { Ok(()) } else { self.fail(NO_MEMORY) };
        }
        let changed = self.v.dirty_bytes();
        if changed > 0 && changed + len > self.limit() / 2 {
            self.v.hurry = true;
            return Err(Error::Busy);
        }
        if !memory::heap_has_room(need) {
            let cached = self.v.cached_bytes();
            self.v.shrink(cached.saturating_sub(need as u64 * 2));
            if !memory::heap_has_room(need) {
                if changed > 0 {
                    self.v.hurry = true;
                    return Err(Error::Busy);
                }
                return self.fail(NO_MEMORY);
            }
        }
        Ok(())
    }

    /// After something was done.
    fn settle(&mut self) {
        if self.disk.is_none() {
            self.v.tidy();
            return;
        }
        if self.first_change == 0 && self.v.has_changes() {
            self.first_change = arch::ticks().max(1);
        }
        let limit = self.limit();
        if self.v.cached_bytes() > limit {
            self.v.shrink(limit - limit / 8);
        }
    }

    fn list(&mut self, dir: &str) -> Result<Arc<Vec<Entry>>, Error> {
        let stamp = (self.generation, self.v.changes, self.boot_changes);
        if let Some((key, when, entries)) = &self.listed {
            if key == dir && *when == stamp {
                return Ok(entries.clone());
            }
        }
        let mut children: BTreeMap<String, Entry> = BTreeMap::new();
        if let Found::Dir(number) = self.find(dir)? {
            let on_disk = self.disk.is_some();
            for n in self.v.list(number)? {
                let inode = self.v.inode(n.file)?;
                let is_dir = n.kind == DIR;
                let entry = Entry { name: n.name.clone(), size: inode.size as usize, is_dir, saved: on_disk && !is_dir, modified: inode.changed };
                children.insert(n.name, entry);
            }
        }
        if dir.is_empty() {
            for (name, data) in &self.boot {
                let entry = Entry { name: name.clone(), size: data.len(), is_dir: false, saved: false, modified: self.boot_time };
                children.entry(name.clone()).or_insert(entry);
            }
            let name = String::from(procfs::DIR);
            children.insert(name.clone(), Entry { name, size: 0, is_dir: true, saved: false, modified: 0 });
        }
        let entries: Arc<Vec<Entry>> = Arc::new(children.into_values().collect());
        self.listed = Some((String::from(dir), stamp, entries.clone()));
        Ok(entries)
    }
}

// ---------------------------------------------------------------- whole files

/// The first `most` bytes of a file (or more), and its size.
pub fn read_start(key: &str, most: u64) -> Result<(u64, Bytes), &'static str> {
    let key = &*follow(key, true)?;
    // Files in /proc are made up on the spot (and before taking the lock:
    // some of them report on the filesystem itself).
    if let Some(name) = procfs::entry(key) {
        let text = procfs::read(name).ok_or("no such file")?;
        return Ok((text.len() as u64, Arc::new(text.into_bytes())));
    }
    run(|s| {
        let file = match s.find(key)? {
            Found::Boot(data) => return Ok((data.len() as u64, data)),
            Found::File(file) => file,
            _ => return s.fail("no such file"),
        };
        s.may(file, READ)?;
        let size = s.v.inode(file)?.size;
        let n = size.min(most);
        if s.disk.is_some() && n > s.limit() / 2 {
            return s.fail("the file is too big to be read all at once");
        }
        let Some(mut data) = memory::try_room(n as usize) else { return s.fail(NO_MEMORY) };
        data.resize(n as usize, 0);
        s.v.read_at(file, 0, &mut data)?;
        Ok((size, Arc::new(data)))
    })
}

pub fn read(key: &str) -> Option<Bytes> {
    read_start(key, u64::MAX).ok().map(|(_, data)| data)
}

pub fn exists(key: &str) -> bool {
    let Ok(key) = follow(key, true) else { return false };
    let key = &*key;
    if let Some(name) = procfs::entry(key) {
        return procfs::ENTRIES.contains(&name);
    }
    run(|s| Ok(matches!(s.find(key)?, Found::File(_) | Found::Boot(_)))).unwrap_or(false)
}

/// Is this one of the files that came with the boot disk (and was not
/// changed since)?
pub fn is_boot(key: &str) -> bool {
    run(|s| Ok(matches!(s.find(key)?, Found::Boot(_)))).unwrap_or(false)
}

pub fn is_dir(key: &str) -> bool {
    let Ok(key) = follow(key, true) else { return false };
    let key = &*key;
    key == procfs::DIR || run(|s| Ok(matches!(s.find(key)?, Found::Dir(_)))).unwrap_or(false)
}

/// May the program work in this directory? (It has to be allowed to look at
/// what is there, too: there is no place where an empty list would be a lie.)
pub fn may_enter(key: &str) -> Result<(), &'static str> {
    let key = &*follow(key, true)?;
    if key == procfs::DIR {
        return Ok(());
    }
    run(|s| match s.find(key)? {
        Found::Dir(number) => s.may(number, READ | 1),
        _ => s.fail("no such directory"),
    })
}

/// A descriptor that says what changes in this directory (see watch.rs).
pub fn watch(key: &str, deep: bool) -> Result<crate::pipe::Fd, &'static str> {
    may_enter(key)?;
    watch::open(&follow(key, true)?, deep, sched::who())
}

/// Write a file, creating any parent directories. Fails if the path names
/// an existing directory, or there is no room for it (then nothing changes).
pub fn write(key: &str, data: &[u8]) -> Result<(), &'static str> {
    write_as(false, key, data)
}

/// The same for the kernel itself in the middle of a system call that cannot
/// be run twice. (As the system, whoever made the call.)
pub fn write_here(key: &str, data: &[u8]) -> Result<(), &'static str> {
    write_as(true, key, data)
}

fn write_as(here: bool, key: &str, data: &[u8]) -> Result<(), &'static str> {
    let key = &*follow_as(here, key, true)?;
    if !valid_key(key) {
        return Err("that is not a usable file name");
    }
    if in_proc(key) {
        // A few /proc files take commands (see procfs::writable).
        return match procfs::entry(key) {
            Some(name) if procfs::writable(name) => procfs::write(name, data),
            _ => Err(PROC_READ_ONLY),
        };
    }
    run_as(here, |s| {
        let found = s.find(key)?;
        let what = if let Found::Nothing = found { '+' } else { '*' };
        match found {
            Found::Dir(_) => return s.fail("a directory with that name already exists"),
            Found::File(file) => s.may(file, WRITE)?,
            _ => s.may_make(key)?,
        }
        s.room(data.len() as u64)?;
        let (parent, name) = split_parent(key);
        let dir = s.folder(parent)?;
        s.v.write_whole(dir, name, data, clock::now())?;
        s.forget_boot(key);
        s.tell(what, key);
        Ok(())
    })
}

/// (A link goes itself, not what it leads to.)
pub fn remove(key: &str) -> Result<(), &'static str> {
    let key = &*follow(key, false)?;
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    run(|s| match s.find(key)? {
        Found::File(_) | Found::Link(_) => {
            let (parent, name) = split_parent(key);
            let dir = s.existing_folder(parent, "no such directory")?;
            s.may_take(dir, name)?;
            s.v.remove(dir, name, false, clock::now())?;
            s.tell('-', key);
            Ok(())
        }
        Found::Boot(_) => {
            s.may(ROOT, WRITE)?;
            s.forget_boot(key);
            s.tell('-', key);
            Ok(())
        }
        Found::Dir(_) => s.fail("that is a directory"),
        Found::Nothing => s.fail("no such file"),
    })
}

/// Give a file or directory (with everything in it) another name or place.
/// Nothing may be at the new path yet.
/// With `replace` a file that is there already is replaced, in one step.
pub fn rename(from: &str, to: &str, replace: bool) -> Result<(), &'static str> {
    let (from, to) = (&*follow(from, false)?, &*follow(to, false)?);
    if in_proc(from) || in_proc(to) {
        return Err(PROC_READ_ONLY);
    }
    if !valid_key(to) {
        return Err("that is not a usable name");
    }
    run(|s| {
        if from == to && replace {
            return Ok(());
        }
        match s.find(to)? {
            Found::Nothing => {}
            Found::File(_) | Found::Link(_) | Found::Boot(_) if replace => {}
            _ => return s.fail("something with the new name already exists"),
        }
        if to.strip_prefix(from).is_some_and(|rest| rest.starts_with('/')) {
            return s.fail("a directory cannot be moved into itself");
        }
        let (to_parent, to_name) = split_parent(to);
        let to_dir = s.existing_folder(to_parent, "the new place is not a directory")?;
        s.may_take(to_dir, to_name)?;
        match s.find(from)? {
            Found::Nothing => s.fail("no such file or directory"),
            Found::Boot(data) => {
                s.may(ROOT, WRITE)?;
                s.room(data.len() as u64)?;
                s.v.write_whole(to_dir, to_name, &data, clock::now())?;
                s.forget_boot(from);
                s.forget_boot(to);
                s.tell('-', from);
                s.tell('+', to);
                Ok(())
            }
            _ if from.is_empty() => s.fail("the root directory cannot be moved"),
            _ => {
                let (parent, name) = split_parent(from);
                let dir = s.existing_folder(parent, "no such directory")?;
                s.may_take(dir, name)?;
                s.v.rename((dir, name), (to_dir, to_name), replace, clock::now())?;
                s.forget_boot(to);
                s.tell('-', from);
                s.tell('+', to);
                Ok(())
            }
        }
    })
}

/// Say when a file or directory was last changed.
pub fn set_time(key: &str, when: u64) -> Result<(), &'static str> {
    let key = &*follow(key, true)?;
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    run(|s| match s.find(key)? {
        Found::Nothing => s.fail("no such file or directory"),
        Found::Boot(_) => Ok(()), // (it has the time of the boot disk)
        Found::File(file) | Found::Dir(file) | Found::Link(file) => {
            if s.may_govern(file).is_err() {
                s.may(file, WRITE)?;
            }
            s.v.set_time(file, when)?;
            s.tell('*', key);
            Ok(())
        }
    })
}

/// Make an empty directory. Fails if something already exists at the path.
pub fn make_dir(key: &str) -> Result<(), &'static str> {
    let key = &*follow(key, false)?;
    if key.is_empty() {
        return Err("the root directory already exists");
    }
    if !valid_key(key) {
        return Err("that is not a usable directory name");
    }
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    run(|s| {
        match s.find(key)? {
            Found::File(_) | Found::Link(_) | Found::Boot(_) => return s.fail("a file with that name already exists"),
            Found::Dir(_) => return s.fail("that directory already exists"),
            Found::Nothing => {}
        }
        let (parent, name) = split_parent(key);
        let dir = s.existing_folder(parent, "the parent directory does not exist")?;
        s.may(dir, WRITE)?;
        s.v.create(dir, name, DIR, clock::now())?;
        s.tell('+', key);
        Ok(())
    })
}

/// Remove a directory. Without `recursive` it must be empty.
pub fn remove_dir(key: &str, recursive: bool) -> Result<(), &'static str> {
    let key = &*follow(key, false)?;
    if key.is_empty() {
        return Err("the root directory cannot be removed");
    }
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    run(|s| {
        let which = match s.find(key)? {
            Found::Dir(file) => file,
            Found::Link(_) => return s.fail("that is a link, not a directory"),
            _ => return s.fail("no such directory"),
        };
        let (parent, name) = split_parent(key);
        let dir = s.existing_folder(parent, "no such directory")?;
        s.may_take(dir, name)?;
        if recursive {
            s.may_clear(which)?;
        }
        s.v.remove(dir, name, !recursive, clock::now())?;
        s.tell('-', key);
        Ok(())
    })
}

/// One entry in a directory listing.
#[derive(Clone)]
pub struct Entry {
    pub name: String,
    pub size: usize,
    pub is_dir: bool,
    pub saved: bool,
    /// Last modified, in seconds since 1970 (0: unknown).
    pub modified: u64,
}

/// What is at a key: (is it a directory, size in bytes, last modified).
pub fn stat(key: &str) -> Option<(bool, u64, u64)> {
    let key = &*follow(key, true).ok()?;
    if key == procfs::DIR {
        return Some((true, 0, clock::now()));
    }
    if let Some(name) = procfs::entry(key) {
        return procfs::read(name).map(|text| (false, text.len() as u64, clock::now()));
    }
    run(|s| match s.find(key)? {
        Found::Nothing => Ok(None),
        Found::Boot(data) => Ok(Some((false, data.len() as u64, s.boot_time))),
        Found::File(file) | Found::Link(file) => s.v.inode(file).map(|i| Some((false, i.size, i.changed))),
        Found::Dir(file) => s.v.inode(file).map(|i| Some((true, 0, i.changed))),
    })
    .ok()
    .flatten()
}

/// Everything there is to know about a file.
pub struct Info {
    /// 1 file, 2 directory, 3 symbolic link.
    pub kind: u8,
    pub mode: u16,
    pub owner: u32,
    pub group: u32,
    pub size: u64,
    pub changed: u64,
    pub made: u64,
}

/// What is at a key; with `through`, a link is followed.
pub fn info(key: &str, through: bool) -> Result<Info, &'static str> {
    let key = &*follow(key, through)?;
    if in_proc(key) {
        let name = procfs::entry(key);
        let size = match name {
            Some(name) => procfs::read(name).ok_or("no such file")?.len() as u64,
            None => 0,
        };
        let mode = if name.is_none() { 0o555 } else if name.is_some_and(procfs::writable) { 0o644 } else { 0o444 };
        let now = clock::now();
        return Ok(Info { kind: if name.is_none() { DIR } else { FILE }, mode, owner: 0, group: 0, size, changed: now, made: now });
    }
    run(|s| match s.find(key)? {
        Found::Nothing => s.fail("no such file or directory"),
        Found::Boot(data) => {
            let mode = if key.ends_with(".exe") || key.ends_with(".sh") { 0o755 } else { 0o644 };
            Ok(Info { kind: FILE, mode, owner: 0, group: 0, size: data.len() as u64, changed: s.boot_time, made: s.boot_time })
        }
        Found::File(file) | Found::Dir(file) | Found::Link(file) => {
            let i = s.v.inode(file)?;
            Ok(Info { kind: i.kind, mode: i.mode, owner: i.owner, group: i.group, size: if i.kind == DIR { 0 } else { i.size }, changed: i.changed, made: i.made })
        }
    })
}

/// Say who may do what with a file, and whose it is.
pub fn set_rights(key: &str, mode: Option<u16>, owner: Option<u32>, group: Option<u32>) -> Result<(), &'static str> {
    let key = &*follow(key, true)?;
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    run(|s| match s.find(key)? {
        Found::Nothing => s.fail("no such file or directory"),
        Found::Boot(_) => s.fail("it is on the boot disk, where files have no owners"),
        Found::File(file) | Found::Dir(file) | Found::Link(file) => {
            s.may_govern(file)?;
            // (To give something away takes the system: it would count as another's then.)
            if s.asks.0 != 0 && (owner.is_some_and(|o| o != s.asks.0) || group.is_some_and(|g| g != s.asks.1)) {
                return s.fail("only the system can give a file to somebody else (sudo chown ...)");
            }
            s.v.set_rights(file, mode, owner, group)?;
            s.tell('*', key);
            Ok(())
        }
    })
}

/// Make a symbolic link at `key` that stands for the path `target` (which
/// need not exist, and is counted from the link's folder if it does not
/// begin with a slash).
pub fn make_link(target: &str, key: &str) -> Result<(), &'static str> {
    let key = &*follow(key, false)?;
    if !valid_key(key) {
        return Err("that is not a usable name");
    }
    if in_proc(key) {
        return Err(PROC_READ_ONLY);
    }
    if target.is_empty() || target.len() > rdxfs::LINK_MOST {
        return Err("a link can lead to a path of 1 to 400 characters");
    }
    run(|s| {
        if !matches!(s.find(key)?, Found::Nothing) {
            return s.fail("something with that name already exists");
        }
        let (parent, name) = split_parent(key);
        let dir = s.existing_folder(parent, "the parent directory does not exist")?;
        s.may(dir, WRITE)?;
        s.v.link(dir, name, target, clock::now())?;
        s.tell('+', key);
        Ok(())
    })
}

/// The path a link stands for.
pub fn read_link(key: &str) -> Result<String, &'static str> {
    let key = &*follow(key, false)?;
    run(|s| match s.find(key)? {
        Found::Link(file) => s.v.target(file),
        Found::Nothing => s.fail("no such file or directory"),
        _ => s.fail("that is not a link"),
    })
}

/// Bytes in files, and how many files there are.
pub fn usage() -> (u64, u64) {
    let guard = STATE.lock();
    let Some(s) = guard.as_ref() else { return (0, 0) };
    let (bytes, files) = s.v.usage();
    (bytes + s.boot.values().map(|d| d.len() as u64).sum::<u64>(), files + s.boot.len() as u64)
}

/// The immediate children of a directory, sorted by name.
pub fn list(dir: &str) -> Arc<Vec<Entry>> {
    let Ok(dir) = follow(dir, true) else { return Arc::default() };
    let dir = &*dir;
    if dir == procfs::DIR {
        let now = clock::now();
        return Arc::new(
            procfs::ENTRIES
                .iter()
                .map(|name| Entry {
                    name: String::from(*name),
                    size: procfs::read(name).map_or(0, |text| text.len()),
                    is_dir: false,
                    saved: false,
                    modified: now,
                })
                .collect(),
        );
    }
    run(|s| {
        if s.asks.0 != 0 {
            if let Found::Dir(number) = s.find(dir)? {
                s.may(number, READ)?;
            }
        }
        s.list(dir)
    })
    .unwrap_or_default()
}

// ---------------------------------------------------------------- open files

/// How `open` opens a file.
#[derive(Clone, Copy, PartialEq)]
pub enum Mode {
    Read,
    /// Written from scratch: what is written becomes the file when it is
    /// closed. Until then the old one stays.
    Replace,
    /// Added to at its end.
    Append,
    /// Read and changed where it is.
    Change,
}

/// An open file. (Copies of a descriptor share it, and so its position.)
pub struct Open {
    generation: u64,
    file: u64,
    mode: Mode,
    key: IrqLock<Option<String>>,
    who: (u32, u32),
    position: IrqLock<u64>,
    /// Where it was when it was opened, for those who watch the folder; when
    /// they were last told that it changed, and whether it did since.
    path: String,
    told: AtomicU64,
    changed: AtomicBool,
}

/// What opening a file gives: the file, or (for /proc and boot files) its
/// contents.
pub enum Opened {
    File(Open),
    Data(Bytes),
}

pub fn open(key: &str, mode: Mode) -> Result<Opened, &'static str> {
    let key = &*follow(key, true)?;
    if mode == Mode::Read {
        if let Some(name) = procfs::entry(key) {
            return procfs::read(name).map(|text| Opened::Data(Arc::new(text.into_bytes()))).ok_or("no such file");
        }
    } else if in_proc(key) {
        return Err(PROC_READ_ONLY);
    } else if !valid_key(key) {
        return Err("that is not a usable file name");
    }
    run(|s| {
        let found = s.find(key)?;
        let now = clock::now();
        let (parent, name) = split_parent(key);
        match (&found, mode) {
            (Found::File(file), Mode::Read) => s.may(*file, READ)?,
            (Found::File(file), Mode::Change) => s.may(*file, READ | WRITE)?,
            (Found::File(file), _) => s.may(*file, WRITE)?,
            (_, Mode::Read) | (Found::Dir(_), _) => {}
            _ => s.may_make(key)?,
        }
        let (file, replaces) = match (found, mode) {
            (Found::Dir(_), _) => return s.fail("that is a directory"),
            (Found::Nothing, Mode::Read) => return s.fail("no such file"),
            (Found::Boot(data), Mode::Read) => return Ok(Opened::Data(data)),
            (_, Mode::Replace) => (s.v.create_unnamed(now)?, true),
            (Found::File(file) | Found::Link(file), _) => (file, false),
            (Found::Nothing, _) => {
                let dir = s.folder(parent)?;
                let file = s.v.create(dir, name, FILE, now)?;
                s.tell('+', key);
                (file, false)
            }
            // A boot file is changed: that makes it one of yours.
            (Found::Boot(data), _) => {
                s.room(data.len() as u64)?;
                let file = s.v.write_whole(ROOT, name, &data, now)?;
                s.forget_boot(key);
                (file, false)
            }
        };
        s.v.open(file);
        Ok(Opened::File(Open {
            generation: s.generation,
            file,
            mode,
            key: IrqLock::new(replaces.then(|| String::from(key))),
            who: s.asks,
            position: IrqLock::new(0),
            path: String::from(key),
            told: AtomicU64::new(0),
            changed: AtomicBool::new(false),
        }))
    })
}

impl Open {
    pub fn read(&self, out: &mut [u8]) -> Result<usize, &'static str> {
        run(|s| {
            let file = s.number(self.generation, self.file)?;
            let mut position = self.position.lock();
            let n = s.v.read_at(file, *position, out)?;
            *position += n as u64;
            Ok(n)
        })
    }

    pub fn write(&self, data: &[u8]) -> Result<(), &'static str> {
        if self.mode == Mode::Read {
            return Err("the file was opened for reading only");
        }
        run(|s| {
            let file = s.number(self.generation, self.file)?;
            s.room(data.len() as u64)?;
            let at = if self.mode == Mode::Append { s.v.inode(file)?.size } else { *self.position.lock() };
            s.v.write_at(file, at, data, clock::now())?;
            *self.position.lock() = at + data.len() as u64;
            self.tell_soon(s);
            Ok(())
        })
    }

    /// Its contents changed: say so at most once a second, and when it is
    /// closed. (A file written from scratch is news when it gets its name.)
    fn tell_soon(&self, s: &mut State) {
        if self.mode == Mode::Replace {
            return;
        }
        let now = arch::ticks();
        let due = now >= self.told.load(Ordering::Relaxed);
        self.changed.store(!due, Ordering::Relaxed);
        if due {
            self.told.store(now + arch::TICK_HZ, Ordering::Relaxed);
            s.tell('*', &self.path);
        }
    }

    /// Move to a place counted from the start (0), from here (1) or from
    /// the end (2). Returns the new place.
    pub fn seek(&self, offset: i64, from: u64) -> Result<u64, &'static str> {
        run(|s| {
            let file = s.number(self.generation, self.file)?;
            let base = match from {
                0 => 0,
                1 => *self.position.lock(),
                2 => s.v.inode(file)?.size,
                _ => return s.fail("there is no such way to seek"),
            };
            match base.checked_add_signed(offset).filter(|at| *at < 1 << 52) {
                Some(at) => {
                    *self.position.lock() = at;
                    Ok(at)
                }
                None => s.fail("that is before the start of the file"),
            }
        })
    }

    pub fn truncate(&self, size: u64) -> Result<(), &'static str> {
        if self.mode == Mode::Read {
            return Err("the file was opened for reading only");
        }
        if size >= 1 << 52 {
            return Err("files cannot be that long");
        }
        run(|s| {
            let file = s.number(self.generation, self.file)?;
            while s.v.truncate(file, size, clock::now())? {}
            self.tell_soon(s);
            Ok(())
        })
    }

    /// A file written from scratch is not to take its name after all.
    pub fn abandon(&self) {
        *self.key.lock() = None;
    }
}

impl Drop for Open {
    fn drop(&mut self) {
        let mut guard = STATE.lock();
        let Some(s) = guard.as_mut() else { return };
        if self.changed.load(Ordering::Relaxed) {
            s.tell('*', &self.path);
        }
        s.closed.push_back(Closed { generation: self.generation, file: self.file, key: self.key.lock().take(), who: self.who });
        // Usually it can be finished at once; if not, the disk's thread will.
        let mut kick = false;
        if !s.frozen && s.finish().is_ok() {
            s.settle();
        } else {
            kick = !core::mem::replace(&mut s.kicked, true);
        }
        drop(guard);
        if kick {
            sched::wake(Wait::DiskWork);
        }
        watch::deliver();
    }
}

/// Wait until everything changed up to now is on the disk.
pub fn sync() -> Result<(), &'static str> {
    let me = sched::current_id();
    let result = run(|s| {
        if s.disk.is_none() {
            return Ok(());
        }
        let changes = s.v.changes;
        let wanted = *s.syncs.entry(me).or_insert(changes);
        if s.v.saved >= wanted || !s.v.has_changes() {
            s.syncs.remove(&me);
            return Ok(());
        }
        s.v.hurry = true;
        Err(Error::Busy)
    });
    if result.is_err() && !waiting() {
        if let Some(s) = STATE.lock().as_mut() {
            s.syncs.remove(&me);
        }
    }
    result
}

// ---------------------------------------------------------------- the disk's side

fn with(f: &mut dyn FnMut(&mut Volume)) {
    if let Some(s) = STATE.lock().as_mut() {
        f(&mut s.v);
    }
}

/// Read what someone is waiting for.
fn serve(device: &mut dyn BlockDevice) -> bool {
    let any = rdxfs::serve(device, &mut |f| with(f));
    if any {
        sched::wake(Wait::Disk);
    }
    any
}

/// The disk during long work: whoever waits for something from it gets that
/// in between.
struct Polite<'a>(&'a mut dyn BlockDevice);

impl BlockDevice for Polite<'_> {
    fn sectors(&self) -> u64 {
        self.0.sectors()
    }
    fn read(&mut self, lba: u64, buf: &mut [u8]) -> bool {
        serve(self.0);
        self.0.read(lba, buf)
    }
    fn write(&mut self, lba: u64, buf: &[u8]) -> bool {
        serve(self.0);
        self.0.write(lba, buf)
    }
    fn flush(&mut self) -> bool {
        self.0.flush()
    }
}

fn log(text: &str) {
    crate::klog::write_fmt(format_args!("[disk] {}\n", text));
}

/// Do what there is to do with the disk the files are on. Called by the
/// thread that owns it, again and again (see `rest`).
pub fn tend(device: &mut dyn BlockDevice) {
    loop {
        let mut again = false;
        if let Some(s) = STATE.lock().as_mut() {
            s.kicked = false;
            if !s.frozen && !s.closed.is_empty() {
                again = s.finish() == Err(Error::Miss);
                s.settle();
            }
        }
        watch::deliver();
        if !serve(device) && !again {
            break;
        }
    }
    let now = arch::ticks();
    let (note, save, stop, job, kind) = {
        let mut guard = STATE.lock();
        let Some(s) = guard.as_mut() else { return };
        let Some(disk) = &s.disk else { return };
        let stop = s.stop == Stop::Asked;
        let due = s.v.hurry || (s.first_change != 0 && now >= s.first_change + arch::TICK_HZ);
        // (Somebody in a hurry may wait for no more than the room of files
        // that have lost their name: that is no change until it is begun.)
        (s.note.take(), (s.v.has_changes() || s.v.hurry) && now >= s.retry_at && due, stop, s.job, disk.kind)
    };
    if let Some(note) = note {
        if let Err(e) = disk::write_note(device, &note) {
            log(&format!("could not write the boot note: {}", e));
        }
    }
    if save || stop {
        let result = rdxfs::commit(&mut Polite(device), &mut |f| with(f), stop);
        mended();
        saved(result, stop, kind);
    }
    if let (Some(repair), false) = (job, stop) {
        let text = check(device, repair);
        if let Some(s) = STATE.lock().as_mut() {
            s.report = text;
            s.job = None;
            s.frozen = false;
        }
        watch::all_changed();
        watch::deliver();
        sched::wake(Wait::Disk);
    }
}

/// How many damaged bitmaps the last save has made anew.
fn mended() -> usize {
    let mut n = 0;
    with(&mut |v| n = core::mem::take(&mut v.mended));
    if n > 0 {
        log(&format!("{} damaged bitmap(s), which say what is free, were made anew", n));
    }
    n
}

fn saved(result: Result<(), &'static str>, stop: bool, kind: &str) {
    let mut guard = STATE.lock();
    let Some(s) = guard.as_mut() else { return };
    let before = s.failed;
    s.failed = result.err();
    s.first_change = if s.v.has_changes() { arch::ticks().max(1) } else { 0 };
    if stop {
        s.stop = result.map_or_else(Stop::Failed, |_| Stop::Done);
    }
    if result.is_err() {
        s.retry_at = arch::ticks() + 5 * arch::TICK_HZ;
    } else {
        s.retry_at = 0;
        let limit = s.limit();
        s.v.shrink(limit);
    }
    drop(guard);
    sched::wake(Wait::Disk);
    match (before, result) {
        (None, Err(e)) => log(&format!("could not save to the {} disk: {} (trying again every 5 seconds)", kind, e)),
        (Some(_), Ok(())) => log(&format!("the files are saved to the {} disk now", kind)),
        _ => {}
    }
}

/// Sleep until there is something to do for `tend`, but not for longer than
/// so many ticks. `seen`: from sched::events, before the last look.
pub fn rest(seen: u64, ticks: u64) {
    if sched::block_until(Wait::DiskWork, seen, arch::ticks() + ticks) {
        sched::yield_now();
    }
}

/// Look the whole disk over, and put it in order if need be and wanted.
fn check(device: &mut dyn BlockDevice, repair: bool) -> String {
    let started = arch::ticks();
    if repair {
        // Nothing may change from here on: it would be lost.
        if let Some(s) = STATE.lock().as_mut() {
            s.frozen = true;
        }
    }
    // (A damaged bitmap is mended by that. With worse damage the check goes
    // on, but a repair would lose what is not saved.)
    let unsaved = rdxfs::commit(&mut Polite(device), &mut |f| with(f), false).err();
    if let Some(e) = unsaved.filter(|e| repair || !e.contains("damaged")) {
        return format!("The disk could not be {}: what has changed since the last save cannot be saved ({}).\nIt is checked and repaired when RDX starts the next time.\n", if repair { "repaired" } else { "checked" }, e);
    }
    let mended = mended();
    let r = rdxfs::check(&mut Polite(device), true, false);
    let mut text = format!(
        "{} files, {} links and {} directories in {} MiB, looked through in {} s.\n",
        r.files,
        r.links,
        r.dirs,
        r.used * BLOCK as u64 >> 20,
        (arch::ticks() - started) / arch::TICK_HZ
    );
    if mended > 0 {
        text.push_str(&format!("{} damaged bitmap(s), which say what is free, were made anew.\n", mended));
    }
    if r.count == 0 {
        text.push_str("Everything is in order.\n");
        return text;
    }
    text.push_str(&format!("{} problem(s):\n", r.count));
    for p in &r.problems {
        text.push_str(&format!("  {}\n", p));
    }
    if !repair {
        text.push_str("To repair what can be repaired: fsck repair\n");
        return text;
    }
    match rdxfs::repair(device) {
        Ok(v) => {
            let left = rdxfs::check(device, false, false).count;
            if let Some(s) = STATE.lock().as_mut() {
                s.v.replaced_by(v);
                s.listed = None;
            }
            text.push_str(if left == 0 {
                "Repaired. Files that had lost their name are in /lost+found; damaged contents stay damaged.\n"
            } else {
                "Repaired, but not everything is in order.\n"
            });
            log("the disk was repaired");
        }
        Err(e) => text.push_str(&format!("It could not be repaired: {}.\n", e)),
    }
    text
}

/// Ask for a check of the disk. `report` says how it went.
pub fn ask_check(repair: bool) -> Result<(), &'static str> {
    let mut guard = STATE.lock();
    let Some(s) = guard.as_mut() else { return Err("there are no files yet") };
    if !s.disk.as_ref().is_some_and(|d| !d.lost) {
        return Err("there is no RDX disk to check");
    }
    if s.job.is_none() {
        s.job = Some(repair);
    }
    drop(guard);
    sched::wake(Wait::DiskWork);
    Ok(())
}

/// /proc/fsck
pub fn report() -> String {
    STATE.lock().as_ref().map_or(String::new(), |s| if s.job.is_some() { String::from("checking\n") } else { s.report.clone() })
}

/// A note for the boot code, to be written into the disk's first sector.
pub fn set_note(area: Vec<u8>) -> bool {
    let mut guard = STATE.lock();
    let Some(s) = guard.as_mut().filter(|s| s.disk.is_some()) else { return false };
    s.note = Some(area);
    drop(guard);
    sched::wake(Wait::DiskWork);
    true
}

/// Save everything and mark the disk as properly closed; wait for that.
/// Fine (true) if there is no disk.
pub fn stop() -> Result<bool, &'static str> {
    {
        let mut guard = STATE.lock();
        let Some(s) = guard.as_mut() else { return Ok(false) };
        if !s.disk.as_ref().is_some_and(|d| !d.lost) {
            return Ok(false);
        }
        s.stop = Stop::Asked;
    }
    sched::wake(Wait::DiskWork);
    let deadline = arch::ticks() + 90 * arch::TICK_HZ; // (a slow drive may need long)
    while arch::ticks() < deadline {
        let answer = STATE.lock().as_ref().map_or(Stop::Done, |s| s.stop);
        match answer {
            Stop::Done => return Ok(true),
            Stop::Failed(why) => {
                go_on();
                return Err(why);
            }
            _ => sched::sleep_ms(10),
        }
    }
    go_on();
    Err("the disk did not answer")
}

/// After `stop`: the disk stays in use after all.
pub fn go_on() {
    if let Some(s) = STATE.lock().as_mut() {
        s.stop = Stop::No;
    }
}

// ---------------------------------------------------------------- disks coming and going

/// What `attach` did.
pub enum Attached {
    /// So many files were on it.
    Files(u64),
    /// It is the one that was pulled out; what was not saved then is now.
    Again,
}

/// Use this disk from now on. Files made while there was none move onto it
/// (and win over what has the same name there).
pub fn attach(device: &mut dyn BlockDevice, mut v: Volume, kind: &'static str, model: &str) -> Result<Attached, &'static str> {
    type Moving = (Option<String>, u64, Inode, Vec<(u64, Bytes)>, Option<String>);
    let disk = Disk { kind, model: String::from(model), bytes: device.sectors() * rdxfs::SECTOR as u64, lost: false };
    let mut things: Vec<Moving> = Vec::new();
    {
        let mut guard = STATE.lock();
        let s = guard.as_mut().ok_or("there are no files yet")?;
        if s.disk.as_ref().is_some_and(|d| d.lost) {
            if s.v.id == v.id && (s.v.saves() == v.saves() || s.v.saves() == v.saves() + 1) {
                s.disk = Some(disk);
                s.failed = None;
                s.retry_at = 0;
                drop(guard);
                sched::wake(Wait::Disk);
                return Ok(Attached::Again);
            }
            if s.v.has_changes() {
                log("this is not the disk that was unplugged, or it was changed since: the last changes are lost");
            }
            s.let_go();
        }
        if s.disk.is_some() {
            return Err("another RDX disk is already in use");
        }
        s.frozen = true;
        // (Everything is in memory, so none of this can miss.)
        let mut todo = vec![(String::new(), ROOT)];
        let mut named = alloc::collections::BTreeSet::new();
        while let Some((path, dir)) = todo.pop() {
            for n in s.v.list(dir).unwrap_or_default() {
                let Ok(inode) = s.v.inode(n.file) else { continue };
                let full = if path.is_empty() { n.name } else { format!("{}/{}", path, n.name) };
                named.insert(n.file);
                let target = if n.kind == LINK { s.v.target(n.file).ok() } else { None };
                things.push((Some(full.clone()), n.file, inode, s.v.pages_of(n.file), target));
                if n.kind == DIR {
                    todo.push((full, n.file));
                }
            }
        }
        let opened: Vec<(u64, u32)> = s.v.opened().collect();
        for (file, _) in opened {
            if !named.contains(&file) {
                if let Ok(inode) = s.v.inode(file) {
                    things.push((None, file, inode, s.v.pages_of(file), None));
                }
            }
        }
    }
    let mut count = v.usage().1;
    let mut numbers = BTreeMap::new();
    let result = (|| -> Result<(), Error> {
        for (path, old, inode, pages, target) in things {
            let file = match &path {
                None => rdxfs::insist(device, &mut v, |v| v.create_unnamed(inode.changed))?,
                Some(path) => {
                    let (parent, name) = split_parent(path);
                    let dir = rdxfs::insist(device, &mut v, |v| v.walk(parent))?.ok_or(Error::Missing)?.0;
                    match rdxfs::insist(device, &mut v, |v| v.find(dir, name))? {
                        Some((there, DIR)) if inode.kind == DIR => there,
                        there => {
                            if there.is_some() {
                                rdxfs::insist(device, &mut v, |v| v.remove(dir, name, false, inode.changed))?;
                                count = count.saturating_sub(1);
                            }
                            match &target {
                                Some(target) => rdxfs::insist(device, &mut v, |v| v.link(dir, name, target, inode.changed))?,
                                None => rdxfs::insist(device, &mut v, |v| v.create(dir, name, inode.kind, inode.changed))?,
                            }
                        }
                    }
                }
            };
            if inode.kind == FILE {
                v.open(file); // (or it might be cleared away meanwhile)
                for (page, data) in pages {
                    let at = page * BLOCK as u64;
                    let n = inode.size.saturating_sub(at).min(BLOCK as u64) as usize;
                    rdxfs::insist(device, &mut v, |v| v.write_at(file, at, &data[..n], inode.changed))?;
                }
                while rdxfs::insist(device, &mut v, |v| v.truncate(file, inode.size, inode.changed))? {}
            }
            if file != ROOT {
                rdxfs::insist(device, &mut v, |v| v.set_rights(file, Some(inode.mode), Some(inode.owner), Some(inode.group)))?;
            }
            numbers.insert(old, file);
        }
        Ok(())
    })();
    let names = rdxfs::insist(device, &mut v, |v| v.list(ROOT)).unwrap_or_default();
    let mut guard = STATE.lock();
    let s = guard.as_mut().unwrap();
    s.frozen = false;
    if let Err(e) = result {
        drop(guard);
        sched::wake(Wait::Disk);
        return Err(words(e));
    }
    let open: BTreeMap<u64, u32> = s.v.opened().collect();
    for (old, new) in &numbers {
        if let Some(&n) = open.get(old) {
            s.moved.insert((s.generation, *old), *new);
            for _ in 0..n {
                v.open(*new);
            }
        }
        v.close(*new); // (does nothing for a directory)
    }
    for n in names {
        s.forget_boot(&n.name);
    }
    s.v = v;
    s.generation += 1;
    s.disk = Some(disk);
    s.stop = Stop::No;
    s.failed = None;
    s.retry_at = 0;
    s.settle();
    drop(guard);
    watch::all_changed();
    watch::deliver();
    sched::wake(Wait::Disk);
    Ok(Attached::Files(count))
}

impl State {
    /// Go on without the disk, and without what is on it.
    fn let_go(&mut self) {
        self.v = State::nowhere();
        self.generation += 1;
        self.moved.clear();
        self.disk = None;
        self.first_change = 0;
        self.failed = None;
        self.stop = Stop::No;
        self.job = None;
        self.frozen = false;
    }
}

/// The disk was closed (see `stop`) and is not used any more.
pub fn detach() {
    if let Some(s) = STATE.lock().as_mut() {
        s.let_go();
    }
    watch::all_changed();
    watch::deliver();
    sched::wake(Wait::Disk);
}

/// The disk was pulled out.
pub fn lost() {
    if let Some(s) = STATE.lock().as_mut() {
        if let Some(d) = &mut s.disk {
            d.lost = true;
        }
        s.job = None;
        s.frozen = false;
    }
    sched::wake(Wait::Disk);
}

pub fn disk_info() -> Option<disk::Info> {
    let guard = STATE.lock();
    let s = guard.as_ref()?;
    let d = s.disk.as_ref().filter(|d| !d.lost)?;
    let overhead = s.v.overhead();
    let waiting = s.v.dirty_bytes() / BLOCK as u64;
    Some(disk::Info {
        kind: d.kind,
        model: d.model.clone(),
        size_bytes: d.bytes,
        capacity_bytes: (s.v.blocks - overhead) * BLOCK as u64,
        used_bytes: (s.v.used_blocks().saturating_sub(overhead) + waiting) * BLOCK as u64,
        saves: s.v.saves(),
    })
}

// ---------------------------------------------------------------- starting

/// Returns (files from the boot disk, files from the RDX disk or None if
/// there is no RDX disk).
pub fn init(boot: &BootInfo) -> (usize, Option<usize>) {
    let mut files: BTreeMap<String, Bytes> = BTreeMap::new();
    files.insert(
        String::from("readme.txt"),
        b"Welcome to RDX.\n\nPrograms (.exe) and scripts (.rx) come from the \\bin folder of the boot disk.\nRun a program by typing its name:   hello      guess      primes 1000\nThe graphical desktop:              desktop    (Log out on its taskbar comes back here)\nMake folders and move around:       mkdir docs    cd docs    pwd    cd ..\nWrite a script:                     edit mine.rx   then   rx mine\nWrite a C program:                  edit mine.c    then   c-comp mine.c   then   mine\nExamples:                           rx demo    rx worm    c-comp sample.c\nFiles you create are saved to the RDX disk when one is attached (see: disk).\n".to_vec().into(),
    );
    let mut from_boot = 1;
    for f in boot.files() {
        let name = String::from_utf8_lossy(f.name()).to_ascii_lowercase();
        if let Some((at, size)) = f.pages() {
            crate::shm::add_boot_file(&name, at, size);
        }
        files.insert(name, f.bytes());
        from_boot += 1;
    }
    *STATE.lock() = Some(State::new(files));

    let mut from_disk = None;
    for mut found in disk::sata_disks() {
        if from_disk.is_some() || !found.rdx {
            disk::found_add(found.entry);
            continue;
        }
        let model = found.entry.model.clone();
        match disk::prepare(&mut found.device) {
            Prepared::Ready(v) => match attach(&mut found.device, v, "SATA", &model) {
                Ok(attached) => {
                    from_disk = Some(if let Attached::Files(n) = attached { n as usize } else { 0 });
                    found.entry.state = "in use";
                    *DEVICE.lock() = Some(Box::new(found.device));
                }
                Err(e) => crate::println!("       the RDX disk cannot be used: {}", e),
            },
            Prepared::Old(contents, why) => {
                crate::println!("       WARNING: the RDX disk is not being written to: {}", why);
                found.entry.state = "RDX disk, only read";
                take_in(contents);
            }
            Prepared::Not(why) => {
                crate::println!("       the RDX disk cannot be used: {}", why);
                found.entry.state = "RDX disk, damaged";
            }
        }
        disk::found_add(found.entry);
    }
    (from_boot, from_disk)
}

/// Files from a disk that could only be read: have them in memory at least.
pub fn take_in(c: crate::olddisk::Contents) {
    for dir in &c.dirs {
        let _ = run(|s| s.folder(dir).map(|_| ()));
    }
    for (key, data) in &c.files {
        let _ = write(key, data);
    }
}

/// Give the SATA disk a thread of its own. (Until then `run` does its work.)
pub fn start() {
    if DEVICE.lock().is_some() {
        sched::spawn("disk", || {
            let Some(mut device) = DEVICE.lock().take() else { return };
            loop {
                let seen = sched::events();
                tend(&mut *device);
                rest(seen, arch::TICK_HZ / 5);
            }
        });
    }
}
