//! PCI configuration space access (legacy port mechanism) and device lookup.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use crate::arch::{inl, outl};
use crate::sync::IrqLock;

/// Configuration access is two steps (address, then data) through ports
/// every CPU shares: one access at a time, or drivers starting on different
/// CPUs read each other's registers.
static CONFIG: IrqLock<()> = IrqLock::new(());

#[derive(Clone, Copy)]
pub struct Device {
    pub bus: u8,
    pub dev: u8,
    pub func: u8,
}

impl Device {
    fn address(&self, offset: u8) -> u32 {
        0x8000_0000
            | (self.bus as u32) << 16
            | (self.dev as u32) << 11
            | (self.func as u32) << 8
            | (offset as u32 & 0xFC)
    }

    pub fn read(&self, offset: u8) -> u32 {
        let _held = CONFIG.lock();
        outl(0xCF8, self.address(offset));
        inl(0xCFC)
    }

    pub fn write(&self, offset: u8, value: u32) {
        let _held = CONFIG.lock();
        outl(0xCF8, self.address(offset));
        outl(0xCFC, value);
    }

    /// Turn on memory-space decoding and bus mastering (DMA).
    pub fn enable(&self) {
        self.write(0x04, self.read(0x04) | 0x6);
    }

    /// Have the device interrupt this CPU by a message (MSI) that arrives there
    /// as `vector`. False if it cannot.
    pub fn enable_msi(&self, vector: u8) -> bool {
        if self.read(0x04) & 1 << 20 == 0 {
            return false; // no list of capabilities
        }
        let mut at = self.read(0x34) as u8 & 0xFC;
        for _ in 0..48 {
            if at == 0 {
                return false;
            }
            let head = self.read(at);
            if head as u8 != 0x05 {
                at = (head >> 8) as u8 & 0xFC;
                continue;
            }
            self.write(at + 4, 0xFEE0_0000 | crate::timer::local_id() << 12);
            let wide = head & 1 << 23 != 0;
            if wide {
                self.write(at + 8, 0);
            }
            let data = at + if wide { 12 } else { 8 };
            self.write(data, self.read(data) & 0xFFFF_0000 | vector as u32);
            // On, with one message (not several); and the old wire off.
            self.write(at, head & !(7 << 20) | 1 << 16);
            self.write(0x04, self.read(0x04) & 0xFFFF | 1 << 10);
            return true;
        }
        false
    }

    /// The line of the old interrupt controller its wire was connected to by
    /// the firmware.
    pub fn line(&self) -> Option<u8> {
        let line = self.read(0x3C) as u8;
        (self.read(0x3C) >> 8 & 0xFF != 0 && matches!(line, 3..=7 | 9..=11 | 14..=15)).then_some(line)
    }

    /// Address of a memory-mapped BAR (32- or 64-bit), or None for an I/O
    /// port BAR or one the firmware left unassigned.
    pub fn bar_mmio(&self, index: u8) -> Option<u64> {
        let offset = 0x10 + index * 4;
        let low = self.read(offset);
        if low & 1 != 0 {
            return None;
        }
        let mut address = (low & 0xFFFF_FFF0) as u64;
        if (low >> 1) & 3 == 2 {
            address |= (self.read(offset + 4) as u64) << 32;
        }
        (address != 0).then_some(address)
    }
}

/// Every device whose class code (class << 16 | subclass << 8 | interface)
/// matches.
pub fn find(class_code: u32) -> Vec<Device> {
    all().into_iter().filter(|d| d.read(0x08) >> 8 == class_code).collect()
}

/// What the first look at the buses found. Looking takes tens of thousands
/// of slow port accesses (almost half a second in a virtual machine), and
/// the devices do not change while the machine runs.
static FOUND: IrqLock<Option<Vec<Device>>> = IrqLock::new(None);

/// Every device (each function of a multi-function one) on every bus.
pub fn all() -> Vec<Device> {
    if let Some(found) = FOUND.lock().as_ref() {
        return found.clone();
    }
    let found = scan();
    *FOUND.lock() = Some(found.clone());
    found
}

fn scan() -> Vec<Device> {
    let mut found = Vec::new();
    for bus in 0..=255u8 {
        for dev in 0..32u8 {
            let first = Device { bus, dev, func: 0 };
            if first.read(0) & 0xFFFF == 0xFFFF {
                continue;
            }
            let multifunction = first.read(0x0C) & 0x0080_0000 != 0;
            for func in 0..if multifunction { 8u8 } else { 1 } {
                let d = Device { bus, dev, func };
                if d.read(0) & 0xFFFF != 0xFFFF {
                    found.push(d);
                }
            }
        }
    }
    found
}

// ---------------------------------------------------------------- /proc/pci

/// Which driver took which device: (bus, device, function, driver).
static CLAIMED: IrqLock<Vec<(u8, u8, u8, &'static str)>> = IrqLock::new(Vec::new());

/// A driver says it is running this device (shown in /proc/pci).
pub fn claim(d: &Device, driver: &'static str) {
    let mut claimed = CLAIMED.lock();
    if !claimed.iter().any(|&(b, v, f, _)| (b, v, f) == (d.bus, d.dev, d.func)) {
        claimed.push((d.bus, d.dev, d.func, driver));
    }
}

fn vendor_name(vendor: u16) -> &'static str {
    match vendor {
        0x8086 => "Intel",
        0x1022 | 0x1002 => "AMD",
        0x10DE => "NVIDIA",
        0x10EC => "Realtek",
        0x14E4 => "Broadcom",
        0x168C => "Qualcomm Atheros",
        0x1B21 => "ASMedia",
        0x1B36 => "Red Hat (QEMU)",
        0x1AF4 => "Red Hat (virtio)",
        0x1234 => "QEMU",
        0x15AD => "VMware",
        0x80EE => "VirtualBox",
        0x1106 => "VIA",
        0x1912 => "Renesas",
        0x144D => "Samsung",
        0x1C5C => "SK hynix",
        0x15B7 => "SanDisk / WD",
        _ => "unknown maker",
    }
}

fn device_name(vendor: u16, device: u16) -> &'static str {
    match (vendor, device) {
        (0x8086, 0x100E) => "82540EM Gigabit Ethernet (e1000)",
        (0x8086, 0x100F) => "82545EM Gigabit Ethernet",
        (0x8086, 0x10D3) => "82574L Gigabit Ethernet",
        (0x8086, 0x153A) | (0x8086, 0x15B8) | (0x8086, 0x15BC) => "Ethernet I217/I219",
        (0x8086, 0x29C0) => "82G33 / Q35 host bridge",
        (0x8086, 0x2918) => "ICH9 LPC bridge",
        (0x8086, 0x2922) => "ICH9 SATA (AHCI)",
        (0x8086, 0x2930) => "ICH9 SMBus",
        (0x8086, 0x1237) => "440FX host bridge",
        (0x8086, 0x7000) => "PIIX3 ISA bridge",
        (0x8086, 0x7010) => "PIIX3 IDE",
        (0x8086, 0x7113) => "PIIX4 power management",
        (0x8086, 0x293E) | (0x8086, 0x2668) => "HD Audio",
        (0x1B36, 0x000D) => "xHCI USB controller",
        (0x1B36, 0x0100) => "QXL display",
        (0x1234, 0x1111) => "standard VGA display",
        (0x1AF4, 0x1000) | (0x1AF4, 0x1041) => "virtio network",
        (0x1AF4, 0x1001) | (0x1AF4, 0x1042) => "virtio disk",
        (0x1AF4, 0x1050) => "virtio display",
        (0x10EC, 0x8139) => "RTL8139 Fast Ethernet",
        (0x10EC, 0x8168) => "RTL8111/8168 Gigabit Ethernet",
        _ => "",
    }
}

/// What a class code is, in words.
pub fn kind(class_code: u32) -> &'static str {
    match class_code >> 8 {
        0x0101 => "IDE controller",
        0x0106 => "SATA controller",
        0x0108 => "NVMe controller",
        0x0100..=0x01FF => "storage controller",
        0x0200 => "Ethernet adapter",
        0x0280 => "wireless adapter",
        0x0200..=0x02FF => "network adapter",
        0x0300 => "VGA display",
        0x0300..=0x03FF => "display",
        0x0401 | 0x0403 => "audio device",
        0x0400..=0x04FF => "multimedia device",
        0x0500..=0x05FF => "memory controller",
        0x0600 => "host bridge",
        0x0601 => "ISA bridge",
        0x0604 => "PCI bridge",
        0x0600..=0x06FF => "bridge",
        0x0C03 => match class_code & 0xFF {
            0x30 => "USB 3 (xHCI) controller",
            0x20 => "USB 2 (EHCI) controller",
            0x10 => "USB 1 (OHCI) controller",
            0x00 => "USB 1 (UHCI) controller",
            _ => "USB controller",
        },
        0x0C05 => "SMBus controller",
        0x0C00..=0x0CFF => "serial bus controller",
        0x0800..=0x08FF => "system device",
        0x0D00..=0x0DFF => "wireless controller",
        _ => "other device",
    }
}

/// /proc/pci: one line per device, fields separated by tabs:
/// slot, vendor:device, class code, driver ("none" if RDX does not drive
/// it), maker, device name (may be empty), kind.
pub fn describe() -> Vec<String> {
    let claimed = CLAIMED.lock().clone();
    all()
        .iter()
        .map(|d| {
            let id = d.read(0);
            let (vendor, device) = (id as u16, (id >> 16) as u16);
            let class = d.read(0x08) >> 8;
            let driver = claimed
                .iter()
                .find(|&&(b, v, f, _)| (b, v, f) == (d.bus, d.dev, d.func))
                .map(|c| c.3)
                .unwrap_or(if class >> 16 == 0x03 { "framebuffer" } else { "none" });
            format!(
                "{:02x}:{:02x}.{}\t{:04x}:{:04x}\t{:06x}\t{}\t{}\t{}\t{}",
                d.bus,
                d.dev,
                d.func,
                vendor,
                device,
                class,
                driver,
                vendor_name(vendor),
                device_name(vendor, device),
                kind(class)
            )
        })
        .collect()
}
