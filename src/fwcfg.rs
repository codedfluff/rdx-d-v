//! QEMU's firmware configuration device (fw_cfg): named values that whoever
//! starts the virtual machine can hand to it, e.g.
//!
//!     -fw_cfg name=opt/rdx/boot,string=text
//!
//! RDX reads one of them, `opt/rdx/boot`, once at start-up and shows it as
//! /proc/boot. The shell looks there to decide whether to start the desktop
//! (`text` keeps the text console; the tests use it, since they drive the
//! shell over the serial port). On a real PC there is no such device and
//! the value is empty: the device is only looked for when the CPU says it
//! runs under a hypervisor.

use core::ptr::addr_of_mut;
use core::sync::atomic::{AtomicUsize, Ordering};

use crate::arch::{inb, outw};

const SELECTOR: u16 = 0x510;
const DATA: u16 = 0x511;
const KEY_SIGNATURE: u16 = 0x0000;
const KEY_FILE_DIR: u16 = 0x0019;
const MAX: usize = 128;

static mut BOOT: [u8; MAX] = [0; MAX];
static BOOT_LEN: AtomicUsize = AtomicUsize::new(0);

fn read_bytes(buf: &mut [u8]) {
    for b in buf {
        *b = inb(DATA);
    }
}

fn under_hypervisor() -> bool {
    let leaf = core::arch::x86_64::__cpuid(1);
    leaf.ecx & (1 << 31) != 0
}

/// Look for the device and read opt/rdx/boot. Called once, before the other
/// processors start.
pub fn init() {
    if !under_hypervisor() {
        return;
    }
    outw(SELECTOR, KEY_SIGNATURE);
    let mut signature = [0u8; 4];
    read_bytes(&mut signature);
    if &signature != b"QEMU" {
        return;
    }
    outw(SELECTOR, KEY_FILE_DIR);
    let mut count = [0u8; 4];
    read_bytes(&mut count);
    let count = u32::from_be_bytes(count).min(4096);
    for _ in 0..count {
        // Each entry: size (u32), selector (u16), reserved (u16), name (56 bytes), big-endian.
        let mut entry = [0u8; 64];
        read_bytes(&mut entry);
        let size = u32::from_be_bytes([entry[0], entry[1], entry[2], entry[3]]) as usize;
        let select = u16::from_be_bytes([entry[4], entry[5]]);
        let name = &entry[8..];
        let end = name.iter().position(|&c| c == 0).unwrap_or(name.len());
        if &name[..end] == b"opt/rdx/boot" {
            outw(SELECTOR, select);
            let len = size.min(MAX);
            // Safe: only this function writes BOOT, once, before anything reads it.
            let boot = unsafe { &mut *addr_of_mut!(BOOT) };
            read_bytes(&mut boot[..len]);
            let len = boot[..len].iter().position(|&c| c == 0).unwrap_or(len);
            BOOT_LEN.store(len, Ordering::Release);
            return;
        }
    }
}

/// The value of opt/rdx/boot ("" when none was given).
pub fn boot_options() -> &'static str {
    let len = BOOT_LEN.load(Ordering::Acquire);
    let boot = unsafe { &*core::ptr::addr_of!(BOOT) };
    core::str::from_utf8(&boot[..len]).unwrap_or("").trim()
}
