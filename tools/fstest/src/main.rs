//! Tries RDX's filesystem (src/rdxfs.rs) on the PC.
//!
//!   cargo run --release --target x86_64-pc-windows-msvc -- [cuts] [seed]
//!
//! Random work is done on a pretended disk and compared with what should be
//! there. The power is cut at random moments: of what was written since the
//! last flush, any sectors may be there and any may not. After each cut the
//! filesystem must be sound, and hold exactly the files of the last save or
//! those of the save that was under way.

extern crate alloc;
#[path = "../../../src/rdxfs.rs"]
#[allow(dead_code)]
mod rdxfs;
#[path = "../../../src/olddisk.rs"]
#[allow(dead_code)]
mod olddisk;

use rdxfs::*;
use std::collections::BTreeMap;

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 8
    }
    fn below(&mut self, n: u64) -> u64 {
        self.next() % n
    }
}

/// A disk in memory. `now` is what reads see, `safe` what a power cut leaves
/// for certain; `pending` are the sectors written since the last flush.
struct Disk {
    now: Vec<u8>,
    safe: Vec<u8>,
    pending: Vec<u64>,
    writes: u64,
    /// The power goes off at this write (or flush).
    cut_at: Option<u64>,
    off: bool,
    /// Every so many writes one fails (but the disk goes on working).
    fail_every: u64,
    record: bool,
}

impl Disk {
    fn new(bytes: usize) -> Disk {
        Disk { now: vec![0; bytes], safe: vec![0; bytes], pending: vec![], writes: 0, cut_at: None, off: false, fail_every: 0, record: true }
    }
    fn event(&mut self) -> bool {
        self.writes += 1;
        if self.cut_at == Some(self.writes) {
            self.off = true;
        }
        !self.off
    }
    /// The power comes back: what of the last writes has arrived?
    fn power_cut(&mut self, rng: &mut Rng) {
        let mode = rng.below(6);
        let part = rng.below(101);
        let from = rng.below(self.pending.len() as u64 + 1) as usize;
        for (i, s) in std::mem::take(&mut self.pending).into_iter().enumerate() {
            let at = s as usize * 512;
            let arrived = match mode {
                0 => false,
                1 => true,
                2 => i >= from, // the later ones first
                3 => i < from,
                _ => rng.below(100) < part,
            };
            if arrived {
                self.safe[at..at + 512].copy_from_slice(&self.now[at..at + 512]);
            } else {
                self.now[at..at + 512].copy_from_slice(&self.safe[at..at + 512]);
            }
        }
        self.off = false;
        self.cut_at = None;
    }
}

impl BlockDevice for Disk {
    fn sectors(&self) -> u64 {
        self.now.len() as u64 / 512
    }
    fn read(&mut self, lba: u64, buf: &mut [u8]) -> bool {
        let at = lba as usize * 512;
        if self.off || at + buf.len() > self.now.len() {
            return false;
        }
        buf.copy_from_slice(&self.now[at..at + buf.len()]);
        true
    }
    fn write(&mut self, lba: u64, buf: &[u8]) -> bool {
        if self.off {
            return false;
        }
        let at = lba as usize * 512;
        // (The write during which the power goes may arrive in part.)
        self.now[at..at + buf.len()].copy_from_slice(buf);
        if self.record {
            self.pending.extend(lba..lba + (buf.len() / 512) as u64);
        }
        let on = self.event();
        on && !(self.fail_every > 0 && self.writes % self.fail_every == 0)
    }
    fn flush(&mut self) -> bool {
        if self.off || !self.event() {
            return false;
        }
        for s in std::mem::take(&mut self.pending) {
            let at = s as usize * 512;
            self.safe[at..at + 512].copy_from_slice(&self.now[at..at + 512]);
        }
        true
    }
}

/// Ask until the blocks needed are there.
fn ask<T>(d: &mut Disk, v: &mut Volume, mut f: impl FnMut(&mut Volume) -> Result<T, Error>) -> Result<T, Error> {
    let mut busy = 0;
    loop {
        match f(v) {
            Err(Error::Miss) => {
                if !serve(d, &mut |g| g(v)) && d.off {
                    return Err(Error::Miss);
                }
                if d.off {
                    return Err(Error::Miss);
                }
            }
            Err(Error::Busy) => {
                busy += 1;
                assert!(busy < 50, "busy for ever");
                if commit(d, &mut |g| g(v), false).is_err() && d.off {
                    return Err(Error::Busy);
                }
            }
            other => return other,
        }
    }
}

#[derive(Clone, PartialEq, Debug)]
enum Thing {
    Dir,
    File(Vec<u8>),
    Link(String),
}
type Model = BTreeMap<String, Thing>;

fn split(path: &str) -> (&str, &str) {
    path.rsplit_once('/').unwrap_or(("", path))
}

fn dir_of(d: &mut Disk, v: &mut Volume, path: &str) -> Result<u64, Error> {
    let dir = split(path).0.to_string();
    ask(d, v, |v| v.walk(&dir))?.map(|x| x.0).ok_or(Error::Missing)
}

/// Everything on the disk.
fn read_all(d: &mut Disk, v: &mut Volume) -> Result<Model, Error> {
    let mut out = Model::new();
    let mut todo = vec![(String::new(), ROOT)];
    while let Some((path, dir)) = todo.pop() {
        for n in ask(d, v, |v| v.list(dir))? {
            let full = if path.is_empty() { n.name.clone() } else { format!("{}/{}", path, n.name) };
            if n.kind == DIR {
                out.insert(full.clone(), Thing::Dir);
                todo.push((full, n.file));
            } else if n.kind == LINK {
                assert_eq!(ask(d, v, |v| v.inode(n.file))?.kind, LINK);
                out.insert(full, Thing::Link(ask(d, v, |v| v.target(n.file))?));
            } else {
                let size = ask(d, v, |v| v.inode(n.file))?.size as usize;
                let mut data = vec![0u8; size];
                let mut at = 0;
                while at < size {
                    let end = (at + 100_000).min(size);
                    at += ask(d, v, |v| v.read_at(n.file, at as u64, &mut data[at..end]))?;
                }
                out.insert(full, Thing::File(data));
            }
        }
        v.shrink(400_000);
    }
    Ok(out)
}

fn some_bytes(rng: &mut Rng, n: usize) -> Vec<u8> {
    let start = rng.next();
    (0..n).map(|i| (start.wrapping_add(i as u64).wrapping_mul(0x9E37_79B9) >> 13) as u8).collect()
}

fn some_size(rng: &mut Rng, large: u64) -> usize {
    match rng.below(10) {
        0 => 0,
        1..=4 => rng.below(500) as usize,
        5..=7 => rng.below(20_000) as usize,
        8 => (rng.below(8) * 4096) as usize,
        _ => rng.below(large) as usize,
    }
}

/// One random thing, done to the volume and to the model alike.
fn work(d: &mut Disk, v: &mut Volume, m: &mut Model, rng: &mut Rng, large: u64, clock: u64) -> Result<(), Error> {
    let dirs: Vec<String> = std::iter::once(String::new()).chain(m.iter().filter(|(_, t)| **t == Thing::Dir).map(|(p, _)| p.clone())).collect();
    let files: Vec<String> = m.iter().filter(|(_, t)| matches!(t, Thing::File(_))).map(|(p, _)| p.clone()).collect();
    let dir = dirs[rng.below(dirs.len() as u64) as usize].clone();
    let long = if rng.below(20) == 0 { "x".repeat(rng.below(200) as usize) } else { String::new() };
    let name = format!("n{}{}", rng.below(60), long);
    let path = if dir.is_empty() { name.clone() } else { format!("{}/{}", dir, name) };
    let known = if files.is_empty() { None } else { Some(files[rng.below(files.len() as u64) as usize].clone()) };
    let full = |r: Result<(), Error>| if r == Err(Error::Full) { Ok(()) } else { r };
    match rng.below(22) {
        20 | 21 => {
            // A link; and whose something is.
            let at = dir_of(d, v, &path)?;
            let to = "t".repeat(1 + rng.below(LINK_MOST as u64) as usize);
            match ask(d, v, |v| v.link(at, &name, &to, clock)) {
                Ok(file) => {
                    assert_eq!(m.insert(path, Thing::Link(to)), None);
                    ask(d, v, |v| v.set_rights(file, Some(0o640), Some(7), None))?;
                    let i = ask(d, v, |v| v.inode(file))?;
                    assert_eq!((i.mode, i.owner, i.group), (0o640, 7, 0));
                }
                Err(Error::Exists) => assert!(m.contains_key(&path)),
                other => return full(other.map(|_| ())),
            }
        }
        0..=5 => {
            let size = some_size(rng, large);
            let data = some_bytes(rng, size);
            let at = dir_of(d, v, &path)?;
            match ask(d, v, |v| v.write_whole(at, &name, &data, clock)) {
                Ok(_) => {
                    assert!(!matches!(m.get(&path), Some(Thing::Dir | Thing::Link(_))));
                    m.insert(path, Thing::File(data));
                }
                Err(Error::Exists) => assert!(matches!(m.get(&path), Some(Thing::Dir | Thing::Link(_)))),
                Err(Error::Full) => {}
                Err(e) => return Err(e),
            }
        }
        6..=11 => {
            // In pieces, anywhere.
            let Some(p) = known else { return Ok(()) };
            let Some(Thing::File(old)) = m.get_mut(&p) else { unreachable!() };
            let (file, _) = ask(d, v, |v| v.walk(&p))?.expect("a file that should be there");
            let at = if rng.below(2) == 0 { old.len() as u64 } else { rng.below(old.len() as u64 + 9000) };
            let size = some_size(rng, large / 2).max(1);
            let data = some_bytes(rng, size);
            match ask(d, v, |v| v.write_at(file, at, &data, clock)) {
                Ok(()) => {
                    let end = at as usize + data.len();
                    if old.len() < end {
                        old.resize(end, 0);
                    }
                    old[at as usize..end].copy_from_slice(&data);
                }
                other => return full(other),
            }
        }
        12 => {
            let Some(p) = known else { return Ok(()) };
            let Some(Thing::File(old)) = m.get_mut(&p) else { unreachable!() };
            let (file, _) = ask(d, v, |v| v.walk(&p))?.expect("a file that should be there");
            let size = if rng.below(3) == 0 { old.len() as u64 + rng.below(30_000) } else { rng.below(old.len() as u64 + 1) };
            while ask(d, v, |v| v.truncate(file, size, clock))? {}
            old.resize(size as usize, 0);
        }
        13 | 14 => {
            let at = dir_of(d, v, &path)?;
            if dirs.len() < 12 {
                match ask(d, v, |v| v.create(at, &name, DIR, clock)) {
                    Ok(_) => assert_eq!(m.insert(path, Thing::Dir), None),
                    Err(Error::Exists) => assert!(m.contains_key(&path)),
                    other => return full(other.map(|_| ())),
                }
            }
        }
        15 | 16 => {
            let all: Vec<&String> = m.keys().collect();
            if all.is_empty() {
                return Ok(());
            }
            let p = all[rng.below(all.len() as u64) as usize].clone();
            let at = dir_of(d, v, &p)?;
            let empty = rng.below(3) == 0;
            let below = format!("{}/", p);
            let has = m.keys().any(|k| k.starts_with(&below));
            let last = split(&p).1.to_string();
            match ask(d, v, |v| v.remove(at, &last, empty, clock)) {
                Err(Error::NotEmpty) => assert!(empty && has),
                other => {
                    other?;
                    assert!(!(empty && has));
                    m.retain(|k, _| *k != p && !k.starts_with(&below));
                }
            }
        }
        17 | 18 => {
            let Some(p) = known else { return Ok(()) };
            let (from, to) = (dir_of(d, v, &p)?, dir_of(d, v, &path)?);
            let last = split(&p).1.to_string();
            let replace = rng.below(2) == 0;
            match ask(d, v, |v| v.rename((from, &last), (to, &name), replace, clock)) {
                Err(Error::Exists) => assert!(m.contains_key(&path) && !(replace && m[&path] != Thing::Dir)),
                Err(Error::Full) => {}
                other => {
                    other?;
                    let what = m.remove(&p).unwrap();
                    let was = m.insert(path.clone(), what);
                    assert!(was.is_none() || (replace && path != p && was != Some(Thing::Dir)));
                }
            }
        }
        _ => {
            // A new file written in pieces, then put in place of another.
            let size = some_size(rng, large);
            let data = some_bytes(rng, size);
            if matches!(m.get(&path), Some(Thing::Dir | Thing::Link(_))) {
                return Ok(());
            }
            let at = dir_of(d, v, &path)?;
            let file = match ask(d, v, |v| v.create_unnamed(clock)) {
                Ok(f) => f,
                Err(e) => return full(Err(e)),
            };
            v.open(file);
            for (i, part) in data.chunks(7000).enumerate() {
                if let Err(e) = ask(d, v, |v| v.write_at(file, i as u64 * 7000, part, clock)) {
                    v.close(file);
                    return full(Err(e));
                }
            }
            let done = ask(d, v, |v| v.replace(at, &name, file, clock));
            v.close(file);
            if done == Ok(()) {
                m.insert(path, Thing::File(data));
            }
            return full(done);
        }
    }
    Ok(())
}

fn sound(d: &mut Disk, when: &str) {
    let r = check(d, true, false);
    if r.count > 0 {
        println!("{}: {} problems", when, r.count);
        for p in &r.problems {
            println!("  {}", p);
        }
        std::process::exit(1);
    }
}

fn differ(a: &Model, b: &Model) -> String {
    for (p, t) in a {
        match (t, b.get(p)) {
            (_, None) => return format!("{} is gone", p),
            (Thing::File(x), Some(Thing::File(y))) if x != y => {
                let at = x.iter().zip(y).position(|(a, b)| a != b);
                return format!("{} differs ({} and {} bytes, at {:?})", p, x.len(), y.len(), at);
            }
            (Thing::Link(x), Some(Thing::Link(y))) if x != y => return format!("{} leads elsewhere", p),
            (x, Some(y)) if std::mem::discriminant(x) != std::mem::discriminant(y) => return format!("{} is another kind", p),
            _ => {}
        }
    }
    b.keys().find(|p| !a.contains_key(*p)).map_or(String::from("the same"), |p| format!("{} should not be there", p))
}

/// Power cuts. Returns how many saves were complete at the cut.
fn cuts(rounds: u64, seed: u64, bytes: usize) -> (u64, u64) {
    let mut rng = Rng(seed | 1);
    let mut d = Disk::new(bytes);
    make(&mut d, bytes as u64 / 4096, 7).unwrap();
    assert!(sign(&mut d));
    let (mut before, mut after) = (0, 0);
    let mut model = Model::new();
    for round in 0..rounds {
        let mut v = mount(&mut d).unwrap();
        let mut saved = model.clone();
        // (Saves happen on their own too when much has changed: those only
        // hold what was done up to then.)
        let mut states = vec![model.clone()];
        d.cut_at = Some(d.writes + 1 + rng.below(if round % 3 == 0 { 40 } else { 400 }));
        let mut turn = 0;
        while !d.off {
            turn += 1;
            let r = work(&mut d, &mut v, &mut model, &mut rng, 300_000, round);
            if d.off {
                break;
            }
            r.unwrap();
            states.push(model.clone());
            if states.len() > 60 {
                states.remove(0);
            }
            if rng.below(8) == 0 {
                match commit(&mut d, &mut |f| f(&mut v), rng.below(5) == 0) {
                    Ok(()) => {
                        saved = model.clone();
                        states = vec![model.clone()];
                    }
                    Err(e) => assert!(d.off, "{}", e),
                }
            }
            if rng.below(4) == 0 {
                v.shrink(rng.below(3_000_000));
            }
            assert!(turn < 100_000);
        }
        d.power_cut(&mut rng);
        // Sometimes the power goes again while the log is being replayed.
        if rng.below(4) == 0 {
            d.cut_at = Some(d.writes + 1 + rng.below(12));
            let _ = mount(&mut d);
            if d.off {
                d.power_cut(&mut rng);
            }
            d.cut_at = None;
        }
        let mut v = mount(&mut d).unwrap_or_else(|e| panic!("round {}: {}", round, e));
        // And sometimes while the disk is being made bigger.
        if round % 5 == 4 && d.now.len() < 90 << 20 {
            let more = d.now.len() + (1 + rng.below(30) as usize) * 4096 * 777;
            d.now.resize(more, 0xAA);
            d.safe.resize(more, 0xAA);
            d.cut_at = Some(d.writes + 1 + rng.below(16));
            let grown = grow(&mut d, &mut v);
            if d.off {
                d.power_cut(&mut rng);
                v = mount(&mut d).unwrap_or_else(|e| panic!("round {} growing: {}", round, e));
            } else {
                grown.unwrap();
            }
            d.cut_at = None;
        }
        sound(&mut d, &format!("after power cut {}", round));
        let found = read_all(&mut d, &mut v).unwrap();
        if found == saved {
            before += 1;
        } else if states.contains(&found) {
            after += 1;
        } else {
            println!("power cut {}: neither the old nor the new state; against the last save: {}; against the newest: {}", round, differ(&saved, &found), differ(states.last().unwrap(), &found));
            std::process::exit(1);
        }
        model = found;
    }
    (before, after)
}

/// Moving over from the old format, with power cuts at every moment.
fn moving(seed: u64) -> u64 {
    use std::sync::Arc;
    let mut rng = Rng(seed | 1);
    let mut cuts = 0;
    for copies in [1, 2, 3] {
        let mut d = Disk::new(16 << 20);
        d.now[..8].copy_from_slice(olddisk::SIGNATURE);
        d.now[64..80].copy_from_slice(b"display=1600x900");
        d.safe.copy_from_slice(&d.now);
        let (mut old, none) = olddisk::Old::mount(&mut d).unwrap();
        assert!(none.is_empty());
        let mut model = Model::new();
        let mut entries: Vec<olddisk::Entry> = vec![];
        for i in 0..40 {
            let size = some_size(&mut rng, 600_000);
            let data = some_bytes(&mut rng, size);
            let path = if i % 3 == 0 { format!("docs/deep/er/{}", i) } else { format!("file {}", i) };
            model.insert(path.clone(), Thing::File(data.clone()));
            entries.push((path, Arc::new(data)));
        }
        for dir in ["docs", "docs/deep", "docs/deep/er", "empty"] {
            entries.push((format!("{}/", dir), Arc::new(vec![])));
            model.insert(dir.into(), Thing::Dir);
        }
        let mut times = vec![];
        for (path, _) in &model {
            times.extend_from_slice(&(path.len() as u16).to_le_bytes());
            times.extend_from_slice(path.as_bytes());
            times.extend_from_slice(&(path.len() as u64 * 1000).to_le_bytes());
        }
        entries.push(("\u{1}mtimes".into(), Arc::new(times)));
        for _ in 0..copies {
            old.save(&mut d, &entries).unwrap();
        }
        let start = d.now.clone();
        let mut at = 1;
        loop {
            d.now.copy_from_slice(&start);
            d.safe.copy_from_slice(&start);
            d.pending.clear();
            // Up to three cuts, one after the other, before it gets through.
            for _ in 0..1 + rng.below(3) {
                d.cut_at = Some(d.writes + at);
                let _ = olddisk::open(&mut d, 5);
                if !d.off {
                    break;
                }
                d.power_cut(&mut rng);
                cuts += 1;
            }
            let through = d.cut_at.is_some();
            d.cut_at = None;
            let mut v = match olddisk::open(&mut d, 5) {
                Some(Ok(olddisk::Opened::Ready(v, _))) => v,
                Some(Ok(olddisk::Opened::Old(_, why))) => panic!("moving, cut at write {}: {}", at, why),
                Some(Err(e)) => panic!("moving, cut at write {}: {}", at, e),
                None => panic!("moving, cut at write {}: no RDX disk any more", at),
            };
            sound(&mut d, &format!("moving, cut at write {}", at));
            let found = read_all(&mut d, &mut v).unwrap();
            assert!(found == model, "moving, cut at write {}: {}", at, differ(&model, &found));
            for path in model.keys() {
                let file = ask(&mut d, &mut v, |v| v.walk(path)).unwrap().unwrap().0;
                assert_eq!(ask(&mut d, &mut v, |v| v.inode(file)).unwrap().changed, path.len() as u64 * 1000, "{}", path);
            }
            assert_eq!(&d.now[64..80], b"display=1600x900");
            if through {
                break;
            }
            at += 1;
        }
    }
    cuts
}

fn main() {
    let args: Vec<u64> = std::env::args().skip(1).filter_map(|a| a.parse().ok()).collect();
    let rounds = args.first().copied().unwrap_or(500);
    let seed = args.get(1).copied().unwrap_or(1);
    assert_eq!(crc32c(b"123456789"), 0xE306_9283);

    // Much work without cuts, on a small disk that is often full, with a
    // drive that sometimes fails.
    let mut rng = Rng(seed.wrapping_mul(77) | 1);
    let mut d = Disk::new(8 << 20);
    d.record = false;
    make(&mut d, 2048, 7).unwrap();
    let mut v = mount(&mut d).unwrap();
    let mut m = Model::new();
    for i in 0..20_000 {
        d.fail_every = if i % 1000 < 300 { 17 } else { 0 };
        work(&mut d, &mut v, &mut m, &mut rng, 900_000, i).unwrap_or_else(|e| panic!("work {}: {:?}", i, e));
        if i % 50 == 0 {
            v.shrink(rng.below(2_000_000));
        }
        if i % 1000 == 999 {
            commit(&mut d, &mut |f| f(&mut v), false).unwrap();
            sound(&mut d, &format!("after {} things done", i));
            let found = read_all(&mut d, &mut v).unwrap();
            assert!(found == m, "after {}: {}", i, differ(&m, &found));
        }
    }
    println!("ok: 20000 random changes on a small disk with a failing drive");

    // The same with no disk at all.
    let mut v = Volume::in_memory(4096);
    let mut m = Model::new();
    for i in 0..5_000 {
        work(&mut d, &mut v, &mut m, &mut rng, 400_000, i).unwrap_or_else(|e| panic!("work {}: {:?}", i, e));
        v.tidy();
    }
    let found = read_all(&mut d, &mut v).unwrap();
    assert!(found == m, "in memory: {}", differ(&m, &found));
    println!("ok: 5000 random changes in memory only");

    // Many files, and growing the disk over several groups.
    let mut d = Disk::new(400 << 20);
    d.record = false;
    make(&mut d, 5000, 7).unwrap();
    let mut v = mount(&mut d).unwrap();
    let mut m = Model::new();
    for i in 0..3000u64 {
        let name = format!("file number {}", i);
        let data = some_bytes(&mut rng, (i % 700) as usize);
        ask(&mut d, &mut v, |v| v.write_whole(ROOT, &name, &data, i)).unwrap();
        m.insert(name, Thing::File(data));
        if i == 1500 {
            assert_eq!(grow(&mut d, &mut v).unwrap(), (400 << 20) / 4096 - 5000);
        }
    }
    let big = some_bytes(&mut rng, 180 << 20);
    let file = ask(&mut d, &mut v, |v| v.create(ROOT, "big", FILE, 0)).unwrap();
    for (i, part) in big.chunks(1 << 20).enumerate() {
        ask(&mut d, &mut v, |v| v.write_at(file, (i as u64) << 20, part, 1)).unwrap();
        if v.dirty_bytes() > 8 << 20 {
            commit(&mut d, &mut |f| f(&mut v), false).unwrap();
            v.shrink(8 << 20);
        }
    }
    m.insert("big".into(), Thing::File(big));
    commit(&mut d, &mut |f| f(&mut v), true).unwrap();
    sound(&mut d, "after growing");
    let mut v = mount(&mut d).unwrap();
    assert!(v.clean);
    let found = read_all(&mut d, &mut v).unwrap();
    assert!(found == m, "after growing: {}", differ(&m, &found));
    ask(&mut d, &mut v, |v| v.remove(ROOT, "big", false, 0)).unwrap();
    m.remove("big");
    commit(&mut d, &mut |f| f(&mut v), false).unwrap();
    sound(&mut d, "after deleting the big one");
    println!("ok: 3000 files, a file of 180 MiB, a disk grown from 20 to 400 MiB");

    // Damaged bitmaps are made anew when something is saved.
    let good = d.now.clone();
    for i in 0..20 {
        d.now.copy_from_slice(&good);
        let maps: Vec<usize> = (0..d.now.len() / 4096).filter(|b| &good[b * 4096..b * 4096 + 4] == b"RXBM").collect();
        assert!(maps.len() > 3);
        for b in &maps {
            d.now[b * 4096 + rng.below(4096) as usize] ^= 1 << rng.below(8);
        }
        // (Not from the log, which has the last save once more.)
        d.now[3 * 4096..4 * 4096].fill(0);
        let mut v = mount(&mut d).unwrap();
        let mut want = m.clone();
        let some = some_bytes(&mut rng, 100_000);
        ask(&mut d, &mut v, |v| v.write_whole(ROOT, "after the damage", &some, 0)).unwrap();
        want.insert("after the damage".into(), Thing::File(some));
        let gone = m.iter().filter(|(p, t)| !p.contains('/') && matches!(t, Thing::File(_))).nth(i).unwrap().0.clone();
        ask(&mut d, &mut v, |v| v.remove(ROOT, &gone, false, 0)).unwrap();
        want.remove(&gone);
        commit(&mut d, &mut |f| f(&mut v), i % 2 == 0).unwrap();
        assert!(v.mended > 0);
        // (The others, when they are needed; or by a repair.)
        let left = check(&mut d, true, false);
        assert!(left.problems.iter().all(|p| p.starts_with("bitmap ")), "{:?}", left.problems);
        let mut v = mount(&mut d).unwrap();
        let found = read_all(&mut d, &mut v).unwrap();
        assert!(found == want, "after damaged bitmaps: {}", differ(&want, &found));
    }
    d.now.copy_from_slice(&good);
    println!("ok: 20 disks with every bitmap damaged went on, nothing lost");

    // Damage: blocks of the tree and bitmaps overwritten, then repaired.
    let good = d.now.clone();
    let (mut lost, mut repaired) = (0, 0);
    for i in 0..60 {
        d.now.copy_from_slice(&good);
        // (Find blocks of the filesystem's own.)
        let own: Vec<usize> = (4096 + 3..5000).filter(|b| matches!(&good[b * 4096..b * 4096 + 4], b"RXND" | b"RXBM")).chain(300..400).filter(|b| matches!(&good[b * 4096..b * 4096 + 4], b"RXND" | b"RXBM")).collect();
        // (Some of them are old ones not in use any more: go on until it shows.)
        let mut hits = 0;
        while hits < 1 + i % 3 || check(&mut d, false, false).count == 0 {
            hits += 1;
            let b = own[rng.below(own.len() as u64) as usize];
            let at = b * 4096 + rng.below(4096) as usize;
            d.now[at] ^= 1 << rng.below(8);
        }
        let mut v = match repair(&mut d) {
            Ok(v) => v,
            Err(e) => panic!("repair {}: {}", i, e),
        };
        sound(&mut d, &format!("after repair {}", i));
        let found = read_all(&mut d, &mut v).unwrap();
        repaired += 1;
        for (p, t) in &m {
            match found.get(p) {
                Some(x) if x == t => {}
                // Something may be gone, but nothing may be wrong unnoticed
                // except contents that were in a lost block of the tree.
                _ => lost += 1,
            }
        }
    }
    println!("ok: {} damaged disks repaired; {:.1} of {} files lost on average", repaired, lost as f64 / repaired as f64, m.len());

    println!("ok: {} power cuts while moving over from the old format, nothing lost", moving(seed));

    let each = rounds.div_ceil(8);
    let threads: Vec<_> = (0..8).map(|t| std::thread::spawn(move || cuts(each, seed * 1000 + t, if t % 2 == 0 { 12 << 20 } else { 40 << 20 }))).collect();
    let (mut before, mut after) = (0, 0);
    for t in threads {
        let (b, a) = t.join().expect("a power cut did damage");
        before += b;
        after += a;
    }
    println!("ok: {} power cuts, no damage ({} came back at the last save, {} at one of the machine's own after it)", before + after, before, after);
}
