//! Physical frame allocator, kernel page tables, and the kernel heap.

use core::alloc::{GlobalAlloc, Layout};
use core::arch::asm;
use core::ptr::null_mut;
use core::sync::atomic::{AtomicU64, Ordering};

use crate::sync::IrqLock;
use crate::uefi::{BootInfo, MEM_CONVENTIONAL};

pub const PAGE: u64 = 4096;
const MIB: u64 = 1024 * 1024;
const GIB: u64 = 1024 * MIB;

// ---------------------------------------------------------------- frames

#[derive(Clone, Copy)]
pub struct Region {
    pub start: u64,
    pub end: u64,
}

const MAX_REGIONS: usize = 64;

struct FrameAllocator {
    regions: [Region; MAX_REGIONS],
    count: usize,
    current: usize,
    next: u64,
    free_head: u64,
    total: u64,
    used: u64,
}

static FRAMES: IrqLock<FrameAllocator> = IrqLock::new(FrameAllocator {
    regions: [Region { start: 0, end: 0 }; MAX_REGIONS],
    count: 0,
    current: 0,
    next: 0,
    free_head: 0,
    total: 0,
    used: 0,
});

impl FrameAllocator {
    fn alloc(&mut self) -> Option<u64> {
        if self.free_head != 0 {
            let frame = self.free_head;
            self.free_head = unsafe { *(frame as *const u64) };
            self.used += 1;
            return Some(frame);
        }
        while self.current < self.count {
            if self.next + PAGE <= self.regions[self.current].end {
                let frame = self.next;
                self.next += PAGE;
                self.used += 1;
                return Some(frame);
            }
            self.current += 1;
            if self.current < self.count {
                self.next = self.regions[self.current].start;
            }
        }
        None
    }

    /// Carve `pages` contiguous frames off the tail of the roomiest region.
    fn alloc_contiguous(&mut self, pages: u64) -> Option<u64> {
        let size = pages * PAGE;
        let mut best: Option<(usize, u64)> = None;
        for i in self.current..self.count {
            let start = if i == self.current { self.next } else { self.regions[i].start };
            let avail = self.regions[i].end.saturating_sub(start);
            if avail >= size && best.map_or(true, |(_, b)| avail > b) {
                best = Some((i, avail));
            }
        }
        let (i, _) = best?;
        self.regions[i].end -= size;
        self.used += pages;
        Some(self.regions[i].end)
    }
}

pub fn alloc_frame() -> Option<u64> {
    if let Some(frame) = FRAMES.lock().alloc() {
        return Some(frame);
    }
    // None left but those in the stock of big pieces: break one up.
    let piece = BIG.lock().take()?.0;
    for i in 0..BIG_FRAMES {
        free_frame(piece + i * PAGE);
    }
    FRAMES.lock().alloc()
}

pub fn free_frame(frame: u64) {
    let mut f = FRAMES.lock();
    unsafe { *(frame as *mut u64) = f.free_head };
    f.free_head = frame;
    f.used -= 1;
}

fn alloc_zeroed_frame() -> u64 {
    let frame = alloc_frame().expect("out of physical memory");
    unsafe { core::ptr::write_bytes(frame as *mut u8, 0, PAGE as usize) };
    frame
}

// ---------------------------------------------------------------- big pieces
//
// Programs that use much memory get it in pieces of 2 MiB: one entry in the
// page tables instead of 512, which the CPU finds its way through much
// faster, above all inside a virtual machine. A stock of them is cleared
// ahead of time by a task of its own. That also touches the memory: a
// virtual machine's host only finds real memory for a page when it is first
// used, and a program should not have to wait for that.

const BIG_SIZE: u64 = 2 * MIB;
const BIG_FRAMES: u64 = BIG_SIZE / PAGE;
const BIG_MOST: usize = 1024;

struct BigPieces {
    clean: [u64; BIG_MOST],
    clean_count: usize,
    dirty: [u64; BIG_MOST],
    dirty_count: usize,
    /// One is being cleared for the stock (it is not in use, for `stats`).
    clearing: bool,
}

static BIG: IrqLock<BigPieces> =
    IrqLock::new(BigPieces { clean: [0; BIG_MOST], clean_count: 0, dirty: [0; BIG_MOST], dirty_count: 0, clearing: false });

impl BigPieces {
    /// A piece from the stock, and whether it is all zeros.
    fn take(&mut self) -> Option<(u64, bool)> {
        if self.clean_count > 0 {
            self.clean_count -= 1;
            return Some((self.clean[self.clean_count], true));
        }
        self.take_dirty().map(|piece| (piece, false))
    }

    fn take_dirty(&mut self) -> Option<u64> {
        if self.dirty_count == 0 {
            return None;
        }
        self.dirty_count -= 1;
        Some(self.dirty[self.dirty_count])
    }

    /// Returns false if there is no room for it.
    fn give(&mut self, piece: u64, clean: bool) -> bool {
        let (list, count) =
            if clean { (&mut self.clean, &mut self.clean_count) } else { (&mut self.dirty, &mut self.dirty_count) };
        if *count == BIG_MOST {
            return false;
        }
        list[*count] = piece;
        *count += 1;
        true
    }
}

impl FrameAllocator {
    /// Cut a 2 MiB piece (aligned to its size) off the end of the roomiest region.
    fn cut_big(&mut self) -> Option<u64> {
        let mut best: Option<(usize, u64, u64)> = None;
        for i in self.current..self.count {
            let start = if i == self.current { self.next } else { self.regions[i].start };
            let end = self.regions[i].end & !(BIG_SIZE - 1);
            if end >= start + BIG_SIZE && best.map_or(true, |(_, _, room)| end - start > room) {
                best = Some((i, end, end - start));
            }
        }
        let (i, end, _) = best?;
        // What is beyond the last whole piece: single frames.
        let mut frame = end;
        while frame + PAGE <= self.regions[i].end {
            unsafe { *(frame as *mut u64) = self.free_head };
            self.free_head = frame;
            frame += PAGE;
        }
        self.regions[i].end = end - BIG_SIZE;
        self.used += BIG_FRAMES;
        Some(end - BIG_SIZE)
    }
}

fn clear_big(piece: u64) {
    unsafe {
        asm!("rep stosq", inout("rcx") BIG_SIZE / 8 => _, inout("rdi") piece => _, in("rax") 0u64,
             options(nostack, preserves_flags));
    }
}

/// 2 MiB of zeros, aligned to its size.
fn alloc_big() -> Option<u64> {
    let taken = BIG.lock().take();
    let (piece, clean) = match taken {
        Some(found) => found,
        None => (FRAMES.lock().cut_big()?, false),
    };
    if !clean {
        clear_big(piece);
    }
    Some(piece)
}

fn free_big(piece: u64, clean: bool) {
    if !BIG.lock().give(piece, clean) {
        for i in 0..BIG_FRAMES {
            free_frame(piece + i * PAGE);
        }
    }
}

/// The task that keeps the stock: a sixth of the memory, 768 MiB at most.
pub fn keep_big_pieces() {
    let total = FRAMES.lock().total;
    let want = ((total * PAGE / 6).min(768 * MIB) / BIG_SIZE) as usize;
    loop {
        let (have, dirty) = {
            let mut big = BIG.lock();
            big.clearing = big.clean_count < want;
            (big.clean_count, if big.clean_count < want { big.take_dirty() } else { None })
        };
        let piece = if have >= want { None } else { dirty.or_else(|| FRAMES.lock().cut_big()) };
        match piece {
            Some(piece) => {
                clear_big(piece);
                let kept = {
                    let mut big = BIG.lock();
                    big.clearing = false;
                    big.give(piece, true)
                };
                if !kept {
                    free_big(piece, false);
                }
                // (others first, where there is only one processor)
                if crate::smp::online() > 1 { crate::sched::yield_now() } else { crate::sched::sleep_ms(10) }
            }
            None => {
                BIG.lock().clearing = false;
                crate::sched::sleep_ms(250)
            }
        }
    }
}

// ---------------------------------------------------------------- paging

const PTE_PRESENT: u64 = 1;
const PTE_WRITE: u64 = 1 << 1;
const PTE_HUGE: u64 = 1 << 7;
/// Not to be run as code. (Zero on a processor without it.)
static PTE_NX: AtomicU64 = AtomicU64::new(0);

fn no_run() -> u64 {
    PTE_NX.load(Ordering::Relaxed)
}

/// Switch on the "not code" bit in page tables, and have the kernel itself
/// obey read-only pages. (The other processors get the same registers.)
unsafe fn protect_pages() {
    #[allow(unused_unsafe)]
    let cpuid = |leaf: u32| unsafe { core::arch::x86_64::__cpuid(leaf) };
    if cpuid(0x8000_0000).eax >= 0x8000_0001 && cpuid(0x8000_0001).edx & (1 << 20) != 0 {
        asm!("rdmsr", "or eax, 0x800", "wrmsr", in("ecx") 0xC000_0080u32, out("eax") _, out("edx") _, options(nostack));
        PTE_NX.store(1 << 63, Ordering::Relaxed);
    }
    asm!("mov {t}, cr0", "or {t}, 0x10000", "mov cr0, {t}", t = out(reg) _, options(nostack));
}

/// CR4: the kernel cannot run programs' memory (SMEP), nor read or write it
/// other than through its own view (SMAP: `copy_from` and `copy_to` are the
/// only ways); programs cannot ask where the kernel's tables are (UMIP). As
/// far as the processor has them. (The other processors get the same CR4.)
unsafe fn guard_from_programs() {
    #[allow(unused_unsafe)]
    let cpuid = |leaf: u32| unsafe { core::arch::x86_64::__cpuid_count(leaf, 0) };
    if cpuid(0).eax < 7 {
        return;
    }
    let f = cpuid(7);
    let bits = (f.ebx as u64 >> 7 & 1) << 20 | (f.ebx as u64 >> 20 & 1) << 21 | (f.ecx as u64 >> 2 & 1) << 11;
    asm!("mov {t}, cr4", "or {t}, {bits}", "mov cr4, {t}", t = out(reg) _, bits = in(reg) bits, options(nostack));
}

/// What keeps the kernel and programs apart here, for /proc/cpuinfo.
pub fn guards() -> &'static [(u32, &'static str)] {
    &[(20, "smep"), (21, "smap"), (11, "umip")]
}

/// The kernel's own code can be run but not changed, its constants can only
/// be read. That needs small pages where the kernel is; `pds` finds the
/// table entry for an address.
unsafe fn protect_kernel(entry_of: impl Fn(u64) -> *mut u64) {
    extern "C" {
        static __ImageBase: u8;
    }
    let base = core::ptr::addr_of!(__ImageBase) as u64;
    let u16_at = |a: u64| (a as *const u16).read_unaligned() as u64;
    let u32_at = |a: u64| (a as *const u32).read_unaligned() as u64;
    let pe = base + u32_at(base + 60);
    if u16_at(base) != 0x5A4D || u32_at(pe) != 0x4550 || base % PAGE != 0 {
        return; // (the firmware kept no header: leave it all as it was)
    }
    let (sections, first, size) = (u16_at(pe + 6), pe + 24 + u16_at(pe + 20), u32_at(pe + 24 + 56));
    let mut big = base & !(BIG_SIZE - 1);
    while big < base + size {
        let table = alloc_zeroed_frame() as *mut u64;
        for i in 0..512 {
            table.add(i).write((big + i as u64 * PAGE) | PTE_PRESENT | PTE_WRITE | no_run());
        }
        for s in 0..sections {
            let at = first + s * 40;
            let (from, flags) = (base + u32_at(at + 12), u32_at(at + 36));
            let to = from + u32_at(at + 8);
            let mut page = from.max(big);
            while page < to.min(big + BIG_SIZE) {
                let bits = if flags & 0x2000_0000 != 0 { 0 } else if flags & 0x8000_0000 != 0 { PTE_WRITE | no_run() } else { no_run() };
                table.add(((page - big) / PAGE) as usize).write(page | PTE_PRESENT | bits);
                page += PAGE;
            }
        }
        *entry_of(big) = table as u64 | PTE_PRESENT | PTE_WRITE;
        big += BIG_SIZE;
    }
}

// ---------------------------------------------------------------- kernel stacks
//
// Each has its own place in an area of its own, with nothing mapped below
// it: running out of stack is a fault at once, not a change to whatever
// memory comes before. Places are used again, never unmapped.

const STACK_AREA: u64 = 376 * GIB; // (up to the MMIO window)
const STACK_SPACING: u64 = 128 * 1024;
pub const KERNEL_STACK: u64 = 64 * 1024;
pub const KERNEL_STACKS: usize = 4096;

struct StackPlaces {
    free: [u16; KERNEL_STACKS],
    free_count: usize,
    next: usize,
}

static STACKS: IrqLock<StackPlaces> = IrqLock::new(StackPlaces { free: [0; KERNEL_STACKS], free_count: 0, next: 0 });

/// A kernel stack; dropping it gives its place back.
pub struct KernelStack(u16);

impl KernelStack {
    pub fn new() -> Option<KernelStack> {
        let mut stacks = STACKS.lock();
        if stacks.free_count > 0 {
            stacks.free_count -= 1;
            return Some(KernelStack(stacks.free[stacks.free_count]));
        }
        if stacks.next == KERNEL_STACKS {
            return None;
        }
        let stack = KernelStack(stacks.next as u16);
        let mut page = stack.top() - KERNEL_STACK;
        while page < stack.top() {
            if unsafe { !map_kernel_page(page) } {
                core::mem::forget(stack); // (what is mapped of it is used by the next try)
                return None;
            }
            page += PAGE;
        }
        stacks.next += 1;
        Some(stack)
    }

    pub fn top(&self) -> u64 {
        STACK_AREA + (self.0 as u64 + 1) * STACK_SPACING
    }
}

impl Drop for KernelStack {
    fn drop(&mut self) {
        let mut stacks = STACKS.lock();
        let n = stacks.free_count;
        stacks.free[n] = self.0;
        stacks.free_count += 1;
    }
}

/// Is this address where a kernel stack ends (the empty room below one)?
pub fn below_kernel_stack(address: u64) -> bool {
    (STACK_AREA..STACK_AREA + KERNEL_STACKS as u64 * STACK_SPACING).contains(&address) && address % STACK_SPACING < STACK_SPACING - KERNEL_STACK
}

/// Give a page of the kernel's own area memory. (Every process shares the
/// tables below the kernel's first entry, so it is there for all.)
unsafe fn map_kernel_page(virt: u64) -> bool {
    let idx = indices(virt);
    let mut table = kernel_address_space() as *mut u64;
    for &i in &idx[..3] {
        let entry = table.add(i);
        if *entry & PTE_PRESENT == 0 {
            let Some(frame) = try_alloc_zeroed_frame() else { return false };
            *entry = frame | PTE_PRESENT | PTE_WRITE;
        }
        table = (*entry & PTE_ADDR) as *mut u64;
    }
    let entry = table.add(idx[3]);
    if *entry & PTE_PRESENT == 0 {
        let Some(frame) = try_alloc_zeroed_frame() else { return false };
        *entry = frame | PTE_PRESENT | PTE_WRITE | no_run();
    }
    true
}

/// Replace the firmware's page tables with our own: an identity map of
/// everything below `limit` using 2 MiB pages, except the first 2 MiB, which
/// stays unmapped so null-pointer dereferences fault instead of scribbling.
unsafe fn init_paging(limit: u64) -> u64 {
    protect_pages();
    let gibs = ((limit + GIB - 1) / GIB).clamp(4, STACK_AREA / GIB);
    let pml4 = alloc_zeroed_frame() as *mut u64;
    let pdpt = alloc_zeroed_frame() as *mut u64;
    pml4.write(pdpt as u64 | PTE_PRESENT | PTE_WRITE);
    for g in 0..gibs {
        let pd = alloc_zeroed_frame() as *mut u64;
        for i in 0..512u64 {
            let addr = g * GIB + i * 2 * MIB;
            if addr != 0 {
                pd.add(i as usize).write(addr | PTE_PRESENT | PTE_WRITE | PTE_HUGE | no_run());
            }
        }
        pdpt.add(g as usize).write(pd as u64 | PTE_PRESENT | PTE_WRITE);
    }
    protect_kernel(|address| ((*pdpt.add((address / GIB) as usize) & PTE_ADDR) as *mut u64).add((address % GIB / BIG_SIZE) as usize));
    asm!("mov cr3, {}", in(reg) pml4 as u64, options(nostack, preserves_flags));
    guard_from_programs();
    KERNEL_PML4.store(pml4 as u64, Ordering::Relaxed);
    IDENTITY_LIMIT.store(gibs * GIB, Ordering::Relaxed);
    gibs
}

/// A free page of conventional memory below 640 KiB, if the firmware left
/// one. Secondary CPUs start in 16-bit real mode and can only run code there.
static LOW_PAGE: AtomicU64 = AtomicU64::new(0);

pub fn low_page() -> Option<u64> {
    let page = LOW_PAGE.load(Ordering::Relaxed);
    (page != 0).then_some(page)
}

/// Temporarily identity-map (or unmap again) the first 2 MiB, which is
/// normally left unmapped to catch null pointers. Needed while secondary
/// CPUs run their start-up code from low memory.
pub fn map_low_memory(mapped: bool) {
    unsafe {
        let pml4 = kernel_address_space() as *const u64;
        let pdpt = (*pml4 & PTE_ADDR) as *const u64;
        let pd = (*pdpt & PTE_ADDR) as *mut u64;
        *pd = if mapped { PTE_PRESENT | PTE_WRITE | PTE_HUGE } else { 0 };
    }
    flush_tlb();
}

/// Discard this CPU's cached address translations.
pub fn flush_tlb() {
    unsafe {
        asm!("mov {tmp}, cr3", "mov cr3, {tmp}", tmp = out(reg) _, options(nostack, preserves_flags));
    }
}

/// End of the identity-mapped region set up at boot.
static IDENTITY_LIMIT: AtomicU64 = AtomicU64::new(0);
/// Device registers that lie beyond it are mapped into this window of
/// otherwise unused kernel address space, wherever they physically are.
const MMIO_WINDOW_START: u64 = 384 * GIB;
const MMIO_WINDOW_END: u64 = 512 * GIB;
static MMIO_NEXT: AtomicU64 = AtomicU64::new(MMIO_WINDOW_START);

/// Make a device's memory-mapped registers reachable and return the address
/// to use for them. Devices below the identity-mapped limit are used as-is;
/// firmware often places others far higher (even above 512 GiB), and those
/// get a mapping in the kernel's MMIO window.
pub fn map_mmio(phys: u64, len: u64) -> Option<u64> {
    let end = phys.checked_add(len)?;
    if end <= IDENTITY_LIMIT.load(Ordering::Relaxed) {
        return Some(phys);
    }
    let first = phys & !(2 * MIB - 1);
    let size = ((end + 2 * MIB - 1) & !(2 * MIB - 1)) - first;
    let virt = MMIO_NEXT.fetch_add(size, Ordering::Relaxed);
    if virt.max(IDENTITY_LIMIT.load(Ordering::Relaxed)) != virt || virt + size > MMIO_WINDOW_END {
        return None; // window exhausted, or RAM reaches into it
    }
    unsafe {
        // The kernel's PDPT is shared by every process, so a mapping added
        // here is visible everywhere.
        let pml4 = kernel_address_space() as *const u64;
        let pdpt = (*pml4 & PTE_ADDR) as *mut u64;
        let mut offset = 0;
        while offset < size {
            let v = virt + offset;
            let pdpt_entry = pdpt.add((v / GIB) as usize);
            if *pdpt_entry & PTE_PRESENT == 0 {
                *pdpt_entry = try_alloc_zeroed_frame()? | PTE_PRESENT | PTE_WRITE;
            }
            let pd = (*pdpt_entry & PTE_ADDR) as *mut u64;
            *pd.add(((v / (2 * MIB)) % 512) as usize) = (first + offset) | PTE_PRESENT | PTE_WRITE | PTE_HUGE | no_run();
            offset += 2 * MIB;
        }
    }
    Some(virt + (phys - first))
}

// ---------------------------------------------------------------- user address spaces
//
// The kernel lives in the low 512 GiB (PML4 slot 0), mapped supervisor-only.
// Every process gets its own PML4 that shares slot 0 with the kernel and owns
// everything above it. User memory is mapped with 4 KiB pages.

const PTE_USER: u64 = 1 << 2;
const PTE_ADDR: u64 = 0x000F_FFFF_FFFF_F000;

/// Start of the address range processes may use (PML4 slot 2).
pub const USER_BASE: u64 = 0x100_0000_0000;
pub const USER_END: u64 = USER_BASE + (1 << 39);

static KERNEL_PML4: AtomicU64 = AtomicU64::new(0);
static VM_LOCK: IrqLock<()> = IrqLock::new(());

pub fn kernel_address_space() -> u64 {
    KERNEL_PML4.load(Ordering::Relaxed)
}

pub fn current_address_space() -> u64 {
    let cr3: u64;
    unsafe { asm!("mov {}, cr3", out(reg) cr3, options(nomem, nostack, preserves_flags)) };
    cr3 & PTE_ADDR
}

pub fn switch_address_space(pml4: u64) {
    if current_address_space() != pml4 {
        unsafe { asm!("mov cr3, {}", in(reg) pml4, options(nostack, preserves_flags)) };
    }
}

/// One zeroed 4 KiB page of physical memory, e.g. for a device driver's
/// control structures. Its address is usable as-is (identity mapped).
pub fn try_alloc_zeroed_frame() -> Option<u64> {
    let frame = alloc_frame()?;
    unsafe { core::ptr::write_bytes(frame as *mut u8, 0, PAGE as usize) };
    Some(frame)
}

pub fn new_address_space() -> Option<u64> {
    let pml4 = try_alloc_zeroed_frame()?;
    unsafe {
        let kernel = kernel_address_space() as *const u64;
        (pml4 as *mut u64).write(kernel.read());
    }
    Some(pml4)
}

fn indices(virt: u64) -> [usize; 4] {
    [
        ((virt >> 39) & 511) as usize,
        ((virt >> 30) & 511) as usize,
        ((virt >> 21) & 511) as usize,
        ((virt >> 12) & 511) as usize,
    ]
}

// ---------------------------------------------------------------- promised pages
//
// Memory a program asks for is only written down at first: an entry in the
// page tables that is not present, with PTE_PROMISED and the rights it will
// have (and PTE_HUGE for 2 MiB at once). The page itself comes when it is
// first touched, by the program (arch::handle_exception) or by the kernel
// for it (`settle`). What a program was told it has is counted, and is there
// when it is touched: `room_for` goes by what is in use and what is
// promised. Only stacks are not counted, as few use more than a page or two.

const PTE_PROMISED: u64 = 1 << 11;
const PTE_COUNTED: u64 = 1 << 52;
/// Pages promised, and not there yet.
static PROMISED: AtomicU64 = AtomicU64::new(0);
/// So many pages come at once, where they are promised: what is next to a
/// page is mostly wanted soon.
const AROUND: u64 = 16;

fn uncount(entry: u64, pages: u64) {
    if entry & PTE_COUNTED != 0 {
        PROMISED.fetch_sub(pages, Ordering::Relaxed);
    }
}

/// Promise `first..end` (whole pages), leaving alone what is there already.
/// Writable, not code. False: no memory for the tables.
pub fn promise_user(pml4: u64, first: u64, end: u64, counted: bool) -> bool {
    if first < USER_BASE || end > USER_END {
        return false;
    }
    let bits = PTE_PROMISED | PTE_WRITE | PTE_USER | no_run() | if counted { PTE_COUNTED } else { 0 };
    let mut page = first;
    while page < end {
        let _guard = VM_LOCK.lock(); // (let go now and then: this may be long)
        let idx = indices(page);
        unsafe {
            let mut table = pml4 as *mut u64;
            let mut size = 0;
            for (level, &i) in idx[..3].iter().enumerate() {
                let entry = table.add(i);
                if level == 2 && *entry == 0 && page % BIG_SIZE == 0 && page + BIG_SIZE <= end {
                    *entry = bits | PTE_HUGE;
                    if counted {
                        PROMISED.fetch_add(BIG_FRAMES, Ordering::Relaxed);
                    }
                    size = BIG_SIZE;
                    break;
                }
                if *entry & PTE_HUGE != 0 {
                    size = BIG_SIZE - page % BIG_SIZE; // (there or promised)
                    break;
                }
                if *entry & PTE_PRESENT == 0 {
                    let Some(fresh) = try_alloc_zeroed_frame() else { return false };
                    *entry = fresh | PTE_PRESENT | PTE_WRITE | PTE_USER;
                }
                table = (*entry & PTE_ADDR) as *mut u64;
            }
            if size == 0 {
                for i in idx[3]..512 {
                    if page + size >= end {
                        break;
                    }
                    if *table.add(i) == 0 {
                        *table.add(i) = bits;
                        if counted {
                            PROMISED.fetch_add(1, Ordering::Relaxed);
                        }
                    }
                    size += PAGE;
                }
            }
            page += size;
        }
    }
    true
}

/// An entry for 2 MiB (there or promised) becomes a table of 512.
unsafe fn split(entry: *mut u64) -> bool {
    let Some(table) = try_alloc_zeroed_frame() else { return false };
    let (piece, bits) = (*entry & PTE_ADDR & !(BIG_SIZE - 1), *entry & !(PTE_ADDR | PTE_HUGE) | *entry & PTE_PROMISED);
    let there = *entry & PTE_PRESENT != 0;
    for i in 0..512 {
        (table as *mut u64).add(i).write(bits | if there { piece + i as u64 * PAGE } else { 0 });
    }
    *entry = table | PTE_PRESENT | PTE_WRITE | PTE_USER;
    true
}

/// If the page at `virt` is only promised, have it there. Not to be called
/// with VM_LOCK held.
pub fn settle(pml4: u64, virt: u64) {
    let mut piece: Option<u64> = None;
    let mut no_big = false;
    loop {
        {
            let _guard = VM_LOCK.lock();
            let Some((entry, big)) = (unsafe { entry_of(pml4, virt) }) else { break };
            unsafe {
                let was = *entry;
                if was & PTE_PROMISED == 0 {
                    break; // (another thread was first)
                }
                if !big {
                    settle_around(entry, virt);
                    break;
                }
                if let Some(ready) = piece.take() {
                    uncount(was, BIG_FRAMES);
                    *entry = ready | PTE_PRESENT | was & !(PTE_PROMISED | PTE_COUNTED);
                    return;
                }
                if no_big {
                    if !split(entry) {
                        break;
                    }
                    continue;
                }
            }
        }
        // (2 MiB may have to be cleared: not with the lock held.)
        piece = alloc_big();
        no_big = piece.is_none();
    }
    if let Some(unused) = piece {
        free_big(unused, true);
    }
}

/// The page of this entry, and those around it that are promised as well.
unsafe fn settle_around(entry: *mut u64, virt: u64) {
    let table = (entry as u64 & !(PAGE - 1)) as *mut u64;
    let mine = virt / PAGE % 512;
    let first = mine & !(AROUND - 1);
    for i in core::iter::once(mine).chain((first..first + AROUND).filter(|&i| i != mine)) {
        let at = table.add(i as usize);
        let was = *at;
        if was & PTE_PROMISED == 0 {
            continue;
        }
        let Some(frame) = try_alloc_zeroed_frame() else { return };
        uncount(was, 1);
        *at = frame | PTE_PRESENT | was & !(PTE_PROMISED | PTE_COUNTED);
    }
}

/// Map a fresh zeroed page at `virt` in the given address space and return
/// its physical address. If the page is already mapped, returns the existing
/// frame. None means out of memory or an address outside the user range.
pub fn map_user_page(pml4: u64, virt: u64, writable: bool) -> Option<u64> {
    map_user(pml4, virt, if writable { PTE_WRITE | no_run() } else { no_run() })
}

/// The same for a page of code, which can be run and not be changed.
pub fn map_user_code(pml4: u64, virt: u64) -> Option<u64> {
    map_user(pml4, virt, 0)
}

fn map_user(pml4: u64, virt: u64, rights: u64) -> Option<u64> {
    if !(USER_BASE..USER_END).contains(&virt) {
        return None;
    }
    settle(pml4, virt);
    // Threads of one process share its page tables and may grow them at the
    // same moment on different CPUs.
    let _guard = VM_LOCK.lock();
    let idx = indices(virt);
    unsafe {
        let mut table = pml4 as *mut u64;
        for &i in &idx[..3] {
            let entry = table.add(i);
            if *entry & PTE_PROMISED != 0 {
                return None; // (and there is no memory)
            }
            if *entry & PTE_PRESENT == 0 {
                *entry = try_alloc_zeroed_frame()? | PTE_PRESENT | PTE_WRITE | PTE_USER;
            }
            if *entry & PTE_HUGE != 0 {
                return Some((*entry & PTE_ADDR) + (virt & (BIG_SIZE - 1) & !(PAGE - 1)));
            }
            table = (*entry & PTE_ADDR) as *mut u64;
        }
        let entry = table.add(idx[3]);
        if *entry & PTE_PRESENT != 0 {
            return Some(*entry & PTE_ADDR);
        }
        if *entry != 0 {
            return None; // (promised, and there is no memory)
        }
        let frame = try_alloc_zeroed_frame()?;
        *entry = frame | PTE_PRESENT | PTE_USER | rights;
        Some(frame)
    }
}

/// Marks a page that belongs to a shared memory object rather than to the
/// process: tearing down the address space must not free it. (Bit 9 of a
/// page table entry is ignored by the CPU and free for the OS to use.)
const PTE_SHARED: u64 = 1 << 9;
/// And this one: it is another program's page (see procmem.rs).
const PTE_VIEW: u64 = 1 << 10;
/// And this one: a file of the boot disk, which nobody may write to, whatever
/// rights they ask for (all programs have the same one: see shm.rs).
const PTE_FIXED: u64 = 1 << 53;

/// The table entry for a page in use or promised, and whether it is for 2 MiB.
unsafe fn entry_of(pml4: u64, virt: u64) -> Option<(*mut u64, bool)> {
    if !(USER_BASE..USER_END).contains(&virt) {
        return None;
    }
    let idx = indices(virt);
    let mut table = pml4 as *mut u64;
    for (level, &i) in idx.iter().enumerate() {
        let entry = table.add(i);
        if *entry & (PTE_PRESENT | PTE_PROMISED) == 0 {
            return None;
        }
        if level == 3 || *entry & PTE_HUGE != 0 {
            return Some((entry, level == 2));
        }
        table = (*entry & PTE_ADDR) as *mut u64;
    }
    None
}

/// Where in physical memory a program's address is, whatever its rights: only pages
/// that are another program's are out of reach.
pub fn reach(pml4: u64, virt: u64) -> Option<u64> {
    settle(pml4, virt);
    let _guard = VM_LOCK.lock();
    reach_locked(pml4, virt)
}

/// Copy up to `len` bytes between a program's memory at `theirs`, whatever
/// its rights, and another's at `ours`: as far as the first page's end on
/// either side. How many, or None if either is not in use (or `ours` is
/// read-only and to be written).
pub fn copy_across(their_space: u64, theirs: u64, our_space: u64, ours: u64, len: u64, write: bool) -> Option<u64> {
    let n = (PAGE - theirs % PAGE).min(PAGE - ours % PAGE).min(len);
    settle(their_space, theirs);
    settle(our_space, ours);
    // Held for the copy: neither side can give the page back meanwhile.
    let _guard = VM_LOCK.lock();
    if write && unsafe { *entry_of(their_space, theirs)?.0 } & PTE_FIXED != 0 {
        return None;
    }
    let there = reach_locked(their_space, theirs)?;
    let here = translate_user(our_space, ours, !write)?;
    let (from, to) = if write { (here, there) } else { (there, here) };
    unsafe { core::ptr::copy(from as *const u8, to as *mut u8, n as usize) };
    Some(n)
}

fn reach_locked(pml4: u64, virt: u64) -> Option<u64> {
    if unsafe { *entry_of(pml4, virt)?.0 } & PTE_VIEW != 0 {
        return None;
    }
    translate_user(pml4, virt, false)
}

pub fn is_shared(pml4: u64, virt: u64) -> bool {
    let _guard = VM_LOCK.lock();
    unsafe { entry_of(pml4, virt).map_or(false, |(entry, _)| *entry & PTE_SHARED != 0) }
}

/// Copy out of a program's memory, page by page through the kernel's own
/// view of it. (Its rights may change at any moment, on another processor:
/// going through the program's own addresses could fault in the kernel.)
pub fn copy_from(pml4: u64, addr: u64, out: &mut [u8]) -> bool {
    let mut done = 0;
    while done < out.len() {
        let Some(at) = addr.checked_add(done as u64) else { return false };
        let n = ((PAGE - at % PAGE) as usize).min(out.len() - done);
        settle_if_promised(pml4, at);
        let _guard = VM_LOCK.lock(); // (or another thread could unmap it halfway)
        let Some(from) = translate_user(pml4, at, false) else { return false };
        unsafe { core::ptr::copy_nonoverlapping(from as *const u8, out.as_mut_ptr().add(done), n) };
        done += n;
    }
    true
}

/// Copy into it. Nothing is written unless all of it may be.
pub fn copy_to(pml4: u64, addr: u64, data: &[u8]) -> bool {
    if !user_range_ok(pml4, addr, data.len() as u64, true) {
        return false;
    }
    let mut done = 0;
    while done < data.len() {
        let at = addr + done as u64;
        let n = ((PAGE - at % PAGE) as usize).min(data.len() - done);
        let _guard = VM_LOCK.lock();
        let Some(to) = translate_user(pml4, at, true) else { return false };
        unsafe { core::ptr::copy_nonoverlapping(data.as_ptr().add(done), to as *mut u8, n) };
        done += n;
    }
    true
}

/// Change what a program's pages may be used for. They can always be read.
/// False (and nothing changed) if some of it is not in use.
pub fn protect_user(pml4: u64, addr: u64, len: u64, writable: bool, code: bool) -> bool {
    let Some(end) = addr.checked_add(len) else { return false };
    let _guard = VM_LOCK.lock();
    let first = addr & !(PAGE - 1);
    unsafe {
        let mut page = first;
        while page < end {
            let Some((entry, big)) = entry_of(pml4, page) else { return false };
            if *entry & PTE_FIXED != 0 && (writable || code) {
                return false;
            }
            page = if big { (page & !(BIG_SIZE - 1)) + BIG_SIZE } else { page + PAGE };
        }
        page = first;
        while page < end {
            let Some((mut entry, big)) = entry_of(pml4, page) else { return false };
            if big {
                // Its pages get different rights now: an entry for each.
                if !split(entry) {
                    return false;
                }
                entry = ((*entry & PTE_ADDR) as *mut u64).add(indices(page)[3]);
            }
            let rights = if writable { PTE_WRITE } else { 0 } | if code { 0 } else { no_run() };
            *entry = (*entry & !(PTE_WRITE | 1 << 63)) | rights;
            page += PAGE;
        }
    }
    true
}

/// Did a program fault on something its tables allow by now? (Its rights
/// were changed from another processor, and this one had the old ones.)
pub fn allows(pml4: u64, virt: u64, error: u64) -> bool {
    let _guard = VM_LOCK.lock();
    let Some((entry, _)) = (unsafe { entry_of(pml4, virt) }) else { return false };
    let entry = unsafe { *entry };
    entry & PTE_PRESENT != 0 && entry & PTE_USER != 0 && (error & 2 == 0 || entry & PTE_WRITE != 0) && (error & 16 == 0 || entry >> 63 == 0)
}

/// The first piece of memory in use at or after `from`, all with the same
/// rights: start, length, writable, code.
pub fn next_region(pml4: u64, from: u64) -> Option<(u64, u64, bool, bool)> {
    let _guard = VM_LOCK.lock();
    let mut at = from.max(USER_BASE) & !(PAGE - 1);
    let mut found: Option<(u64, u64)> = None;
    unsafe {
        while at < USER_END {
            // (Skipping empty tables whole.)
            let idx = indices(at);
            let mut table = pml4 as *const u64;
            let (mut entry, mut size) = (0, 0);
            for (level, &i) in idx.iter().enumerate() {
                entry = *table.add(i);
                size = PAGE << (9 * (3 - level));
                if entry & PTE_PRESENT == 0 || entry & PTE_HUGE != 0 || level == 3 {
                    break;
                }
                table = (entry & PTE_ADDR) as *const u64;
            }
            let used = entry & (PTE_PRESENT | PTE_PROMISED) != 0;
            let rights = entry & (PTE_WRITE | 1 << 63);
            match found {
                Some((start, was)) if !used || rights != was => return Some((start, at - start, was & PTE_WRITE != 0, was >> 63 == 0)),
                None if used => found = Some((at, rights)),
                _ => {}
            }
            at = (at & !(size - 1)) + size;
        }
    }
    found.map(|(start, was)| (start, at - start, was & PTE_WRITE != 0, was >> 63 == 0))
}

/// Have every processor forget what it remembers of the page tables: this
/// one now, the others as soon as they are told.
pub fn flush_everywhere() {
    flush_tlb();
    crate::sched::interrupt_others();
}

/// Map a page of another program.
pub fn map_view_page(pml4: u64, virt: u64, frame: u64) -> bool {
    map_foreign_page(pml4, virt, frame, PTE_SHARED | PTE_VIEW)
}

/// Map an existing frame (owned by a shared memory object) at `virt`;
/// `fixed`: only to be read.
pub fn map_shared_page(pml4: u64, virt: u64, frame: u64, fixed: bool) -> bool {
    map_foreign_page(pml4, virt, frame, PTE_SHARED | if fixed { PTE_FIXED } else { 0 })
}

fn map_foreign_page(pml4: u64, virt: u64, frame: u64, kind: u64) -> bool {
    if !(USER_BASE..USER_END).contains(&virt) {
        return false;
    }
    let _guard = VM_LOCK.lock();
    let idx = indices(virt);
    unsafe {
        let mut table = pml4 as *mut u64;
        for &i in &idx[..3] {
            let entry = table.add(i);
            if *entry & PTE_HUGE != 0 {
                return false; // (there, or promised)
            }
            if *entry & PTE_PRESENT == 0 {
                let Some(fresh) = try_alloc_zeroed_frame() else { return false };
                *entry = fresh | PTE_PRESENT | PTE_WRITE | PTE_USER;
            }
            table = (*entry & PTE_ADDR) as *mut u64;
        }
        let entry = table.add(idx[3]);
        if *entry != 0 {
            return false; // something is already mapped there
        }
        let write = if kind & PTE_FIXED != 0 { 0 } else { PTE_WRITE };
        *entry = frame | PTE_PRESENT | write | PTE_USER | kind | no_run();
    }
    true
}

/// Let a mapping made by `map_shared_page` lead to another frame. (The caller
/// has all processors forget the old one: flush_everywhere.)
pub fn turn_shared_page(pml4: u64, virt: u64, frame: u64) {
    let _guard = VM_LOCK.lock();
    let idx = indices(virt);
    unsafe {
        let mut table = pml4 as *mut u64;
        for &i in &idx[..3] {
            let entry = *table.add(i);
            if entry & PTE_PRESENT == 0 || entry & PTE_HUGE != 0 {
                return;
            }
            table = (entry & PTE_ADDR) as *mut u64;
        }
        let entry = table.add(idx[3]);
        if *entry & PTE_PRESENT != 0 && *entry & PTE_SHARED != 0 {
            *entry = *entry & !PTE_ADDR | frame;
        }
    }
}

/// Remove a mapping made by `map_shared_page` (the frame is left alone: it
/// belongs to whoever shared it). Returns false if there was none.
///
/// Only this CPU's translation cache is flushed. That is enough for a
/// process that is not running on another CPU at this moment, which is
/// what the callers ensure; others reload their tables on switching to it.
pub fn unmap_shared_page(pml4: u64, virt: u64) -> bool {
    if !(USER_BASE..USER_END).contains(&virt) {
        return false;
    }
    let _guard = VM_LOCK.lock();
    let idx = indices(virt);
    unsafe {
        let mut table = pml4 as *mut u64;
        for &i in &idx[..3] {
            let entry = *table.add(i);
            if entry & PTE_PRESENT == 0 || entry & PTE_HUGE != 0 {
                return false;
            }
            table = (entry & PTE_ADDR) as *mut u64;
        }
        let entry = table.add(idx[3]);
        if *entry & PTE_PRESENT == 0 || *entry & PTE_SHARED == 0 {
            return false;
        }
        *entry = 0;
        asm!("invlpg [{}]", in(reg) virt, options(nostack, preserves_flags));
    }
    true
}

/// Physical address behind a user virtual address, if user mode may access it.
fn translate_user(pml4: u64, virt: u64, write: bool) -> Option<u64> {
    if !(USER_BASE..USER_END).contains(&virt) {
        return None;
    }
    let idx = indices(virt);
    unsafe {
        let mut table = pml4 as *const u64;
        for (level, &i) in idx.iter().enumerate() {
            let entry = *table.add(i);
            if entry & PTE_PRESENT == 0 || entry & PTE_USER == 0 {
                return None;
            }
            if level == 2 && entry & PTE_HUGE != 0 {
                return Some((entry & PTE_ADDR) + (virt & (BIG_SIZE - 1))); // (always writable: see protect_user)
            }
            if level == 3 {
                if write && entry & PTE_WRITE == 0 {
                    return None;
                }
                return Some((entry & PTE_ADDR) | (virt & 0xFFF));
            }
            table = (entry & PTE_ADDR) as *const u64;
        }
    }
    None
}

/// `settle`, with a look first that needs no lock: most pages are there.
fn settle_if_promised(pml4: u64, virt: u64) {
    if translate_user(pml4, virt, false).is_none() {
        settle(pml4, virt);
    }
}

/// True if user mode can read (or write) every byte of `addr..addr+len`.
/// System calls use this before touching memory a process handed them.
pub fn user_range_ok(pml4: u64, addr: u64, len: u64, write: bool) -> bool {
    let Some(end) = addr.checked_add(len) else { return false };
    let mut page = addr & !(PAGE - 1);
    while page < end {
        if translate_user(pml4, page, write).is_none() {
            settle(pml4, page);
            if translate_user(pml4, page, write).is_none() {
                return false;
            }
        }
        page += PAGE;
    }
    true
}

unsafe fn count_table(table: u64, level: u32) -> u64 {
    let mut pages = 0;
    for i in 0..512 {
        let entry = *(table as *const u64).add(i);
        if entry & PTE_PRESENT != 0 {
            if level > 1 && entry & PTE_HUGE != 0 {
                pages += BIG_FRAMES;
            } else if level > 1 {
                pages += count_table(entry & PTE_ADDR, level - 1);
            } else if entry & PTE_SHARED == 0 {
                pages += 1;
            }
        }
    }
    pages
}

/// Bytes of memory a process has to itself (not what it shares).
pub fn address_space_size(pml4: u64) -> u64 {
    let _guard = VM_LOCK.lock();
    let mut pages = 0;
    unsafe {
        for i in 1..512 {
            let entry = *(pml4 as *const u64).add(i);
            if entry & PTE_PRESENT != 0 {
                pages += count_table(entry & PTE_ADDR, 3);
            }
        }
    }
    pages * PAGE
}

unsafe fn free_table(table: u64, level: u32) {
    for i in 0..512 {
        let entry = *(table as *const u64).add(i);
        if entry & PTE_PRESENT != 0 {
            if level > 1 && entry & PTE_HUGE != 0 {
                free_big(entry & PTE_ADDR, false);
            } else if level > 1 {
                free_table(entry & PTE_ADDR, level - 1);
            } else if entry & PTE_SHARED == 0 {
                free_frame(entry & PTE_ADDR);
            }
        } else if entry & PTE_PROMISED != 0 {
            uncount(entry, if level > 1 { BIG_FRAMES } else { 1 });
        }
    }
    free_frame(table);
}

/// Release every page and page table a process owned. Must not be called
/// while that address space is the active one.
pub fn free_address_space(pml4: u64) {
    unsafe {
        for i in 1..512 {
            let entry = *(pml4 as *const u64).add(i);
            if entry & PTE_PRESENT != 0 {
                free_table(entry & PTE_ADDR, 3);
            }
        }
    }
    free_frame(pml4);
}

// ---------------------------------------------------------------- heap

/// One contiguous region, shared by two allocators. Blocks over 2 KiB are
/// whole pages, taken from a list of free ranges (kept in address order, so
/// neighbours join up again when they are freed). Smaller ones come in
/// powers of two, each with its own list of freed blocks, cut from 64 KiB
/// pieces of the same region.
struct Heap {
    start: usize,
    end: usize,
    /// The first free range, or 0. Each starts with a `FreeRange`.
    ranges: usize,
    /// What is left of the piece small blocks are being cut from.
    next: usize,
    piece_end: usize,
    free: [usize; 12],
    used: usize,
}

struct FreeRange {
    size: usize,
    next: usize,
}

const SMALL_MAX: usize = 2048;
const PIECE: usize = 64 * 1024;
const PAGE_SIZE: usize = PAGE as usize;

static HEAP: IrqLock<Heap> =
    IrqLock::new(Heap { start: 0, end: 0, ranges: 0, next: 0, piece_end: 0, free: [0; 12], used: 0 });

impl Heap {
    /// The first free range with room for `size` bytes (whole pages) at a
    /// multiple of `align`; 0 if there is none.
    unsafe fn take_pages(&mut self, size: usize, align: usize) -> usize {
        let align = align.max(PAGE_SIZE);
        let mut before = 0usize;
        let mut at = self.ranges;
        while at != 0 {
            let FreeRange { size: room, next } = core::ptr::read(at as *const FreeRange);
            let ptr = (at + align - 1) & !(align - 1);
            let skipped = ptr - at;
            if skipped + size <= room {
                // What is left behind the block, then what is left before it.
                let mut after = next;
                let rest = room - skipped - size;
                if rest > 0 {
                    after = ptr + size;
                    core::ptr::write(after as *mut FreeRange, FreeRange { size: rest, next });
                }
                if skipped > 0 {
                    core::ptr::write(at as *mut FreeRange, FreeRange { size: skipped, next: after });
                    after = at;
                }
                if before == 0 {
                    self.ranges = after;
                } else {
                    (*(before as *mut FreeRange)).next = after;
                }
                return ptr;
            }
            before = at;
            at = next;
        }
        0
    }

    unsafe fn give_pages(&mut self, ptr: usize, mut size: usize) {
        let mut before = 0usize;
        let mut next = self.ranges;
        while next != 0 && next < ptr {
            before = next;
            next = (*(next as *const FreeRange)).next;
        }
        if next != 0 && ptr + size == next {
            let joined = core::ptr::read(next as *const FreeRange);
            size += joined.size;
            next = joined.next;
        }
        if before != 0 && before + (*(before as *const FreeRange)).size == ptr {
            let range = &mut *(before as *mut FreeRange);
            range.size += size;
            range.next = next;
            return;
        }
        core::ptr::write(ptr as *mut FreeRange, FreeRange { size, next });
        if before == 0 {
            self.ranges = ptr;
        } else {
            (*(before as *mut FreeRange)).next = ptr;
        }
    }
}

/// How big a block is for this request.
fn block_size(layout: Layout) -> usize {
    let size = layout.size().max(layout.align()).max(16);
    if size <= SMALL_MAX { size.next_power_of_two() } else { layout.size().max(1).div_ceil(PAGE_SIZE) * PAGE_SIZE }
}

fn is_small(layout: Layout) -> bool {
    layout.size().max(layout.align()) <= SMALL_MAX
}

/// Can the heap take `len` more bytes and keep a reserve for the kernel's
/// own work? Asked before storing what programs send, which must be able to
/// fail without taking the kernel down.
pub fn heap_has_room(len: usize) -> bool {
    let h = HEAP.lock();
    let size = h.end - h.start;
    h.used.saturating_add(len) < size - size / 16
}

/// How big the kernel's heap is, and how much of it is in use.
pub fn heap_state() -> (usize, usize) {
    let h = HEAP.lock();
    (h.end - h.start, h.used)
}

/// An empty Vec with room for `len` bytes, or None.
pub fn try_room(len: usize) -> Option<alloc::vec::Vec<u8>> {
    let mut out = alloc::vec::Vec::new();
    (heap_has_room(len) && out.try_reserve_exact(len).is_ok()).then_some(out)
}

pub struct KernelAllocator;

unsafe impl GlobalAlloc for KernelAllocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        let mut h = HEAP.lock();
        let size = block_size(layout);
        if !is_small(layout) {
            let ptr = h.take_pages(size, layout.align());
            if ptr != 0 {
                h.used += size;
            }
            return ptr as *mut u8;
        }
        let class = size.trailing_zeros() as usize;
        let head = h.free[class];
        if head != 0 {
            h.free[class] = *(head as *const usize);
            h.used += size;
            return head as *mut u8;
        }
        let mut ptr = (h.next + size - 1) & !(size - 1);
        if ptr + size > h.piece_end {
            ptr = h.take_pages(PIECE, PAGE_SIZE);
            if ptr == 0 {
                return null_mut();
            }
            h.piece_end = ptr + PIECE;
        }
        h.next = ptr + size;
        h.used += size;
        ptr as *mut u8
    }

    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        let mut h = HEAP.lock();
        let size = block_size(layout);
        h.used -= size;
        if !is_small(layout) {
            h.give_pages(ptr as usize, size);
            return;
        }
        let class = size.trailing_zeros() as usize;
        *(ptr as *mut usize) = h.free[class];
        h.free[class] = ptr as usize;
    }
}

// ---------------------------------------------------------------- init + stats

pub struct Stats {
    pub total_bytes: u64,
    pub used_bytes: u64,
    pub heap_size: usize,
    pub heap_used: usize,
    pub mapped_gib: u64,
}

static MAPPED_GIB: IrqLock<u64> = IrqLock::new(0);

pub fn init(boot: &BootInfo) {
    let mut ram_top = 0u64;
    {
        let mut f = FRAMES.lock();
        for d in boot.memory_map() {
            let start = d.start;
            let end = (d.start + d.pages * PAGE).min(STACK_AREA); // (more than that is not used)
            // Types 1..=10 are real RAM of one kind or another (loader, boot
            // services, runtime, conventional, ACPI); the rest is MMIO/reserved.
            if (1..=10).contains(&d.kind) && end > ram_top {
                ram_top = end;
            }
            if d.kind != MEM_CONVENTIONAL {
                continue;
            }
            // Note one free page in low memory for starting other CPUs.
            let low = start.max(0x8000);
            if LOW_PAGE.load(Ordering::Relaxed) == 0 && low + PAGE <= end.min(0x9F000) {
                LOW_PAGE.store(low, Ordering::Relaxed);
            }
            // Leave the first 2 MiB alone: it is unmapped once paging is ours.
            let start = start.max(2 * MIB);
            if end <= start || f.count == MAX_REGIONS {
                continue;
            }
            let i = f.count;
            f.regions[i] = Region { start, end };
            f.count += 1;
            f.total += (end - start) / PAGE;
        }
        f.next = f.regions[0].start;
        assert!(f.count > 0, "firmware reported no usable memory");
    }

    // Heap: a quarter of RAM up to 64 MiB, or an eighth up to 512 MiB (files
    // live in it), shrinking if fragmented.
    let total_bytes = FRAMES.lock().total * PAGE;
    let mut heap_bytes = (total_bytes / 4).clamp(4 * MIB, 64 * MIB).max((total_bytes / 8).min(512 * MIB)) & !(PAGE - 1);
    let heap_start = loop {
        if let Some(addr) = FRAMES.lock().alloc_contiguous(heap_bytes / PAGE) {
            break addr;
        }
        heap_bytes /= 2;
        assert!(heap_bytes >= MIB, "no contiguous memory for the kernel heap");
    };
    {
        let mut h = HEAP.lock();
        h.start = heap_start as usize;
        h.end = (heap_start + heap_bytes) as usize;
        unsafe { h.give_pages(heap_start as usize, heap_bytes as usize) };
    }

    let fb_end = if boot.has_fb { boot.fb_base + boot.fb_size as u64 } else { 0 };
    let gibs = unsafe { init_paging(ram_top.max(fb_end)) };
    *MAPPED_GIB.lock() = gibs;
}

/// Memory kept back for the kernel, and for starting what is needed to put
/// things right (a shell, the system monitor): programs that ask for more
/// do not get it (see syscall::sbrk).
pub fn reserve() -> u64 {
    (FRAMES.lock().total * PAGE / 24).clamp(12 * MIB, 96 * MIB)
}

/// Can a program have this many bytes more? `small`: it has little so far,
/// and gets some of what is kept back, so that one that takes everything
/// does not keep the others from starting.
pub fn room_for(bytes: u64, small: bool) -> bool {
    let s = stats();
    let kept = if small { reserve() / 3 } else { reserve() };
    let promised = PROMISED.load(Ordering::Relaxed) * PAGE;
    s.total_bytes.saturating_sub(s.used_bytes + promised) >= bytes.saturating_add(kept)
}

pub fn stats() -> Stats {
    let stock = {
        let big = BIG.lock();
        (big.clean_count + big.dirty_count + big.clearing as usize) as u64 * BIG_FRAMES
    } + STACKS.lock().free_count as u64 * (KERNEL_STACK / PAGE);
    let (total, used) = {
        let f = FRAMES.lock();
        (f.total * PAGE, f.used.saturating_sub(stock) * PAGE)
    };
    let (heap_size, heap_used) = {
        let h = HEAP.lock();
        (h.end - h.start, h.used)
    };
    Stats { total_bytes: total, used_bytes: used, heap_size, heap_used, mapped_gib: *MAPPED_GIB.lock() }
}

/// Copy of the usable-RAM regions as they stand now, for `memmap`.
pub fn regions(out: &mut [Region; MAX_REGIONS]) -> usize {
    let f = FRAMES.lock();
    out[..f.count].copy_from_slice(&f.regions[..f.count]);
    f.count
}

pub const REGION_CAPACITY: usize = MAX_REGIONS;
