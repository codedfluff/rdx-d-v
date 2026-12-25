//! Persistent storage for the filesystem, on any block device.
//!
//! Safety first: RDX only ever writes to a disk whose first sector starts
//! with the signature "RDXDISK1" (build.cmd creates such an image). Any
//! other disk — including every disk in a real PC — is left untouched.
//!
//! The on-disk format is deliberately simple: the whole set of files is
//! written as one snapshot. There are two snapshot slots, used alternately,
//! each with a header holding a generation number and checksum. A save
//! writes the *older* slot and only then its header, so if power is lost
//! mid-save the previous snapshot is still intact.
//!
//!   sector 0        "RDXDISK1"
//!   sector 1, 2     headers for slot 0 and slot 1
//!   sector 16...    slot 0 data, then slot 1 data (half the disk each)
//!
//! Two kinds of device can hold it. A SATA disk is found at boot and written
//! synchronously, as part of the operation that changed a file. A USB drive
//! is owned by the USB driver's thread, which may be plugged in at any time;
//! changes are flagged and that thread writes them out moments later.

use alloc::collections::BTreeMap;
use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;

use crate::ahci;
use crate::sync::IrqLock;

pub const SECTOR: usize = 512;
const DISK_MAGIC: &[u8; 8] = b"RDXDISK1";
const SNAPSHOT_MAGIC: &[u8; 8] = b"RDXSNAP1";
const DATA_START: u64 = 16;

/// Anything that stores numbered 512-byte sectors.
pub trait BlockDevice {
    fn sectors(&self) -> u64;
    /// Read whole sectors starting at `lba`; `buf.len()` is a multiple of 512.
    fn read(&mut self, lba: u64, buf: &mut [u8]) -> bool;
    fn write(&mut self, lba: u64, buf: &[u8]) -> bool;
    /// Make the device commit anything it is still holding in a cache.
    fn flush(&mut self) -> bool;
}

/// The RDX snapshot format on some device.
pub struct Volume {
    slot_sectors: u64,
    generation: u64,
    /// Slot holding the newest snapshot; the next save goes to the other.
    active: u64,
    used_bytes: u64,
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
pub const ENTRY_BYTES: u64 = 6;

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

impl Volume {
    /// If the device carries the RDX signature, load its newest valid
    /// snapshot. Returns the volume and the files it held.
    pub fn mount(device: &mut dyn BlockDevice) -> Option<(Volume, Vec<(String, Vec<u8>)>)> {
        let mut first = vec![0u8; SECTOR];
        if device.sectors() < DATA_START + 16 || !device.read(0, &mut first) || &first[..8] != DISK_MAGIC {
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
        let volume = Volume { slot_sectors, generation, active, used_bytes: data.len() as u64 };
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
        self.used_bytes = length;
        Ok(())
    }

    /// Describe this volume for the `disk` command.
    pub fn info(&self, kind: &'static str, model: &str, sectors: u64) -> Info {
        Info {
            kind,
            model: String::from(model),
            size_bytes: sectors * SECTOR as u64,
            capacity_bytes: self.slot_sectors * SECTOR as u64,
            used_bytes: self.used_bytes,
            saves: self.generation,
        }
    }
}

#[derive(Clone)]
pub struct Info {
    /// "SATA" or "USB".
    pub kind: &'static str,
    pub model: String,
    pub size_bytes: u64,
    pub capacity_bytes: u64,
    pub used_bytes: u64,
    pub saves: u64,
}

/// The SATA disk in use, if there is one.
static SATA: IrqLock<Option<(ahci::Disk, Volume)>> = IrqLock::new(None);
/// Description of whichever disk is in use (SATA or USB).
static INFO: IrqLock<Option<Info>> = IrqLock::new(None);

pub fn set_info(info: Option<Info>) {
    *INFO.lock() = info;
}

pub fn info() -> Option<Info> {
    INFO.lock().clone()
}

/// Is any RDX disk in use (so that files are being saved)?
pub fn is_mounted() -> bool {
    INFO.lock().is_some()
}

/// Is the disk in use a SATA one, written synchronously by `save`?
pub fn sata_mounted() -> bool {
    SATA.lock().is_some()
}

pub enum Mount {
    /// No disk carrying the RDX signature is attached.
    NoDisk,
    /// Mounted; these are the files it held.
    Ready(Vec<(String, Vec<u8>)>),
}

/// Look for a SATA RDX disk and load its newest valid snapshot.
pub fn init() -> Mount {
    let mut result = Mount::NoDisk;
    for (i, mut disk) in ahci::probe().into_iter().enumerate() {
        let (rdx, what) = layout(&mut disk);
        let place = format!("SATA disk {}", i + 1);
        let mut state = if rdx { "RDX disk, not in use" } else { "not RDX" };
        if rdx && matches!(result, Mount::NoDisk) {
            if let Some((volume, files)) = Volume::mount(&mut disk) {
                set_info(Some(volume.info("SATA", disk.model(), disk.sectors)));
                state = "in use";
                found_add(Found { kind: "SATA", place, model: String::from(disk.model()), bytes: disk.sectors * SECTOR as u64, state, layout: what });
                *SATA.lock() = Some((disk, volume));
                result = Mount::Ready(files);
                continue;
            }
        }
        found_add(Found { kind: "SATA", place, model: String::from(disk.model()), bytes: disk.sectors * SECTOR as u64, state, layout: what });
    }
    result
}

/// Write a new snapshot containing exactly `files` to the SATA disk.
pub fn save(files: &[Entry]) -> Result<(), &'static str> {
    let mut guard = SATA.lock();
    let Some((disk, volume)) = guard.as_mut() else { return Ok(()) };
    volume.save(disk, files)?;
    set_info(Some(volume.info("SATA", disk.model(), disk.sectors)));
    Ok(())
}

// ---------------------------------------------------------------- every disk found

/// A disk RDX has seen, for the Control panel's Storage page (/proc/disks).
/// Only one carrying the RDX signature is ever written; the others are
/// only read, to say what is on them.
#[derive(Clone)]
pub struct Found {
    /// "SATA" or "USB".
    pub kind: &'static str,
    /// Where it is: "SATA disk 1", "USB port 3".
    pub place: String,
    pub model: String,
    pub bytes: u64,
    /// "in use" (the RDX disk files are saved to), "RDX disk, not in use",
    /// "ejected", or "not RDX".
    pub state: &'static str,
    /// What is on it: "RDX disk", "GPT: 3 partitions (...)", ...
    pub layout: String,
}

static FOUND: IrqLock<Vec<Found>> = IrqLock::new(Vec::new());

pub fn found() -> Vec<Found> {
    FOUND.lock().clone()
}

pub fn found_add(entry: Found) {
    let mut found = FOUND.lock();
    found.retain(|f| f.place != entry.place);
    found.push(entry);
}

pub fn found_remove(place: &str) {
    FOUND.lock().retain(|f| f.place != place);
}

pub fn found_state(place: &str, state: &'static str) {
    for f in FOUND.lock().iter_mut().filter(|f| f.place == place) {
        f.state = state;
    }
}

/// "512 MiB", "1.5 GiB".
pub fn size_text(bytes: u64) -> String {
    const MIB: u64 = 1024 * 1024;
    if bytes >= 1024 * MIB {
        let tenths = bytes * 10 / (1024 * MIB);
        format!("{}.{} GiB", tenths / 10, tenths % 10)
    } else {
        format!("{} MiB", bytes / MIB)
    }
}

fn mbr_type_name(kind: u8) -> &'static str {
    match kind {
        0x01 | 0x04 | 0x06 | 0x0E => "FAT",
        0x0B | 0x0C => "FAT32",
        0x07 => "NTFS or exFAT",
        0x05 | 0x0F => "extended",
        0x82 => "Linux swap",
        0x83 => "Linux",
        0xEF => "EFI system",
        _ => "other",
    }
}

/// Say what is on a disk, only reading it: the RDX signature, a GPT or MBR
/// partition table (with each partition), a file system with no table, or
/// nothing known. Returns (is it an RDX disk, the description).
pub fn layout(device: &mut dyn BlockDevice) -> (bool, String) {
    let mut first = vec![0u8; SECTOR];
    if !device.read(0, &mut first) {
        return (false, String::from("could not be read"));
    }
    if &first[..8] == DISK_MAGIC {
        return (true, String::from("RDX disk"));
    }
    if first[510] != 0x55 || first[511] != 0xAA {
        return (false, String::from("empty, or nothing RDX knows"));
    }
    let entry = |i: usize| {
        let e = &first[446 + i * 16..462 + i * 16];
        (e[4], u32::from_le_bytes(e[12..16].try_into().unwrap()) as u64)
    };
    // A GPT disk has one MBR entry of type EE covering it all.
    if (0..4).any(|i| entry(i).0 == 0xEE) {
        let mut header = vec![0u8; SECTOR];
        if !device.read(1, &mut header) || &header[..8] != b"EFI PART" {
            return (false, String::from("GPT (its header could not be read)"));
        }
        let entries_at = u64_at(&header, 72);
        let count = (u32::from_le_bytes(header[80..84].try_into().unwrap()) as usize).min(128);
        let size = (u32::from_le_bytes(header[84..88].try_into().unwrap()) as usize).clamp(128, 512);
        let mut table = vec![0u8; (count * size).div_ceil(SECTOR) * SECTOR];
        if table.is_empty() || !device.read(entries_at, &mut table) {
            return (false, String::from("GPT (its partition list could not be read)"));
        }
        let mut parts = Vec::new();
        for i in 0..count {
            let e = &table[i * size..i * size + 128];
            if e[..16].iter().all(|&b| b == 0) {
                continue;
            }
            let sectors = u64_at(e, 40).saturating_sub(u64_at(e, 32)) + 1;
            let mut name = String::new();
            for pair in e[56..128].chunks(2) {
                let c = u16::from_le_bytes([pair[0], pair[1]]);
                if c == 0 {
                    break;
                }
                name.push(if (0x20..0x7F).contains(&c) { c as u8 as char } else { '?' });
            }
            if name.is_empty() {
                name = String::from("unnamed");
            }
            parts.push(format!("{} {}", name, size_text(sectors * SECTOR as u64)));
        }
        let shown = parts.len().min(6);
        let more = if parts.len() > shown { ", ..." } else { "" };
        return (false, format!("GPT, {} partition(s): {}{}", parts.len(), parts[..shown].join(", "), more));
    }
    let parts: Vec<String> = (0..4)
        .map(entry)
        .filter(|&(kind, sectors)| kind != 0 && sectors != 0)
        .map(|(kind, sectors)| format!("{} {}", mbr_type_name(kind), size_text(sectors * SECTOR as u64)))
        .collect();
    if parts.is_empty() || &first[54..57] == b"FAT" || &first[82..85] == b"FAT" {
        return (false, String::from("a FAT file system with no partition table"));
    }
    (false, format!("MBR, {} partition(s): {}", parts.len(), parts.join(", ")))
}

// ---------------------------------------------------------------- the boot note

/// What the boot code reads from the RDX disk before RDX starts (the
/// screen mode): text in its first sector, bytes 64 to 511.
pub const NOTE_START: usize = 64;

/// A note waiting for the USB thread to write it (when the RDX disk is a
/// USB drive).
static PENDING_NOTE: IrqLock<Option<Vec<u8>>> = IrqLock::new(None);

/// Put `text` (lines like "display=1920x1080") in the RDX disk's first
/// sector, for the boot code. Only a disk that starts with the RDX
/// signature is written.
pub fn set_boot_note(text: &str) -> Result<(), &'static str> {
    let mut area = vec![0u8; SECTOR - NOTE_START];
    let n = text.len().min(area.len() - 1);
    area[..n].copy_from_slice(&text.as_bytes()[..n]);
    {
        let mut guard = SATA.lock();
        if let Some((disk, _)) = guard.as_mut() {
            return write_note(disk, &area);
        }
    }
    if info().is_some_and(|i| i.kind == "USB") {
        *PENDING_NOTE.lock() = Some(area);
        return Ok(());
    }
    Err("there is no RDX disk to keep it on")
}

pub fn take_pending_note() -> Option<Vec<u8>> {
    PENDING_NOTE.lock().take()
}

/// Write the note area of an RDX disk's first sector.
pub fn write_note(device: &mut dyn BlockDevice, area: &[u8]) -> Result<(), &'static str> {
    let mut first = vec![0u8; SECTOR];
    if !device.read(0, &mut first) || &first[..8] != DISK_MAGIC {
        return Err("the RDX disk could not be read");
    }
    first[NOTE_START..].copy_from_slice(area);
    if !device.write(0, &first) || !device.flush() {
        return Err("disk write failed");
    }
    Ok(())
}

/// The in-memory shape of the filesystem: file name -> contents.
/// (Shared, so that reading a file or saving them all copies nothing.)
pub type FileMap = BTreeMap<String, Arc<Vec<u8>>>;

/// A file or directory on its way to the disk.
pub type Entry = (String, Arc<Vec<u8>>);
