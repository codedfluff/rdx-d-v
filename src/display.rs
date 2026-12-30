//! The screen and raw input, for one graphical program at a time.
//!
//! Normally the kernel's text console owns the framebuffer and every key
//! goes to the console's input queue. A program (the window server) can
//! take the display over with the display_open system call. From then on:
//!
//!   * the framebuffer is mapped into that program, which draws on it
//!     directly, and the console stops drawing (it keeps track of what it
//!     would have shown, and puts it back afterwards);
//!   * keys and mouse movement go to that program as events, read from the
//!     descriptor display_open returned. Ctrl+C is just a key: the program
//!     decides what it means.
//!
//! Closing the descriptor - which happens by itself when the program exits
//! or crashes - hands everything back to the console. So a broken
//! graphical program can never leave the machine with a dead screen.
//!
//! One more program can be put above that one, if it runs as the system: the
//! questions for a password, and the lock screen. Until it is done the other
//! one draws on nothing and gets no keys.
//!
//! Each event is 16 bytes: kind (u32: 1 key, 2 mouse, 3 wheel, 4 modifiers,
//! 5 a key going down or up), code (u32: the key's byte, or the mouse
//! buttons held: bit 0 left, 1 right, 2 middle; bit 8: a tablet), then four i16: movement since the last event (dx, dy) and the
//! pointer's position on the screen (x, y), which the kernel keeps within
//! the screen. A wheel event's dy is the steps turned (> 0: scroll down).

use alloc::collections::VecDeque;
use alloc::sync::Arc;
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

use crate::memory::{self, PAGE};
use crate::sched::{self, Process, Wait};
use crate::sync::IrqLock;
use crate::uefi::BootInfo;
use crate::console;

pub const EVENT_KEY: u32 = 1;
pub const EVENT_MOUSE: u32 = 2;
pub const EVENT_WHEEL: u32 = 3;
const EVENT_MODIFIERS: u32 = 4;
const EVENT_RAW: u32 = 5;
/// The screen is this program's again, after another was above it: all of it
/// has to be drawn anew.
const EVENT_SHOWN: u32 = 6;
/// In a mouse event's code: the device says where it is, not how far it moved.
const ABSOLUTE: u32 = 0x100;
const MAX_EVENTS: usize = 512;

#[derive(Clone, Copy)]
struct Mode {
    fb: u64,
    width: usize,
    height: usize,
    stride: usize,
    bgr: bool,
}

struct State {
    mode: Option<Mode>,
    events: VecDeque<[u8; 16]>,
    x: i32,
    y: i32,
    buttons: u32,
}

static STATE: IrqLock<State> = IrqLock::new(State { mode: None, events: VecDeque::new(), x: 0, y: 0, buttons: 0 });
static OWNED: AtomicBool = AtomicBool::new(false);
static OWNER: AtomicU32 = AtomicU32::new(0);
/// Has any mouse ever reported? (For `/proc` and the mouse program.)
static MOUSE_SEEN: AtomicBool = AtomicBool::new(false);

/// The screen modes the firmware offered at boot, and what the RDX disk
/// asked for (see uefi.rs). A fixed array: `init` runs before the heap.
struct Modes {
    list: [(u32, u32); crate::uefi::MAX_MODES],
    count: usize,
    wanted: (u32, u32),
    used: bool,
}
static MODES: IrqLock<Modes> = IrqLock::new(Modes { list: [(0, 0); crate::uefi::MAX_MODES], count: 0, wanted: (0, 0), used: false });

/// One line per mode, smallest first: "1280x800", then a tab and "current"
/// for the one in use. Then, if the RDX disk asked for a mode, a line
/// "wanted WxH used" or "wanted WxH missing".
pub fn modes() -> alloc::vec::Vec<alloc::string::String> {
    let (mut list, wanted, used) = {
        let m = MODES.lock();
        (m.list[..m.count].to_vec(), m.wanted, m.used)
    };
    let current = STATE.lock().mode.map(|m| (m.width as u32, m.height as u32));
    list.sort_by_key(|&(w, h)| (w as u64 * h as u64, w));
    let mut lines: alloc::vec::Vec<alloc::string::String> = list
        .iter()
        .map(|&(w, h)| alloc::format!("{}x{}{}", w, h, if Some((w, h)) == current { "\tcurrent" } else { "" }))
        .collect();
    if wanted != (0, 0) {
        lines.push(alloc::format!("wanted {}x{} {}", wanted.0, wanted.1, if used { "used" } else { "missing" }));
    }
    lines
}

/// Is WxH one of the modes the firmware offers?
pub fn has_mode(width: u32, height: u32) -> bool {
    let m = MODES.lock();
    m.list[..m.count].contains(&(width, height))
}

pub fn init(boot: &BootInfo) {
    *MODES.lock() = Modes { list: boot.modes, count: boot.mode_count, wanted: boot.mode_wanted, used: boot.mode_used };
    if !boot.has_fb {
        return;
    }
    let mut s = STATE.lock();
    s.mode = Some(Mode { fb: boot.fb_base, width: boot.width, height: boot.height, stride: boot.stride, bgr: boot.bgr });
    s.x = boot.width as i32 / 2;
    s.y = boot.height as i32 / 2;
}

/// Does a graphical program have the screen and the input?
pub fn owned() -> bool {
    OWNED.load(Ordering::Relaxed)
}

/// Which process has the screen (0: the console).
pub fn owner() -> u32 {
    if owned() { OWNER.load(Ordering::Relaxed) } else { 0 }
}

pub fn mouse_seen() -> bool {
    MOUSE_SEEN.load(Ordering::Relaxed)
}

/// What display_open tells the program (32 bytes): framebuffer address in
/// its memory, width, height, stride (pixels per row), pixel format (0:
/// blue, green, red, unused - 1: red, green, blue, unused), and where the
/// pointer is.
pub struct Info {
    pub address: u64,
    pub width: u32,
    pub height: u32,
    pub stride: u32,
    pub format: u32,
    pub x: i32,
    pub y: i32,
}

/// Who has the screen: a program, and the framebuffer in its memory.
struct Holder {
    pid: u32,
    process: Arc<Process>,
    pages: u64,
}

/// The program that has the screen, and one that was put above it.
struct Holders {
    usual: Option<Holder>,
    above: Option<Holder>,
    /// What the covered program draws on meanwhile: one page, over and over.
    nowhere: u64,
}

static HOLDERS: IrqLock<Holders> = IrqLock::new(Holders { usual: None, above: None, nowhere: 0 });
/// Is there one above? Then only that one gets keys and the pointer.
static ABOVE: AtomicBool = AtomicBool::new(false);
static HELD: AtomicU32 = AtomicU32::new(0);

/// Give the screen to the program `process`, mapping the framebuffer into
/// its memory at Layout::display. With `above` (for the system only) even
/// while another program has it: that one neither sees keys nor can it draw
/// until the one above is done - so it can ask for a password.
pub fn acquire(pid: u32, process: Arc<Process>, above: bool) -> Result<Info, &'static str> {
    let mode = STATE.lock().mode.ok_or("this machine has no framebuffer (started with no display?)")?;
    let mut holders = HOLDERS.lock();
    if (above && holders.above.is_some()) || (!above && holders.usual.is_some()) {
        return Err("another program already has the display");
    }
    let first = mode.fb & !(PAGE - 1);
    let covered = !above && holders.above.is_some(); // (its turn comes when that one is done)
    let pages = ((mode.stride * mode.height * 4) as u64 + (mode.fb & (PAGE - 1))).div_ceil(PAGE);
    if above && holders.nowhere == 0 {
        holders.nowhere = memory::try_alloc_zeroed_frame().ok_or("out of memory")?;
    }
    let (space, at) = (process.space, process.layout.display);
    for i in 0..pages {
        if !memory::map_shared_page(space, at + i * PAGE, if covered { holders.nowhere } else { first + i * PAGE }, false) {
            (0..i).for_each(|k| {
                memory::unmap_shared_page(space, at + k * PAGE);
            });
            return Err("could not map the framebuffer");
        }
    }
    let nowhere = holders.nowhere;
    if above {
        if let Some(under) = &holders.usual {
            for i in 0..under.pages {
                memory::turn_shared_page(under.process.space, under.process.layout.display + i * PAGE, nowhere);
            }
            memory::flush_everywhere();
        }
    }
    let holder = Some(Holder { pid, process, pages });
    if above { holders.above = holder } else { holders.usual = holder }
    if !covered {
        ABOVE.store(above, Ordering::SeqCst);
        OWNED.store(true, Ordering::SeqCst);
        OWNER.store(pid, Ordering::SeqCst);
        STATE.lock().events.clear();
        console::suspend(true);
    }
    let (x, y) = {
        let s = STATE.lock();
        (s.x, s.y)
    };
    Ok(Info {
        address: at + (mode.fb & (PAGE - 1)),
        width: mode.width as u32,
        height: mode.height as u32,
        stride: mode.stride as u32,
        format: if mode.bgr { 0 } else { 1 },
        x,
        y,
    })
}

/// Hand the screen back: to the program below, or to the console.
fn release(above: bool) {
    let mut holders = HOLDERS.lock();
    let Some(gone) = (if above { holders.above.take() } else { holders.usual.take() }) else { return };
    // (It must not draw on it any more, however long it goes on.)
    for i in 0..gone.pages {
        memory::unmap_shared_page(gone.process.space, gone.process.layout.display + i * PAGE);
    }
    if !above && holders.above.is_some() {
        // (The one above goes on.)
    } else if let Some(under) = &holders.usual {
        if let Some(mode) = STATE.lock().mode {
            let first = mode.fb & !(PAGE - 1);
            for i in 0..under.pages {
                memory::turn_shared_page(under.process.space, under.process.layout.display + i * PAGE, first + i * PAGE);
            }
        }
        ABOVE.store(false, Ordering::SeqCst);
        OWNER.store(under.pid, Ordering::SeqCst);
        let mut s = STATE.lock();
        s.events.clear();
        push(&mut s, EVENT_SHOWN, 0, 0, 0);
        push(&mut s, EVENT_MODIFIERS, HELD.load(Ordering::Relaxed), 0, 0);
    } else {
        ABOVE.store(false, Ordering::SeqCst);
        OWNED.store(false, Ordering::SeqCst);
        OWNER.store(0, Ordering::SeqCst);
        STATE.lock().events.clear();
        console::suspend(false);
    }
    drop(holders);
    memory::flush_everywhere();
    sched::wake(Wait::Input);
    sched::let_go_later(gone.process);
}

fn push(s: &mut State, kind: u32, code: u32, dx: i32, dy: i32) {
    let mut event = [0u8; 16];
    event[0..4].copy_from_slice(&kind.to_le_bytes());
    event[4..8].copy_from_slice(&code.to_le_bytes());
    let clamp = |v: i32| v.clamp(i16::MIN as i32, i16::MAX as i32) as i16;
    event[8..10].copy_from_slice(&clamp(dx).to_le_bytes());
    event[10..12].copy_from_slice(&clamp(dy).to_le_bytes());
    event[12..14].copy_from_slice(&clamp(s.x).to_le_bytes());
    event[14..16].copy_from_slice(&clamp(s.y).to_le_bytes());
    if s.events.len() >= MAX_EVENTS {
        s.events.pop_front(); // nobody is reading: forget the oldest
    }
    s.events.push_back(event);
}

/// A key, while a graphical program has the input. Returns false if the
/// console has it, in which case the caller queues it as usual.
pub fn key(code: u32) -> bool {
    if !owned() {
        return false;
    }
    push(&mut STATE.lock(), EVENT_KEY, code, 0, 0);
    sched::wake(Wait::Input);
    true
}

/// A key went down (code: the key and 0x100) or up (the key). dx: the
/// character it types by itself, 0 if none.
pub fn raw_key(key: u8, down: bool, types: u16) {
    if owned() {
        push(&mut STATE.lock(), EVENT_RAW, key as u32 | (down as u32) << 8, types as i32, 0);
        sched::wake(Wait::Input);
    }
}

/// Shift, Ctrl, Alt or Super went down or up (code: the MOD_ bits held now).
pub fn modifiers(held: u8) {
    HELD.store(held as u32, Ordering::Relaxed);
    if owned() {
        push(&mut STATE.lock(), EVENT_MODIFIERS, held as u32, 0, 0);
        sched::wake(Wait::Input);
    }
}

/// The mouse moved (dx, dy in pixels, y growing downwards) and/or its
/// buttons changed. From the PS/2 and USB mouse drivers.
pub fn mouse(dx: i32, dy: i32, buttons: u32) {
    moved(dx, dy, buttons, 0);
}

fn moved(dx: i32, dy: i32, buttons: u32, how: u32) {
    MOUSE_SEEN.store(true, Ordering::Relaxed);
    let wake = {
        let mut s = STATE.lock();
        let Some(mode) = s.mode else { return };
        s.x = (s.x + dx).clamp(0, mode.width as i32 - 1);
        s.y = (s.y + dy).clamp(0, mode.height as i32 - 1);
        let changed = buttons != s.buttons;
        s.buttons = buttons;
        if !owned() {
            return;
        }
        // Several moves in a row with nothing else in between become one,
        // so a program that is busy for a moment gets one jump, not a pile.
        let (x, y) = (s.x, s.y);
        if let Some(last) = s.events.back_mut() {
            let kind = u32::from_le_bytes([last[0], last[1], last[2], last[3]]);
            let code = u32::from_le_bytes([last[4], last[5], last[6], last[7]]);
            if !changed && kind == EVENT_MOUSE && code == buttons | how {
                let old_dx = i16::from_le_bytes([last[8], last[9]]) as i32;
                let old_dy = i16::from_le_bytes([last[10], last[11]]) as i32;
                let clamp = |v: i32| v.clamp(i16::MIN as i32, i16::MAX as i32) as i16;
                last[8..10].copy_from_slice(&clamp(old_dx + dx).to_le_bytes());
                last[10..12].copy_from_slice(&clamp(old_dy + dy).to_le_bytes());
                last[12..14].copy_from_slice(&clamp(x).to_le_bytes());
                last[14..16].copy_from_slice(&clamp(y).to_le_bytes());
                return;
            }
        }
        push(&mut s, EVENT_MOUSE, buttons | how, dx, dy);
        true
    };
    if wake {
        sched::wake(Wait::Input);
    }
}

/// The mouse wheel turned: steps > 0 towards the user (scroll down), < 0 away.
pub fn wheel(steps: i32) {
    if steps == 0 || !owned() {
        return;
    }
    {
        let mut s = STATE.lock();
        if s.mode.is_none() {
            return;
        }
        let buttons = s.buttons;
        push(&mut s, EVENT_WHEEL, buttons, 0, steps);
    }
    sched::wake(Wait::Input);
}

/// A pointing device that reports where it is rather than how far it
/// moved (a tablet, or QEMU's virtual one): x and y are 0..=range across
/// the whole screen.
/// How far the pointer goes for a mouse's movement, in percent (tablets,
/// which say where the pointer is, are not affected).
static POINTER_SPEED: AtomicU32 = AtomicU32::new(100);
/// What was left over after scaling, so slow movements are not lost.
static LEFT_OVER: IrqLock<(i32, i32)> = IrqLock::new((0, 0));

pub fn set_pointer_speed(percent: u32) {
    POINTER_SPEED.store(percent.clamp(25, 400), Ordering::Relaxed);
}

/// A mouse moved by (dx, dy): scaled by the pointer speed.
pub fn mouse_relative(dx: i32, dy: i32, buttons: u32) {
    let speed = POINTER_SPEED.load(Ordering::Relaxed) as i32;
    let (sx, sy) = {
        let mut left = LEFT_OVER.lock();
        let x = dx * speed + left.0;
        let y = dy * speed + left.1;
        *left = (x % 100, y % 100);
        (x / 100, y / 100)
    };
    mouse(sx, sy, buttons);
}

pub fn mouse_absolute(x: u32, y: u32, range: u32, buttons: u32) {
    let (dx, dy) = {
        let s = STATE.lock();
        let Some(mode) = s.mode else { return };
        let tx = (x as u64 * mode.width as u64 / (range as u64 + 1)) as i32;
        let ty = (y as u64 * mode.height as u64 / (range as u64 + 1)) as i32;
        (tx - s.x, ty - s.y)
    };
    moved(dx, dy, buttons, ABSOLUTE);
}

/// Kept in a descriptor: dropping the last copy gives the display back.
pub struct Handle {
    pub above: bool,
}

impl Handle {
    /// Take waiting events, as many whole ones as fit. (None while another
    /// is above.)
    pub fn read(&self, out: &mut [u8]) -> usize {
        let mut s = STATE.lock();
        if ABOVE.load(Ordering::SeqCst) != self.above {
            return 0;
        }
        let mut n = 0;
        while n + 16 <= out.len() {
            let Some(event) = s.events.pop_front() else { break };
            out[n..n + 16].copy_from_slice(&event);
            n += 16;
        }
        n
    }

    pub fn has_events(&self) -> bool {
        ABOVE.load(Ordering::SeqCst) == self.above && !STATE.lock().events.is_empty()
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        release(self.above);
    }
}

/// A line for /proc: who has the screen, and where the mouse is.
pub fn status() -> alloc::string::String {
    let s = STATE.lock();
    let screen = match s.mode {
        Some(m) => alloc::format!("{}x{} framebuffer", m.width, m.height),
        None => alloc::string::String::from("no framebuffer"),
    };
    let user = match owner() {
        0 => alloc::string::String::from("the text console"),
        pid => alloc::format!("process {}", pid),
    };
    alloc::format!(
        "screen:  {}, in use by {}\nmouse:   {} (pointer at {},{}, buttons {:03b})\n",
        screen,
        user,
        if mouse_seen() {
            "working"
        } else if crate::mouse::present() {
            "PS/2 mouse found, not moved yet"
        } else {
            "not heard from yet"
        },
        s.x,
        s.y,
        s.buttons
    )
}
