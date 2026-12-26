//! The format RDX disks had before RDXFS, and moving over from it.
//!
//! All files were one snapshot. There are two places for it, used in turn,
//! each with a header holding a generation number and a checksum:
//!
//!   sector 0        "RDXDISK1"
//!   sector 1, 2     headers for slot 0 and slot 1
//!   sector 16...    slot 0 data, then slot 1 data (half the disk each)
//!
//! `open` turns such a disk into one with RDXFS. How it does that without
//! ever risking the files is in docs/rdxfs.md. (tools/fstest cuts the power
//! while it is at it.)

use alloc::collections::BTreeMap;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;

use crate::rdxfs::{self, BlockDevice, BLOCK, DIR, ROOT, SECTOR};

pub const SIGNATURE: &[u8; 8] = b"RDXDISK1";
const SNAPSHOT_MAGIC: &[u8; 8] = b"RDXSNAP1";
const DATA_START: u64 = 16;
/// Name of the entry that carries the timestamps.
const TIMES_ENTRY: &str = "\u{1}mtimes";

/// A file or directory (its name ends in `/`) on its way to the disk.
pub type Entry = (String, Arc<Vec<u8>>);

/// The RDX snapshot format on some device.
pub struct Old {
    slot_sectors: u64,
    generation: u64,
    /// Slot holding the newest snapshot; the next save goes to the other.
    active: u64,
}

const CHECKSUM_START: u64 = 0xCBF2_9CE4_8422_2325;

/// FNV-1a, carried on from the bytes before.
fn checksum(mut hash: u64, data: &[u8]) -> u64 {
    for &b in data {
        hash = (hash ^ b as u64).wrapping_mul(0x0000_0100_0000_01B3);
    }
    hash
}

fn u64_at(buf: &[u8], offset: usize) -> u64 {
    u64::from_le_bytes(buf[offset..offset + 8].try_into().unwrap())
}

/// The generation in a slot's header, if there is a snapshot in it.
fn slot_generation(device: &mut dyn BlockDevice, slot: u64) -> Option<u64> {
    let mut header = vec![0u8; SECTOR];
    (device.read(1 + slot, &mut header) && &header[..8] == SNAPSHOT_MAGIC).then(|| u64_at(&header, 8))
}

/// Read and verify one snapshot slot. Returns (generation, data).
fn read_slot(device: &mut dyn BlockDevice, slot: u64, slot_sectors: u64) -> Option<(u64, Vec<u8>)> {
    let mut header = vec![0u8; SECTOR];
    if !device.read(1 + slot, &mut header) || &header[..8] != SNAPSHOT_MAGIC {
        return None;
    }
    let generation = u64_at(&header, 8);
    let length = u64_at(&header, 16);
    if length > slot_sectors * SECTOR as u64 {
        return None;
    }
    let padded = (length as usize).div_ceil(SECTOR) * SECTOR;
    let mut data = Vec::new();
    if data.try_reserve_exact(padded).is_err() {
        return None;
    }
    data.resize(padded, 0u8);
    if padded > 0 && !device.read(DATA_START + slot * slot_sectors, &mut data) {
        return None;
    }
    data.truncate(length as usize);
    (checksum(CHECKSUM_START, &data) == u64_at(&header, 24)).then_some((generation, data))
}

fn parse(data: &[u8]) -> Vec<(String, Vec<u8>)> {
    let mut files = Vec::new();
    let mut pos = 0;
    while pos + 2 <= data.len() {
        let name_len = u16::from_le_bytes([data[pos], data[pos + 1]]) as usize;
        pos += 2;
        let Some(name) = data.get(pos..pos + name_len) else { break };
        pos += name_len;
        let Some(size) = data.get(pos..pos + 4) else { break };
        let size = u32::from_le_bytes(size.try_into().unwrap()) as usize;
        pos += 4;
        let Some(contents) = data.get(pos..pos + size) else { break };
        pos += size;
        files.push((String::from_utf8_lossy(name).into_owned(), contents.to_vec()));
    }
    files
}

/// How many bytes a file or directory takes in a snapshot, besides its
/// contents and its name.
const ENTRY_BYTES: u64 = 6;

/// How long the snapshot of these files is.
fn snapshot_length(files: &[Entry]) -> u64 {
    files.iter().map(|(name, data)| ENTRY_BYTES + name.len() as u64 + data.len() as u64).sum()
}

/// Gathers a snapshot's bytes into big writes, so that all of it never has
/// to be in memory at once.
struct Writer<'a> {
    device: &'a mut dyn BlockDevice,
    lba: u64,
    buffer: Vec<u8>,
    sum: u64,
}

impl Writer<'_> {
    const ROOM: usize = 256 * 1024;

    fn put(&mut self, mut data: &[u8]) -> bool {
        self.sum = checksum(self.sum, data);
        while !data.is_empty() {
            let n = data.len().min(Self::ROOM - self.buffer.len());
            self.buffer.extend_from_slice(&data[..n]);
            data = &data[n..];
            if self.buffer.len() == Self::ROOM && !self.write_out() {
                return false;
            }
        }
        true
    }

    fn write_out(&mut self) -> bool {
        let padded = self.buffer.len().div_ceil(SECTOR) * SECTOR;
        self.buffer.resize(padded, 0);
        let ok = padded == 0 || self.device.write(self.lba, &self.buffer);
        self.lba += (padded / SECTOR) as u64;
        self.buffer.clear();
        ok
    }
}

impl Old {
    /// If the device carries the RDX signature, load its newest valid
    /// snapshot. Returns the volume and the files it held.
    pub fn mount(device: &mut dyn BlockDevice) -> Option<(Old, Vec<(String, Vec<u8>)>)> {
        let mut first = vec![0u8; SECTOR];
        if device.sectors() < DATA_START + 16 || !device.read(0, &mut first) || &first[..8] != SIGNATURE {
            return None;
        }
        let slot_sectors = (device.sectors() - DATA_START) / 2;
        // The newer one; if that is damaged, the other.
        let newer = u64::from(slot_generation(device, 1) > slot_generation(device, 0));
        let mut best: Option<(u64, u64, Vec<u8>)> = None;
        for slot in [newer, 1 - newer] {
            if best.is_none() {
                best = read_slot(device, slot, slot_sectors).map(|(generation, data)| (generation, slot, data));
            }
        }
        let (generation, active, data) = best.unwrap_or((0, 1, Vec::new()));
        let volume = Old { slot_sectors, generation, active };
        Some((volume, parse(&data)))
    }

    /// Write a new snapshot containing exactly `files`.
    pub fn save(&mut self, device: &mut dyn BlockDevice, files: &[Entry]) -> Result<(), &'static str> {
        let length = snapshot_length(files);
        if length > self.slot_sectors * SECTOR as u64 {
            return Err("the disk is full");
        }
        let slot = 1 - self.active;
        let mut buffer = Vec::new();
        if buffer.try_reserve_exact(Writer::ROOM).is_err() {
            return Err("not enough memory");
        }
        let mut out = Writer { device: &mut *device, lba: DATA_START + slot * self.slot_sectors, buffer, sum: CHECKSUM_START };
        for (name, contents) in files {
            let ok = out.put(&(name.len() as u16).to_le_bytes())
                && out.put(name.as_bytes())
                && out.put(&(contents.len() as u32).to_le_bytes())
                && out.put(contents);
            if !ok {
                return Err("disk write failed");
            }
        }
        if !out.write_out() {
            return Err("disk write failed");
        }
        let sum = out.sum;
        let mut header = vec![0u8; SECTOR];
        header[..8].copy_from_slice(SNAPSHOT_MAGIC);
        header[8..16].copy_from_slice(&(self.generation + 1).to_le_bytes());
        header[16..24].copy_from_slice(&length.to_le_bytes());
        header[24..32].copy_from_slice(&sum.to_le_bytes());
        if !device.write(1 + slot, &header) || !device.flush() {
            return Err("disk write failed");
        }
        self.generation += 1;
        self.active = slot;
        Ok(())
    }

}

/// (u16 name length, name, u64 time) for each file and directory.
fn parse_times(data: &[u8]) -> BTreeMap<String, u64> {
    let mut times = BTreeMap::new();
    let mut pos = 0;
    while pos + 2 <= data.len() {
        let len = u16::from_le_bytes([data[pos], data[pos + 1]]) as usize;
        pos += 2;
        let (Some(name), Some(time)) = (data.get(pos..pos + len), data.get(pos + len..pos + len + 8)) else { break };
        pos += len + 8;
        times.insert(String::from_utf8_lossy(name).into_owned(), u64::from_le_bytes(time.try_into().unwrap()));
    }
    times
}

/// What an old disk held, sorted out: files and directories by path.
pub struct Contents {
    pub files: BTreeMap<String, Arc<Vec<u8>>>,
    pub dirs: Vec<String>,
    pub times: BTreeMap<String, u64>,
}

impl Contents {
    fn new(entries: Vec<(String, Vec<u8>)>) -> Contents {
        let mut c = Contents { files: BTreeMap::new(), dirs: Vec::new(), times: BTreeMap::new() };
        for (name, data) in entries {
            if name == TIMES_ENTRY {
                c.times = parse_times(&data);
            } else if let Some(dir) = name.strip_suffix('/') {
                if !dir.is_empty() {
                    c.dirs.push(String::from(dir));
                }
            } else {
                c.files.insert(name, Arc::new(data));
            }
        }
        c
    }

    fn time(&self, path: &str) -> u64 {
        self.times.get(path).copied().unwrap_or(0)
    }
}

/// What `open` found.
pub enum Opened {
    /// RDXFS, ready for use; and whether the disk was in the old format.
    Ready(rdxfs::Volume, bool),
    /// In the old format, and why it could not be moved over. Nothing on it
    /// was lost; these are its files.
    Old(Contents, &'static str),
}

/// Open a disk with either of RDX's signatures. None: it has neither.
pub fn open(device: &mut dyn BlockDevice, id: u64) -> Option<Result<Opened, &'static str>> {
    let mut first = vec![0u8; SECTOR];
    if device.sectors() < DATA_START + 16 || !device.read(0, &mut first) {
        return None;
    }
    if &first[..8] == rdxfs::SIGNATURE {
        let mut volume = match rdxfs::mount(device) {
            Ok(v) => v,
            Err(e) => return Some(Err(e)),
        };
        return Some(rdxfs::grow(device, &mut volume).map(|_| Opened::Ready(volume, false)));
    }
    if &first[..8] != SIGNATURE {
        return None;
    }
    let (mut old, entries) = Old::mount(device)?;
    if old.generation == 0 {
        // Never used (or, if there are headers, not readable: hands off).
        if slot_generation(device, 0).is_some() || slot_generation(device, 1).is_some() {
            return Some(Err("neither of the two copies of the files on it can be read: they are damaged, or need more memory than this computer has"));
        }
        let blocks = device.sectors() * SECTOR as u64 / BLOCK as u64;
        let made = rdxfs::make(device, blocks, id).and_then(|_| rdxfs::mount(device));
        return Some(match made {
            Ok(v) if rdxfs::sign(device) => Ok(Opened::Ready(v, false)),
            Ok(_) => Err("the disk could not be written"),
            Err(e) => Err(e),
        });
    }
    let entries: Vec<Entry> = entries.into_iter().map(|(name, data)| (name, Arc::new(data))).collect();
    let moved = move_over(device, &mut old, &entries, id);
    Some(Ok(match moved {
        Ok(volume) => Opened::Ready(volume, true),
        Err(why) => {
            let entries = entries.into_iter().map(|(name, data)| (name, Arc::unwrap_or_clone(data))).collect();
            Opened::Old(Contents::new(entries), why)
        }
    }))
}

fn move_over(device: &mut dyn BlockDevice, old: &mut Old, entries: &[Entry], id: u64) -> Result<rdxfs::Volume, &'static str> {
    // The newest copy has to be the one in the second half.
    if old.active == 0 {
        old.save(device, entries)?;
    }
    let Some((_, data)) = read_slot(device, 1, old.slot_sectors) else { return Err("the copy in its second half cannot be read") };
    let again = parse(&data);
    drop(data);
    if again.len() != entries.len() || again.iter().zip(entries).any(|(a, b)| a.0 != b.0 || a.1 != **b.1) {
        return Err("the copy in its second half is not the same");
    }
    let c = Contents::new(again);

    // A new filesystem in the first half (its headers in sectors 0 to 7 are
    // left alone).
    const SHORT: &str = "it is too full to be moved to the new format; make the disk bigger first (run.cmd bigger)";
    let blocks = (DATA_START + old.slot_sectors) * SECTOR as u64 / BLOCK as u64;
    let bytes: u64 = c.files.values().map(|d| d.len().div_ceil(BLOCK) as u64 + 1).sum();
    if blocks < 256 || bytes + blocks / 16 + blocks / 32 + 128 > blocks {
        return Err(SHORT);
    }
    rdxfs::make(device, blocks, id)?;
    let mut v = rdxfs::mount(device)?;
    let wrong = |e: rdxfs::Error| if e == rdxfs::Error::Full { SHORT } else { "a file could not be copied" };
    for dir in &c.dirs {
        folder(device, &mut v, dir).map_err(wrong)?;
    }
    for (path, data) in &c.files {
        let (parent, name) = path.rsplit_once('/').unwrap_or(("", path));
        let dir = folder(device, &mut v, parent).map_err(wrong)?;
        rdxfs::insist(device, &mut v, |v| v.write_whole(dir, name, data, c.time(path))).map_err(wrong)?;
        if v.dirty_bytes() > 2 << 20 {
            rdxfs::commit(device, &mut |f| f(&mut v), false)?;
            v.shrink(2 << 20);
        }
    }
    // (Making the files changed the times of the directories.)
    for dir in &c.dirs {
        let file = folder(device, &mut v, dir).map_err(wrong)?;
        rdxfs::insist(device, &mut v, |v| v.set_changed(file, c.time(dir))).map_err(wrong)?;
    }
    rdxfs::commit(device, &mut |f| f(&mut v), true)?;

    // All of it back from the disk, and compared.
    const DIFFERENT: &str = "the new copy was not the same as the old one";
    if rdxfs::check(device, true, false).count > 0 {
        return Err(DIFFERENT);
    }
    let mut v = rdxfs::mount(device)?;
    let mut buffer = Vec::new();
    for (path, data) in &c.files {
        let found = rdxfs::insist(device, &mut v, |v| v.walk(path)).map_err(|_| DIFFERENT)?;
        let Some((file, rdxfs::FILE)) = found else { return Err(DIFFERENT) };
        let inode = rdxfs::insist(device, &mut v, |v| v.inode(file)).map_err(|_| DIFFERENT)?;
        if inode.size != data.len() as u64 || inode.changed != c.time(path) {
            return Err(DIFFERENT);
        }
        for (i, part) in data.chunks(256 * 1024).enumerate() {
            buffer.resize(part.len(), 0);
            let at = i as u64 * 256 * 1024;
            let n = rdxfs::insist(device, &mut v, |v| v.read_at(file, at, &mut buffer)).map_err(|_| DIFFERENT)?;
            if n != part.len() || buffer != part {
                return Err(DIFFERENT);
            }
        }
        v.shrink(2 << 20);
    }
    for dir in &c.dirs {
        if !matches!(rdxfs::insist(device, &mut v, |v| v.walk(dir)), Ok(Some((_, DIR)))) {
            return Err(DIFFERENT);
        }
    }

    // From here on it is a disk with RDXFS, and the second half is free.
    if !rdxfs::sign(device) {
        return Err("the disk could not be written");
    }
    rdxfs::grow(device, &mut v)?;
    Ok(v)
}

/// The directory at a path, made if it is not there.
fn folder(device: &mut dyn BlockDevice, v: &mut rdxfs::Volume, path: &str) -> Result<u64, rdxfs::Error> {
    let mut at = ROOT;
    for part in path.split('/').filter(|p| !p.is_empty()) {
        at = match rdxfs::insist(device, v, |v| v.find(at, part))? {
            Some((file, DIR)) => file,
            Some(_) => return Err(rdxfs::Error::Exists),
            None => rdxfs::insist(device, v, |v| v.create(at, part, DIR, 0))?,
        };
    }
    Ok(at)
}
