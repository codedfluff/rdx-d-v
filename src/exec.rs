//! Program loader. RDX executables are 64-bit PE files — the same container
//! format as a Windows .exe — with no imports. One that can be moved (it has
//! relocations) goes to another address every time it is started, like its
//! stack and heap: whoever finds a mistake in it cannot count on where
//! things are.
//! They are not Windows programs: they talk to the kernel through RDX system
//! calls, not the Windows API.

use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;

use crate::memory::{self, PAGE, USER_BASE};
use crate::pipe::FdTable;
use crate::{fs, sched};

/// Where programs are linked (lld-link /base), and are if they cannot be moved.
pub const IMAGE_BASE: u64 = USER_BASE + 0x40_0000;
const IMAGE_MAX: u64 = 64 * 1024 * 1024;
pub const HEAP_MAX: u64 = 16 << 30; // address space; pages are mapped as the heap grows
const STACK_PAGES: u64 = 256; // 1 MiB, promised at the start (memory.rs)
/// How far the main stack may grow: pages below the first 1 MiB are mapped
/// when first touched (see arch::handle_exception), so deep recursion works
/// without every program paying for a big stack.
pub const STACK_MAX: u64 = 8 * 1024 * 1024;
/// Where the parts of one program are.
#[derive(Clone, Copy)]
pub struct Layout {
    pub image: u64,
    pub heap: u64,
    pub stack_top: u64,
    /// The first of the other threads' stacks ends here; the next are below.
    pub threads_top: u64,
    /// From here on: shared memory, and what others put into this program.
    pub shared: u64,
    /// The screen, for the program that has it.
    pub display: u64,
}

/// Each part has a zone of its own, and lies somewhere in its first 56 GB.
const ZONE: u64 = 64 << 30;

impl Layout {
    fn random() -> Layout {
        let mut bytes = [0u8; 48];
        crate::random::fill(&mut bytes);
        let place = |zone: u64, step: u64| {
            let at = zone as usize * 8 - 8;
            let r = u64::from_le_bytes(bytes[at..at + 8].try_into().unwrap_or([0; 8]));
            USER_BASE + zone * ZONE + r % ((56 << 30) / step) * step
        };
        Layout {
            image: place(1, 0x1_0000),
            heap: place(2, 2 << 20), // (whole big pages)
            stack_top: place(3, PAGE) + (1 << 30),
            threads_top: place(4, PAGE) + (1 << 30),
            shared: place(5, PAGE),
            display: place(6, PAGE),
        }
    }

    /// The page the kernel puts into every program: where signal handlers and
    /// threads return to.
    pub fn gate(&self) -> u64 {
        self.stack_top + PAGE
    }
}

/// The longest command line, in bytes. It lies at the top of the first stack.
pub const COMMAND_MAX: u64 = 128 * 1024;
/// Between the arguments of a command line, instead of spaces, when one of them
/// has a space or a quote in it (see _start in user/rdx.c).
pub const SEPARATOR: char = '\x1f';

fn u16_at(data: &[u8], off: usize) -> Result<u16, &'static str> {
    let b = data.get(off..off + 2).ok_or("truncated executable")?;
    Ok(u16::from_le_bytes([b[0], b[1]]))
}

fn u32_at(data: &[u8], off: usize) -> Result<u32, &'static str> {
    let b = data.get(off..off + 4).ok_or("truncated executable")?;
    Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}

fn u64_at(data: &[u8], off: usize) -> Result<u64, &'static str> {
    Ok(u32_at(data, off)? as u64 | (u32_at(data, off + 4)? as u64) << 32)
}

/// The search path used when the environment has no PATH: the root
/// directory, where the shipped programs live.
pub const DEFAULT_PATH: &str = "/";
/// What people get to begin with: also the programs installed for everybody (see user/package.h).
pub const PEOPLE_PATH: &str = "/:/Apps/bin";

/// Environment variables as (name, value) pairs.
pub type Env = Vec<(String, String)>;

/// The value of a variable in an environment.
pub fn env_get<'a>(env: &'a Env, name: &str) -> Option<&'a str> {
    env.iter().find(|(n, _)| n == name).map(|(_, value)| value.as_str())
}

/// Find the program a command name refers to: a file of exactly that name
/// (or that name with ".exe" added), looked for first relative to `cwd` and
/// then in each directory of `path` (a colon-separated list, like the PATH
/// variable it comes from). A name containing a slash is a path in its own
/// right and is not searched for. Returns the file's key and its contents.
pub fn resolve(name: &str, cwd: &str, path: &str) -> Option<(String, Arc<Vec<u8>>)> {
    let mut bases: Vec<String> = alloc::vec![String::from(cwd)];
    if !name.contains('/') {
        for dir in path.split(':').filter(|d| !d.is_empty()) {
            let key = fs::resolve("", dir);
            if !bases.contains(&key) {
                bases.push(key);
            }
        }
    }
    for base in &bases {
        for candidate in [fs::resolve(base, name), fs::resolve(base, &format!("{}.exe", name))] {
            if let Some(image) = fs::read(&candidate) {
                return Some((candidate, image));
            }
            if fs::waiting() {
                return None; // (not "no", but "not yet")
            }
        }
    }
    None
}

/// Programs that always run as the system, whoever starts them: they ask who
/// it is, and do only what they are for. Only as they are on the boot disk.
const TRUSTED: &[&str] = &["sudo.exe", "login.exe", "passwd.exe"];

/// Load `image` into a fresh address space and start it as a process with
/// the given open files, working directory and environment. `cmdline` is
/// handed to the program's entry point.
pub fn spawn(
    name: &str,
    image: &[u8],
    cmdline: &str,
    fds: FdTable,
    cwd: String,
    env: Env,
) -> Result<u32, &'static str> {
    if sched::full() {
        return Err("too many programs are running");
    }
    let trusted = sched::who().0 != 0 && TRUSTED.contains(&name) && fs::is_boot(name);
    // (Nothing the caller could mislead it with.)
    let env = if trusted { alloc::vec![(String::from("PATH"), String::from(DEFAULT_PATH)), (String::from("HOME"), String::from("/"))] } else { env };
    let space = memory::new_address_space().ok_or("out of memory")?;
    match load(space, image, cmdline) {
        Ok((entry, stack, args, layout)) => {
            Ok(sched::spawn_process(name, &cmdline.replace(SEPARATOR, " "), space, entry, stack, layout, args, fds, cwd, env, trusted))
        }
        Err(e) => {
            memory::free_address_space(space);
            Err(e)
        }
    }
}

/// Returns where it starts, its stack, where its command line is, and the rest.
fn load(space: u64, image: &[u8], cmdline: &str) -> Result<(u64, u64, u64, Layout), &'static str> {
    if cmdline.len() as u64 >= COMMAND_MAX {
        return Err("the command line is too long");
    }
    // DOS header -> PE signature -> COFF header -> optional header.
    if image.get(0..2) != Some(b"MZ") {
        return Err("not an executable (no MZ header)");
    }
    let pe = u32_at(image, 0x3C)? as usize;
    if image.get(pe..pe + 4) != Some(b"PE\0\0") {
        return Err("not an executable (no PE signature)");
    }
    if u16_at(image, pe + 4)? != 0x8664 {
        return Err("executable is not x86-64");
    }
    let section_count = u16_at(image, pe + 6)? as usize;
    let opt_size = u16_at(image, pe + 20)? as usize;
    let kind = u16_at(image, pe + 22)?;
    let opt = pe + 24;
    if u16_at(image, opt)? != 0x20B {
        return Err("executable is not PE32+");
    }
    let entry_rva = u32_at(image, opt + 16)? as u64;
    let linked = u64_at(image, opt + 24)?;
    let image_size = u32_at(image, opt + 56)? as u64;
    if linked != IMAGE_BASE {
        return Err("executable is linked at the wrong base address (rebuild it with build.cmd)");
    }
    if image_size > IMAGE_MAX || entry_rva >= image_size {
        return Err("executable is malformed or too large");
    }
    // Data directory 1 is the import table: we have no DLLs to offer.
    if u32_at(image, opt + 108)? > 1 && u32_at(image, opt + 112 + 8 + 4)? != 0 {
        return Err("executable imports DLLs (Windows programs cannot run on RDX)");
    }

    // Can it be moved? (Linked with /dynamicbase, and the relocations, if it
    // needs any, are there: data directory 5.)
    let mut layout = Layout::random();
    let relocations = if u32_at(image, opt + 108)? > 5 { (u32_at(image, opt + 152)? as u64, u32_at(image, opt + 156)? as u64) } else { (0, 0) };
    if kind & 1 != 0 || u16_at(image, opt + 70)? & 0x40 == 0 {
        layout.image = IMAGE_BASE;
    }
    let base = layout.image;

    // Map each section and copy its bytes in through the physical frames.
    let sections = opt + opt_size;
    for i in 0..section_count {
        let s = sections + i * 40;
        let virt_size = u32_at(image, s + 8)? as u64;
        let rva = u32_at(image, s + 12)? as u64;
        let raw_size = u32_at(image, s + 16)? as u64;
        let raw_off = u32_at(image, s + 20)? as u64;
        let flags = u32_at(image, s + 36)?;
        let (code, writable) = (flags & 0x2000_0000 != 0, flags & 0x8000_0000 != 0);
        if code && writable {
            return Err("executable has code that can be changed (rebuild it)");
        }

        let mem_size = virt_size.max(raw_size);
        if rva % PAGE != 0 || rva + mem_size > image_size {
            return Err("executable has a malformed section");
        }
        let file_size = raw_size.min(mem_size);
        let file = image
            .get(raw_off as usize..(raw_off + file_size) as usize)
            .ok_or("executable section runs past the end of the file")?;

        // What the file has no bytes for (zeros, to be written) can wait.
        let there = if writable { file_size.next_multiple_of(PAGE).min(mem_size) } else { mem_size };
        let rest = base + rva + there;
        if there < mem_size && !memory::promise_user(space, rest, (base + rva + mem_size).next_multiple_of(PAGE), true) {
            return Err("out of memory");
        }
        let mut off = 0;
        while off < there {
            let page = base + rva + off;
            let frame = if code { memory::map_user_code(space, page) } else { memory::map_user_page(space, page, writable) };
            let frame = frame.ok_or("out of memory")?;
            if off < file_size {
                let n = (file_size - off).min(PAGE) as usize;
                unsafe { core::ptr::copy_nonoverlapping(file.as_ptr().add(off as usize), frame as *mut u8, n) };
            }
            off += PAGE;
        }
    }

    if base != linked {
        relocate(space, image, sections, section_count, relocations, base, base.wrapping_sub(linked))?;
    }

    // One read-only page of kernel-supplied code: where signal handlers
    // return to. It makes the `sigreturn` system call (number 44).
    let page = memory::map_user_code(space, layout.gate()).ok_or("out of memory")?;
    const SIGRETURN: [u8; 9] = [0xB8, 44, 0, 0, 0, 0xCD, 0x80, 0x0F, 0x0B]; // mov eax, 44; int 0x80; ud2
    const THREAD_EXIT: [u8; 9] = [0xB8, 13, 0, 0, 0, 0xCD, 0x80, 0x0F, 0x0B]; // the same with thread_exit
    unsafe {
        core::ptr::copy_nonoverlapping(SIGRETURN.as_ptr(), page as *mut u8, SIGRETURN.len());
        core::ptr::copy_nonoverlapping(THREAD_EXIT.as_ptr(), (page + sched::THREAD_RETURN) as *mut u8, THREAD_EXIT.len());
    }

    // Stack, with the command line at its top.
    let stack_top = layout.stack_top;
    if !memory::promise_user(space, stack_top - STACK_PAGES * PAGE, stack_top, false) {
        return Err("out of memory");
    }
    // (The pages are zeroed, so the string is already NUL-terminated.)
    let args = stack_top - (cmdline.len() as u64 + 1).next_multiple_of(16).max(256);
    if !memory::copy_to(space, args, cmdline.as_bytes()) {
        return Err("out of memory");
    }

    // The entry point is entered like a called function: 16-byte aligned
    // stack minus a return slot, with room above for its shadow space.
    let stack = args - 64 - 8;
    Ok((base + entry_rva, stack, args, layout))
}

/// Add `moved` to every address the program holds, as its relocations list
/// them (blocks: a page, a length, and 16 bits for each place in it).
fn relocate(space: u64, image: &[u8], sections: usize, count: usize, (rva, size): (u64, u64), base: u64, moved: u64) -> Result<(), &'static str> {
    const BAD: &str = "executable has malformed relocations";
    if size == 0 {
        return Ok(());
    }
    // Where they are in the file.
    let mut list: &[u8] = &[];
    for i in 0..count {
        let s = sections + i * 40;
        let (start, raw_size, raw_off) = (u32_at(image, s + 12)? as u64, u32_at(image, s + 16)? as u64, u32_at(image, s + 20)? as u64);
        if rva >= start && rva + size <= start + raw_size {
            let from = (raw_off + rva - start) as usize;
            list = image.get(from..from + size as usize).ok_or(BAD)?;
        }
    }
    if list.is_empty() {
        return Err(BAD);
    }
    while list.len() >= 8 {
        let (page, len) = (u32_at(list, 0)? as u64, u32_at(list, 4)? as usize);
        if page % PAGE != 0 || len < 8 || len > list.len() {
            return Err(BAD);
        }
        // (The kernel's own view of the page: it may be one the program cannot write.)
        let frame = memory::reach(space, base + page).ok_or(BAD)?;
        for at in (8..len & !1).step_by(2) {
            let entry = u16_at(list, at)? as u64;
            match (entry >> 12, entry & 0xFFF) {
                (0, _) => {} // (to fill up)
                (10, offset) if offset <= PAGE - 8 => unsafe {
                    let place = (frame + offset) as *mut u64;
                    place.write_unaligned(place.read_unaligned().wrapping_add(moved));
                },
                _ => return Err(BAD),
            }
        }
        list = &list[len..];
    }
    Ok(())
}
