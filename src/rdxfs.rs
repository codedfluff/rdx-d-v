//! RDXFS, the filesystem on the RDX disk. The format, and why a power cut
//! cannot harm it, is in docs/rdxfs.md.
//!
//! This file knows nothing of the rest of the kernel, so that tools/fstest
//! can run it on the PC with a pretended disk that loses power.
//!
//! `Volume` is what is in memory. Its functions never touch the disk: one
//! that needs a block which is not there notes that in `wants` and returns
//! `Error::Miss`, having changed nothing. Whoever owns the disk then calls
//! `serve`, and the caller tries again. `commit` saves what has changed.

use alloc::collections::{BTreeMap, BTreeSet, VecDeque};
use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;

/// Anything that stores numbered 512-byte sectors.
pub trait BlockDevice {
    fn sectors(&self) -> u64;
    /// Read whole sectors starting at `lba`; `buf.len()` is a multiple of 512.
    fn read(&mut self, lba: u64, buf: &mut [u8]) -> bool;
    fn write(&mut self, lba: u64, buf: &[u8]) -> bool;
    /// Make the device commit anything it is still holding in a cache.
    fn flush(&mut self) -> bool;
}

pub const SECTOR: usize = 512;
pub const BLOCK: usize = 4096;
const PER_BLOCK: u64 = (BLOCK / SECTOR) as u64;
pub const SIGNATURE: &[u8; 8] = b"RDXDISK2";

const SUPER: u32 = u32::from_le_bytes(*b"RXSB");
const NODE: u32 = u32::from_le_bytes(*b"RXND");
const BITMAP: u32 = u32::from_le_bytes(*b"RXBM");
const LOG: u32 = u32::from_le_bytes(*b"RXLG");

const HEAD: usize = 40;
const GROUP: u64 = ((BLOCK - HEAD) * 8) as u64;
const LOG_AT: u64 = 3;
const LOG_LIST: usize = (BLOCK - HEAD) / 8; // blocks named in one block of the log's list
const SLOT: usize = 20;
const EXTENT_MOST: u64 = 192;
pub const SMALL: u64 = 400; // files up to this size are kept in the tree
const NAME_MOST: usize = 255;

const K_INODE: u64 = 1 << 56;
const K_NAME: u64 = 2 << 56;
const K_EXTENT: u64 = 3 << 56;
const K_SMALL: u64 = 4 << 56;
const K_LEFTOVER: u64 = 5 << 56;
const PLACE: u64 = (1 << 56) - 1;

pub const ROOT: u64 = 1;
pub const FILE: u8 = 1;
pub const DIR: u8 = 2;
/// A symbolic link: its contents are the path it stands for.
pub const LINK: u8 = 3;
/// The longest path a link can have (it is kept in the tree).
pub const LINK_MOST: usize = 400;

pub type Bytes = Arc<Vec<u8>>;
type Key = (u64, u64);

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Error {
    /// Something has to be read from the disk first (it is in `wants`).
    Miss,
    /// What has changed has to be saved first (see `hurry`).
    Busy,
    Full,
    Damaged,
    Missing,
    Exists,
    NotEmpty,
    BadName,
}

// ---------------------------------------------------------------- numbers and checksums

fn u16_at(b: &[u8], at: usize) -> usize {
    u16::from_le_bytes([b[at], b[at + 1]]) as usize
}
fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}
fn u64_at(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}
fn put16(b: &mut [u8], at: usize, v: usize) {
    b[at..at + 2].copy_from_slice(&(v as u16).to_le_bytes());
}
fn put32(b: &mut [u8], at: usize, v: u32) {
    b[at..at + 4].copy_from_slice(&v.to_le_bytes());
}
fn put64(b: &mut [u8], at: usize, v: u64) {
    b[at..at + 8].copy_from_slice(&v.to_le_bytes());
}

const fn crc_table() -> [u32; 256] {
    let mut table = [0; 256];
    let mut i = 0;
    while i < 256 {
        let mut c = i as u32;
        let mut k = 0;
        while k < 8 {
            c = if c & 1 != 0 { c >> 1 ^ 0x82F6_3B78 } else { c >> 1 };
            k += 1;
        }
        table[i] = c;
        i += 1;
    }
    table
}
static CRC_TABLE: [u32; 256] = crc_table();

/// The processor has an instruction for it (SSE 4.2).
unsafe fn crc_fast(crc: u32, data: &[u8]) -> u32 {
    let mut c = crc as u64;
    let mut eights = data.chunks_exact(8);
    for eight in &mut eights {
        let v = u64::from_le_bytes(eight.try_into().unwrap());
        core::arch::asm!("crc32 {c}, {v}", c = inout(reg) c, v = in(reg) v, options(pure, nomem, nostack));
    }
    let mut c = c as u32;
    for &b in eights.remainder() {
        core::arch::asm!("crc32 {c:e}, {b}", c = inout(reg) c, b = in(reg_byte) b, options(pure, nomem, nostack));
    }
    c
}

fn has_sse42() -> bool {
    use core::sync::atomic::{AtomicU8, Ordering};
    static KNOWN: AtomicU8 = AtomicU8::new(0);
    match KNOWN.load(Ordering::Relaxed) {
        0 => {
            let has = core::arch::x86_64::__cpuid(1).ecx & 1 << 20 != 0;
            KNOWN.store(if has { 2 } else { 1 }, Ordering::Relaxed);
            has
        }
        known => known == 2,
    }
}

fn crc_more(crc: u32, data: &[u8]) -> u32 {
    if has_sse42() {
        return unsafe { crc_fast(crc, data) };
    }
    data.iter().fold(crc, |c, &b| CRC_TABLE[((c ^ b as u32) & 255) as usize] ^ c >> 8)
}

pub fn crc32c(data: &[u8]) -> u32 {
    !crc_more(!0, data)
}

/// The checksum of a block of the filesystem's own.
fn block_crc(b: &[u8]) -> u32 {
    !crc_more(crc_more(crc_more(!0, &b[..4]), &[0; 4]), &b[8..])
}

fn block_ok(b: &[u8], kind: u32, number: u64) -> bool {
    u32_at(b, 0) == kind && u64_at(b, 8) == number && u32_at(b, 4) == block_crc(b)
}

fn seal(b: &mut [u8], seq: u64) {
    put64(b, 16, seq);
    let crc = block_crc(b);
    put32(b, 4, crc);
}

fn fresh(kind: u32, number: u64) -> Vec<u8> {
    let mut b = vec![0u8; BLOCK];
    put32(&mut b, 0, kind);
    put64(&mut b, 8, number);
    if kind == NODE {
        put16(&mut b, 28, BLOCK);
    }
    b
}

fn name_key(dir: u64, name: &str) -> Key {
    // FNV-1a, folded to 56 bits.
    let mut h = 0xCBF2_9CE4_8422_2325u64;
    for &b in name.as_bytes() {
        h = (h ^ b as u64).wrapping_mul(0x0000_0100_0000_01B3);
    }
    (dir, K_NAME | (h ^ h >> 56) & PLACE)
}

pub fn good_name(name: &str) -> bool {
    !name.is_empty() && name.len() <= NAME_MOST && name != "." && name != ".." && name.bytes().all(|b| b >= 0x20 && b != 0x7F && b != b'/')
}

// ---------------------------------------------------------------- tree nodes

fn level(n: &[u8]) -> usize {
    u16_at(n, 24)
}
fn count(n: &[u8]) -> usize {
    u16_at(n, 26)
}
fn key_at(n: &[u8], i: usize) -> Key {
    (u64_at(n, HEAD + i * SLOT), u64_at(n, HEAD + i * SLOT + 8))
}
fn value_at(n: &[u8], i: usize) -> &[u8] {
    let at = u16_at(n, HEAD + i * SLOT + 16);
    &n[at..at + u16_at(n, HEAD + i * SLOT + 18)]
}
/// Is what a node says about itself possible? (Its checksum being right,
/// this can only fail for one that was made wrong.)
fn node_sound(n: &[u8]) -> bool {
    let c = count(n);
    let slots = HEAD + c * SLOT;
    slots <= BLOCK
        && level(n) < 12
        && (0..c).all(|i| {
            let (at, len) = (u16_at(n, HEAD + i * SLOT + 16), u16_at(n, HEAD + i * SLOT + 18));
            at >= slots && at + len <= BLOCK && (level(n) == 0 || len == 8) && (i == 0 || key_at(n, i - 1) < key_at(n, i))
        })
}
/// Where the key is, or where it would go.
fn search(n: &[u8], key: Key) -> Result<usize, usize> {
    let (mut lo, mut hi) = (0, count(n));
    while lo < hi {
        let mid = (lo + hi) / 2;
        match key_at(n, mid).cmp(&key) {
            core::cmp::Ordering::Equal => return Ok(mid),
            core::cmp::Ordering::Less => lo = mid + 1,
            core::cmp::Ordering::Greater => hi = mid,
        }
    }
    Err(lo)
}
/// Which of the nodes below has this key.
fn child_for(n: &[u8], key: Key) -> usize {
    match search(n, key) {
        Ok(i) => i,
        Err(i) => i.saturating_sub(1),
    }
}
fn child_at(n: &[u8], i: usize) -> u64 {
    u64_at(value_at(n, i), 0)
}
fn bytes_used(n: &[u8]) -> usize {
    (0..count(n)).map(|i| SLOT + u16_at(n, HEAD + i * SLOT + 18)).sum()
}
fn fits(n: &[u8], len: usize) -> bool {
    HEAD + bytes_used(n) + SLOT + len <= BLOCK
}
fn node_remove(n: &mut [u8], i: usize) {
    let c = count(n);
    n.copy_within(HEAD + (i + 1) * SLOT..HEAD + c * SLOT, HEAD + i * SLOT);
    put16(n, 26, c - 1);
}
fn node_fill(n: &mut [u8], items: &[(Key, Vec<u8>)]) {
    let mut at = BLOCK;
    for (i, (key, value)) in items.iter().enumerate() {
        at -= value.len();
        n[at..at + value.len()].copy_from_slice(value);
        let s = HEAD + i * SLOT;
        put64(n, s, key.0);
        put64(n, s + 8, key.1);
        put16(n, s + 16, at);
        put16(n, s + 18, value.len());
    }
    put16(n, 26, items.len());
    put16(n, 28, at);
}
fn node_items(n: &[u8]) -> Vec<(Key, Vec<u8>)> {
    (0..count(n)).map(|i| (key_at(n, i), value_at(n, i).to_vec())).collect()
}
/// (The caller has made sure that it fits.)
fn node_insert(n: &mut [u8], i: usize, key: Key, value: &[u8]) {
    let c = count(n);
    if u16_at(n, 28) < HEAD + (c + 1) * SLOT + value.len() {
        let items = node_items(n); // (gaps left by what was removed: close them)
        node_fill(n, &items);
    }
    let at = u16_at(n, 28) - value.len();
    n[at..at + value.len()].copy_from_slice(value);
    let s = HEAD + i * SLOT;
    n.copy_within(s..HEAD + c * SLOT, s + SLOT);
    put64(n, s, key.0);
    put64(n, s + 8, key.1);
    put16(n, s + 16, at);
    put16(n, s + 18, value.len());
    put16(n, 26, c + 1);
    put16(n, 28, at);
}

// ---------------------------------------------------------------- the volume

#[derive(Clone)]
struct Slot {
    data: Bytes,
    dirty: bool,
    /// On its way to the disk: what is there may still be old.
    writing: bool,
    used: bool,
}

#[derive(Clone, Copy, Default, Debug)]
struct Counters {
    free: u64,
    next: u64,
    files: u64,
    bytes: u64,
}

/// To take back what a function did before it found that it cannot go on.
#[derive(Default)]
struct Undo {
    nodes: Vec<(u64, Option<Slot>)>,
    seen: BTreeSet<u64>,
    counters: Counters,
    held: Vec<u64>,
    groups: Vec<(usize, u32)>,
}

#[derive(Clone, PartialEq, Eq, PartialOrd, Ord, Debug)]
pub enum Want {
    Block(u64),
    /// Pages of a file: where they are, and their checksums.
    Pages { file: u64, first: u64, block: u64, sums: Vec<u32> },
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Inode {
    pub kind: u8,
    pub mode: u16,
    pub owner: u32,
    pub group: u32,
    pub links: u32,
    pub size: u64,
    pub changed: u64,
    pub made: u64,
}

impl Inode {
    fn new(kind: u8, now: u64, who: (u32, u32)) -> Inode {
        Inode { kind, mode: [0o644, 0o755, 0o777][kind as usize - 1], owner: who.0, group: who.1, links: 1, size: 0, changed: now, made: now }
    }
    fn encode(&self) -> Vec<u8> {
        let mut b = vec![0u8; 64];
        b[0] = self.kind;
        put16(&mut b, 2, self.mode as usize);
        put32(&mut b, 4, self.owner);
        put32(&mut b, 8, self.group);
        put32(&mut b, 12, self.links);
        put64(&mut b, 16, self.size);
        put64(&mut b, 24, self.changed);
        put64(&mut b, 32, self.made);
        b
    }
    fn decode(b: &[u8]) -> Option<Inode> {
        (b.len() >= 40 && (FILE..=LINK).contains(&b[0])).then(|| Inode {
            kind: b[0],
            mode: u16_at(b, 2) as u16,
            owner: u32_at(b, 4),
            group: u32_at(b, 8),
            links: u32_at(b, 12),
            size: u64_at(b, 16),
            changed: u64_at(b, 24),
            made: u64_at(b, 32),
        })
    }
}

pub struct Name {
    pub name: String,
    pub file: u64,
    pub kind: u8,
}

fn names_in(value: &[u8]) -> Vec<Name> {
    let mut out = Vec::new();
    let mut at = 0;
    while at + 11 <= value.len() {
        let len = u16_at(value, at + 9);
        let Some(name) = value.get(at + 11..at + 11 + len) else { break };
        out.push(Name { name: String::from_utf8_lossy(name).into_owned(), file: u64_at(value, at), kind: value[at + 8] });
        at += 11 + len;
    }
    out
}
fn names_out(names: &[Name]) -> Vec<u8> {
    let mut out = Vec::new();
    for n in names {
        out.extend_from_slice(&n.file.to_le_bytes());
        out.push(n.kind);
        out.extend_from_slice(&(n.name.len() as u16).to_le_bytes());
        out.extend_from_slice(n.name.as_bytes());
    }
    out
}

/// File contents on their way to the disk: first block, pages.
type Batch = Vec<(u64, Vec<Bytes>)>;

struct Frozen {
    seq: u64,
    log_at: u64,
    log_moves: bool,
    nodes: Vec<(u64, Bytes)>,
    changes: u64,
}

/// How far a save has come (see `commit`). Kept here, so that one that
/// failed because the drive did can go on where it was.
#[derive(Clone)]
enum Stage {
    Idle,
    Data(Arc<Batch>, Vec<(u64, u64)>, Option<Arc<Frozen>>),
    Log(Arc<Frozen>),
    Home(Arc<Frozen>),
}

enum Step {
    Again,
    /// (True: the tree comes next, so flush.)
    Data(Arc<Batch>, bool),
    Log(Arc<Frozen>),
    Home(Arc<Frozen>),
    Nothing,
}

pub struct Volume {
    /// Made up when the filesystem was made, to know it again.
    pub id: u64,
    /// False: there is no disk, everything stays in memory.
    device: bool,
    pub blocks: u64,
    log_at: u64,
    log_len: u64,
    /// The log is being moved: where it was. (Used once more, for that save.)
    old_log: Option<(u64, u64)>,
    map0: u64,
    root: u64,
    seq: u64,
    pub clean: bool,
    /// File contents have been written since the last flush.
    unflushed: bool,
    counters: Counters,
    /// Whose files are new ones: user and group.
    pub who: (u32, u32),
    nodes: BTreeMap<u64, Slot>,
    dirty_nodes: BTreeSet<u64>,
    pages: BTreeMap<Key, Slot>,
    dirty_pages: BTreeSet<Key>,
    /// Blocks freed since the last save: not to be used before the next one
    /// is complete (first block, count). And those of the save under way.
    held: BTreeMap<u64, u64>,
    releasing: BTreeMap<u64, u64>,
    held_count: u64,
    releasing_count: u64,
    group_free: Vec<Option<u32>>,
    hint: u64,
    pub wants: Vec<Want>,
    bad: BTreeSet<(u64, u64)>, // (file or 0, page or block): could not be read; said once
    undo: Undo,
    open: BTreeMap<u64, u32>,
    leftovers: bool,
    /// How many damaged bitmaps were made anew (for whoever tells the user).
    pub mended: usize,
    stage: Stage,
    /// Something waits for the next save.
    pub hurry: bool,
    /// Number of changes so far, and of those that are on the disk.
    pub changes: u64,
    pub saved: u64,
    node_cursor: u64,
    page_cursor: Key,
}

impl Volume {
    fn empty(blocks: u64, log_len: u64, device: bool) -> Volume {
        let map0 = LOG_AT + log_len;
        Volume {
            id: 0,
            device,
            blocks,
            log_at: LOG_AT,
            log_len,
            old_log: None,
            map0,
            root: map0 + 1,
            seq: 0,
            clean: true,
            unflushed: false,
            counters: Counters { free: 0, next: ROOT + 1, files: 0, bytes: 0 },
            who: (0, 0),
            nodes: BTreeMap::new(),
            dirty_nodes: BTreeSet::new(),
            pages: BTreeMap::new(),
            dirty_pages: BTreeSet::new(),
            held: BTreeMap::new(),
            releasing: BTreeMap::new(),
            held_count: 0,
            releasing_count: 0,
            group_free: vec![None; blocks.div_ceil(GROUP) as usize],
            hint: 0,
            wants: Vec::new(),
            bad: BTreeSet::new(),
            undo: Undo::default(),
            open: BTreeMap::new(),
            leftovers: true,
            mended: 0,
            stage: Stage::Idle,
            hurry: false,
            changes: 0,
            saved: 0,
            node_cursor: 0,
            page_cursor: (0, 0),
        }
    }

    /// One as a super block describes it.
    fn described(b: &[u8]) -> Option<Volume> {
        let field = |i: usize| u64_at(b, HEAD + i * 8);
        let (blocks, log_len, map0, log_at) = (field(1), field(2), field(3), field(10));
        let fits = |at: u64, n: u64| n > 0 && at >= LOG_AT && at < blocks && n <= blocks - at;
        if !(256..1 << 40).contains(&blocks) || log_len < 16 || !fits(log_at, log_len) || !fits(map0, 2) || map0 >= GROUP || field(4) != map0 + 1 {
            return None;
        }
        let mut v = Volume::empty(blocks, log_len, true);
        v.id = field(11);
        v.log_at = log_at;
        v.map0 = map0;
        v.root = map0 + 1;
        v.seq = u64_at(b, 16);
        v.counters = Counters { free: field(5), next: field(6), files: field(7), bytes: field(8) };
        v.clean = field(9) != 0;
        Some(v)
    }

    /// One with no disk behind it, for up to `blocks` blocks of contents.
    pub fn in_memory(blocks: u64) -> Volume {
        let mut v = Volume::empty(blocks.max(256), 1, false);
        for (number, data) in v.first_blocks(true) {
            v.nodes.insert(number, Slot { data: Arc::new(data), dirty: true, writing: false, used: true });
        }
        v.leftovers = false;
        v
    }

    fn map_block(&self, group: u64) -> u64 {
        if group == 0 { self.map0 } else { group * GROUP }
    }

    /// The bitmap of a group nothing is in yet. Blocks past the end of the
    /// disk count as used.
    fn first_bitmap(&self, group: u64) -> (Vec<u8>, u64) {
        let mut b = fresh(BITMAP, self.map_block(group));
        let base = group * GROUP;
        let used = if group == 0 { self.root + 1 } else { 1 };
        let mut free = 0;
        for i in 0..GROUP {
            if i < used || base + i >= self.blocks {
                b[HEAD + (i / 8) as usize] |= 1 << (i % 8);
            } else {
                free += 1;
            }
        }
        put32(&mut b, 28, free as u32);
        (b, free)
    }

    /// Every bitmap, the root of the tree with the root directory in it, and
    /// (not `bare`) the super blocks. Sets the counters.
    fn first_blocks(&mut self, bare: bool) -> Vec<(u64, Vec<u8>)> {
        let mut out = Vec::new();
        self.counters = Counters { free: 0, next: ROOT + 1, files: 0, bytes: 0 };
        for g in 0..self.blocks.div_ceil(GROUP) {
            let (b, free) = self.first_bitmap(g);
            self.counters.free += free;
            self.group_free[g as usize] = Some(free as u32);
            out.push((self.map_block(g), b));
        }
        let mut root = fresh(NODE, self.root);
        node_fill(&mut root, &[((ROOT, K_INODE), Inode::new(DIR, 0, (0, 0)).encode())]);
        out.push((self.root, root));
        if !bare {
            out.push((1, self.super_block(1, true)));
            out.push((2, self.super_block(2, true)));
        }
        out
    }

    fn super_block(&self, number: u64, clean: bool) -> Vec<u8> {
        let mut b = fresh(SUPER, number);
        let c = &self.counters;
        let fields = [1, self.blocks, self.log_len, self.map0, self.root, c.free, c.next, c.files, c.bytes, clean as u64, self.log_at, self.id];
        for (i, v) in fields.iter().enumerate() {
            put64(&mut b, HEAD + i * 8, *v);
        }
        b
    }

    // ---------------------------------------------------------------- blocks in memory

    /// A block of the filesystem's own.
    fn node(&mut self, number: u64) -> Result<Bytes, Error> {
        if let Some(slot) = self.nodes.get_mut(&number) {
            slot.used = true;
            return Ok(slot.data.clone());
        }
        if number == 0 || number >= self.blocks || self.bad.remove(&(0, number)) {
            return Err(Error::Damaged);
        }
        let want = Want::Block(number);
        if !self.wants.contains(&want) {
            self.wants.push(want);
        }
        Err(Error::Miss)
    }

    fn remember(&mut self, number: u64) {
        if self.undo.seen.insert(number) {
            self.undo.nodes.push((number, self.nodes.get(&number).cloned()));
        }
    }

    /// The same to change it. (It has to be in memory.)
    fn node_mut(&mut self, number: u64) -> &mut Vec<u8> {
        self.remember(number);
        self.dirty_nodes.insert(number);
        let slot = self.nodes.get_mut(&number).expect("block to change is in memory");
        slot.dirty = true;
        slot.used = true;
        Arc::make_mut(&mut slot.data)
    }

    fn node_new(&mut self, number: u64, data: Vec<u8>) {
        self.bad.remove(&(0, number));
        self.remember(number);
        self.dirty_nodes.insert(number);
        let writing = self.nodes.get(&number).is_some_and(|s| s.writing);
        self.nodes.insert(number, Slot { data: Arc::new(data), dirty: true, writing, used: true });
    }

    fn node_free(&mut self, number: u64) -> Result<(), Error> {
        self.free_run(number, 1)?;
        self.remember(number);
        self.nodes.remove(&number);
        self.dirty_nodes.remove(&number);
        Ok(())
    }

    /// Do something that changes the tree: all of it or, if that cannot be,
    /// nothing.
    fn change<T>(&mut self, f: impl FnOnce(&mut Volume) -> Result<T, Error>) -> Result<T, Error> {
        self.undo = Undo { counters: self.counters, ..Undo::default() };
        let result = f(self);
        let undo = core::mem::take(&mut self.undo);
        if result.is_ok() {
            self.changes += 1;
            return result;
        }
        for (number, slot) in undo.nodes {
            match slot {
                Some(slot) => {
                    if slot.dirty {
                        self.dirty_nodes.insert(number);
                    } else {
                        self.dirty_nodes.remove(&number);
                    }
                    self.nodes.insert(number, slot);
                }
                None => {
                    self.nodes.remove(&number);
                    self.dirty_nodes.remove(&number);
                }
            }
        }
        for start in undo.held {
            if let Some(n) = self.held.remove(&start) {
                self.held_count -= n;
            }
        }
        for (group, free) in undo.groups.into_iter().rev() {
            self.group_free[group] = Some(free);
        }
        self.counters = undo.counters;
        result
    }

    /// For what programs ask for: not while a save has to come first.
    fn act<T>(&mut self, f: impl FnOnce(&mut Volume) -> Result<T, Error>) -> Result<T, Error> {
        if self.device && self.dirty_nodes.len() as u64 >= self.log_room() / 2 {
            self.hurry = true;
            return Err(Error::Busy);
        }
        self.change(f)
    }

    fn log_room(&self) -> u64 {
        let len = self.old_log.map_or(self.log_len, |o| o.1);
        len - len.div_ceil(LOG_LIST as u64 + 1)
    }

    // ---------------------------------------------------------------- free blocks

    /// How many can be used now.
    fn free_now(&self) -> u64 {
        self.counters.free.saturating_sub(self.held_count + self.releasing_count)
    }

    /// Kept free for the tree.
    fn margin(&self) -> u64 {
        8 + (self.blocks / 64).min(2048)
    }

    /// Is there room for so many more pages?
    fn check_room(&mut self, pages: u64) -> Result<(), Error> {
        let need = self.dirty_pages.len() as u64 + pages + self.margin();
        if need <= self.free_now() {
            return Ok(());
        }
        if self.device && (self.leftovers || (need <= self.counters.free && self.held_count + self.releasing_count > 0)) {
            self.hurry = true;
            return Err(Error::Busy);
        }
        Err(Error::Full)
    }

    /// If block `b` is held back, the first one after it that is not.
    fn past_held(&self, b: u64) -> Option<u64> {
        for map in [&self.held, &self.releasing] {
            if let Some((&start, &n)) = map.range(..=b).next_back() {
                if b < start + n {
                    return Some(start + n);
                }
            }
        }
        None
    }

    /// Up to `want` free blocks in a row, near `near` if possible.
    fn alloc_run(&mut self, want: u64, near: u64) -> Result<(u64, u64), Error> {
        let groups = self.group_free.len() as u64;
        let near = if near < self.blocks { near } else { 0 };
        let mut best = (0, 0);
        for turn in 0..=groups {
            let g = (near / GROUP + turn) % groups;
            if self.group_free[g as usize] == Some(0) {
                continue;
            }
            let map = self.node(self.map_block(g))?;
            self.group_free[g as usize] = Some(u32_at(&map, 28));
            let bits = &map[HEAD..];
            let base = g * GROUP;
            let mut i = if turn == 0 { near % GROUP } else { 0 };
            while i < GROUP {
                if bits[(i / 8) as usize] == 255 && i % 8 == 0 {
                    i += 8;
                    continue;
                }
                if bits[(i / 8) as usize] >> (i % 8) & 1 != 0 {
                    i += 1;
                    continue;
                }
                if let Some(next) = self.past_held(base + i) {
                    i = next - base;
                    continue;
                }
                let start = i;
                while i < GROUP && i - start < want && bits[(i / 8) as usize] >> (i % 8) & 1 == 0 && self.past_held(base + i).is_none() {
                    i += 1;
                }
                if i - start > best.1 {
                    best = (base + start, i - start);
                }
                if best.1 == want {
                    break;
                }
            }
            if best.1 >= want.min(16) {
                break;
            }
        }
        if best.1 == 0 {
            return Err(Error::Full);
        }
        self.mark(best.0, best.1, true)?;
        Ok(best)
    }

    fn mark(&mut self, start: u64, n: u64, used: bool) -> Result<(), Error> {
        let g = start / GROUP;
        let number = self.map_block(g);
        self.node(number)?;
        let from = start % GROUP;
        let map = self.node_mut(number);
        for i in from..from + n {
            let bit = 1u8 << (i % 8);
            let byte = &mut map[HEAD + (i / 8) as usize];
            if (*byte & bit != 0) == used {
                return Err(Error::Damaged); // used twice, or freed twice
            }
            *byte ^= bit;
        }
        let was = u32_at(map, 28);
        let now = if used { was.wrapping_sub(n as u32) } else { was + n as u32 };
        put32(map, 28, now);
        self.undo.groups.push((g as usize, was));
        self.group_free[g as usize] = Some(now);
        if used {
            self.counters.free = self.counters.free.wrapping_sub(n);
        } else {
            self.counters.free += n;
        }
        Ok(())
    }

    fn free_run(&mut self, start: u64, n: u64) -> Result<(), Error> {
        if start < self.root + 1 || start + n > self.blocks {
            return Err(Error::Damaged);
        }
        self.mark(start, n, false)?;
        if self.device {
            self.held.insert(start, n);
            self.held_count += n;
            self.undo.held.push(start);
        }
        Ok(())
    }

    // ---------------------------------------------------------------- the tree

    /// The way to where `key` is or would be: (block, which one below it).
    fn path(&mut self, key: Key) -> Result<Vec<(u64, usize)>, Error> {
        let mut path = Vec::new();
        let mut at = self.root;
        loop {
            let n = self.node(at)?;
            if level(&n) == 0 {
                path.push((at, 0));
                return Ok(path);
            }
            if count(&n) == 0 || path.len() > 12 {
                return Err(Error::Damaged);
            }
            let i = child_for(&n, key);
            path.push((at, i));
            at = child_at(&n, i);
        }
    }

    fn get(&mut self, key: Key) -> Result<Option<Vec<u8>>, Error> {
        let leaf = self.path(key)?.last().unwrap().0;
        let n = self.node(leaf)?;
        Ok(search(&n, key).ok().map(|i| value_at(&n, i).to_vec()))
    }

    /// The last item with a key up to this one.
    fn at_most(&mut self, key: Key) -> Result<Option<(Key, Vec<u8>)>, Error> {
        self.at_most_in(self.root, key, 0)
    }

    fn at_most_in(&mut self, block: u64, key: Key, depth: usize) -> Result<Option<(Key, Vec<u8>)>, Error> {
        let n = self.node(block)?;
        let end = match search(&n, key) {
            Ok(i) => i + 1,
            Err(i) => i,
        };
        if level(&n) == 0 {
            return Ok((end > 0).then(|| (key_at(&n, end - 1), value_at(&n, end - 1).to_vec())));
        }
        if depth > 12 {
            return Err(Error::Damaged);
        }
        for i in (0..end.max(1).min(count(&n))).rev() {
            if let Some(found) = self.at_most_in(child_at(&n, i), key, depth + 1)? {
                return Ok(Some(found));
            }
        }
        Ok(None)
    }

    /// The first item with this key or a later one.
    fn at_least(&mut self, key: Key) -> Result<Option<(Key, Vec<u8>)>, Error> {
        self.at_least_in(self.root, key, 0)
    }

    fn at_least_in(&mut self, block: u64, key: Key, depth: usize) -> Result<Option<(Key, Vec<u8>)>, Error> {
        let n = self.node(block)?;
        if level(&n) == 0 {
            let (Ok(i) | Err(i)) = search(&n, key);
            return Ok((i < count(&n)).then(|| (key_at(&n, i), value_at(&n, i).to_vec())));
        }
        if depth > 12 {
            return Err(Error::Damaged);
        }
        for i in child_for(&n, key)..count(&n) {
            if let Some(found) = self.at_least_in(child_at(&n, i), key, depth + 1)? {
                return Ok(Some(found));
            }
        }
        Ok(None)
    }

    fn put(&mut self, key: Key, value: &[u8]) -> Result<(), Error> {
        let path = self.path(key)?;
        let leaf = path.last().unwrap().0;
        let n = self.node(leaf)?;
        match search(&n, key) {
            Ok(i) if value_at(&n, i).len() == value.len() => {
                let at = u16_at(&n, HEAD + i * SLOT + 16);
                drop(n);
                self.node_mut(leaf)[at..at + value.len()].copy_from_slice(value);
                return Ok(());
            }
            Ok(i) => {
                drop(n);
                node_remove(self.node_mut(leaf), i);
            }
            Err(_) => drop(n),
        }
        self.insert(&path, path.len() - 1, key, value)
    }

    fn insert(&mut self, path: &[(u64, usize)], depth: usize, key: Key, value: &[u8]) -> Result<(), Error> {
        let block = path[depth].0;
        let n = self.node(block)?;
        let (Ok(i) | Err(i)) = search(&n, key);
        if fits(&n, value.len()) {
            drop(n);
            node_insert(self.node_mut(block), i, key, value);
            return Ok(());
        }
        // Too full: what is in it goes into two.
        let level = level(&n);
        let mut items = node_items(&n);
        drop(n);
        let last = i == items.len();
        items.insert(i, (key, value.to_vec()));
        let mut cut = items.len() - 1; // (added at the end: the next will be too, so keep this one full)
        if !last {
            let all: usize = items.iter().map(|(_, v)| SLOT + v.len()).sum();
            let mut sum = 0;
            cut = items.iter().position(|(_, v)| {
                sum += SLOT + v.len();
                sum > all / 2
            }).unwrap_or(1).clamp(1, items.len() - 1);
        }
        let right = self.alloc_run(1, block)?.0;
        let make = |number: u64, items: &[(Key, Vec<u8>)]| {
            let mut b = fresh(NODE, number);
            put16(&mut b, 24, level);
            node_fill(&mut b, items);
            b
        };
        let right_key = items[cut].0;
        self.node_new(right, make(right, &items[cut..]));
        if depth == 0 {
            // The root stays where it is: its two halves go below it.
            let left = self.alloc_run(1, block)?.0;
            self.node_new(left, make(left, &items[..cut]));
            let mut root = fresh(NODE, block);
            put16(&mut root, 24, level + 1);
            node_fill(&mut root, &[((0, 0), left.to_le_bytes().to_vec()), (right_key, right.to_le_bytes().to_vec())]);
            self.node_new(block, root);
            return Ok(());
        }
        self.node_new(block, make(block, &items[..cut]));
        self.insert(path, depth - 1, right_key, &right.to_le_bytes())
    }

    fn del(&mut self, key: Key) -> Result<bool, Error> {
        let path = self.path(key)?;
        let leaf = path.last().unwrap().0;
        let n = self.node(leaf)?;
        let Ok(i) = search(&n, key) else { return Ok(false) };
        drop(n);
        node_remove(self.node_mut(leaf), i);
        // Nothing left in it: away with it, and with what is above if that
        // was all it had.
        for depth in (1..path.len()).rev() {
            let (block, _) = path[depth];
            if count(&self.node(block)?) > 0 {
                break;
            }
            self.node_free(block)?;
            let (above, which) = path[depth - 1];
            let n = self.node_mut(above);
            let low = key_at(n, which);
            node_remove(n, which);
            if which == 0 && count(n) > 0 {
                // The next one takes over its keys. (The first key of a node
                // is always the lowest that belongs into it.)
                put64(n, HEAD, low.0);
                put64(n, HEAD + 8, low.1);
            }
        }
        // The root: with nothing below it, a leaf again; with one, that.
        loop {
            let n = self.node(self.root)?;
            if level(&n) == 0 || count(&n) > 1 {
                break;
            }
            if count(&n) == 0 {
                let root = fresh(NODE, self.root);
                self.node_new(self.root, root);
                break;
            }
            let only = child_at(&n, 0);
            if !self.nodes.contains_key(&only) {
                break; // (some other time)
            }
            let below = self.node(only)?;
            let mut root = fresh(NODE, self.root);
            put16(&mut root, 24, level(&below));
            node_fill(&mut root, &node_items(&below));
            drop(below);
            self.node_free(only)?;
            self.node_new(self.root, root);
        }
        Ok(true)
    }

    // ---------------------------------------------------------------- where a file's pages are

    fn extent_at_most(&mut self, file: u64, page: u64) -> Result<Option<(u64, Vec<u8>)>, Error> {
        Ok(self.at_most((file, K_EXTENT | page))?.filter(|(k, v)| k.0 == file && k.1 & !PLACE == K_EXTENT && v.len() >= 16).map(|(k, v)| (k.1 & PLACE, v)))
    }

    /// Pages `from` to `to` (not included) get no blocks any more.
    fn punch(&mut self, file: u64, from: u64, to: u64) -> Result<(), Error> {
        while to > from {
            let Some((first, v)) = self.extent_at_most(file, to - 1)? else { return Ok(()) };
            let (start, n) = (u64_at(&v, 0), u32_at(&v, 8) as u64);
            if first + n <= from {
                return Ok(());
            }
            if v.len() as u64 != 12 + 4 * n {
                return Err(Error::Damaged);
            }
            let (lo, hi) = (first.max(from), (first + n).min(to));
            let part = |a: u64, b: u64| {
                let mut out = Vec::with_capacity(12 + 4 * (b - a) as usize);
                out.extend_from_slice(&(start + a - first).to_le_bytes());
                out.extend_from_slice(&((b - a) as u32).to_le_bytes());
                out.extend_from_slice(&v[12 + 4 * (a - first) as usize..12 + 4 * (b - first) as usize]);
                out
            };
            self.del((file, K_EXTENT | first))?;
            if first < lo {
                self.put((file, K_EXTENT | first), &part(first, lo))?;
            }
            if hi < first + n {
                self.put((file, K_EXTENT | hi), &part(hi, first + n))?;
            }
            self.free_run(start + lo - first, hi - lo)?;
        }
        Ok(())
    }

    /// Pages from `first` on are in the blocks from `start` on now.
    fn map(&mut self, file: u64, first: u64, start: u64, sums: &[u32]) -> Result<(), Error> {
        let n = sums.len() as u64;
        self.punch(file, first, first + n)?;
        let mut key = first;
        let mut value = Vec::new();
        if first > 0 {
            if let Some((before, v)) = self.extent_at_most(file, first - 1)? {
                let (s, c) = (u64_at(&v, 0), u32_at(&v, 8) as u64);
                if before + c == first && s + c == start && c + n <= EXTENT_MOST && s / GROUP == start / GROUP {
                    key = before;
                    value = v;
                }
            }
        }
        if value.is_empty() {
            value.extend_from_slice(&start.to_le_bytes());
            value.extend_from_slice(&0u32.to_le_bytes());
        }
        let total = u32_at(&value, 8) + n as u32;
        put32(&mut value, 8, total);
        for s in sums {
            value.extend_from_slice(&s.to_le_bytes());
        }
        self.put((file, K_EXTENT | key), &value)
    }

    // ---------------------------------------------------------------- pages

    /// A page of a file. `ahead`: how many more after it to read as well, if
    /// it has to be read. None: there is nothing there (zeros).
    fn page(&mut self, file: u64, page: u64, ahead: u64) -> Result<Option<Bytes>, Error> {
        if let Some(slot) = self.pages.get_mut(&(file, page)) {
            slot.used = true;
            return Ok(Some(slot.data.clone()));
        }
        if self.bad.remove(&(file, page)) {
            return Err(Error::Damaged);
        }
        if let Some((first, v)) = self.extent_at_most(file, page)? {
            let n = u32_at(&v, 8) as u64;
            if v.len() as u64 != 12 + 4 * n {
                return Err(Error::Damaged);
            }
            if page < first + n {
                let off = page - first;
                let most = (n - off).min(1 + ahead);
                let sums = (off..off + most).map(|i| u32_at(&v, 12 + 4 * i as usize)).collect();
                let want = Want::Pages { file, first: page, block: u64_at(&v, 0) + off, sums };
                if !self.wants.contains(&want) {
                    self.wants.push(want);
                }
                return Err(Error::Miss);
            }
        }
        if page == 0 {
            if let Some(mut small) = self.get((file, K_SMALL))? {
                small.resize(BLOCK, 0);
                let data = Arc::new(small);
                self.pages.insert((file, 0), Slot { data: data.clone(), dirty: false, writing: false, used: true });
                return Ok(Some(data));
            }
        }
        Ok(None)
    }

    fn set_page(&mut self, file: u64, page: u64, data: Bytes) {
        let writing = self.pages.get(&(file, page)).is_some_and(|s| s.writing);
        self.bad.remove(&(file, page));
        self.pages.insert((file, page), Slot { data, dirty: true, writing, used: true });
        self.dirty_pages.insert((file, page));
    }

    fn drop_pages(&mut self, file: u64, from: u64) {
        let gone: Vec<Key> = self.pages.range((file, from)..=(file, u64::MAX)).map(|(k, _)| *k).collect();
        for k in gone {
            self.pages.remove(&k);
            self.dirty_pages.remove(&k);
        }
    }

    // ---------------------------------------------------------------- files

    pub fn inode(&mut self, file: u64) -> Result<Inode, Error> {
        let b = self.get((file, K_INODE))?.ok_or(Error::Missing)?;
        Inode::decode(&b).ok_or(Error::Damaged)
    }

    fn set_inode(&mut self, file: u64, inode: &Inode) -> Result<(), Error> {
        self.put((file, K_INODE), &inode.encode())
    }

    pub fn find(&mut self, dir: u64, name: &str) -> Result<Option<(u64, u8)>, Error> {
        let Some(v) = self.get(name_key(dir, name))? else { return Ok(None) };
        Ok(names_in(&v).into_iter().find(|n| n.name == name).map(|n| (n.file, n.kind)))
    }

    /// The file at a path ("docs/notes.txt"; "" is the root directory).
    pub fn walk(&mut self, path: &str) -> Result<Option<(u64, u8)>, Error> {
        let mut at = (ROOT, DIR);
        for part in path.split('/').filter(|p| !p.is_empty()) {
            if at.1 != DIR {
                return Ok(None);
            }
            match self.find(at.0, part)? {
                Some(next) => at = next,
                None => return Ok(None),
            }
        }
        Ok(Some(at))
    }

    fn name_set(&mut self, dir: u64, name: &str, to: Option<(u64, u8)>) -> Result<Option<(u64, u8)>, Error> {
        let key = name_key(dir, name);
        let mut names = self.get(key)?.map_or(Vec::new(), |v| names_in(&v));
        let was = names.iter().position(|n| n.name == name).map(|i| names.remove(i)).map(|n| (n.file, n.kind));
        if let Some((file, kind)) = to {
            names.push(Name { name: String::from(name), file, kind });
        }
        if names.is_empty() {
            self.del(key)?;
        } else {
            let value = names_out(&names);
            if value.len() > 900 {
                return Err(Error::BadName); // (three long names with the same hash)
            }
            self.put(key, &value)?;
        }
        Ok(was)
    }

    fn touch(&mut self, dir: u64, now: u64) -> Result<(), Error> {
        let mut inode = self.inode(dir)?;
        if inode.kind != DIR {
            return Err(Error::Missing);
        }
        if inode.changed != now {
            inode.changed = now;
            self.set_inode(dir, &inode)?;
        }
        Ok(())
    }

    fn new_inode(&mut self, inode: Inode) -> Result<u64, Error> {
        let file = self.counters.next;
        self.counters.next += 1;
        if inode.kind == FILE {
            self.counters.files += 1;
            self.counters.bytes += inode.size;
        }
        self.set_inode(file, &inode)?;
        Ok(file)
    }

    /// Make an empty file or a directory. Nothing may have the name yet.
    pub fn create(&mut self, dir: u64, name: &str, kind: u8, now: u64) -> Result<u64, Error> {
        if !good_name(name) {
            return Err(Error::BadName);
        }
        self.check_room(1)?;
        self.act(|v| {
            v.touch(dir, now)?;
            if v.find(dir, name)?.is_some() {
                return Err(Error::Exists);
            }
            let file = v.new_inode(Inode::new(kind, now, v.who))?;
            v.name_set(dir, name, Some((file, kind)))?;
            Ok(file)
        })
    }

    /// Make a symbolic link to `target`. Nothing may have the name yet.
    pub fn link(&mut self, dir: u64, name: &str, target: &str, now: u64) -> Result<u64, Error> {
        if !good_name(name) || target.is_empty() || target.len() > LINK_MOST {
            return Err(Error::BadName);
        }
        self.check_room(1)?;
        self.act(|v| {
            v.touch(dir, now)?;
            if v.find(dir, name)?.is_some() {
                return Err(Error::Exists);
            }
            let file = v.new_inode(Inode { size: target.len() as u64, ..Inode::new(LINK, now, v.who) })?;
            v.put((file, K_SMALL), target.as_bytes())?;
            v.name_set(dir, name, Some((file, LINK)))?;
            Ok(file)
        })
    }

    /// The path a link stands for.
    pub fn target(&mut self, file: u64) -> Result<String, Error> {
        let b = self.get((file, K_SMALL))?.ok_or(Error::Damaged)?;
        String::from_utf8(b).map_err(|_| Error::Damaged)
    }

    /// Say who may do what with a file, and whose it is.
    pub fn set_rights(&mut self, file: u64, mode: Option<u16>, owner: Option<u32>, group: Option<u32>) -> Result<(), Error> {
        self.act(|v| {
            let mut inode = v.inode(file)?;
            inode.mode = mode.map_or(inode.mode, |m| m & 0o7777);
            inode.owner = owner.unwrap_or(inode.owner);
            inode.group = group.unwrap_or(inode.group);
            v.set_inode(file, &inode)
        })
    }

    /// A file without a name, to be given one by `replace` when it is
    /// complete. (If that never happens it is a leftover.)
    pub fn create_unnamed(&mut self, now: u64) -> Result<u64, Error> {
        self.check_room(1)?;
        self.leftovers = true;
        self.act(|v| {
            let file = v.new_inode(Inode::new(FILE, now, v.who))?;
            v.put((0, K_LEFTOVER | file), &[])?;
            Ok(file)
        })
    }

    /// The file `file` (without a name so far) gets this one; the file that
    /// had it loses it.
    pub fn replace(&mut self, dir: u64, name: &str, file: u64, now: u64) -> Result<(), Error> {
        if !good_name(name) {
            return Err(Error::BadName);
        }
        let was = self.act(|v| {
            v.touch(dir, now)?;
            v.del((0, K_LEFTOVER | file))?;
            v.take_name(dir, name, file)
        })?;
        self.forgotten(was);
        Ok(())
    }

    /// (Part of a change:) put a new file in place of the one with this name.
    fn take_name(&mut self, dir: u64, name: &str, file: u64) -> Result<Option<u64>, Error> {
        let was = self.name_set(dir, name, Some((file, FILE)))?;
        if let Some((old, kind)) = was {
            if kind != FILE {
                return Err(Error::Exists);
            }
            let (old_inode, mut inode) = (self.inode(old)?, self.inode(file)?);
            inode.mode = old_inode.mode;
            inode.owner = old_inode.owner;
            inode.group = old_inode.group;
            inode.made = old_inode.made;
            self.set_inode(file, &inode)?;
            self.put((0, K_LEFTOVER | old), &[])?;
        }
        Ok(was.map(|w| w.0))
    }

    /// A file has lost its name.
    fn forgotten(&mut self, file: Option<u64>) {
        let Some(file) = file else { return };
        self.leftovers = true;
        if !self.open.contains_key(&file) {
            self.drop_pages(file, 0);
        }
    }

    /// Write a whole file: afterwards it is there with these contents, and
    /// after a power cut with these or the old ones.
    pub fn write_whole(&mut self, dir: u64, name: &str, data: &[u8], now: u64) -> Result<u64, Error> {
        if !good_name(name) {
            return Err(Error::BadName);
        }
        self.check_room((data.len() as u64).div_ceil(BLOCK as u64).max(1))?;
        let (file, was) = self.act(|v| {
            v.touch(dir, now)?;
            let file = v.new_inode(Inode { size: data.len() as u64, ..Inode::new(FILE, now, v.who) })?;
            Ok((file, v.take_name(dir, name, file)?))
        })?;
        self.forgotten(was);
        for (i, part) in data.chunks(BLOCK).enumerate() {
            let mut page = Vec::with_capacity(BLOCK);
            page.extend_from_slice(part);
            page.resize(BLOCK, 0);
            self.set_page(file, i as u64, Arc::new(page));
        }
        Ok(file)
    }

    /// Take a name away. For a directory everything in it goes too, unless
    /// `empty_only`.
    pub fn remove(&mut self, dir: u64, name: &str, empty_only: bool, now: u64) -> Result<(), Error> {
        let was = self.act(|v| {
            v.touch(dir, now)?;
            let Some((file, kind)) = v.name_set(dir, name, None)? else { return Err(Error::Missing) };
            if kind == DIR && empty_only && v.first_name(file)?.is_some() {
                return Err(Error::NotEmpty);
            }
            v.put((0, K_LEFTOVER | file), &[])?;
            Ok(file)
        })?;
        self.forgotten(Some(was));
        Ok(())
    }

    fn first_name(&mut self, dir: u64) -> Result<Option<(Key, Vec<u8>)>, Error> {
        Ok(self.at_least((dir, K_NAME))?.filter(|(k, _)| k.0 == dir && k.1 & !PLACE == K_NAME))
    }

    /// Give a file or directory another name or place. Nothing may be there -
    /// or, with `replace`, a file: it goes in the same step, so that after a
    /// power cut there is either the old one or the new one.
    pub fn rename(&mut self, from: (u64, &str), to: (u64, &str), replace: bool, now: u64) -> Result<(), Error> {
        if !good_name(to.1) {
            return Err(Error::BadName);
        }
        self.check_room(0)?;
        let was = self.act(|v| {
            v.touch(from.0, now)?;
            v.touch(to.0, now)?;
            let old = match v.find(to.0, to.1)? {
                Some(_) if replace && from == to => return Ok(None),
                Some((_, kind)) if !replace || kind == DIR => return Err(Error::Exists),
                Some((file, _)) => {
                    v.name_set(to.0, to.1, None)?;
                    v.put((0, K_LEFTOVER | file), &[])?;
                    Some(file)
                }
                None => None,
            };
            let what = v.name_set(from.0, from.1, None)?.ok_or(Error::Missing)?;
            v.name_set(to.0, to.1, Some(what))?;
            Ok(old)
        })?;
        if was.is_some() {
            self.forgotten(was);
        }
        Ok(())
    }

    /// Say when a file or directory was last changed.
    pub fn set_time(&mut self, file: u64, when: u64) -> Result<(), Error> {
        self.act(|v| {
            let mut inode = v.inode(file)?;
            inode.changed = when;
            v.set_inode(file, &inode)
        })
    }

    /// What is in a directory, in no particular order.
    pub fn list(&mut self, dir: u64) -> Result<Vec<Name>, Error> {
        let mut out = Vec::new();
        let mut from = (dir, K_NAME);
        while let Some((k, v)) = self.at_least(from)?.filter(|(k, _)| k.0 == dir && k.1 & !PLACE == K_NAME) {
            out.extend(names_in(&v));
            from = (dir, k.1 + 1);
        }
        Ok(out)
    }

    /// Read from a place in a file. How many bytes: fewer only at its end.
    pub fn read_at(&mut self, file: u64, at: u64, out: &mut [u8]) -> Result<usize, Error> {
        let size = self.inode(file)?.size;
        let n = (out.len() as u64).min(size.saturating_sub(at)) as usize;
        if n == 0 {
            return Ok(0);
        }
        let (first, last) = (at / BLOCK as u64, (at + n as u64 - 1) / BLOCK as u64);
        // Read on from what was read before: then more will be wanted.
        let ahead = if first == 0 || self.pages.contains_key(&(file, first - 1)) { 63 } else { 3 };
        let mut missing = false;
        let mut done = 0;
        let mut asked = 0; // (pages up to here are asked for already)
        for page in first..=last {
            let off = if page == first { (at % BLOCK as u64) as usize } else { 0 };
            let len = (BLOCK - off).min(n - done);
            if missing && page < asked && !self.pages.contains_key(&(file, page)) {
                done += len;
                continue;
            }
            match self.page(file, page, ahead.max(last - page)) {
                Ok(Some(data)) => out[done..done + len].copy_from_slice(&data[off..off + len]),
                Ok(None) => out[done..done + len].fill(0),
                Err(Error::Miss) => {
                    missing = true;
                    match self.wants.last() {
                        Some(Want::Pages { file: f, first, sums, .. }) if *f == file && *first == page => asked = page + sums.len() as u64,
                        _ => return Err(Error::Miss), // (a block of the tree first)
                    }
                }
                Err(e) => return Err(e),
            }
            done += len;
        }
        if missing { Err(Error::Miss) } else { Ok(n) }
    }

    /// Write at a place in a file, which grows if need be.
    pub fn write_at(&mut self, file: u64, at: u64, data: &[u8], now: u64) -> Result<(), Error> {
        if data.is_empty() {
            return Ok(());
        }
        let end = at.checked_add(data.len() as u64).filter(|end| end / (BLOCK as u64) < 1 << 40).ok_or(Error::Full)?;
        let old = self.inode(file)?;
        let (first, last) = (at / BLOCK as u64, (end - 1) / BLOCK as u64);
        let new = (first..=last).filter(|p| !self.dirty_pages.contains(&(file, *p))).count() as u64;
        self.check_room(new)?;
        // The pages of which something stays: the first, the last. (Any
        // other is written over completely.)
        let mut kept: [Option<Bytes>; 2] = [None, None];
        for (k, page) in [first, last].into_iter().enumerate() {
            let start = page * BLOCK as u64;
            let whole = at <= start && (end >= start + BLOCK as u64 || end >= old.size);
            if !whole && start < old.size && (k == 0 || last != first) {
                kept[k] = self.page(file, page, 0)?;
            }
        }
        self.act(|v| {
            let mut inode = old;
            if end > inode.size {
                v.counters.bytes += end - inode.size;
                inode.size = end;
            }
            inode.changed = now;
            v.set_inode(file, &inode)
        })?;
        let mut done = 0;
        for page in first..=last {
            let off = if page == first { (at % BLOCK as u64) as usize } else { 0 };
            let len = (BLOCK - off).min(data.len() - done);
            let kept = if page == first { kept[0].take() } else if page == last { kept[1].take() } else { None };
            if kept.is_some() {
                drop(kept); // (it is among the pages, so it can be changed there)
                let writing = {
                    let slot = self.pages.get_mut(&(file, page)).expect("the page was just looked at");
                    Arc::make_mut(&mut slot.data)[off..off + len].copy_from_slice(&data[done..done + len]);
                    slot.data.clone()
                };
                self.set_page(file, page, writing);
            } else {
                let mut fresh = vec![0u8; BLOCK];
                fresh[off..off + len].copy_from_slice(&data[done..done + len]);
                self.set_page(file, page, Arc::new(fresh));
            }
            done += len;
        }
        Ok(())
    }

    /// Make a file longer (with zeros) or shorter. Shortening a big one is
    /// done in steps: true means call it again.
    pub fn truncate(&mut self, file: u64, size: u64, now: u64) -> Result<bool, Error> {
        const STEP: u64 = 64 << 20;
        let old = self.inode(file)?;
        let to = size.max(old.size.saturating_sub(STEP));
        let tail = (to % BLOCK as u64) as usize;
        let last = to / BLOCK as u64;
        let mut cut = None;
        if to < old.size && tail > 0 {
            // (One page out of the margin, so that this works on a full disk.)
            cut = self.page(file, last, 0)?;
        }
        self.act(|v| {
            if to < old.size {
                v.punch(file, last + (tail > 0) as u64, old.size.div_ceil(BLOCK as u64))?;
                if let Some(mut small) = v.get((file, K_SMALL))? {
                    if to < small.len() as u64 {
                        small.truncate(to as usize);
                        if to == 0 { v.del((file, K_SMALL))?; } else { v.put((file, K_SMALL), &small)?; }
                    }
                }
            }
            v.counters.bytes = v.counters.bytes + to - old.size;
            v.set_inode(file, &Inode { size: to, changed: now, ..old })
        })?;
        if to < old.size {
            self.drop_pages(file, last + (tail > 0) as u64);
            if let Some(page) = cut {
                let mut page = page.to_vec();
                page[tail..].fill(0);
                self.set_page(file, last, Arc::new(page));
            }
        }
        Ok(to != size)
    }

    pub fn set_changed(&mut self, file: u64, changed: u64) -> Result<(), Error> {
        self.act(|v| {
            let inode = v.inode(file)?;
            v.set_inode(file, &Inode { changed, ..inode })
        })
    }

    /// Someone has the file open: its contents stay until `close`, even if
    /// it loses its name.
    pub fn open(&mut self, file: u64) {
        *self.open.entry(file).or_insert(0) += 1;
    }

    pub fn close(&mut self, file: u64) {
        if let Some(n) = self.open.get_mut(&file) {
            *n -= 1;
            if *n == 0 {
                self.open.remove(&file);
                self.leftovers = true;
            }
        }
    }

    pub fn opened(&self) -> impl Iterator<Item = (u64, u32)> + '_ {
        self.open.iter().map(|(f, n)| (*f, *n))
    }

    /// The pages of a file that are in memory.
    pub fn pages_of(&self, file: u64) -> Vec<(u64, Bytes)> {
        self.pages.range((file, 0)..=(file, u64::MAX)).map(|(k, s)| (k.1, s.data.clone())).collect()
    }

    /// The disk was repaired: go on with this one. (Files keep their numbers.)
    pub fn replaced_by(&mut self, mut v: Volume) {
        v.open = core::mem::take(&mut self.open);
        v.changes = self.changes + 1;
        v.saved = v.changes;
        *self = v;
    }

    /// Free some of what files that have lost their name had. True: there is
    /// more to do.
    fn reap(&mut self) -> Result<bool, Error> {
        if !self.leftovers {
            return Ok(false);
        }
        let mut from = (0, K_LEFTOVER);
        while let Some((key, _)) = self.at_least(from)?.filter(|(k, _)| k.0 == 0 && k.1 & !PLACE == K_LEFTOVER) {
            let file = key.1 & PLACE;
            from = (0, key.1 + 1);
            if self.open.contains_key(&file) {
                continue;
            }
            self.change(|v| {
                for _ in 0..16 {
                    let Some((k, value)) = v.at_least((file, 0))?.filter(|(k, _)| k.0 == file) else {
                        v.del(key)?;
                        return Ok(());
                    };
                    match k.1 & !PLACE {
                        K_NAME => {
                            for n in names_in(&value) {
                                v.put((0, K_LEFTOVER | n.file), &[])?;
                            }
                        }
                        K_EXTENT => {
                            let n = u32_at(&value, 8) as u64;
                            v.free_run(u64_at(&value, 0), n)?;
                        }
                        // The inode goes last (its key is the first).
                        K_INODE => {
                            if let Some((next, more)) = v.at_least((file, K_INODE + 1))?.filter(|(k, _)| k.0 == file) {
                                match next.1 & !PLACE {
                                    K_NAME => {
                                        for n in names_in(&more) {
                                            v.put((0, K_LEFTOVER | n.file), &[])?;
                                        }
                                    }
                                    K_EXTENT => v.free_run(u64_at(&more, 0), u32_at(&more, 8) as u64)?,
                                    _ => {}
                                }
                                v.del(next)?;
                                continue;
                            }
                            if let Some(inode) = Inode::decode(&value).filter(|i| i.kind == FILE) {
                                v.counters.files -= 1;
                                v.counters.bytes -= inode.size;
                            }
                        }
                        _ => {}
                    }
                    v.del(k)?;
                }
                Ok(())
            })?;
            self.drop_pages(file, 0);
            return Ok(true);
        }
        self.leftovers = false;
        Ok(false)
    }

    /// Without a disk there are no saves: free what deleted files had.
    pub fn tidy(&mut self) {
        while !self.device && self.reap() == Ok(true) {}
    }

    // ---------------------------------------------------------------- saving

    pub fn has_changes(&self) -> bool {
        !self.dirty_nodes.is_empty() || !self.dirty_pages.is_empty() || !matches!(self.stage, Stage::Idle)
    }

    pub fn dirty_bytes(&self) -> u64 {
        ((self.dirty_nodes.len() + self.dirty_pages.len()) * BLOCK) as u64
    }

    /// (bytes in files, files)
    pub fn usage(&self) -> (u64, u64) {
        (self.counters.bytes, self.counters.files)
    }

    pub fn used_blocks(&self) -> u64 {
        self.blocks.saturating_sub(self.counters.free)
    }

    /// Blocks that no file can ever have: the log, the bitmaps.
    pub fn overhead(&self) -> u64 {
        let log = if self.log_at == LOG_AT { 0 } else { self.log_len };
        self.root + self.blocks.div_ceil(GROUP) + log
    }

    pub fn saves(&self) -> u64 {
        self.seq
    }

    /// Give up to `most` changed pages places on the disk. True: the tree
    /// has changed so much that it has to be saved before more can be.
    fn place(&mut self, most: usize, batch: &mut Batch, pages: &mut Vec<Key>) -> Result<bool, Error> {
        while pages.len() < most {
            let Some(&(file, first)) = self.dirty_pages.iter().next() else { break };
            if self.dirty_nodes.len() as u64 + 40 >= self.log_room() * 3 / 4 {
                return Ok(true);
            }
            let mut n = 1;
            while n < EXTENT_MOST && self.dirty_pages.contains(&(file, first + n)) {
                n += 1;
            }
            let size = self.inode(file)?.size;
            let data: Vec<Bytes> = (0..n).map(|i| self.pages[&(file, first + i)].data.clone()).collect();
            let small = first == 0 && size <= SMALL;
            let hint = self.hint;
            let (start, n) = self.change(|v| {
                if small {
                    v.punch(file, 0, 1)?;
                    if size == 0 { v.del((file, K_SMALL))?; } else { v.put((file, K_SMALL), &data[0][..size as usize])?; }
                    return Ok((0, 1));
                }
                // After the page before it, so that reading on is quick.
                let near = match if first > 0 { v.extent_at_most(file, first - 1)? } else { None } {
                    Some((_, e)) => u64_at(&e, 0) + u32_at(&e, 8) as u64,
                    None => hint,
                };
                let (start, n) = v.alloc_run(n, near)?;
                let sums: Vec<u32> = data[..n as usize].iter().map(|d| crc32c(d)).collect();
                if first == 0 {
                    v.del((file, K_SMALL))?;
                }
                v.map(file, first, start, &sums)?;
                Ok((start, n))
            })?;
            for i in 0..n {
                let key = (file, first + i);
                self.dirty_pages.remove(&key);
                let slot = self.pages.get_mut(&key).unwrap();
                slot.dirty = false;
                slot.writing = start != 0;
                if start != 0 {
                    pages.push(key);
                }
            }
            if start != 0 {
                self.hint = start + n;
                batch.push((start, data.into_iter().take(n as usize).collect()));
            }
        }
        Ok(false)
    }

    fn next_step(&mut self, closing: bool) -> Result<Step, Error> {
        match &self.stage {
            Stage::Data(batch, _, frozen) => {
                self.unflushed |= !batch.is_empty();
                return Ok(Step::Data(batch.clone(), frozen.is_some() && self.unflushed));
            }
            Stage::Log(frozen) => return Ok(Step::Log(frozen.clone())),
            Stage::Home(frozen) => return Ok(Step::Home(frozen.clone())),
            Stage::Idle => {}
        }
        if (self.dirty_nodes.len() as u64) < self.log_room() / 2 && self.reap()? {
            return Ok(Step::Again);
        }
        let mut batch = Vec::new();
        let mut pages = Vec::new();
        // Many pages are done some at a time, for all of this is under the
        // lock; the last of them together with the tree, so that no file is
        // saved without its contents.
        let few = 256;
        let some = self.dirty_pages.len() > few;
        let result = self.place(if some { few } else { usize::MAX }, &mut batch, &mut pages);
        let full = match result {
            Ok(full) => full,
            Err(e) if batch.is_empty() => return Err(e),
            Err(_) => {
                // (What was done so far is written, then on it goes.)
                self.stage = Stage::Data(Arc::new(batch), pages, None);
                return Ok(Step::Again);
            }
        };
        if some && !full {
            self.stage = Stage::Data(Arc::new(batch), pages, None);
            return Ok(Step::Again);
        }
        if self.dirty_nodes.is_empty() && (!closing || self.clean) {
            self.hurry = false;
            self.saved = self.changes;
            return Ok(Step::Nothing);
        }
        self.seq += 1;
        self.clean = closing;
        for number in [1, 2] {
            let b = self.super_block(number, closing);
            self.nodes.insert(number, Slot { data: Arc::new(b), dirty: true, writing: false, used: false });
            self.dirty_nodes.insert(number);
        }
        let mut nodes = Vec::new();
        for number in core::mem::take(&mut self.dirty_nodes) {
            let slot = self.nodes.get_mut(&number).unwrap();
            let data: &mut Vec<u8> = Arc::make_mut(&mut slot.data);
            seal(data, self.seq);
            slot.dirty = false;
            slot.writing = true;
            nodes.push((number, slot.data.clone()));
        }
        self.releasing = core::mem::take(&mut self.held);
        self.releasing_count = core::mem::take(&mut self.held_count);
        self.hurry = false;
        let changes = if full { self.saved } else { self.changes };
        let frozen = {
            let old = self.old_log.take();
            Arc::new(Frozen { seq: self.seq, log_at: old.map_or(self.log_at, |o| o.0), log_moves: old.is_some(), nodes, changes })
        };
        self.stage = Stage::Data(Arc::new(batch), pages, Some(frozen));
        Ok(Step::Again)
    }

    fn step_done(&mut self) {
        match core::mem::replace(&mut self.stage, Stage::Idle) {
            Stage::Idle => {}
            Stage::Data(_, pages, frozen) => {
                for key in pages {
                    if let Some(slot) = self.pages.get_mut(&key) {
                        slot.writing = false;
                    }
                }
                if let Some(frozen) = frozen {
                    self.unflushed = false;
                    self.stage = Stage::Log(frozen);
                }
            }
            Stage::Log(frozen) => self.stage = Stage::Home(frozen),
            Stage::Home(frozen) => {
                for (number, _) in &frozen.nodes {
                    if let Some(slot) = self.nodes.get_mut(number) {
                        slot.writing = false;
                    }
                }
                self.releasing.clear();
                self.releasing_count = 0;
                self.saved = self.saved.max(frozen.changes);
            }
        }
    }

    // ---------------------------------------------------------------- what is kept in memory

    pub fn cached_bytes(&self) -> u64 {
        ((self.nodes.len() + self.pages.len()) * (BLOCK + 128)) as u64
    }

    /// Forget blocks not used for a while until at most `most` bytes are
    /// kept (or all are needed).
    pub fn shrink(&mut self, most: u64) {
        let mut turns = 2 * self.pages.len() + 1;
        while self.cached_bytes() > most && turns > 0 && !self.pages.is_empty() {
            turns -= 1;
            let next = self.pages.range_mut(self.page_cursor..).next();
            let Some((&key, slot)) = next else {
                self.page_cursor = (0, 0);
                continue;
            };
            self.page_cursor = (key.0, key.1 + 1);
            if slot.dirty || slot.writing {
                continue;
            }
            if core::mem::take(&mut slot.used) {
                continue;
            }
            self.pages.remove(&key);
        }
        if !self.device {
            return;
        }
        let mut turns = 2 * self.nodes.len() + 1;
        while self.cached_bytes() > most && turns > 0 {
            turns -= 1;
            let next = self.nodes.range_mut(self.node_cursor..).next();
            let Some((&key, slot)) = next else {
                self.node_cursor = 0;
                continue;
            };
            self.node_cursor = key + 1;
            if slot.dirty || slot.writing || core::mem::take(&mut slot.used) {
                continue;
            }
            self.nodes.remove(&key);
        }
    }

    fn arrived(&mut self, want: &Want, data: Option<Vec<u8>>) {
        match want {
            Want::Block(number) => {
                if self.nodes.contains_key(number) {
                    return;
                }
                let kind = if *number == self.map0 || *number % GROUP == 0 { BITMAP } else { NODE };
                match data.filter(|b| block_ok(b, kind, *number) && (kind == BITMAP || node_sound(b))) {
                    Some(b) => {
                        self.nodes.insert(*number, Slot { data: Arc::new(b), dirty: false, writing: false, used: true });
                    }
                    None => {
                        self.bad.insert((0, *number));
                    }
                }
            }
            Want::Pages { file, first, block, sums } => {
                for (i, &sum) in sums.iter().enumerate() {
                    let key = (*file, first + i as u64);
                    if self.pages.contains_key(&key) {
                        continue;
                    }
                    // Is it still that page? (The file may have changed.)
                    let still = match self.extent_at_most(key.0, key.1) {
                        Ok(Some((f, v))) => key.1 < f + u32_at(&v, 8) as u64 && u64_at(&v, 0) + (key.1 - f) == block + i as u64,
                        _ => false,
                    };
                    if !still {
                        continue;
                    }
                    let part = data.as_ref().map(|d| &d[i * BLOCK..(i + 1) * BLOCK]).filter(|d| crc32c(d) == sum);
                    if let Some(part) = part {
                        self.pages.insert(key, Slot { data: Arc::new(part.to_vec()), dirty: false, writing: false, used: true });
                    } else if i == 0 || data.is_some() {
                        self.bad.insert(key);
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------- with the disk

/// Does something with the volume, holding its lock.
pub type With<'a> = &'a mut dyn FnMut(&mut dyn FnMut(&mut Volume));

/// Read what is wanted. True if there was something.
pub fn serve(device: &mut dyn BlockDevice, with: With) -> bool {
    let mut wants = Vec::new();
    with(&mut |v| wants = core::mem::take(&mut v.wants));
    for want in &wants {
        let (block, n) = match want {
            Want::Block(b) => (*b, 1),
            Want::Pages { block, sums, .. } => (*block, sums.len()),
        };
        let mut data = vec![0u8; n * BLOCK];
        let mut data = device.read(block * PER_BLOCK, &mut data).then(|| core::mem::take(&mut data));
        with(&mut |v| v.arrived(want, data.take()));
    }
    !wants.is_empty()
}

/// Save all changes. On an error (the drive's) nothing is lost: call it
/// again to go on. `closing`: the disk is not going to be used after this.
pub fn commit(device: &mut dyn BlockDevice, with: With, closing: bool) -> Result<(), &'static str> {
    const FAILED: &str = "the disk could not be written";
    let mut turns = 0;
    let mut mended = false;
    loop {
        let mut step = Ok(Step::Nothing);
        with(&mut |v| step = v.next_step(closing));
        match step {
            Ok(Step::Nothing) => return Ok(()),
            Ok(Step::Again) => continue,
            Err(Error::Miss) => {
                if !serve(device, with) {
                    return Err("the disk could not be read");
                }
                continue;
            }
            Err(Error::Full) => return Err("the disk is full"),
            Err(Error::Damaged) if !mended && mend_bitmaps(device, with) => {
                mended = true;
                continue;
            }
            Err(_) => return Err("the disk is damaged"),
            Ok(Step::Data(batch, flush)) => {
                for (start, pages) in batch.iter() {
                    if !write_run(device, *start, pages.iter().map(|p| &p[..])) {
                        return Err(FAILED);
                    }
                }
                if flush && !device.flush() {
                    return Err(FAILED);
                }
            }
            Ok(Step::Log(frozen)) => {
                if !write_log(device, &frozen) || !device.flush() {
                    return Err(FAILED);
                }
            }
            Ok(Step::Home(frozen)) => {
                // When the log moves, the super blocks (the first two) must
                // not say so before all else is where it belongs.
                let mut i = if frozen.log_moves { 2 } else { 0 };
                while i < frozen.nodes.len() {
                    let mut n = 1;
                    while i + n < frozen.nodes.len() && frozen.nodes[i + n].0 == frozen.nodes[i].0 + n as u64 {
                        n += 1;
                    }
                    if !write_run(device, frozen.nodes[i].0, frozen.nodes[i..i + n].iter().map(|(_, b)| &b[..])) {
                        return Err(FAILED);
                    }
                    i += n;
                }
                if !device.flush() {
                    return Err(FAILED);
                }
                if frozen.log_moves {
                    for (number, b) in &frozen.nodes[..2] {
                        if !write_hard(device, number * PER_BLOCK, b) || !device.flush() {
                            return Err(FAILED);
                        }
                    }
                }
                with(&mut |v| v.step_done());
                // Leftovers and changed pages that did not fit into this one.
                let mut more = false;
                with(&mut |v| more = closing && v.has_changes() || v.leftovers && v.open.is_empty() || v.hurry);
                turns += 1;
                if !more || turns > 1000 {
                    return Ok(());
                }
                continue;
            }
        }
        with(&mut |v| v.step_done());
    }
}

/// The bitmaps only repeat what the tree says: if some are damaged and the
/// tree is not, make them anew. Between two saves, when the tree on the disk
/// is the one of the last save. (Nothing can have been taken or given back
/// since in a group whose bitmap could not be read; one that was changed
/// stays in memory.) True if there was something to mend.
fn mend_bitmaps(device: &mut dyn BlockDevice, with: With) -> bool {
    let report = check(device, false, false);
    if report.bitmaps.is_empty() || report.count != report.bitmaps.len() as u64 {
        return false;
    }
    with(&mut |v| {
        for (number, map) in &report.bitmaps {
            v.bad.remove(&(0, *number));
            if !v.nodes.contains_key(number) {
                v.nodes.insert(*number, Slot { data: Arc::new(map.clone()), dirty: true, writing: false, used: true });
                v.dirty_nodes.insert(*number);
                v.mended += 1;
            }
        }
    });
    true
}

/// A drive may refuse once and do it the next time.
fn write_hard(device: &mut dyn BlockDevice, lba: u64, data: &[u8]) -> bool {
    (0..3).any(|_| device.write(lba, data))
}

/// Write blocks that lie next to each other, in pieces of up to 256 KiB.
fn write_run<'a>(device: &mut dyn BlockDevice, start: u64, blocks: impl Iterator<Item = &'a [u8]>) -> bool {
    let mut buffer: Vec<u8> = Vec::new();
    let mut at = start;
    for b in blocks {
        if buffer.capacity() == 0 {
            buffer.reserve_exact(64 * BLOCK);
        }
        buffer.extend_from_slice(b);
        if buffer.len() == 64 * BLOCK {
            if !write_hard(device, at * PER_BLOCK, &buffer) {
                return false;
            }
            at += 64;
            buffer.clear();
        }
    }
    buffer.is_empty() || write_hard(device, at * PER_BLOCK, &buffer)
}

fn write_log(device: &mut dyn BlockDevice, frozen: &Frozen) -> bool {
    let n = frozen.nodes.len();
    let lists: Vec<Vec<u8>> = frozen
        .nodes
        .chunks(LOG_LIST)
        .enumerate()
        .map(|(i, part)| {
            let mut b = fresh(LOG, frozen.log_at + i as u64);
            put32(&mut b, 24, n as u32);
            for (k, (number, _)) in part.iter().enumerate() {
                put64(&mut b, HEAD + k * 8, *number);
            }
            seal(&mut b, frozen.seq);
            b
        })
        .collect();
    write_run(device, frozen.log_at, lists.iter().map(|b| &b[..]).chain(frozen.nodes.iter().map(|(_, b)| &b[..])))
}

fn read_block(device: &mut dyn BlockDevice, number: u64) -> Option<Vec<u8>> {
    let mut b = vec![0u8; BLOCK];
    device.read(number * PER_BLOCK, &mut b).then_some(b)
}

/// If the log holds a complete save, do its last step (again).
fn replay(device: &mut dyn BlockDevice, v: &Volume) -> bool {
    let (log_at, log_len, blocks) = (v.log_at, v.log_len, v.blocks);
    let Some(first) = read_block(device, log_at).filter(|b| block_ok(b, LOG, log_at)) else { return false };
    let (n, seq) = (u32_at(&first, 24) as usize, u64_at(&first, 16));
    let lists = n.div_ceil(LOG_LIST);
    if n == 0 || (lists + n) as u64 > log_len {
        return false;
    }
    let mut numbers = Vec::new();
    for i in 0..lists {
        let at = log_at + i as u64;
        let Some(b) = read_block(device, at).filter(|b| block_ok(b, LOG, at) && u64_at(b, 16) == seq) else { return false };
        numbers.extend((0..LOG_LIST.min(n - i * LOG_LIST)).map(|k| u64_at(&b, HEAD + k * 8)));
    }
    let copies = log_at + lists as u64;
    let good = |b: &[u8], number: u64| u64_at(b, 8) == number && u64_at(b, 16) == seq && u32_at(b, 4) == block_crc(b);
    for (i, &number) in numbers.iter().enumerate() {
        if number == 0 || number >= blocks || !read_block(device, copies + i as u64).is_some_and(|b| good(&b, number)) {
            return false;
        }
    }
    for (i, &number) in numbers.iter().enumerate() {
        let Some(b) = read_block(device, copies + i as u64) else { return false };
        if !device.write(number * PER_BLOCK, &b) {
            return false;
        }
    }
    device.flush()
}

/// Make a new, empty filesystem on the first `blocks` blocks. (Without the
/// signature: see `sign`.)
pub fn make(device: &mut dyn BlockDevice, blocks: u64, id: u64) -> Result<(), &'static str> {
    if blocks < 256 || blocks * PER_BLOCK > device.sectors() {
        return Err("the disk is too small");
    }
    let mut v = Volume::empty(blocks, (blocks / 16).clamp(64, 4096), true);
    v.id = id;
    // An old log must not come back to life.
    let mut ok = device.write(LOG_AT * PER_BLOCK, &vec![0u8; BLOCK]);
    for (number, mut b) in v.first_blocks(false) {
        seal(&mut b, 0);
        ok = ok && device.write(number * PER_BLOCK, &b);
    }
    if ok && device.flush() { Ok(()) } else { Err("the disk could not be written") }
}

/// Put the signature on the disk: from now on it is one with RDXFS.
pub fn sign(device: &mut dyn BlockDevice) -> bool {
    let mut first = vec![0u8; SECTOR];
    if !device.read(0, &mut first) {
        return false;
    }
    first[..8].copy_from_slice(SIGNATURE);
    device.write(0, &first) && device.flush()
}

fn read_super(device: &mut dyn BlockDevice) -> Option<Vec<u8>> {
    let mut best: Option<Vec<u8>> = None;
    for number in [1, 2] {
        if let Some(b) = read_block(device, number).filter(|b| block_ok(b, SUPER, number)) {
            if best.as_ref().map_or(true, |o| u64_at(&b, 16) > u64_at(o, 16)) {
                best = Some(b);
            }
        }
    }
    best
}

/// Open the filesystem on a disk (whatever its signature says).
pub fn mount(device: &mut dyn BlockDevice) -> Result<Volume, &'static str> {
    const SUPERS: &str = "neither of its super blocks can be read";
    const SENSE: &str = "its super block makes no sense";
    let b = read_super(device).ok_or(SUPERS)?;
    if u64_at(&b, HEAD) != 1 {
        return Err("it was made by a newer RDX");
    }
    let mut v = Volume::described(&b).ok_or(SENSE)?;
    if v.blocks * PER_BLOCK > device.sectors() {
        return Err("the disk is smaller than what is on it");
    }
    if replay(device, &v) {
        v = read_super(device).and_then(|b| Volume::described(&b)).ok_or(SENSE)?;
    }
    Ok(v)
}

/// Do something to the volume, reading what it needs and saving when it
/// has to.
pub fn insist<T>(device: &mut dyn BlockDevice, v: &mut Volume, mut f: impl FnMut(&mut Volume) -> Result<T, Error>) -> Result<T, Error> {
    loop {
        match f(v) {
            Err(Error::Miss) if serve(device, &mut |g| g(v)) => {}
            Err(Error::Busy) if (v.has_changes() || v.hurry) && commit(device, &mut |g| g(v), false).is_ok() => {}
            other => return other,
        }
    }
}

/// The disk has become larger: use all of it. How many blocks were added.
pub fn grow(device: &mut dyn BlockDevice, v: &mut Volume) -> Result<u64, &'static str> {
    let (old, new) = (v.blocks, device.sectors() / PER_BLOCK);
    if new <= old {
        return Ok(0);
    }
    let last = (old - 1) / GROUP;
    // What the last group does not have yet counts as used in its bitmap.
    let added = ((last + 1) * GROUP).min(new) - old;
    let number = v.map_block(last);
    if insist(device, v, |v| v.node(number)).is_err() {
        return Err("a bitmap is damaged");
    }
    // The bitmaps of the new groups, first: nobody knows of them yet.
    v.blocks = new;
    let mut free = added;
    let mut ok = true;
    let mut groups = Vec::new();
    for g in last + 1..new.div_ceil(GROUP) {
        let (mut b, n) = v.first_bitmap(g);
        seal(&mut b, 0);
        ok = ok && device.write(v.map_block(g) * PER_BLOCK, &b);
        free += n;
        groups.push(Some(n as u32));
    }
    if !ok || !device.flush() {
        v.blocks = old;
        return Err("the disk could not be written");
    }
    v.group_free.extend(groups);
    if v.change(|v| if added > 0 { v.mark(old, added, false) } else { Ok(()) }).is_err() {
        return Err("a bitmap is damaged");
    }
    v.counters.free += free - added;
    v.held.clear(); // (nothing was there that a power cut could need)
    v.held_count = 0;
    // A larger disk gets a longer log, so that more can be saved at once.
    let mut log = (0, 0);
    let want = (new / 16).clamp(64, 4096);
    if want >= 2 * v.log_len {
        if let Ok(run) = insist(device, v, |v| v.change(|v| v.alloc_run(want, old))) {
            if run.1 >= 2 * v.log_len {
                log = run;
            } else if v.change(|v| v.free_run(run.0, run.1)).is_err() {
                return Err("a bitmap is damaged");
            }
        }
    }
    if v.dirty_nodes.is_empty() {
        let b = v.super_block(1, false); // (so that there is something to save)
        v.nodes.insert(1, Slot { data: Arc::new(b), dirty: true, writing: false, used: false });
        v.dirty_nodes.insert(1);
    }
    if log.1 > 0 {
        if !device.write(log.0 * PER_BLOCK, &vec![0u8; BLOCK]) || !device.flush() {
            return Err("the disk could not be written");
        }
        let old = (v.log_at, v.log_len);
        if old.0 != LOG_AT && insist(device, v, |v| v.change(|v| v.free_run(old.0, old.1))).is_err() {
            return Err("a bitmap is damaged");
        }
        v.old_log = Some(old);
        (v.log_at, v.log_len) = log;
    }
    commit(device, &mut |f| f(v), false)?;
    Ok(new - old)
}

// ---------------------------------------------------------------- checking

#[derive(Default)]
pub struct Report {
    /// What is wrong, in words (the first 50), and how many things are.
    pub problems: Vec<String>,
    pub count: u64,
    pub files: u64,
    pub dirs: u64,
    pub links: u64,
    pub used: u64,
    /// What the damaged bitmaps should be.
    bitmaps: Vec<(u64, Vec<u8>)>,
    /// Every item that could be read.
    items: Vec<(Key, Vec<u8>)>,
    /// Every block of the tree that could be read.
    tree: Vec<u64>,
}

impl Report {
    fn say(&mut self, what: String) {
        self.count += 1;
        if self.problems.len() < 50 {
            self.problems.push(what);
        }
    }
}

/// Look through everything on the disk (after a save, with nothing changed
/// since). `contents`: read the files' contents too. The items of the tree
/// are kept in the report if `keep`.
pub fn check(device: &mut dyn BlockDevice, contents: bool, keep: bool) -> Report {
    let mut r = Report::default();
    let Some(sb) = read_super(device) else {
        r.say(String::from("neither super block can be read"));
        return r;
    };
    let Some(v) = Volume::described(&sb) else {
        r.say(String::from("the super block makes no sense"));
        return r;
    };
    let field = |i: usize| u64_at(&sb, HEAD + i * 8);
    let mut used = vec![0u8; (v.blocks as usize).div_ceil(8)];
    let mut take = |r: &mut Report, start: u64, n: u64, whose: &str| {
        for b in start..start + n {
            if b >= v.blocks {
                r.say(format!("{} has block {}, which the disk does not have", whose, b));
                return false;
            }
            if used[b as usize / 8] >> (b % 8) & 1 != 0 {
                r.say(format!("block {} is used twice, once by {}", b, whose));
                return false;
            }
            used[b as usize / 8] |= 1 << (b % 8);
        }
        true
    };
    take(&mut r, 0, v.root, "the filesystem");
    for g in 1..v.blocks.div_ceil(GROUP) {
        take(&mut r, g * GROUP, 1, "a bitmap");
    }
    if v.log_at != LOG_AT {
        take(&mut r, v.log_at, v.log_len, "the log");
    }

    // The tree, leaf by leaf from the left.
    struct Seen {
        inode: Option<Inode>,
        names: u32,
        pages: u64,
        leftover: bool,
    }
    let mut files: BTreeMap<u64, Seen> = BTreeMap::new();
    let mut names: Vec<(u64, String, u64, u8)> = Vec::new();
    let mut last: Option<Key> = None;
    let mut todo: VecDeque<(u64, Option<usize>, bool)> = VecDeque::new();
    todo.push_back((v.root, None, false));
    while let Some((number, expected, checked)) = todo.pop_front() {
        if !checked && !take(&mut r, number, 1, "the tree") {
            continue;
        }
        let Some(n) = read_block(device, number).filter(|b| block_ok(b, NODE, number) && node_sound(b)) else {
            r.say(format!("block {} of the tree is damaged", number));
            continue;
        };
        if keep {
            r.tree.push(number);
        }
        if expected.is_some_and(|l| l != level(&n)) {
            r.say(format!("block {} of the tree is on the wrong level", number));
            continue;
        }
        if level(&n) > 0 {
            for i in (0..count(&n)).rev() {
                todo.push_front((child_at(&n, i), Some(level(&n) - 1), false));
            }
            continue;
        }
        for (key, value) in node_items(&n) {
            if last.is_some_and(|l| l >= key) {
                r.say(format!("the tree is out of order in block {}", number));
                continue;
            }
            last = Some(key);
            let seen = files.entry(if key.0 == 0 { key.1 & PLACE } else { key.0 }).or_insert(Seen { inode: None, names: 0, pages: 0, leftover: false });
            let mut good = true;
            match key.1 & !PLACE {
                K_INODE => {
                    seen.inode = Inode::decode(&value);
                    good = seen.inode.is_some();
                }
                K_NAME => names.extend(names_in(&value).into_iter().map(|n| (key.0, n.name, n.file, n.kind))),
                K_EXTENT => {
                    let n = if value.len() >= 12 { u32_at(&value, 8) as u64 } else { 0 };
                    good = n > 0 && value.len() as u64 == 12 + 4 * n;
                    if good {
                        let (first, start) = (key.1 & PLACE, u64_at(&value, 0));
                        if first < seen.pages {
                            r.say(format!("file {} has two places for page {}", key.0, first));
                        }
                        seen.pages = first + n;
                        good = take(&mut r, start, n, &format!("file {}", key.0));
                        if good && contents {
                            let mut data = vec![0u8; n as usize * BLOCK];
                            let read = device.read(start * PER_BLOCK, &mut data);
                            for i in 0..n as usize {
                                if !read || crc32c(&data[i * BLOCK..(i + 1) * BLOCK]) != u32_at(&value, 12 + 4 * i) {
                                    r.say(format!("page {} of file {} is damaged", first + i as u64, key.0));
                                }
                            }
                        }
                    }
                }
                K_SMALL => {}
                K_LEFTOVER => seen.leftover = true,
                _ => good = false,
            }
            if !good {
                r.say(format!("an item of file {} is not usable", key.0));
            } else if keep {
                r.items.push((key, value));
            }
        }
    }

    // Names and files belong together.
    for (dir, name, file, kind) in &names {
        let dir_ok = files.get(dir).is_some_and(|d| d.inode.is_some_and(|i| i.kind == DIR));
        match files.get_mut(file) {
            Some(Seen { inode: Some(inode), names, .. }) if inode.kind == *kind && dir_ok => {
                *names += 1;
                if *names > 1 {
                    r.say(format!("file {} has more than one name (\"{}\")", file, name));
                }
            }
            _ => r.say(format!("\"{}\" is the name of nothing", name)),
        }
    }
    let mut bytes = 0;
    for (file, seen) in &files {
        let Some(inode) = seen.inode else {
            r.say(format!("there are parts of a file {} that does not exist", file));
            continue;
        };
        if inode.kind == FILE {
            r.files += 1;
            bytes += inode.size;
        } else if inode.kind == DIR {
            r.dirs += 1;
        } else {
            r.links += 1;
        }
        if seen.names == 0 && !seen.leftover && *file != ROOT {
            // (What was in a deleted directory is noted when that is freed.)
            r.say(format!("file {} has lost its name", file));
        }
        if seen.pages > inode.size.div_ceil(BLOCK as u64) {
            r.say(format!("file {} has contents past its end", file));
        }
    }
    if !files.contains_key(&ROOT) {
        r.say(String::from("there is no root directory"));
    }
    if r.files != field(7) || bytes != field(8) {
        r.say(format!("{} files with {} bytes were counted, not {} with {}", field(7), field(8), r.files, bytes));
    }

    // The bitmaps say the same.
    let mut free = 0;
    let mut wrong = 0u64;
    for g in 0..v.blocks.div_ceil(GROUP) {
        let number = v.map_block(g);
        let map = read_block(device, number).filter(|b| block_ok(b, BITMAP, number));
        let mut right = fresh(BITMAP, number);
        let mut here = 0;
        for i in 0..GROUP {
            let b = g * GROUP + i;
            let is = b >= v.blocks || used[b as usize / 8] >> (b % 8) & 1 != 0;
            here += !is as u64;
            if is {
                right[HEAD + (i / 8) as usize] |= 1 << (i % 8);
            }
            if let Some(map) = &map {
                wrong += (is != (map[HEAD + (i / 8) as usize] >> (i % 8) & 1 != 0)) as u64;
            }
        }
        free += here;
        if map.is_none() {
            r.say(format!("bitmap {} is damaged", g));
            put32(&mut right, 28, here as u32);
            r.bitmaps.push((number, right));
        }
    }
    r.used = v.blocks - free;
    if wrong > 0 {
        r.say(format!("{} blocks are wrong in the bitmaps", wrong));
    }
    if free != field(5) {
        r.say(format!("{} blocks are free, not {}", free, field(5)));
    }
    r
}

/// Put a damaged filesystem in order: everything that can be read is put
/// into a new tree, which takes the old one's place in one save.
pub fn repair(device: &mut dyn BlockDevice) -> Result<Volume, &'static str> {
    let report = check(device, false, true);
    let mut items = report.items;
    let sb = read_super(device).ok_or("neither of its super blocks can be read")?;
    let mut v = Volume::described(&sb).ok_or("its super block makes no sense")?;
    let first = v.first_blocks(true);
    v.counters.next = u64_at(&sb, HEAD + 48).max(items.iter().map(|(k, _)| k.0.max(if k.0 == 0 { k.1 & PLACE } else { 0 })).max().unwrap_or(1) + 1);
    for (number, data) in first {
        v.dirty_nodes.insert(number);
        v.nodes.insert(number, Slot { data: Arc::new(data), dirty: true, writing: false, used: true });
    }
    // Which files there are, and which names mean one of them.
    let mut kinds: BTreeMap<u64, Inode> = items.iter().filter(|(k, _)| k.1 == K_INODE).filter_map(|(k, b)| Some((k.0, Inode::decode(b)?))).collect();
    kinds.insert(ROOT, kinds.get(&ROOT).copied().filter(|i| i.kind == DIR).unwrap_or(Inode::new(DIR, 0, (0, 0))));
    let leftover: BTreeSet<u64> = items.iter().filter(|(k, _)| k.0 == 0).map(|(k, _)| k.1 & PLACE).collect();
    let mut named: BTreeSet<u64> = BTreeSet::new();
    let mut pages: BTreeMap<u64, u64> = BTreeMap::new();
    for (key, value) in items.iter_mut() {
        if key.1 & !PLACE == K_NAME {
            let mut names = names_in(value);
            names.retain(|n| {
                kinds.get(&key.0).is_some_and(|d| d.kind == DIR) && kinds.get(&n.file).is_some_and(|i| i.kind == n.kind) && n.file != ROOT && !leftover.contains(&n.file) && named.insert(n.file)
            });
            *value = names_out(&names);
        } else if key.1 & !PLACE == K_EXTENT {
            pages.insert(key.0, (key.1 & PLACE) + u32_at(value, 8) as u64);
        }
    }
    const BAD: &str = "it is too damaged to be repaired";
    let run = |v: &mut Volume, f: &mut dyn FnMut(&mut Volume) -> Result<(), Error>| v.change(|v| f(v)).map_err(|_| BAD);
    // The blocks first: the new tree must not get any of the files', nor
    // any of the old tree's as long as that is the one that counts.
    if v.log_at != LOG_AT {
        let (at, n) = (v.log_at, v.log_len);
        run(&mut v, &mut |v| v.mark(at, n, true))?;
    }
    let old: Vec<u64> = report.tree.into_iter().filter(|b| *b != v.root).collect();
    for b in &old {
        run(&mut v, &mut |v| v.mark(*b, 1, true))?;
    }
    for (key, value) in &items {
        if key.1 & !PLACE == K_EXTENT && kinds.contains_key(&key.0) {
            run(&mut v, &mut |v| v.mark(u64_at(value, 0), u32_at(value, 8) as u64, true))?;
        }
    }
    for (file, inode) in &kinds {
        let mut inode = *inode;
        if inode.kind == FILE {
            // (A file does not end before its last page.)
            inode.size = inode.size.max(pages.get(file).map_or(0, |p| (p - 1) * BLOCK as u64 + 1));
            v.counters.files += 1;
            v.counters.bytes += inode.size;
        }
        run(&mut v, &mut |v| v.set_inode(*file, &inode))?;
    }
    for (key, value) in &items {
        let owner = if key.0 == 0 { key.1 & PLACE } else { key.0 };
        if key.1 != K_INODE && kinds.contains_key(&owner) && !(value.is_empty() && key.0 != 0) {
            run(&mut v, &mut |v| v.put(*key, value))?;
        }
    }
    // Files nobody knows the name of.
    let lost: Vec<(u64, u8)> = kinds.iter().filter(|(f, _)| **f != ROOT && !named.contains(f) && !leftover.contains(f)).map(|(f, i)| (*f, i.kind)).collect();
    if !lost.is_empty() {
        let mut place = 0;
        run(&mut v, &mut |v| {
            place = match v.find(ROOT, "lost+found")? {
                Some((dir, DIR)) => dir,
                _ => {
                    let dir = v.new_inode(Inode::new(DIR, 0, (0, 0)))?;
                    v.name_set(ROOT, "lost+found", Some((dir, DIR)))?;
                    dir
                }
            };
            Ok(())
        })?;
        for (file, kind) in lost {
            run(&mut v, &mut |v| v.name_set(place, &format!("file-{}", file), Some((file, kind))).map(|_| ()))?;
        }
    }
    for b in &old {
        run(&mut v, &mut |v| v.free_run(*b, 1))?;
    }
    // Nobody knows of the new tree yet, so it can be written right away; only
    // its root, the bitmaps and the super blocks change over in one save.
    let new: Vec<u64> = v.dirty_nodes.iter().copied().filter(|b| *b != v.root && *b != v.map0 && *b % GROUP != 0).collect();
    let seq = v.seq + 1;
    for number in new {
        let slot = v.nodes.get_mut(&number).unwrap();
        let data: &mut Vec<u8> = Arc::make_mut(&mut slot.data);
        seal(data, seq);
        slot.dirty = false;
        if !write_hard(device, number * PER_BLOCK, data) {
            return Err("the disk could not be written");
        }
        v.dirty_nodes.remove(&number);
    }
    if !device.flush() {
        return Err("the disk could not be written");
    }
    if v.dirty_nodes.len() as u64 + 2 > v.log_room() {
        return Err("the repair is too big for the log");
    }
    commit(device, &mut |f| f(&mut v), false)?;
    Ok(v)
}
