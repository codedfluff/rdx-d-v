//! The other end of a cable: a small machine for RDX, in QEMU, to talk to.
//!
//!   nettest line OUR-PORT QEMU-PORT LOSS LEASE
//!
//! QEMU sends its frames to OUR-PORT and takes ours at QEMU-PORT (-netdev
//! dgram). LOSS in 10,000 TCP packets are thrown away, in both directions.
//! The machine is 10.9.0.1/24: it gives out 10.9.0.50 by DHCP for LEASE
//! seconds; names two name servers, 10.9.0.2, who is there and never answers,
//! and 10.9.0.3; serves /N, N bytes, by HTTP on port 80; and on port 9 says
//! what it was sent. What happens is written down, a line for each.

use crate::tcp::*;
use crate::Rng;
use std::collections::VecDeque;
use std::net::UdpSocket;
use std::time::{Duration, Instant};

const US: Ip = [10, 9, 0, 1];
const DEAD: Ip = [10, 9, 0, 2];
const NAMES: Ip = [10, 9, 0, 3];
const THEM: Ip = [10, 9, 0, 50];
const MAC: [u8; 6] = [0x52, 0x54, 0, 9, 0, 1];

struct Talk {
    tcp: Tcp,
    port: u16,
    asked: Vec<u8>,
    left: Option<usize>,
    answer: Vec<u8>,
    count: u64,
    sum: u64,
}

struct Wire {
    socket: UdpSocket,
    to: u16,
    their_mac: [u8; 6],
}

impl Wire {
    fn frame(&self, kind: u16, payload: &[u8]) {
        let mut f = [&self.their_mac[..], &MAC[..], &kind.to_be_bytes()[..], payload].concat();
        f.resize(f.len().max(60), 0);
        let _ = self.socket.send_to(&f, ("127.0.0.1", self.to));
    }
    fn ip(&self, from: Ip, to: Ip, protocol: u8, payload: &[u8]) {
        let mut p = vec![0x45, 0, 0, 0, 0, 0, 0x40, 0, 64, protocol, 0, 0];
        p[2..4].copy_from_slice(&((20 + payload.len()) as u16).to_be_bytes());
        p.extend_from_slice(&from);
        p.extend_from_slice(&to);
        let sum = checksum(&p);
        p[10..12].copy_from_slice(&sum.to_be_bytes());
        p.extend_from_slice(payload);
        self.frame(0x0800, &p);
    }
    fn udp(&self, from: Ip, from_port: u16, to: Ip, to_port: u16, data: &[u8]) {
        let len = (8 + data.len()) as u16;
        let udp = [&from_port.to_be_bytes()[..], &to_port.to_be_bytes()[..], &len.to_be_bytes()[..], &[0, 0], data].concat();
        self.ip(from, to, 17, &udp);
    }
}

fn dhcp(wire: &Wire, m: &[u8], lease: u32) {
    if m.len() < 240 {
        return;
    }
    let mut kind = 0;
    let mut i = 240;
    while i + 2 < m.len() && m[i] != 255 {
        if m[i] == 53 {
            kind = m[i + 2];
        }
        i += 2 + m[i + 1] as usize;
    }
    let extending = m[12..16] != [0; 4];
    println!("dhcp {}", if kind == 1 { "discover" } else if extending { "extend" } else { "request" });
    let mut r = vec![0u8; 240];
    r[0] = 2;
    r[1] = 1;
    r[2] = 6;
    r[4..8].copy_from_slice(&m[4..8]);
    r[16..20].copy_from_slice(&THEM);
    r[28..34].copy_from_slice(&m[28..34]);
    r[236..240].copy_from_slice(&[99, 130, 83, 99]);
    r.extend_from_slice(&[53, 1, if kind == 1 { 2 } else { 5 }, 54, 4]);
    r.extend_from_slice(&US);
    r.extend_from_slice(&[1, 4, 255, 255, 255, 0, 3, 4]);
    r.extend_from_slice(&US);
    r.extend_from_slice(&[6, 8]);
    r.extend_from_slice(&DEAD);
    r.extend_from_slice(&NAMES);
    r.extend_from_slice(&[51, 4]);
    r.extend_from_slice(&lease.to_be_bytes());
    r.push(255);
    wire.udp(US, 67, if extending { THEM } else { [255; 4] }, 68, &r);
}

fn name_server(wire: &Wire, at: Ip, from_port: u16, q: &[u8]) {
    let mut name = String::new();
    let mut i = 12;
    while i < q.len() && q[i] != 0 {
        let end = (i + 1 + q[i] as usize).min(q.len());
        name += &(String::from_utf8_lossy(&q[i + 1..end]).into_owned() + ".");
        i = end;
    }
    println!("dns {} {}", at[3], name);
    if at == DEAD || q.len() < i + 5 {
        return;
    }
    let known = name == "far.test.";
    let mut a = q[..i + 5].to_vec();
    a[2] = 0x81;
    a[3] = if known { 0x80 } else { 0x83 };
    a[7] = known as u8;
    a[10..12].fill(0);
    if known {
        a.extend_from_slice(&[0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 5, 0, 4, 10, 9, 0, 1]); // (good for 5 s)
    }
    wire.udp(at, 53, THEM, from_port, &a);
}

fn work(t: &mut Talk) {
    let new: Vec<u8> = t.tcp.recv_buf.drain(..).collect();
    if t.port == 9 {
        for b in new {
            t.count += 1;
            t.sum = t.sum.wrapping_mul(31).wrapping_add(b as u64);
        }
        if t.tcp.peer_fin && !t.tcp.fin_wanted {
            t.tcp.push(format!("{} {}", t.count, t.sum).as_bytes());
            t.tcp.fin_wanted = true;
        }
        return;
    }
    t.asked.extend(new);
    if t.left.is_none() && t.asked.windows(4).any(|w| w == b"\r\n\r\n") {
        let text = String::from_utf8_lossy(&t.asked).into_owned();
        let n = text.split(['/', ' ']).nth(2).and_then(|n| n.parse().ok()).unwrap_or(0);
        t.answer = format!("HTTP/1.0 200 OK\r\nContent-Length: {n}\r\n\r\n").into_bytes();
        t.left = Some(n);
    }
    if let Some(left) = &mut t.left {
        while *left > 0 || !t.answer.is_empty() {
            if t.answer.is_empty() {
                let n = (*left).min(65536);
                t.answer = vec![b'x'; n];
                *left -= n;
            }
            let took = t.tcp.push(&t.answer);
            t.answer.drain(..took);
            if took == 0 {
                return;
            }
        }
        t.tcp.fin_wanted = true;
    }
}

pub fn run(arguments: &[u64]) {
    let [our_port, to, loss, lease] = arguments else { panic!("line OUR-PORT QEMU-PORT LOSS LEASE") };
    let socket = UdpSocket::bind(("127.0.0.1", *our_port as u16)).expect("the port");
    socket.set_read_timeout(Some(Duration::from_millis(1))).unwrap();
    let mut wire = Wire { socket, to: *to as u16, their_mac: [0xFF; 6] };
    let mut rng = Rng(0x1234_5678_9ABC_DEF1);
    let mut talks: Vec<Talk> = Vec::new();
    let began = Instant::now();
    let mut buffer = [0u8; 2000];
    println!("ready");
    loop {
        // (Windows reports a closed port at the other end as an error of the next receive)
        let mut wait = wire.socket.recv_from(&mut buffer);
        let mut out = Vec::new();
        let mut frames = VecDeque::new();
        wire.socket.set_nonblocking(true).unwrap();
        while let Ok((n, _)) = wait {
            frames.push_back(buffer[..n].to_vec());
            if frames.len() >= 64 {
                break;
            }
            wait = wire.socket.recv_from(&mut buffer);
        }
        wire.socket.set_nonblocking(false).unwrap();
        let now = began.elapsed().as_micros() as u64 + 1_000_000;
        for f in frames {
            if f.len() < 42 {
                continue;
            }
            wire.their_mac.copy_from_slice(&f[6..12]);
            let p = &f[14..];
            if f[12..14] == [8, 6] && p[7] == 1 && p[24..27] == US[..3] && p[27] <= 3 {
                let mut r = vec![0, 1, 8, 0, 6, 4, 0, 2];
                r.extend_from_slice(&MAC);
                r.extend_from_slice(&p[24..28]);
                r.extend_from_slice(&p[8..18]);
                wire.frame(0x0806, &r);
            }
            if f[12..14] != [8, 0] {
                continue;
            }
            let total = (u16::from_be_bytes([p[2], p[3]]) as usize).min(p.len());
            let to: Ip = p[16..20].try_into().unwrap();
            let body = &p[20..total.max(20)];
            if p[9] == 17 && body.len() > 8 {
                let port = |i: usize| u16::from_be_bytes([body[i], body[i + 1]]);
                match port(2) {
                    67 => dhcp(&wire, &body[8..], *lease as u32),
                    53 if to == DEAD || to == NAMES => name_server(&wire, to, port(0), &body[8..]),
                    _ => {}
                }
            } else if p[9] == 1 && body.len() >= 8 && body[0] == 8 && (to == US || to[0] == 172) {
                // Behind this machine is another router, and then 172.x.
                let (from, kind) = match p[8] {
                    _ if to == US => (US, 0),
                    1 => (US, 11),
                    2 => ([10, 8, 0, 1], 11),
                    _ => (to, 0),
                };
                let mut r = vec![kind, 0, 0, 0];
                if kind == 0 {
                    r.extend_from_slice(&body[4..]);
                } else {
                    r.extend_from_slice(&[0; 4]);
                    r.extend_from_slice(&p[..28]);
                }
                let sum = checksum(&r);
                r[2..4].copy_from_slice(&sum.to_be_bytes());
                wire.ip(from, THEM, 1, &r);
            } else if p[9] == PROTO_TCP && to == US && !rng.chance(*loss) {
                let Some(s) = Segment::parse(body) else { continue };
                if s.flags & (SYN | ACK) == SYN {
                    talks.retain(|t| t.tcp.state != State::Closed || t.tcp.remote_port != s.from_port);
                }
                if let Some(t) = talks.iter_mut().find(|t| t.tcp.remote_port == s.from_port && t.tcp.local_port == s.to_port) {
                    t.tcp.input(US, now, &s, &mut out);
                } else if s.flags & (SYN | ACK | RST) == SYN && (s.to_port == 80 || s.to_port == 9) {
                    let tcp = Tcp::answer(&s, THEM, rng.next() as u32, 1);
                    talks.push(Talk { tcp, port: s.to_port, asked: Vec::new(), left: None, answer: Vec::new(), count: 0, sum: 0 });
                } else if s.flags & RST == 0 {
                    Tcp::refuse(US, THEM, &s, &mut out);
                }
            }
        }
        for t in talks.iter_mut() {
            work(t);
            t.tcp.output(US, now, &mut out);
        }
        talks.retain(|t| !t.tcp.done(now));
        for o in out {
            if !rng.chance(*loss) {
                wire.ip(US, THEM, PROTO_TCP, &o.payload);
            }
        }
    }
}
