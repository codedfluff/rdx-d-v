//! The disks RDX finds, and what is on them.
//!
//! Safety first: RDX only ever writes to a disk whose first sector starts
//! with one of its signatures, "RDXDISK2" (see rdxfs.rs) or, from before
//! that, "RDXDISK1" (see olddisk.rs; build.cmd makes empty ones like that).
//! Any other disk - including every disk in a real PC - is left untouched.

use alloc::format;
use alloc::string::String;
use alloc::vec;
use alloc::vec::Vec;

pub use crate::rdxfs::{BlockDevice, SECTOR};

use crate::sync::IrqLock;
use crate::{ahci, fs, olddisk, random, rdxfs};

fn u64_at(buf: &[u8], offset: usize) -> u64 {
    u64::from_le_bytes(buf[offset..offset + 8].try_into().unwrap())
}

/// About the disk that is in use.
#[derive(Clone)]
pub struct Info {
    /// "SATA" or "USB".
    pub kind: &'static str,
    pub model: String,
    pub size_bytes: u64,
    /// What files can use of that.
    pub capacity_bytes: u64,
    pub used_bytes: u64,
    pub saves: u64,
}

pub fn info() -> Option<Info> {
    fs::disk_info()
}

/// Is any RDX disk in use (so that files are being saved)?
pub fn is_mounted() -> bool {
    info().is_some()
}

pub struct SataDisk {
    pub device: ahci::Disk,
    pub rdx: bool,
    pub entry: Found,
}

pub fn sata_disks() -> Vec<SataDisk> {
    let mut out = Vec::new();
    for (i, mut device) in ahci::probe().into_iter().enumerate() {
        let (rdx, what) = layout(&mut device);
        let entry = Found {
            kind: "SATA",
            place: format!("SATA disk {}", i + 1),
            model: String::from(device.model()),
            bytes: device.sectors * SECTOR as u64,
            state: if rdx { "RDX disk, not in use" } else { "not RDX" },
            layout: what,
        };
        out.push(SataDisk { device, rdx, entry });
    }
    out
}

/// What `prepare` made of a disk with an RDX signature.
pub enum Prepared {
    Ready(rdxfs::Volume),
    /// It has the old format and has to stay as it is; why.
    Old(olddisk::Contents, &'static str),
    Not(&'static str),
}

fn log(text: &str) {
    crate::klog::write_fmt(format_args!("[disk] {}\n", text));
}

/// Open a disk; if it is in the old format, move it over; if it was not
/// closed properly, see whether all is well, and put it in order if not.
pub fn prepare(device: &mut dyn BlockDevice) -> Prepared {
    let mut id = [0u8; 8];
    random::fill(&mut id);
    let volume = match olddisk::open(device, u64::from_le_bytes(id)) {
        None => return Prepared::Not("it has no RDX signature"),
        Some(Err(e)) => return Prepared::Not(e),
        Some(Ok(olddisk::Opened::Old(contents, why))) => {
            log(why);
            return Prepared::Old(contents, why);
        }
        Some(Ok(olddisk::Opened::Ready(volume, moved))) => {
            if moved {
                log("the disk was moved over to the new format; all files were read back and compared");
            }
            volume
        }
    };
    if volume.clean {
        return Prepared::Ready(volume);
    }
    let report = rdxfs::check(device, false, false);
    if report.count == 0 {
        log("the disk was not closed properly; it was checked and is in order");
        return Prepared::Ready(volume);
    }
    log(&format!("the disk was not closed properly and has {} problem(s):", report.count));
    for p in report.problems.iter().take(10) {
        log(&format!("  {}", p));
    }
    match rdxfs::repair(device) {
        Ok(volume) => {
            log("it was repaired; files that had lost their name are in /lost+found");
            Prepared::Ready(volume)
        }
        Err(e) => Prepared::Not(e),
    }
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
    /// "ejected", "RDX disk, only read", "RDX disk, damaged", or "not RDX".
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
    if &first[..8] == rdxfs::SIGNATURE || &first[..8] == olddisk::SIGNATURE {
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

/// Put `text` (lines like "display=1920x1080") in the RDX disk's first
/// sector, for the boot code.
pub fn set_boot_note(text: &str) -> Result<(), &'static str> {
    let mut area = vec![0u8; SECTOR - NOTE_START];
    let n = text.len().min(area.len() - 1);
    area[..n].copy_from_slice(&text.as_bytes()[..n]);
    if fs::set_note(area) { Ok(()) } else { Err("there is no RDX disk to keep it on") }
}

/// Write the note area of an RDX disk's first sector.
pub fn write_note(device: &mut dyn BlockDevice, area: &[u8]) -> Result<(), &'static str> {
    let mut first = vec![0u8; SECTOR];
    if !device.read(0, &mut first) || &first[..8] != rdxfs::SIGNATURE {
        return Err("the RDX disk could not be read");
    }
    first[NOTE_START..].copy_from_slice(area);
    if !device.write(0, &first) || !device.flush() {
        return Err("disk write failed");
    }
    Ok(())
}
