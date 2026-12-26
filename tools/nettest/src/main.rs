//! Tries RDX's TCP (src/tcp.rs) on the PC.
//!
//!   cargo run --release --target x86_64-pc-windows-msvc -- [rounds] [seed]
//!
//! Two ends talk over pretended lines that lose, delay, double and reorder
//! packets, forget SACK, and have a certain speed and queue. What arrives has
//! to be what was sent, both have to come to an end, and lines of known speed
//! have to be used well. Then random segments, which may do no harm.

extern crate alloc;
#[path = "../../../src/tcp.rs"]
#[allow(dead_code)]
mod tcp;
mod line;

use std::collections::BTreeMap;
use tcp::*;

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 8
    }
    fn below(&mut self, n: u64) -> u64 {
        self.next() % n.max(1)
    }
    /// True `n` times in 10,000.
    fn chance(&mut self, n: u64) -> bool {
        self.below(10_000) < n
    }
}

#[derive(Clone, Copy, Debug)]
struct Line {
    /// Bytes per second.
    speed: u64,
    /// One way, in microseconds.
    delay: u64,
    /// Bytes that may wait for the line.
    queue: u64,
    /// In 10,000.
    loss: u64,
    late: u64,
    double: u64,
    sack: bool,
    scale: bool,
}

const A: Ip = [10, 0, 0, 1];
const B: Ip = [10, 0, 0, 2];

/// Packets on their way in one direction.
struct Way {
    line: Line,
    free_at: u64,
    under_way: BTreeMap<(u64, u64), Vec<u8>>,
    count: u64,
    lost: u64,
}

impl Way {
    fn new(line: Line) -> Way {
        Way { line, free_at: 0, under_way: BTreeMap::new(), count: 0, lost: 0 }
    }
    fn put(&mut self, now: u64, mut packet: Vec<u8>, rng: &mut Rng) {
        self.count += 1;
        check_sum(&packet);
        if packet[13] & SYN != 0 {
            // An old machine on the way, or at the other end.
            let header = (packet[12] >> 4) as usize * 4;
            let mut i = 20;
            while i < header {
                let len = if packet[i] <= 1 { 1 } else { packet[i + 1] as usize };
                if packet[i] == 4 && !self.line.sack || packet[i] == 3 && !self.line.scale {
                    packet[i..i + len].fill(1);
                }
                i += len;
            }
        }
        let size = packet.len() as u64 + 34;
        let start = self.free_at.max(now);
        if (start - now) * self.line.speed / 1_000_000 > self.line.queue || rng.chance(self.line.loss) {
            self.lost += 1;
            return;
        }
        self.free_at = start + size * 1_000_000 / self.line.speed;
        let mut at = self.free_at + self.line.delay;
        if rng.chance(self.line.late) {
            at += rng.below(self.line.delay + 3000);
        }
        if rng.chance(self.line.double) {
            self.under_way.insert((at + rng.below(2000), self.count << 1), packet.clone());
        }
        self.under_way.insert((at, self.count << 1 | 1), packet);
    }
    fn next(&self) -> Option<u64> {
        self.under_way.keys().next().map(|k| k.0)
    }
    fn take(&mut self, now: u64) -> Option<Vec<u8>> {
        let key = *self.under_way.keys().next()?;
        if key.0 > now {
            return None;
        }
        self.under_way.remove(&key)
    }
}

fn check_sum(s: &[u8]) {
    // (A and B give the same sum in either order)
    let mut all = [&A[..], &B[..], &[0, PROTO_TCP], &(s.len() as u16).to_be_bytes()[..]].concat();
    all.extend_from_slice(s);
    assert_eq!(checksum(&all), 0, "wrong checksum");
}

fn byte(seed: u64, i: usize) -> u8 {
    ((i as u64 ^ seed).wrapping_mul(0x9E37_79B9_7F4A_7C15) >> 56) as u8
}

/// A program at one end: writes `total` bytes, reads until the end.
struct App {
    seed: u64,
    total: usize,
    written: usize,
    read: usize,
    other_seed: u64,
    other_total: usize,
    /// Reads so much at a time, and rests so long in between (0: at once).
    gulp: usize,
    rest: u64,
    next_read: u64,
    finished_at: u64,
}

impl App {
    fn work(&mut self, t: &mut Tcp, now: u64) {
        assert!(!t.failed, "the connection failed at {} ms, {}/{} written, {}/{} read", now / 1000, self.written, self.total, self.read, self.other_total);
        if t.state == State::Established {
            while self.written < self.total {
                let n = (self.total - self.written).min(4096);
                let data: Vec<u8> = (self.written..self.written + n).map(|i| byte(self.seed, i)).collect();
                let took = t.push(&data);
                self.written += took;
                if took < n {
                    break;
                }
            }
            if self.written == self.total {
                t.fin_wanted = true;
            }
        }
        if now >= self.next_read && !t.recv_buf.is_empty() {
            let n = if self.rest == 0 { t.recv_buf.len() } else { self.gulp.min(t.recv_buf.len()) };
            for b in t.recv_buf.drain(..n) {
                assert_eq!(b, byte(self.other_seed, self.read), "wrong byte at {}", self.read);
                self.read += 1;
            }
            self.next_read = now + self.rest;
        }
        if t.peer_fin && t.recv_buf.is_empty() && self.finished_at == 0 {
            assert_eq!(self.read, self.other_total, "the end came too early");
            self.finished_at = now;
        }
    }
}

struct Outcome {
    /// Until B had everything.
    us: u64,
    packets: u64,
    lost: u64,
}

/// The kernel looks at connections every so often, in microseconds.
const TICK: u64 = 1000;

fn talk(line: Line, a_total: usize, b_total: usize, slow_reader: Option<(usize, u64)>, rng: &mut Rng) -> Outcome {
    let (mut there, mut back) = (Way::new(line), Way::new(line));
    let (sa, sb) = (rng.next(), rng.next());
    let app = |seed, total, other_seed, other_total, slow: Option<(usize, u64)>| {
        let (gulp, rest) = slow.unwrap_or((0, 0));
        App { seed, total, written: 0, read: 0, other_seed, other_total, gulp, rest, next_read: 0, finished_at: 0 }
    };
    let (mut pa, mut pb) = (app(sa, a_total, sb, b_total, None), app(sb, b_total, sa, a_total, slow_reader));
    // (numbers near where they go round)
    let mut a = Tcp::new(State::SynSent, 1000, B, 80, 0u32.wrapping_sub(rng.below(300_000) as u32));
    let mut b: Option<Tcp> = None;
    let b_first = 0u32.wrapping_sub(rng.below(300_000) as u32);
    let mut now = 1_000_000u64;
    let began = now;
    let mut out = Vec::new();
    let limit = now + 600_000_000 + (a_total + b_total) as u64 * 1_000_000 / line.speed * 50;
    let mut established = 0;
    loop {
        assert!(now < limit, "no end: {line:?}, A {:?} {}/{} B {}/{}", a.state, pa.read, b_total, pb.read, a_total);
        while let Some(p) = back.take(now) {
            a.input(A, now, &Segment::parse(&p).unwrap(), &mut out);
        }
        pa.work(&mut a, now);
        a.output(A, now, &mut out);
        for o in out.drain(..) {
            there.put(now, o.payload, rng);
        }
        while let Some(p) = there.take(now) {
            let s = Segment::parse(&p).unwrap();
            match &mut b {
                Some(b) => established += b.input(B, now, &s, &mut out) as u32,
                None if s.flags & SYN != 0 => b = Some(Tcp::answer(&s, A, b_first, 1)),
                None => {}
            }
        }
        if let Some(b) = &mut b {
            pb.work(b, now);
            b.output(B, now, &mut out);
            for o in out.drain(..) {
                back.put(now, o.payload, rng);
            }
            if a.done(now) && b.done(now) && pa.finished_at > 0 && pb.finished_at > 0 {
                break;
            }
        }
        // The next thing that happens: a packet, or the clock.
        let clock = now - now % TICK + TICK;
        now = [there.next(), back.next()].into_iter().flatten().fold(clock, u64::min).max(now + 1);
    }
    assert_eq!(established, 1);
    assert!(pa.finished_at > 0 && pb.finished_at > 0, "closed without the end being read");
    Outcome { us: pb.finished_at - began, packets: there.count + back.count, lost: there.lost + back.lost }
}

const PLAIN: Line = Line { speed: 12_500_000, delay: 10_000, queue: 250_000, loss: 0, late: 0, double: 0, sack: true, scale: true };

fn main() {
    if std::env::args().nth(1).as_deref() == Some("line") {
        return line::run(&std::env::args().skip(2).map(|a| a.parse().expect("a number")).collect::<Vec<u64>>());
    }
    let mut arguments = std::env::args().skip(1).map(|a| a.parse::<u64>().expect("a number"));
    let (rounds, seed) = (arguments.next().unwrap_or(400), arguments.next().unwrap_or(1));
    let mut rng = Rng(seed.wrapping_mul(0x9E37_79B9_7F4A_7C15) | 1);

    let mut worst = 0;
    for round in 0..rounds {
        let line = Line {
            speed: [30_000, 200_000, 1_250_000, 12_500_000, 125_000_000][rng.below(5) as usize],
            delay: [50, 1_000, 10_000, 50_000, 150_000][rng.below(5) as usize],
            queue: [8_000, 64_000, 500_000][rng.below(3) as usize],
            loss: [0, 50, 200, 500, 1500][rng.below(5) as usize],
            late: [0, 0, 100, 2000][rng.below(4) as usize],
            double: [0, 0, 100, 1000][rng.below(4) as usize],
            sack: !rng.chance(3000),
            scale: !rng.chance(3000),
        };
        let most = if line.speed < 1_000_000 { 100_000 } else { 1_500_000 };
        let (a, b) = (rng.below(most) as usize * rng.below(2) as usize, rng.below(most) as usize * rng.below(2) as usize);
        let slow = rng.chance(1500).then(|| (500 + rng.below(60_000) as usize, 1000 + rng.below(20_000)));
        if std::env::var("SHOW").is_ok() {
            println!("round {round}: {line:?} {a} {b} {slow:?}");
        }
        worst = worst.max(talk(line, a, b, slow, &mut rng).us);
    }
    println!("{rounds} conversations over bad lines: ok (the longest took {} s)", worst / 1_000_000);

    // A reader that stops for a long time, and goes on.
    talk(PLAIN, 3_000_000, 0, Some((400_000, 5_000_000)), &mut rng);
    println!("a closed window opens again: ok");

    // How well lines are used, in percent of their speed; and the least it may be.
    let mut bad = false;
    let megabit = 125_000;
    for (name, line, bytes, least) in [
        ("100 Mbit/s, 20 ms", PLAIN, 60_000_000, 85),
        ("100 Mbit/s, 20 ms, small queue", Line { queue: 60_000, ..PLAIN }, 60_000_000, 70),
        ("20 Mbit/s, 100 ms", Line { speed: 20 * megabit, delay: 50_000, ..PLAIN }, 30_000_000, 85),
        ("1 Gbit/s, 0.4 ms", Line { speed: 1000 * megabit, delay: 200, queue: 1_000_000, ..PLAIN }, 200_000_000, 85),
        ("100 Mbit/s, 1 ms, 2 % lost", Line { delay: 500, loss: 200, ..PLAIN }, 30_000_000, 50),
        ("10 Mbit/s, 10 ms, 2 % lost", Line { speed: 10 * megabit, delay: 5_000, loss: 200, ..PLAIN }, 10_000_000, 50),
        ("100 Mbit/s, 20 ms, 2 % lost", Line { loss: 200, ..PLAIN }, 10_000_000, 4),
        ("the same without SACK", Line { loss: 200, sack: false, ..PLAIN }, 10_000_000, 3),
        ("100 Mbit/s, 20 ms, 10 % late", Line { late: 1000, ..PLAIN }, 30_000_000, 15),
    ] {
        let o = talk(line, bytes, 0, None, &mut rng);
        let percent = bytes as u64 * 100 * 1_000_000 / o.us / line.speed;
        let ok = percent >= least;
        bad |= !ok;
        println!("{name}: {} KB/s, {percent} % of the line, {} of {} packets lost{}", bytes as u64 * 1000 / o.us, o.lost, o.packets, if ok { "" } else { "   TOO SLOW" });
    }
    assert!(!bad);

    // Random segments at every stage: whatever they do to the connection,
    // nothing may break.
    for _ in 0..rounds * 10 {
        let mut t = Tcp::new(State::SynSent, 1, B, 2, rng.next() as u32);
        let mut out = Vec::new();
        let mut now = 1_000_000;
        t.output(A, now, &mut out);
        let iss = t.snd_nxt;
        let mut theirs = rng.next() as u32;
        let mut ours = iss.wrapping_add(1);
        for step in 0..60 {
            let mut s = vec![0u8; 20];
            let near = |rng: &mut Rng, x: u32| if rng.chance(300) { rng.next() as u32 } else { x.wrapping_add(rng.below(9000) as u32).wrapping_sub(rng.below(4000) as u32) };
            let (sequence, acknowledged) = if step == 0 || rng.chance(3000) { (theirs, ours) } else { (near(&mut rng, theirs), near(&mut rng, ours)) };
            s[4..8].copy_from_slice(&sequence.to_be_bytes());
            s[8..12].copy_from_slice(&acknowledged.to_be_bytes());
            s[13] = if step == 0 { SYN | ACK } else if rng.chance(300) { rng.next() as u8 & 0x3F } else { ACK | if rng.chance(300) { FIN } else { 0 } };
            s[14..16].copy_from_slice(&(rng.next() as u16 >> rng.below(16)).to_be_bytes());
            match rng.below(4) {
                0 => s.extend_from_slice(&[2, 4, rng.next() as u8, rng.next() as u8, 4, 2, 3, 3, rng.next() as u8, 1, 1, 1]),
                1 => {
                    s.extend_from_slice(&[1, 1, 5, 18]);
                    for _ in 0..4 {
                        let edge = near(&mut rng, ours);
                        s.extend_from_slice(&edge.to_be_bytes());
                    }
                }
                2 => s.extend((0..rng.below(10) * 4).map(|_| rng.next() as u8)),
                _ => {}
            }
            s[12] = ((s.len() / 4) as u8) << 4;
            if rng.chance(200) {
                s[12] = rng.next() as u8;
            }
            if step > 0 {
                s.extend((0..rng.below(3000) * rng.below(2)).map(|_| 7u8));
            }
            if let Some(segment) = Segment::parse(&s) {
                t.input(A, now, &segment, &mut out);
            }
            if step == 0 {
                theirs = theirs.wrapping_add(1);
            }
            now += rng.below(400_000);
            t.push(&vec![1; rng.below(20_000) as usize]);
            if rng.chance(500) {
                t.recv_buf.clear();
            }
            if rng.chance(100) {
                t.fin_wanted = true;
            }
            t.output(A, now, &mut out);
            ours = t.snd_nxt;
            out.clear();
        }
    }
    println!("random segments: ok");
}
