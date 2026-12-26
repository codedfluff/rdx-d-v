//! Sound: a driver for Intel HD Audio controllers, and the mixer above it.
//!
//! The controller plays a ring of memory over and over, 48,000 stereo
//! samples a second. One kernel task stays a little ahead of it, adding up
//! what every program's stream has waiting and writing that into the ring.
//! Programs hand over samples with system call 72 at whatever rate they
//! have; the mixer converts it. Nothing here uses interrupts.
//!
//! What is wired to the controller (the "codec" chip) describes itself as a
//! graph of small parts: converters, mixers, selectors and pins (sockets,
//! speakers). The driver looks for a way from each analog output pin back to
//! a converter and opens everything along it. Sound over HDMI or optical
//! outputs is not supported.
//!
//! Tested against QEMU's `intel-hda` and `ich9-intel-hda`; real codecs use
//! the same code but are unverified.

use alloc::collections::VecDeque;
use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU64, Ordering};

use crate::sync::IrqLock;
use crate::{arch, klog, memory, pci, sched};

/// What the card plays, in samples a second (a sample: left and right).
const RATE: u64 = 48_000;
const PAGES: usize = 32;
const PAGE_SAMPLES: usize = 1024;
/// The ring: about two thirds of a second.
const RING: u64 = (PAGES * PAGE_SAMPLES) as u64;
/// How far ahead of the card the mixer stays. It covers the times the mixing
/// task gets to run late, and is also how late a sound is heard: so it starts
/// short, and gets longer each time that was not enough.
const AHEAD_FIRST: u64 = RATE * 40 / 1000;
const AHEAD_MOST: u64 = RATE * 120 / 1000;
const MAX_STREAMS: usize = 16;

// ---------------------------------------------------------------- streams

struct Stream {
    pid: u32,
    rate: u32,
    paused: bool,
    /// Samples written but not mixed yet.
    queue: VecDeque<[i16; 2]>,
    /// How far the mixer is between the first two of them (of 2^32).
    fraction: u64,
    /// Where in the card's time the last mixed sample is.
    end: u64,
}

struct Mixer {
    ready: bool,
    streams: [Option<Stream>; MAX_STREAMS],
    /// Samples the card has played, and samples mixed for it, since it started.
    played: u64,
    mixed: u64,
    volume: u32,
    muted: bool,
    /// For /proc/sound.
    card: String,
}

static MIXER: IrqLock<Mixer> = IrqLock::new(Mixer {
    ready: false,
    streams: [const { None }; MAX_STREAMS],
    played: 0,
    mixed: 0,
    volume: 70,
    muted: false,
    card: String::new(),
});

impl Stream {
    /// How many samples a program may have waiting: a fifth of a second.
    fn room(&self) -> usize {
        (self.rate as usize / 5).saturating_sub(self.queue.len())
    }

    /// The next sample at the card's rate, if there is one.
    fn next(&mut self) -> Option<[i32; 2]> {
        let a = *self.queue.front()?;
        let b = *self.queue.get(1).unwrap_or(&a);
        let part = (self.fraction >> 17) as i32; // (of 2^15)
        let between = |x: i16, y: i16| x as i32 + (((y as i32 - x as i32) as i64 * part as i64) >> 15) as i32;
        let sample = [between(a[0], b[0]), between(a[1], b[1])];
        self.fraction += ((self.rate as u64) << 32) / RATE;
        while self.fraction >= 1 << 32 {
            self.fraction -= 1 << 32;
            self.queue.pop_front();
        }
        Some(sample)
    }
}

impl Mixer {
    fn mine(&mut self, id: u64) -> Option<&mut Stream> {
        let pid = sched::current_pid();
        self.streams.get_mut(id as usize)?.as_mut().filter(|s| s.pid == pid)
    }

    /// The sum of every stream's next sample, at the chosen volume.
    fn next(&mut self) -> [i16; 2] {
        let mut sum = [0i32; 2];
        let end = self.mixed + 1;
        for stream in self.streams.iter_mut().flatten().filter(|s| !s.paused) {
            if let Some(sample) = stream.next() {
                sum[0] += sample[0];
                sum[1] += sample[1];
                stream.end = end;
            }
        }
        self.mixed = end;
        // Loudness is heard as a curve: squaring makes the steps feel even.
        let gain = if self.muted { 0 } else { (self.volume * self.volume) as i64 };
        sum.map(|s| (s as i64 * gain / 10_000).clamp(-32768, 32767) as i16)
    }
}

/// A new stream for the calling process, or None (no card, too many streams).
pub fn open(rate: u64) -> Option<u64> {
    if !(4_000..=192_000).contains(&rate) {
        return None;
    }
    let queue = VecDeque::with_capacity(rate as usize / 5 + 1);
    let pid = sched::current_pid();
    let mut mixer = MIXER.lock();
    if !mixer.ready {
        return None;
    }
    let id = mixer.streams.iter().position(|s| s.is_none())?;
    mixer.streams[id] = Some(Stream { pid, rate: rate as u32, paused: false, queue, fraction: 0, end: 0 });
    Some(id as u64)
}

/// How many samples stream `id` would take now.
pub fn room(id: u64) -> Option<usize> {
    MIXER.lock().mine(id).map(|s| s.room())
}

/// Add 16-bit stereo samples; how many were taken.
pub fn write(id: u64, bytes: &[u8]) -> Option<u64> {
    let mut mixer = MIXER.lock();
    let stream = mixer.mine(id)?;
    let count = (bytes.len() / 4).min(stream.room());
    for s in bytes.chunks_exact(4).take(count) {
        stream.queue.push_back([i16::from_le_bytes([s[0], s[1]]), i16::from_le_bytes([s[2], s[3]])]);
    }
    Some(count as u64)
}

/// Samples of stream `id` written but not heard yet: the ones in its queue,
/// and what the card has to play before it gets to them.
pub fn waiting(id: u64) -> Option<u64> {
    let mut mixer = MIXER.lock();
    let (played, mixed) = (mixer.played, mixer.mixed);
    let stream = mixer.mine(id)?;
    let until = if stream.queue.is_empty() { stream.end } else { mixed };
    Some(stream.queue.len() as u64 + until.saturating_sub(played) * stream.rate as u64 / RATE)
}

/// The part of those that the mixer has not taken yet: when it runs out,
/// there is a gap.
pub fn queued(id: u64) -> Option<u64> {
    MIXER.lock().mine(id).map(|s| s.queue.len() as u64)
}

pub fn pause(id: u64, on: bool) -> Option<u64> {
    MIXER.lock().mine(id)?.paused = on;
    Some(0)
}

pub fn clear(id: u64) -> Option<u64> {
    MIXER.lock().mine(id)?.queue.clear();
    Some(0)
}

pub fn close(id: u64) -> Option<u64> {
    let mut mixer = MIXER.lock();
    mixer.mine(id)?;
    let old = mixer.streams[id as usize].take();
    drop(mixer);
    drop(old); // (its memory is given back without holding the mixer up)
    Some(0)
}

/// The sound.volume and sound.muted settings.
pub fn set_volume(volume: u32, muted: bool) {
    let mut mixer = MIXER.lock();
    mixer.volume = volume.min(100);
    mixer.muted = muted;
}

/// /proc/sound: name, tab, value.
pub fn status() -> Vec<String> {
    let mixer = MIXER.lock();
    let mut lines = Vec::new();
    lines.push(format!("card\t{}", if mixer.card.is_empty() { "starting" } else { &mixer.card }));
    lines.push(format!("volume\t{}", mixer.volume));
    lines.push(format!("muted\t{}", mixer.muted as u32));
    for s in mixer.streams.iter().flatten() {
        lines.push(format!("stream\tprocess {}, {} Hz{}", s.pid, s.rate, if s.paused { ", paused" } else { "" }));
    }
    lines
}

// ---------------------------------------------------------------- the controller

const GCAP: u64 = 0x00;
const GCTL: u64 = 0x08;
const STATESTS: u64 = 0x0E;
const INTCTL: u64 = 0x20;
const CORBLBASE: u64 = 0x40;
const CORBWP: u64 = 0x48;
const CORBRP: u64 = 0x4A;
const CORBCTL: u64 = 0x4C;
const CORBSIZE: u64 = 0x4E;
const RIRBLBASE: u64 = 0x50;
const RIRBWP: u64 = 0x58;
const RINTCNT: u64 = 0x5A;
const RIRBCTL: u64 = 0x5C;
const RIRBSTS: u64 = 0x5D;
const RIRBSIZE: u64 = 0x5E;
// A stream's registers, from its base.
const SD_CTL: u64 = 0x00;
const SD_LPIB: u64 = 0x04;
const SD_CBL: u64 = 0x08;
const SD_LVI: u64 = 0x0C;
const SD_FMT: u64 = 0x12;
const SD_BDL: u64 = 0x18;

/// 48 kHz, 16 bits, two channels.
const FORMAT: u32 = 0x0011;
/// The number the card's one stream goes by.
const TAG: u32 = 1;

/// The running stream's control register, to stop it when the kernel stops.
static RUNNING: AtomicU64 = AtomicU64::new(0);

/// Stop the card at once (the ring would be played over and over).
pub fn silence() {
    let ctl = RUNNING.swap(0, Ordering::Relaxed);
    if ctl != 0 {
        unsafe { (ctl as *mut u32).write_volatile(TAG << 20) };
    }
}

struct Card {
    regs: u64,
    /// The output stream's registers.
    stream: u64,
    corb: u64,
    rirb: u64,
    corb_entries: u16,
    rirb_entries: u16,
    rirb_read: u16,
    pages: [u64; PAGES],
    last_position: u32,
    codec: u32,
    /// Pins that play, and what they are for.
    speakers: Vec<u32>,
    headphones: Vec<u32>,
    speakers_off: bool,
}

/// A part of the codec.
#[derive(Clone, Default)]
struct Widget {
    id: u32,
    caps: u32,
    inputs: Vec<u32>,
    /// The input chosen by an earlier path through this part.
    chosen: Option<usize>,
}

impl Widget {
    fn kind(&self) -> u32 {
        self.caps >> 20 & 0xF
    }
}

const CONVERTER: u32 = 0;
const MIXER_PART: u32 = 2;
const SELECTOR: u32 = 3;
const PIN: u32 = 4;

/// Wait up to `ms` for `done`.
fn wait(ms: u64, mut done: impl FnMut() -> bool) -> bool {
    let end = arch::ticks() + sched::ms_to_ticks(ms) + 1;
    loop {
        if done() {
            return true;
        }
        if arch::ticks() >= end {
            return false;
        }
        core::hint::spin_loop();
    }
}

impl Card {
    fn r8(&self, reg: u64) -> u8 {
        unsafe { ((self.regs + reg) as *const u8).read_volatile() }
    }
    fn r16(&self, reg: u64) -> u16 {
        unsafe { ((self.regs + reg) as *const u16).read_volatile() }
    }
    fn r32(&self, reg: u64) -> u32 {
        unsafe { ((self.regs + reg) as *const u32).read_volatile() }
    }
    fn w8(&self, reg: u64, value: u8) {
        unsafe { ((self.regs + reg) as *mut u8).write_volatile(value) }
    }
    fn w16(&self, reg: u64, value: u16) {
        unsafe { ((self.regs + reg) as *mut u16).write_volatile(value) }
    }
    fn w32(&self, reg: u64, value: u32) {
        unsafe { ((self.regs + reg) as *mut u32).write_volatile(value) }
    }

    /// Bring up one controller and find something on it that plays.
    fn start(device: &pci::Device) -> Result<Card, &'static str> {
        device.enable();
        device.write(0x04, device.read(0x04) & 0xFFFF | 1 << 10); // (no interrupts)
        if device.read(0) & 0xFFFF == 0x8086 {
            device.write(0x44, device.read(0x44) & !7); // (its memory traffic in the normal class)
        }
        let bar = device.bar_mmio(0).ok_or("its registers have no address")?;
        let regs = memory::map_mmio(bar, 0x4000).ok_or("its registers cannot be mapped")?;
        let frame = || memory::try_alloc_zeroed_frame().ok_or("out of memory");
        let mut card = Card {
            regs,
            stream: 0,
            corb: 0,
            rirb: 0,
            corb_entries: 0,
            rirb_entries: 0,
            rirb_read: 0,
            pages: [0; PAGES],
            last_position: 0,
            codec: 0,
            speakers: Vec::new(),
            headphones: Vec::new(),
            speakers_off: false,
        };

        // Reset: the codecs report in afterwards.
        card.w32(GCTL, card.r32(GCTL) & !1);
        if !wait(100, || card.r32(GCTL) & 1 == 0) {
            return Err("it does not reset");
        }
        sched::sleep_ms(1);
        card.w32(GCTL, card.r32(GCTL) | 1);
        if !wait(100, || card.r32(GCTL) & 1 != 0) {
            return Err("it does not come out of reset");
        }
        sched::sleep_ms(10);
        card.w32(INTCTL, 0);
        let present = card.r16(STATESTS) & 0x7FFF;
        let caps = card.r16(GCAP);
        if caps >> 12 & 0xF == 0 {
            return Err("it has no output streams");
        }
        if present == 0 {
            return Err("nothing is connected to it");
        }

        // The command ring and the answer ring share nothing but the idea.
        card.corb = frame()?;
        card.rirb = frame()?;
        let list = frame()?;
        for page in card.pages.iter_mut() {
            *page = frame()?;
        }
        if caps & 1 == 0 && card.pages.iter().chain([&card.corb, &card.rirb, &list]).any(|&p| p >> 32 != 0) {
            return Err("it cannot reach the memory it was given");
        }
        card.start_rings()?;

        for codec in (0..15).filter(|c| present & 1 << c != 0) {
            card.codec = codec;
            if card.find_outputs() {
                break;
            }
        }
        if card.speakers.is_empty() && card.headphones.is_empty() {
            return Err("no analog output found");
        }

        // The ring: a list of its pages, played round and round.
        for (i, &page) in card.pages.iter().enumerate() {
            unsafe {
                ((list + i as u64 * 16) as *mut u64).write_volatile(page);
                ((list + i as u64 * 16 + 8) as *mut u64).write_volatile(PAGE_SAMPLES as u64 * 4);
            }
        }
        let inputs = (caps >> 8 & 0xF) as u64;
        card.stream = 0x80 + inputs * 0x20; // (the first output stream comes after the inputs)
        let s = card.stream;
        card.w32(s + SD_CTL, 1);
        wait(20, || card.r32(s + SD_CTL) & 1 != 0);
        card.w32(s + SD_CTL, 0);
        if !wait(20, || card.r32(s + SD_CTL) & 1 == 0) {
            return Err("its stream does not reset");
        }
        card.w32(s + SD_CBL, RING as u32 * 4);
        card.w16(s + SD_LVI, PAGES as u16 - 1);
        card.w16(s + SD_FMT, FORMAT as u16);
        card.w32(s + SD_BDL, list as u32);
        card.w32(s + SD_BDL + 4, (list >> 32) as u32);
        card.w32(s + SD_CTL, TAG << 20);
        Ok(card)
    }

    fn start_rings(&mut self) -> Result<(), &'static str> {
        self.w8(CORBCTL, 0);
        self.w8(RIRBCTL, 0);
        wait(20, || self.r8(CORBCTL) & 2 == 0 && self.r8(RIRBCTL) & 2 == 0);
        // The biggest size each supports (256, 16 or 2 entries).
        let pick = |sizes: u8| if sizes & 0x40 != 0 { (2, 256) } else if sizes & 0x20 != 0 { (1, 16) } else { (0, 2) };
        let (code, entries) = pick(self.r8(CORBSIZE));
        self.w8(CORBSIZE, code);
        self.corb_entries = entries;
        let (code, entries) = pick(self.r8(RIRBSIZE));
        self.w8(RIRBSIZE, code);
        self.rirb_entries = entries;
        self.w32(CORBLBASE, self.corb as u32);
        self.w32(CORBLBASE + 4, (self.corb >> 32) as u32);
        self.w32(RIRBLBASE, self.rirb as u32);
        self.w32(RIRBLBASE + 4, (self.rirb >> 32) as u32);
        self.w16(CORBWP, 0);
        self.w16(CORBRP, 1 << 15);
        wait(10, || self.r16(CORBRP) & 1 << 15 != 0);
        self.w16(CORBRP, 0);
        wait(10, || self.r16(CORBRP) & 1 << 15 == 0);
        self.w16(RIRBWP, 1 << 15);
        self.w16(RINTCNT, 1);
        self.w8(RIRBSTS, 5);
        // Answers are flagged (bit 0) so that the flag can be cleared: some
        // controllers stop after RINTCNT answers until it is.
        self.w8(RIRBCTL, 3);
        self.w8(CORBCTL, 2);
        if !wait(20, || self.r8(CORBCTL) & 2 != 0) {
            return Err("its command ring does not start");
        }
        Ok(())
    }

    /// Send the codec's part `id` a command (20 bits); its answer, or 0.
    fn command(&mut self, id: u32, command: u32) -> u32 {
        let next = (self.r16(CORBWP) + 1) % self.corb_entries;
        unsafe {
            ((self.corb + next as u64 * 4) as *mut u32).write_volatile(self.codec << 28 | id << 20 | command);
        }
        self.w16(CORBWP, next);
        loop {
            let read = self.rirb_read;
            if !wait(30, || self.r16(RIRBWP) % self.rirb_entries != read) {
                return 0;
            }
            self.rirb_read = (read + 1) % self.rirb_entries;
            let answer = unsafe { ((self.rirb + self.rirb_read as u64 * 8) as *const u64).read_volatile() };
            self.w8(RIRBSTS, 5);
            if answer >> 32 & 1 << 4 == 0 {
                return answer as u32; // (the others are news nobody asked for)
            }
        }
    }

    fn parameter(&mut self, id: u32, which: u32) -> u32 {
        self.command(id, 0xF0000 | which)
    }

    /// The parts a part can take its sound from.
    fn inputs_of(&mut self, id: u32) -> Vec<u32> {
        let length = self.parameter(id, 0x0E);
        let long = length & 0x80 != 0;
        let (bits, per) = if long { (16, 2) } else { (8, 4) };
        let mut found: Vec<u32> = Vec::new();
        let mut i = 0;
        while i < length & 0x7F {
            let answer = self.command(id, 0xF0200 | i);
            for k in 0..per.min((length & 0x7F) - i) {
                let entry = answer >> (k * bits) & ((1 << bits) - 1);
                let part = entry & ((1 << (bits - 1)) - 1);
                let range = entry >> (bits - 1) != 0;
                match found.last() {
                    Some(&last) if range && part > last && part - last < 128 => found.extend(last + 1..=part),
                    _ => found.push(part),
                }
            }
            i += per;
        }
        found
    }

    /// Look through the codec for output pins with a way to a converter, and
    /// open those ways. False if it has none.
    fn find_outputs(&mut self) -> bool {
        let groups = self.parameter(0, 4);
        for group in (groups >> 16 & 0xFF)..(groups >> 16 & 0xFF) + (groups & 0xFF) {
            if self.parameter(group, 5) & 0xFF != 1 {
                continue; // (a modem)
            }
            self.command(group, 0x70500); // full power
            sched::sleep_ms(10);
            let default_amp = self.parameter(group, 0x12);
            let default_input_amp = self.parameter(group, 0x0D);
            let range = self.parameter(group, 4);
            let mut parts: Vec<Widget> = Vec::new();
            for id in (range >> 16 & 0xFF)..(range >> 16 & 0xFF) + (range & 0xFF) {
                let caps = self.parameter(id, 9);
                let inputs = if caps & 1 << 8 != 0 { self.inputs_of(id) } else { Vec::new() };
                if caps & 1 << 10 != 0 {
                    self.command(id, 0x70500);
                }
                parts.push(Widget { id, caps, inputs, chosen: None });
            }
            for i in 0..parts.len() {
                // An analog pin that can play and has something attached: a
                // line output (0), a speaker (1) or headphones (2).
                if parts[i].kind() != PIN || parts[i].caps & 1 << 9 != 0 {
                    continue;
                }
                let id = parts[i].id;
                let pin_caps = self.parameter(id, 0x0C);
                let wiring = self.command(id, 0xF1C00);
                let what = wiring >> 20 & 0xF;
                if pin_caps & 1 << 4 == 0 || wiring >> 30 == 1 || what > 2 {
                    continue;
                }
                let mut path = Vec::new();
                if !find_path(&parts, i, &mut path) {
                    continue;
                }
                for &(at, input) in &path {
                    self.open_part(&mut parts[at], input, default_amp, default_input_amp);
                }
                let headphones = what == 2 && pin_caps & 1 << 3 != 0;
                self.command(id, 0x70700 | if headphones { 0xC0 } else { 0x40 });
                if pin_caps & 1 << 16 != 0 {
                    self.command(id, 0x70C02); // the amplifier outside the codec
                }
                if what == 1 {
                    self.speakers.push(id);
                } else {
                    // (sockets that cannot tell whether something is plugged
                    // in never turn the speakers off)
                    self.headphones.push(if pin_caps & 1 << 2 != 0 && wiring >> 8 & 1 == 0 { id } else { id | 1 << 31 });
                }
            }
            if !self.speakers.is_empty() || !self.headphones.is_empty() {
                return true;
            }
        }
        false
    }

    /// Let sound through a part, from its input number `input`.
    fn open_part(&mut self, part: &mut Widget, input: usize, default_amp: u32, default_input_amp: u32) {
        let id = part.id;
        if part.kind() == CONVERTER {
            self.command(id, 0x20000 | FORMAT);
            self.command(id, 0x70600 | TAG << 4);
        } else if part.kind() != MIXER_PART && part.inputs.len() > 1 {
            self.command(id, 0x70100 | input as u32);
        }
        let own = part.caps & 1 << 3 != 0;
        // The step that neither raises nor lowers is given by the part.
        if part.caps & 1 << 2 != 0 {
            let amp = if own { self.parameter(id, 0x12) } else { default_amp };
            self.command(id, 0x3B000 | amp & 0x7F);
        }
        if part.caps & 1 << 1 != 0 && part.kind() != PIN {
            let amp = if own { self.parameter(id, 0x0D) } else { default_input_amp };
            let count = if part.kind() == MIXER_PART { part.inputs.len().min(16) } else { 1 };
            for i in 0..count {
                let on = part.kind() != MIXER_PART || i == input;
                if on || part.chosen.is_none() {
                    self.command(id, 0x37000 | (i as u32) << 8 | if on { amp & 0x7F } else { 0x80 });
                }
            }
        }
        part.chosen = Some(input);
    }

    /// Headphones plugged in or pulled out: the speakers go off and on.
    fn check_sockets(&mut self) {
        if self.speakers.is_empty() {
            return;
        }
        let mut plugged = false;
        for pin in self.headphones.clone() {
            if pin >> 31 == 0 {
                plugged |= self.command(pin, 0xF0900) >> 31 != 0;
            }
        }
        if plugged != self.speakers_off {
            self.speakers_off = plugged;
            for pin in self.speakers.clone() {
                self.command(pin, 0x70700 | if plugged { 0 } else { 0x40 });
            }
        }
    }

    fn run(&mut self, on: bool) {
        let ctl = self.stream + SD_CTL;
        self.w32(ctl, TAG << 20 | if on { 2 } else { 0 });
        RUNNING.store(if on { self.regs + ctl } else { 0 }, Ordering::Relaxed);
    }

    /// How many samples the card has played since this was last asked.
    fn progress(&mut self) -> u64 {
        let size = RING as u32 * 4;
        let position = self.r32(self.stream + SD_LPIB) % size;
        let step = (position + size - self.last_position) % size / 4;
        self.last_position = (self.last_position + step * 4) % size;
        step as u64
    }

    fn put(&self, at: u64, sample: [i16; 2]) {
        let i = (at % RING) as usize;
        let page = self.pages[i / PAGE_SAMPLES] as *mut [i16; 2];
        unsafe { page.add(i % PAGE_SAMPLES).write_volatile(sample) };
    }
}

/// A way from part `at` back to a converter: (part, which input) for each
/// step. Parts already in use keep the input they have.
fn find_path(parts: &[Widget], at: usize, path: &mut Vec<(usize, usize)>) -> bool {
    let part = &parts[at];
    if path.len() > 8 || path.iter().any(|&(p, _)| p == at) {
        return false;
    }
    if part.kind() == CONVERTER {
        path.push((at, 0));
        return part.caps & 1 << 9 == 0 || path.pop().is_none(); // (not a digital one)
    }
    if !path.is_empty() && part.kind() != MIXER_PART && part.kind() != SELECTOR {
        return false;
    }
    for (i, id) in part.inputs.iter().enumerate() {
        if part.chosen.is_some_and(|c| c != i) {
            continue;
        }
        if let Some(next) = parts.iter().position(|p| p.id == *id) {
            path.push((at, i));
            if find_path(parts, next, path) {
                return true;
            }
            path.pop();
        }
    }
    false
}

// ---------------------------------------------------------------- the mixing task

pub fn start() {
    sched::spawn("sound", task);
}

fn probe() -> Option<Card> {
    let mut problem = "none";
    for device in pci::find(0x04_03_00) {
        match Card::start(&device) {
            Ok(mut card) => {
                pci::claim(&device, "hda");
                let id = card.parameter(0, 0);
                let name = format!(
                    "Intel HD Audio, codec {:04x}:{:04x}, {} output(s)",
                    id >> 16,
                    id & 0xFFFF,
                    card.speakers.len() + card.headphones.len()
                );
                klog::write_fmt(format_args!("[sound] {}\n", name));
                let mut mixer = MIXER.lock();
                mixer.card = name;
                mixer.ready = true;
                return Some(card);
            }
            Err(why) => {
                klog::write_fmt(format_args!("[sound] the HD Audio controller cannot be used: {}\n", why));
                problem = why;
            }
        }
    }
    MIXER.lock().card = if problem == "none" { String::from(problem) } else { format!("none ({})", problem) };
    None
}

fn task() {
    let Some(mut card) = probe() else { return };
    let mut running = false;
    let mut idle_since = 0;
    let mut checked = 0;
    let mut ahead = AHEAD_FIRST;
    loop {
        let now = arch::ticks();
        if now >= checked + arch::TICK_HZ {
            checked = now;
            card.check_sockets();
            // Streams of programs that ended without closing them.
            let owners: Vec<u32> = MIXER.lock().streams.iter().flatten().map(|s| s.pid).collect();
            for pid in owners.into_iter().filter(|&p| !sched::exists(p)) {
                for id in 0..MAX_STREAMS {
                    let mut mixer = MIXER.lock();
                    let gone = if mixer.streams[id].as_ref().is_some_and(|s| s.pid == pid) { mixer.streams[id].take() } else { None };
                    drop(mixer);
                    drop(gone);
                }
            }
        }
        let wanted = MIXER.lock().streams.iter().any(|s| s.is_some());
        if wanted {
            idle_since = now;
        }
        if !running {
            if !wanted {
                sched::sleep_ms(20);
                continue;
            }
            card.run(true);
            running = true;
            ahead = AHEAD_FIRST;
            let mut mixer = MIXER.lock();
            mixer.mixed = mixer.mixed.max(mixer.played);
        }
        let step = card.progress();
        let (from, to) = {
            let mut mixer = MIXER.lock();
            mixer.played += step;
            if mixer.mixed < mixer.played {
                mixer.mixed = mixer.played; // (too late: what was missed stays silent)
                ahead = (ahead + RATE * 20 / 1000).min(AHEAD_MOST);
            }
            (mixer.mixed, mixer.mixed.max(mixer.played + ahead))
        };
        let played = MIXER.lock().played;
        for at in played.saturating_sub(step)..played {
            card.put(at, [0, 0]); // (so that running late is a gap, not an echo)
        }
        // In small portions, so that the lock (which holds off interrupts)
        // is never kept long.
        let mut at = from;
        while at < to {
            let mut portion = [[0i16; 2]; 128];
            let count = (to - at).min(128) as usize;
            {
                let mut mixer = MIXER.lock();
                portion[..count].iter_mut().for_each(|s| *s = mixer.next());
            }
            for sample in &portion[..count] {
                card.put(at, *sample);
                at += 1;
            }
        }
        // A second after the last stream closed the card can rest.
        if !wanted && now > idle_since + arch::TICK_HZ {
            card.run(false);
            running = false;
        }
        sched::sleep_ms(5);
    }
}
