//! The network stack, on top of the Ethernet driver.
//!
//! One kernel thread polls the adapter for incoming frames and drives:
//!
//!   * ARP — answering "who has my address?" and learning other machines'
//!     hardware addresses;
//!   * IPv4 with ICMP echo, so the machine answers pings and can send them;
//!   * UDP — datagram sockets, plus the two built-in users of UDP: the DHCP
//!     client that configures the machine, and the DNS resolver that turns
//!     names into addresses;
//!   * TCP — reliable connections, outgoing (connect) and incoming (listen
//!     and accept). What one connection does is in tcp.rs.
//!
//! Programs reach all of this through sockets, which they hold as ordinary
//! file descriptors (see pipe.rs and syscall.rs). Nothing here blocks: every
//! operation either completes or says "not yet", and the system call layer
//! turns "not yet" into a short sleep and a retry.
//!
//! Packets for this machine itself (127.0.0.1, localhost, its own address) go
//! round in here and never reach an adapter; that works without one, too.
//!
//! Simplifications worth knowing about: no IP fragmentation and no IPv6.

use alloc::collections::VecDeque;
use alloc::format;
use alloc::string::String;
use alloc::vec;
use alloc::vec::Vec;

use core::sync::atomic::{AtomicBool, Ordering};

use crate::e1000::Nic;
use crate::sync::IrqLock;
pub use crate::tcp::Ip;
use crate::tcp::{checksum, Outgoing, Segment, State, Tcp, PROTO_TCP};
use crate::{arch, random, sched, serial, tcp, timer};

type Mac = [u8; 6];

const BROADCAST_MAC: Mac = [0xFF; 6];
const ETHERTYPE_IP: u16 = 0x0800;
const ETHERTYPE_ARP: u16 = 0x0806;
const PROTO_ICMP: u8 = 1;
const PROTO_UDP: u8 = 17;
/// Packets to ourselves that may wait, and those the packet log keeps (of
/// each its first bytes).
const ROUND: usize = 4096;
const LOGGED: usize = 1024;
const LOGGED_BYTES: usize = 200;

/// So many name servers are kept, and so many names remembered.
const NAME_SERVERS: usize = 3;
const NAMES: usize = 256;
/// So many connections may be half open: more are only somebody's attempt to
/// use up the memory.
const HALF_OPEN: usize = 64;
const LINGERING: usize = 1024;
/// How long a connection its program has closed waits for the other side to
/// end, and how long at most it goes on delivering, in microseconds.
const LAST_WAIT: u64 = 10_000_000;
const LAST_DELIVERY: u64 = 600_000_000;

// ---------------------------------------------------------------- helpers

pub fn format_ip(ip: Ip) -> String {
    format!("{}.{}.{}.{}", ip[0], ip[1], ip[2], ip[3])
}

/// Several, with commas between them.
fn format_ips(ips: &[Ip]) -> String {
    let mut text = String::new();
    for ip in ips {
        if !text.is_empty() {
            text.push(',');
        }
        text.push_str(&format_ip(*ip));
    }
    text
}

fn duration(seconds: u64) -> String {
    match seconds {
        0..120 => format!("{} s", seconds),
        120..7200 => format!("{} min", seconds / 60),
        _ => format!("{} h", seconds / 3600),
    }
}

pub fn parse_ip(text: &str) -> Option<Ip> {
    let mut ip = [0u8; 4];
    let mut parts = text.split('.');
    for slot in ip.iter_mut() {
        *slot = parts.next()?.parse().ok()?;
    }
    parts.next().is_none().then_some(ip)
}

fn ms(milliseconds: u64) -> u64 {
    sched::ms_to_ticks(milliseconds)
}

fn random_u32() -> u32 {
    let mut bytes = [0; 4];
    random::fill(&mut bytes);
    u32::from_le_bytes(bytes)
}

/// SipHash-2-4 of one word.
fn siphash(key: [u64; 2], word: u64) -> u64 {
    let mut v = [key[0] ^ 0x736f6d6570736575, key[1] ^ 0x646f72616e646f6d, key[0] ^ 0x6c7967656e657261, key[1] ^ 0x7465646279746573];
    let round = |v: &mut [u64; 4]| {
        v[0] = v[0].wrapping_add(v[1]);
        v[1] = v[1].rotate_left(13) ^ v[0];
        v[0] = v[0].rotate_left(32);
        v[2] = v[2].wrapping_add(v[3]);
        v[3] = v[3].rotate_left(16) ^ v[2];
        v[0] = v[0].wrapping_add(v[3]);
        v[3] = v[3].rotate_left(21) ^ v[0];
        v[2] = v[2].wrapping_add(v[1]);
        v[1] = v[1].rotate_left(17) ^ v[2];
        v[2] = v[2].rotate_left(32);
    };
    for m in [word, 8 << 56] {
        v[3] ^= m;
        round(&mut v);
        round(&mut v);
        v[0] ^= m;
    }
    v[2] ^= 0xFF;
    for _ in 0..4 {
        round(&mut v);
    }
    v[0] ^ v[1] ^ v[2] ^ v[3]
}

// ---------------------------------------------------------------- sockets

enum Kind {
    /// A UDP port, with datagrams that have arrived: (from, port, data).
    Udp { port: u16, queue: VecDeque<(Ip, u16, Vec<u8>)> },
    Tcp(Tcp),
    /// A TCP port accepting connections; `ready` are established ones the
    /// application has not collected yet.
    Listener { port: u16, ready: VecDeque<u32> },
}

struct Socket {
    id: u32,
    kind: Kind,
    /// The program that opened it (or accepted it last).
    owner: u32,
    /// Bytes its programs have read and written.
    taken: u64,
    given: u64,
}

impl Socket {
    fn new(id: u32, kind: Kind, owner: u32) -> Socket {
        Socket { id, kind, owner, taken: 0, given: 0 }
    }
}

/// What a program's descriptor holds. Closing the last copy closes the socket.
pub struct SocketHandle(u32);

impl SocketHandle {
    pub fn id(&self) -> u32 {
        self.0
    }
}

impl Drop for SocketHandle {
    fn drop(&mut self) {
        close(self.0);
    }
}

/// Result of a read or write on a socket.
pub enum Io {
    Done(usize),
    WouldBlock,
    /// Reading: the peer has finished and everything has been read.
    /// Writing: the connection is gone.
    Closed,
}

pub enum Connect {
    Connecting,
    Connected,
    Failed,
}

pub enum Lookup {
    Found(Ip),
    Pending,
    Failed,
}

/// A name that is being asked for, or that is remembered.
struct DnsQuery {
    name: String,
    /// Both are chosen at random for each question, so that nobody who does
    /// not see it can make up an answer.
    id: u16,
    port: u16,
    started: u64,
    /// Ask again then, and the so manieth time.
    again: u64,
    asked: usize,
    /// Servers that could not say.
    refused: usize,
    /// None while waiting; then the answer (or None for "no such name"),
    /// good until `until`.
    result: Option<Option<Ip>>,
    until: u64,
}

// ---------------------------------------------------------------- the stack

#[derive(PartialEq, Clone, Copy)]
enum Dhcp {
    /// Asking whether any server is out there.
    Discovering,
    /// A server offered an address; we have asked to take it.
    Requesting { server: Ip, offered: Ip },
    /// We have an address.
    Bound,
}

/// For how long the address is ours (in ticks).
#[derive(Clone, Copy)]
struct Lease {
    server: Ip,
    /// From then on any server may be asked for longer; it is over.
    rebind: u64,
    until: u64,
    /// When to ask next for longer.
    ask: u64,
}

/// An answer to an echo request.
struct Echo {
    sequence: u16,
    tick: u64,
    from: Ip,
    /// It came from where the request was going (and not from a router on the
    /// way, where its time was over).
    there: bool,
}

/// A packet as the packet log has it.
struct Logged {
    us: u64,
    out: bool,
    length: usize,
    start: Vec<u8>,
}

struct Net {
    /// None: there is no adapter (or none this kernel knows).
    nic: Option<Nic>,
    mac: Mac,
    ip: Ip,
    mask: Ip,
    gateway: Ip,
    dns: Vec<Ip>,
    /// The one of them that answered last.
    dns_first: usize,
    dhcp: Dhcp,
    lease: Option<Lease>,
    dhcp_id: u32,
    dhcp_next_try: u64,
    /// The cable was in, when it was last looked at; when to look next.
    link: bool,
    link_look: u64,
    /// Hardware addresses we have learned, and when they were last heard of.
    arp: Vec<(Ip, Mac, u64)>,
    /// Addresses we have recently asked about: (address, when).
    arp_asked: Vec<(Ip, u64)>,
    /// Packets that wait for such an answer, and since when.
    held: VecDeque<(Outgoing, u64)>,
    /// Frames the adapter had no room for yet.
    backlog: VecDeque<Vec<u8>>,
    /// When programs with a question open are woken next.
    nudge_at: u64,
    echo_replies: Vec<Echo>,
    /// Packets from us to us: (address, protocol, contents).
    round: VecDeque<(Ip, u8, Vec<u8>)>,
    /// The packet log: kept until then; the number of the first one in it.
    log_until: u64,
    log: VecDeque<Logged>,
    log_first: u64,
    sockets: Vec<Socket>,
    next_socket: u32,
    next_port: u16,
    /// For first_sequence.
    secret: [u64; 2],
    dns_queries: Vec<DnsQuery>,
    sent: u64,
    received: u64,
    sent_bytes: u64,
    received_bytes: u64,
    /// A fixed address set by hand (no DHCP).
    fixed: bool,
}

static NET: IrqLock<Option<Net>> = IrqLock::new(None);

/// Is this one of our own addresses, `ip` being the one we were given?
fn is_own(ip: Ip, address: Ip) -> bool {
    address[0] == 127 || (address == ip && ip != [0; 4])
}

/// The address we have for a conversation with `remote`: one with ourselves
/// has the same at both ends.
fn local_for(ip: Ip, remote: Ip) -> Ip {
    if is_own(ip, remote) { remote } else { ip }
}

impl Net {
    fn send_frame(&mut self, to: Mac, ethertype: u16, payload: &[u8]) {
        let mut frame = Vec::with_capacity(14 + payload.len());
        frame.extend_from_slice(&to);
        frame.extend_from_slice(&self.mac);
        frame.extend_from_slice(&ethertype.to_be_bytes());
        frame.extend_from_slice(payload);
        if frame.len() > 1514 {
            return;
        }
        self.note(true, &frame);
        let Some(nic) = self.nic.as_mut() else { return };
        if !self.backlog.is_empty() || !nic.send(&frame) {
            if self.backlog.len() < 1024 {
                self.backlog.push_back(frame);
            }
            return;
        }
        self.sent += 1;
        self.sent_bytes += frame.len() as u64;
    }

    /// The adapter may have room again.
    fn send_backlog(&mut self) {
        let Some(nic) = self.nic.as_mut() else { return };
        while let Some(frame) = self.backlog.front() {
            if !nic.send(frame) {
                break;
            }
            self.sent += 1;
            self.sent_bytes += frame.len() as u64;
            self.backlog.pop_front();
        }
    }

    /// A line for the packet log, if somebody reads it.
    fn note(&mut self, out: bool, frame: &[u8]) {
        if self.log_until == 0 {
            return;
        }
        if arch::ticks() > self.log_until {
            self.log_until = 0;
            self.log_first += self.log.len() as u64;
            self.log.clear();
            return;
        }
        if self.log.len() >= LOGGED {
            self.log.pop_front();
            self.log_first += 1;
        }
        self.log.push_back(Logged { us: timer::now_us(), out, length: frame.len(), start: frame[..frame.len().min(LOGGED_BYTES)].to_vec() });
    }

    /// Wrap `payload` in an IPv4 header and send it to hardware address `to`.
    fn send_ip(&mut self, to: Mac, source: Ip, destination: Ip, protocol: u8, payload: &[u8]) {
        self.send_ip_far(to, source, destination, protocol, payload, 64);
    }

    /// The same, over at most `hops` routers.
    fn send_ip_far(&mut self, to: Mac, source: Ip, destination: Ip, protocol: u8, payload: &[u8], hops: u8) {
        let total = (20 + payload.len()) as u16;
        let mut packet = vec![0x45, 0, 0, 0, 0, 0, 0x40, 0, hops, protocol, 0, 0];
        packet[2..4].copy_from_slice(&total.to_be_bytes());
        packet.extend_from_slice(&source);
        packet.extend_from_slice(&destination);
        let sum = checksum(&packet);
        packet[10..12].copy_from_slice(&sum.to_be_bytes());
        packet.extend_from_slice(payload);
        self.send_frame(to, ETHERTYPE_IP, &packet);
    }

    /// ARP: operation 1 = "who has `target_ip`?", 2 = "I do".
    fn send_arp(&mut self, operation: u16, target_mac: Mac, target_ip: Ip) {
        let mut packet = vec![0, 1, 8, 0, 6, 4]; // Ethernet, IPv4, address sizes
        packet.extend_from_slice(&operation.to_be_bytes());
        packet.extend_from_slice(&self.mac);
        packet.extend_from_slice(&self.ip);
        packet.extend_from_slice(&if operation == 1 { [0; 6] } else { target_mac });
        packet.extend_from_slice(&target_ip);
        self.send_frame(if operation == 1 { BROADCAST_MAC } else { target_mac }, ETHERTYPE_ARP, &packet);
    }

    /// A machine on this network has shown its hardware address.
    fn learn(&mut self, ip: Ip, mac: Mac) {
        if ip == [0; 4] || self.next_hop(ip) != ip {
            return; // (what comes from further away has the gateway's)
        }
        let now = arch::ticks();
        match self.arp.iter_mut().find(|(known, ..)| *known == ip) {
            Some(entry) => (entry.1, entry.2) = (mac, now),
            None => {
                if self.arp.len() >= 256 {
                    let oldest = (0..self.arp.len()).min_by_key(|&i| self.arp[i].2).unwrap_or(0);
                    self.arp.swap_remove(oldest);
                }
                self.arp.push((ip, mac, now));
            }
        }
        for (packet, since) in core::mem::take(&mut self.held) {
            if now < since + ms(3000) {
                self.deliver_or_hold(packet, since);
            }
        }
    }

    /// Which machine on the local network a packet for `ip` goes to: the
    /// destination itself if it is on our network, otherwise the gateway.
    fn next_hop(&self, ip: Ip) -> Ip {
        let local = (0..4).all(|i| ip[i] & self.mask[i] == self.ip[i] & self.mask[i]);
        if local || self.gateway == [0; 4] { ip } else { self.gateway }
    }

    /// Hardware address to use for a packet to `ip`. If it is not known yet
    /// this asks for it (at most every 200 ms) and returns None; the caller
    /// drops the packet and whatever sent it tries again shortly.
    fn mac_for(&mut self, ip: Ip) -> Option<Mac> {
        let hop = self.next_hop(ip);
        let now = arch::ticks();
        let known = self.arp.iter().find(|(known, ..)| *known == hop).map(|&(_, mac, heard)| (mac, heard));
        if known.is_none_or(|(_, heard)| now > heard + ms(60_000)) {
            // (one not heard of for a minute may have changed: ask, but go on using it for a while)
            let recently = self.arp_asked.iter().any(|&(asked, when)| asked == hop && now < when + ms(200));
            if !recently {
                self.arp_asked.retain(|&(asked, when)| asked != hop && now < when + ms(5000));
                self.arp_asked.push((hop, now));
                self.send_arp(1, [0; 6], hop);
            }
        }
        let (mac, heard) = known?;
        if now > heard + ms(300_000) {
            self.arp.retain(|(known, ..)| *known != hop);
        }
        Some(mac)
    }

    /// Send a queued packet, if its next hop's hardware address is known.
    fn deliver(&mut self, packet: &Outgoing) -> bool {
        if is_own(self.ip, packet.to) {
            if self.round.len() < ROUND {
                self.round.push_back((packet.to, packet.protocol, packet.payload.clone()));
            }
            return true;
        }
        if self.dhcp != Dhcp::Bound {
            return true; // (there is no way out: lost, as on any line)
        }
        match self.mac_for(packet.to) {
            Some(mac) => {
                let ip = self.ip;
                self.send_ip(mac, ip, packet.to, packet.protocol, &packet.payload);
                true
            }
            None => false,
        }
    }

    /// Send it now, or as soon as the hardware address is known.
    fn deliver_or_hold(&mut self, packet: Outgoing, since: u64) {
        if !self.deliver(&packet) {
            if self.held.len() >= 64 {
                self.held.pop_front();
            }
            self.held.push_back((packet, since));
        }
    }

    fn udp(to: Ip, from_port: u16, to_port: u16, data: &[u8]) -> Outgoing {
        let mut udp = Vec::with_capacity(8 + data.len());
        udp.extend_from_slice(&from_port.to_be_bytes());
        udp.extend_from_slice(&to_port.to_be_bytes());
        udp.extend_from_slice(&((8 + data.len()) as u16).to_be_bytes());
        udp.extend_from_slice(&[0, 0]); // checksum is optional over IPv4
        udp.extend_from_slice(data);
        Outgoing { to, protocol: PROTO_UDP, payload: udp }
    }

    fn send_udp(&mut self, to: Ip, from_port: u16, to_port: u16, data: &[u8]) -> bool {
        self.deliver(&Net::udp(to, from_port, to_port, data))
    }

    // ------------------------------------------------------------ DHCP

    fn send_dhcp(&mut self, message_type: u8, requested: Option<(Ip, Ip)>) {
        // BOOTP request header, then options.
        let mut m = vec![0u8; 240];
        m[0] = 1; // request
        m[1] = 1; // Ethernet
        m[2] = 6; // hardware address length
        m[4..8].copy_from_slice(&self.dhcp_id.to_be_bytes());
        let extending = self.dhcp == Dhcp::Bound;
        if extending {
            let ip = self.ip;
            m[12..16].copy_from_slice(&ip);
        } else {
            m[10] = 0x80; // please reply by broadcast: we have no address yet
        }
        m[28..34].copy_from_slice(&self.mac);
        m[236..240].copy_from_slice(&[99, 130, 83, 99]); // magic cookie
        m.extend_from_slice(&[53, 1, message_type]);
        if let Some((offered, server)) = requested {
            m.extend_from_slice(&[50, 4]);
            m.extend_from_slice(&offered);
            m.extend_from_slice(&[54, 4]);
            m.extend_from_slice(&server);
        }
        m.extend_from_slice(&[12, 3, b'r', b'd', b'x']); // what lists of machines show
        m.extend_from_slice(&[55, 6, 1, 3, 6, 51, 58, 59]); // ask for: mask, router, DNS, times
        m.push(255);
        if let (true, Some(lease)) = (extending, self.lease) {
            // First only the server that gave it, then whoever is there.
            let ip = self.ip;
            let to = if arch::ticks() < lease.rebind { lease.server } else { [255; 4] };
            let packet = Net::udp(to, 68, 67, &m);
            if to == [255; 4] {
                self.send_ip(BROADCAST_MAC, ip, to, PROTO_UDP, &packet.payload);
            } else {
                self.deliver_or_hold(packet, arch::ticks());
            }
            return;
        }

        let mut udp = vec![0, 68, 0, 67, 0, 0, 0, 0]; // from port 68 to 67, no checksum
        let length = (8 + m.len()) as u16;
        udp[4..6].copy_from_slice(&length.to_be_bytes());
        udp.extend_from_slice(&m);
        self.send_ip(BROADCAST_MAC, [0; 4], [255; 4], PROTO_UDP, &udp);
    }

    fn handle_dhcp(&mut self, m: &[u8]) {
        if m.len() < 240 || m[0] != 2 || m[4..8] != self.dhcp_id.to_be_bytes() || m[236..240] != [99, 130, 83, 99] {
            return;
        }
        let offered: Ip = m[16..20].try_into().unwrap();
        let (mut kind, mut server, mut mask, mut router, mut dns) = (0u8, [0u8; 4], [0u8; 4], [0u8; 4], Vec::new());
        let (mut time, mut renew, mut rebind) = (None, None, None);
        let mut i = 240;
        while i + 1 < m.len() && m[i] != 255 {
            if m[i] == 0 {
                i += 1; // padding
                continue;
            }
            let (option, len) = (m[i], m[i + 1] as usize);
            let Some(value) = m.get(i + 2..i + 2 + len) else { break };
            match (option, len) {
                (53, 1) => kind = value[0],
                (54, 4) => server.copy_from_slice(value),
                (1, 4) => mask.copy_from_slice(value),
                (3, n) if n >= 4 => router.copy_from_slice(&value[..4]),
                (6, _) => dns = value.chunks_exact(4).take(NAME_SERVERS).map(|a| [a[0], a[1], a[2], a[3]]).collect(),
                (51 | 58 | 59, 4) => {
                    let seconds = u32::from_be_bytes([value[0], value[1], value[2], value[3]]);
                    let seconds = (seconds != u32::MAX).then_some(seconds as u64); // (all ones: for ever)
                    match option {
                        51 => time = seconds,
                        58 => renew = seconds,
                        _ => rebind = seconds,
                    }
                }
                _ => {}
            }
            i += 2 + len;
        }
        match (self.dhcp, kind) {
            // An offer: ask for exactly that address from that server.
            (Dhcp::Discovering, 2) => {
                self.dhcp = Dhcp::Requesting { server, offered };
                self.send_dhcp(3, Some((offered, server)));
                self.dhcp_next_try = arch::ticks() + ms(3000);
            }
            // The acknowledgement: the address is ours.
            (Dhcp::Requesting { .. } | Dhcp::Bound, 5) if !self.fixed && offered != [0; 4] => {
                let now = arch::ticks();
                if self.dhcp != Dhcp::Bound || self.ip != offered {
                    self.arp.clear();
                    serial::log(&format!("[net] address {} via DHCP\n", format_ip(offered)));
                } else {
                    serial::log(&format!("[net] address {} is ours for longer\n", format_ip(offered)));
                }
                self.ip = offered;
                self.mask = mask;
                self.gateway = router;
                self.use_name_servers(dns);
                self.dhcp = Dhcp::Bound;
                self.lease = time.map(|time| {
                    let time = time.max(4);
                    let renew = renew.filter(|&t| t < time).unwrap_or(time / 2);
                    let rebind = rebind.filter(|&t| t >= renew && t < time).unwrap_or(time * 7 / 8);
                    let server = match (server, self.lease) {
                        ([0, 0, 0, 0], Some(lease)) => lease.server,
                        _ => server,
                    };
                    let at = |seconds: u64| now + ms(seconds * 1000);
                    Lease { server, rebind: at(rebind), until: at(time), ask: at(renew) }
                });
            }
            // Refused: start over.
            (Dhcp::Requesting { .. }, 6) => self.dhcp = Dhcp::Discovering,
            (Dhcp::Bound, 6) if !self.fixed => self.lose_address("the server took back"),
            _ => {}
        }
    }

    fn lose_address(&mut self, why: &str) {
        serial::log(&format!("[net] {} address {}\n", why, format_ip(self.ip)));
        self.ip = [0; 4];
        self.dhcp = Dhcp::Discovering;
        self.lease = None;
        self.dhcp_next_try = 0;
        self.arp.clear();
    }

    /// Ask for the address for longer, in good time.
    fn mind_lease(&mut self, now: u64) {
        if self.dhcp != Dhcp::Bound || self.fixed {
            return;
        }
        let Some(mut lease) = self.lease else { return };
        if now >= lease.until {
            return self.lose_address("too late to keep");
        }
        if now >= lease.ask {
            let left = (if now < lease.rebind { lease.rebind } else { lease.until }) - now;
            lease.ask = now + (left / 2).clamp(ms(1000), ms(60_000));
            self.lease = Some(lease);
            self.dhcp_id = random_u32();
            self.send_dhcp(3, None);
        }
    }

    fn use_name_servers(&mut self, servers: Vec<Ip>) {
        if servers != self.dns {
            self.dns = servers;
            self.dns_first = 0;
            self.dns_queries.clear(); // (another network may have other names)
        }
    }

    // ------------------------------------------------------------ DNS

    /// Ask a name server for the IPv4 address ("A" record) of a name: the one
    /// that answered last, and then the others in turn.
    fn send_dns_query(&mut self, index: usize) {
        let now = arch::ticks();
        let query = &mut self.dns_queries[index];
        let turn = query.asked;
        query.asked += 1;
        let rounds = (query.asked / self.dns.len().max(1)).min(3);
        query.again = now + ms(300 << rounds);
        let (id, port, name) = (query.id, query.port, query.name.clone());
        let mut q = Vec::new();
        q.extend_from_slice(&id.to_be_bytes());
        q.extend_from_slice(&[0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0]); // recursion wanted; 1 question
        for label in name.split('.').filter(|l| !l.is_empty()) {
            q.push(label.len().min(63) as u8);
            q.extend_from_slice(&label.as_bytes()[..label.len().min(63)]);
        }
        q.extend_from_slice(&[0, 0, 1, 0, 1]); // end of name; type A; class IN
        if let Some(&server) = self.dns.get((self.dns_first + turn) % self.dns.len().max(1)) {
            self.deliver_or_hold(Net::udp(server, port, 53, &q), now);
        }
    }

    fn handle_dns(&mut self, from: Ip, port: u16, m: &[u8]) {
        let Some(server) = self.dns.iter().position(|&s| s == from) else { return };
        if m.len() < 12 || m[2] & 0x80 == 0 {
            return;
        }
        let id = u16::from_be_bytes([m[0], m[1]]);
        let Some(index) = self.dns_queries.iter().position(|q| q.id == id && q.port == port && q.result.is_none()) else { return };
        let query = &mut self.dns_queries[index];
        let (questions, answers) = (u16::from_be_bytes([m[4], m[5]]), u16::from_be_bytes([m[6], m[7]]));
        // Names are sequences of length-prefixed labels ending in 0, or a
        // two-byte pointer (top bits 11) to an earlier name.
        let skip_name = |mut i: usize| -> Option<usize> {
            loop {
                let len = *m.get(i)? as usize;
                if len & 0xC0 == 0xC0 {
                    return Some(i + 2);
                }
                if len == 0 {
                    return Some(i + 1);
                }
                i += 1 + len;
            }
        };
        // It has to be the answer to this question.
        let mut same = 12;
        for label in query.name.split('.').filter(|l| !l.is_empty()) {
            let end = same + 1 + label.len();
            if m.get(same).map(|&n| n as usize) != Some(label.len()) || !m.get(same + 1..end).is_some_and(|l| l.eq_ignore_ascii_case(label.as_bytes())) {
                return;
            }
            same = end;
        }
        let mut found = None;
        let mut time = u32::MAX;
        let mut i = 12;
        let parsed = (|| {
            for _ in 0..questions {
                i = skip_name(i)? + 4;
            }
            for _ in 0..answers {
                i = skip_name(i)?;
                let header = m.get(i..i + 10)?;
                let kind = u16::from_be_bytes([header[0], header[1]]);
                let len = u16::from_be_bytes([header[8], header[9]]) as usize;
                let data = m.get(i + 10..i + 10 + len)?;
                time = time.min(u32::from_be_bytes([header[4], header[5], header[6], header[7]]));
                if kind == 1 && len == 4 && found.is_none() {
                    found = Some([data[0], data[1], data[2], data[3]]);
                }
                i += 10 + len;
            }
            Some(())
        })();
        let _ = parsed;
        // 0: here it is, or there is no address; 3: no such name. Anything
        // else is this server's trouble, and another one may know better.
        if found.is_none() && !matches!(m[3] & 15, 0 | 3) {
            query.refused += 1;
            if query.refused < self.dns.len() {
                return self.send_dns_query(index);
            }
        }
        let seconds = if found.is_some() { (time as u64).clamp(5, 86_400) } else { 8 };
        query.result = Some(found);
        query.until = arch::ticks() + ms(seconds * 1000);
        self.dns_first = server;
    }

    fn lookup(&mut self, name: &str) -> Lookup {
        if let Some(ip) = parse_ip(name) {
            return Lookup::Found(ip);
        }
        let name = name.trim_end_matches('.').to_ascii_lowercase();
        if name == "localhost" || name.ends_with(".localhost") {
            return Lookup::Found([127, 0, 0, 1]);
        }
        if self.dhcp != Dhcp::Bound || self.dns.is_empty() || name.is_empty() || name.len() > 253 || name.split('.').any(|l| l.is_empty() || l.len() > 63) {
            return Lookup::Failed;
        }
        let now = arch::ticks();
        self.dns_queries.retain(|q| q.result.is_none() || now < q.until);
        if let Some(i) = self.dns_queries.iter().position(|q| q.name == name) {
            let query = &mut self.dns_queries[i];
            match query.result {
                Some(Some(ip)) => return Lookup::Found(ip),
                Some(None) => return Lookup::Failed,
                None => {}
            }
            if now > query.started + ms(30_000) {
                self.dns_queries.remove(i); // (nobody has waited for this one for long: anew)
            } else if now > query.started + ms(6000) && query.asked >= 2 * self.dns.len() {
                // (Not by the time alone: the machine may have stood still.)
                query.result = Some(None); // no server ever answered
                query.until = now + ms(3000);
                return Lookup::Failed;
            } else {
                if now >= query.again {
                    self.send_dns_query(i);
                }
                return Lookup::Pending;
            }
        }
        if self.dns_queries.len() >= NAMES {
            let oldest = (0..self.dns_queries.len()).min_by_key(|&i| self.dns_queries[i].started).unwrap_or(0);
            self.dns_queries.remove(oldest);
        }
        let port = self.ephemeral_port(true);
        self.dns_queries.push(DnsQuery { name, id: random_u32() as u16, port, started: now, again: now, asked: 0, refused: 0, result: None, until: 0 });
        self.send_dns_query(self.dns_queries.len() - 1);
        Lookup::Pending
    }

    // ------------------------------------------------------------ receiving

    fn handle_udp(&mut self, source: Ip, segment: &[u8]) {
        if segment.len() < 8 {
            return;
        }
        let from_port = u16::from_be_bytes([segment[0], segment[1]]);
        let to_port = u16::from_be_bytes([segment[2], segment[3]]);
        let length = (u16::from_be_bytes([segment[4], segment[5]]) as usize).clamp(8, segment.len());
        let data = &segment[8..length];
        match to_port {
            68 => self.handle_dhcp(data),
            _ if from_port == 53 && self.dns_queries.iter().any(|q| q.port == to_port && q.result.is_none()) => self.handle_dns(source, to_port, data),
            _ => {
                for socket in self.sockets.iter_mut() {
                    if let Kind::Udp { port, queue } = &mut socket.kind {
                        if *port == to_port && queue.len() < 64 {
                            queue.push_back((source, from_port, data.to_vec()));
                        }
                    }
                }
            }
        }
    }

    fn handle_tcp(&mut self, source: Ip, segment: &[u8], out: &mut Vec<Outgoing>) {
        let Some(segment) = Segment::parse(segment) else { return };
        let (local, now) = (local_for(self.ip, source), timer::now_us());
        let syn = segment.flags & tcp::SYN != 0;
        let find = |sockets: &[Socket], over: bool| {
            sockets.iter().position(|s| match &s.kind {
                Kind::Tcp(t) => {
                    t.local_port == segment.to_port && t.remote == source && t.remote_port == segment.from_port && (t.state == State::Closed) == over
                }
                _ => false,
            })
        };
        // One that is over still answers, but does not stand in the way of a
        // new one between the same ports.
        let existing = find(&self.sockets, false).or_else(|| if syn { None } else { find(&self.sockets, true) });
        if let Some(index) = existing {
            let id = self.sockets[index].id;
            let Kind::Tcp(tcp) = &mut self.sockets[index].kind else { return };
            let established = tcp.input(local, now, &segment, out);
            if tcp.orphaned_at.is_some() {
                tcp.recv_buf.clear(); // (nobody will read it, and the peer is to come to its end)
            }
            let listener = tcp.listener;
            if established {
                // Hand the finished connection to its listening socket.
                if let Some(Socket { kind: Kind::Listener { ready, .. }, .. }) =
                    self.sockets.iter_mut().find(|s| Some(s.id) == listener)
                {
                    ready.push_back(id);
                }
            }
            return;
        }

        // No such connection. A SYN to a listening port starts one.
        let listening = self.sockets.iter().find_map(|s| match &s.kind {
            Kind::Listener { port, ready } if *port == segment.to_port && ready.len() < 16 => Some(s.id),
            _ => None,
        });
        if let (Some(listener), true) = (listening, segment.flags & (tcp::SYN | tcp::ACK | tcp::RST) == tcp::SYN) {
            let half_open = self.sockets.iter().filter(|s| matches!(&s.kind, Kind::Tcp(t) if t.state == State::SynReceived)).count();
            if half_open >= HALF_OPEN || self.open() >= 512 {
                return;
            }
            let tcp = Tcp::answer(&segment, source, self.first_sequence(segment.to_port, source, segment.from_port), listener); // (run_tcp sends the SYN+ACK)
            let id = self.new_id();
            let owner = self.sockets.iter().find(|s| s.id == listener).map_or(0, |s| s.owner);
            self.sockets.push(Socket::new(id, Kind::Tcp(tcp), owner));
            return;
        }
        // Anything else gets a reset, so the sender knows nobody is here.
        if segment.flags & tcp::RST == 0 {
            Tcp::refuse(local, source, &segment, out);
        }
    }

    fn handle_ip(&mut self, from: Mac, packet: &[u8], out: &mut Vec<Outgoing>) {
        if packet.len() < 20 || packet[0] >> 4 != 4 {
            return;
        }
        let header = ((packet[0] & 0x0F) as usize) * 4;
        let total = u16::from_be_bytes([packet[2], packet[3]]) as usize;
        if header < 20 || total < header || total > packet.len() {
            return;
        }
        let source: Ip = packet[12..16].try_into().unwrap();
        let destination: Ip = packet[16..20].try_into().unwrap();
        let payload = &packet[header..total];
        if is_own(self.ip, source) || destination[0] == 127 {
            return; // (what we say to ourselves does not come from outside)
        }
        let for_us = destination == self.ip && self.ip != [0; 4];
        match packet[9] {
            PROTO_ICMP if for_us && payload.len() >= 8 => {
                self.learn(source, from);
                if payload[0] == 8 {
                    // Echo request: send the same bytes back as a reply.
                    let mut reply = payload.to_vec();
                    reply[0] = 0;
                    reply[2..4].fill(0);
                    let sum = checksum(&reply);
                    reply[2..4].copy_from_slice(&sum.to_be_bytes());
                    let ip = self.ip;
                    self.send_ip(from, ip, source, PROTO_ICMP, &reply);
                } else if payload[0] == 0 {
                    let sequence = u16::from_be_bytes([payload[6], payload[7]]);
                    self.echo_came(sequence, source, true);
                } else if matches!(payload[0], 3 | 11) && payload.len() >= 36 {
                    // Did not get there, or was on its way for too long. The
                    // start of what we sent is in it.
                    let sent = &payload[8..];
                    let header = ((sent[0] & 0x0F) as usize) * 4;
                    if sent[9] == PROTO_ICMP && sent.get(header..header + 6).is_some_and(|e| e[0] == 8 && e[4..6] == *b"RD") {
                        if let Some(sequence) = sent.get(header + 6..header + 8) {
                            self.echo_came(u16::from_be_bytes([sequence[0], sequence[1]]), source, false);
                        }
                    }
                }
            }
            // DHCP replies arrive before we have an address, so UDP is not
            // filtered on the destination here.
            PROTO_UDP => self.handle_udp(source, payload),
            PROTO_TCP if for_us => {
                self.learn(source, from);
                self.handle_tcp(source, payload, out);
            }
            _ => {}
        }
    }

    fn echo_came(&mut self, sequence: u16, from: Ip, there: bool) {
        if self.echo_replies.len() >= 64 {
            self.echo_replies.remove(0);
        }
        self.echo_replies.push(Echo { sequence, tick: arch::ticks(), from, there });
    }

    /// Take in what we have sent to ourselves. True: there was something.
    fn go_round(&mut self, out: &mut Vec<Outgoing>) -> bool {
        let packets = core::mem::take(&mut self.round);
        let some = !packets.is_empty();
        for (address, protocol, payload) in packets {
            match protocol {
                PROTO_TCP => self.handle_tcp(address, &payload, out),
                // (not for the parts that ask others for addresses and names)
                PROTO_UDP if payload.len() >= 8 && payload[2..4] != 68u16.to_be_bytes() => self.handle_udp(address, &payload),
                PROTO_ICMP if payload.len() >= 8 && payload[0] == 8 => self.echo_came(u16::from_be_bytes([payload[6], payload[7]]), address, true),
                _ => {}
            }
        }
        some
    }

    fn handle_frame(&mut self, frame: &[u8], out: &mut Vec<Outgoing>) {
        if frame.len() < 14 {
            return;
        }
        self.note(false, frame);
        self.received += 1;
        self.received_bytes += frame.len() as u64;
        let from: Mac = frame[6..12].try_into().unwrap();
        let payload = &frame[14..];
        match u16::from_be_bytes([frame[12], frame[13]]) {
            ETHERTYPE_ARP if payload.len() >= 28 => {
                let sender_mac: Mac = payload[8..14].try_into().unwrap();
                let sender_ip: Ip = payload[14..18].try_into().unwrap();
                let target_ip: Ip = payload[24..28].try_into().unwrap();
                self.learn(sender_ip, sender_mac);
                if u16::from_be_bytes([payload[6], payload[7]]) == 1 && target_ip == self.ip && self.ip != [0; 4] {
                    self.send_arp(2, sender_mac, sender_ip);
                }
            }
            ETHERTYPE_IP => self.handle_ip(from, payload, out),
            _ => {}
        }
    }

    // ------------------------------------------------------------ housekeeping

    fn new_id(&mut self) -> u32 {
        self.next_socket += 1;
        self.next_socket
    }

    /// The first sequence number of a connection: goes up with the time, so
    /// that the other side can tell a new one from an old one between the
    /// same ports, and from where nobody else can know (RFC 6528).
    fn first_sequence(&self, local_port: u16, remote: Ip, remote_port: u16) -> u32 {
        let ports = (local_port as u64) << 48 | (remote_port as u64) << 32 | u32::from_be_bytes(remote) as u64;
        (siphash(self.secret, ports) as u32).wrapping_add((timer::now_us() / 4) as u32)
    }

    /// A local port number nothing else is using. For connections they go
    /// round in small steps, so that none comes again soon: the other side
    /// may still remember it.
    fn ephemeral_port(&mut self, any: bool) -> u16 {
        loop {
            self.next_port = (self.next_port + 1 + (random_u32() % 4) as u16) % 16384;
            let candidate = 49152 + if any { (random_u32() % 16384) as u16 } else { self.next_port };
            let taken = self.sockets.iter().any(|s| match &s.kind {
                Kind::Udp { port, .. } | Kind::Listener { port, .. } => *port == candidate,
                Kind::Tcp(t) => t.local_port == candidate,
            }) || self.dns_queries.iter().any(|q| q.result.is_none() && q.port == candidate);
            if !taken {
                return candidate;
            }
        }
    }

    /// Let every connection send what it can, and free finished ones.
    /// Returns true if a connection was given up.
    fn run_tcp(&mut self, out: &mut Vec<Outgoing>) -> bool {
        let (ip, now) = (self.ip, timer::now_us());
        let mut lost = false;
        self.sockets.retain_mut(|socket| {
            let Kind::Tcp(tcp) = &mut socket.kind else { return true };
            let before = tcp.failed;
            let local = local_for(ip, tcp.remote);
            tcp.output(local, now, out);
            lost |= tcp.failed != before;
            // One whose descriptor is closed stays until all is delivered and
            // both sides have ended, but not for ever.
            let Some(orphaned) = tcp.orphaned_at else { return true };
            if tcp.done(now) {
                return false;
            }
            if tcp.state != State::Closed && now > orphaned + if tcp.delivered() { LAST_WAIT } else { LAST_DELIVERY } {
                tcp.abort(local, out);
                return false;
            }
            true
        });
        lost
    }

    fn flush(&mut self, out: Vec<Outgoing>) {
        let now = arch::ticks();
        for packet in out {
            self.deliver_or_hold(packet, now);
        }
    }

    /// Nothing is under way that depends on the time.
    fn quiet(&self) -> bool {
        (self.fixed || self.dhcp == Dhcp::Bound || self.nic.is_none())
            && self.round.is_empty()
            && !self.asking()
            && self.held.is_empty()
            && self.backlog.is_empty()
            && self.sockets.iter().all(|s| match &s.kind {
                Kind::Tcp(t) => t.quiet(),
                _ => true,
            })
    }

    /// Programs wait for the answer to a question that is asked again after
    /// a while.
    fn asking(&self) -> bool {
        let now = arch::ticks();
        self.dns_queries.iter().any(|q| q.result.is_none() && now < q.started + ms(30_000)) || self.arp_asked.iter().any(|&(_, when)| now < when + ms(5000))
    }

    /// Take in what has arrived and keep everything moving. Called by the
    /// network thread, when the adapter reports something and while there is
    /// time to be watched, and by socket calls that want promptness.
    fn poll(&mut self) {
        let mut out = Vec::new();
        let mut arrived = false;
        while let Some(frame) = self.nic.as_mut().and_then(|nic| nic.receive()) {
            self.handle_frame(&frame, &mut out);
            arrived = true;
        }
        self.send_backlog();
        let now = arch::ticks();
        if now >= self.link_look {
            self.link_look = now + ms(1000);
            let link = self.link_up();
            if link && !self.link {
                // The cable is in again, perhaps to another network: ask
                // whether the address is still right.
                if let Some(lease) = &mut self.lease {
                    lease.ask = now;
                    lease.rebind = lease.rebind.min(now);
                }
                self.arp.clear();
            }
            self.link = link;
            self.held.retain(|(_, since)| now < since + ms(3000));
        }
        self.mind_lease(now);
        // Whatever came in may be what a blocked program is waiting for; and
        // those with a question open look again now and then.
        let mut news = arrived;
        if now >= self.nudge_at && self.asking() {
            self.nudge_at = now + ms(100);
            news = true;
        }
        if !self.fixed && self.dhcp != Dhcp::Bound && now >= self.dhcp_next_try && self.link_up() {
            self.dhcp = Dhcp::Discovering;
            self.dhcp_id = random_u32();
            self.send_dhcp(1, None);
            self.dhcp_next_try = now + ms(3000);
        }
        news |= self.run_tcp(&mut out);
        self.flush(out);
        // (Not for ever: others wait for the lock. The rest is for next time.)
        for _ in 0..16 {
            let mut out = Vec::new();
            if !self.go_round(&mut out) {
                break;
            }
            news = true;
            self.run_tcp(&mut out);
            self.flush(out);
        }
        if let Some(nic) = self.nic.as_mut() {
            nic.tell();
        }
        if news {
            sched::wake(sched::Wait::Net);
        }
    }

    fn read(&mut self, id: u32, buf: &mut [u8]) -> Io {
        match self.sockets.iter_mut().find(|s| s.id == id).map(|s| &mut s.kind) {
            Some(Kind::Tcp(tcp)) => {
                if tcp.recv_buf.is_empty() {
                    let finished = tcp.peer_fin || tcp.failed || tcp.state == State::Closed;
                    return if finished { Io::Closed } else { Io::WouldBlock };
                }
                let n = buf.len().min(tcp.recv_buf.len());
                for (slot, byte) in buf.iter_mut().zip(tcp.recv_buf.drain(..n)) {
                    *slot = byte;
                }
                Io::Done(n)
            }
            Some(Kind::Udp { queue, .. }) => match queue.pop_front() {
                Some((_, _, data)) => {
                    let n = buf.len().min(data.len());
                    buf[..n].copy_from_slice(&data[..n]);
                    Io::Done(n)
                }
                None => Io::WouldBlock,
            },
            _ => Io::Closed,
        }
    }

    /// Programs have read and written so much.
    fn count(&mut self, id: u32, taken: usize, given: usize) {
        if let Some(socket) = self.sockets.iter_mut().find(|s| s.id == id) {
            socket.taken += taken as u64;
            socket.given += given as u64;
        }
    }

    /// How many are in use. Those that are over only wait two seconds for
    /// late packets; when there are too many of them, the oldest go.
    fn open(&mut self) -> usize {
        let over = |s: &Socket| matches!(&s.kind, Kind::Tcp(t) if t.state == State::Closed && t.orphaned_at.is_some());
        let mut lingering = self.sockets.iter().filter(|s| over(s)).count();
        let open = self.sockets.len() - lingering;
        if lingering >= LINGERING {
            self.sockets.retain(|s| {
                let goes = lingering >= LINGERING * 3 / 4 && over(s);
                lingering -= goes as usize;
                !goes
            });
        }
        open
    }

    fn full(&mut self) -> bool {
        self.open() >= 256
    }

    fn link_up(&self) -> bool {
        self.nic.as_ref().is_some_and(|nic| nic.link_up())
    }

    fn tcp_mut(&mut self, id: u32) -> Option<&mut Tcp> {
        self.sockets.iter_mut().find(|s| s.id == id).and_then(|s| match &mut s.kind {
            Kind::Tcp(tcp) => Some(tcp),
            _ => None,
        })
    }
}

/// The adapter has reported something by an interrupt at least once: it need
/// not be asked all the time.
static REPORTS: AtomicBool = AtomicBool::new(false);
/// The network's thread waits for longer than a tick.
static RESTS: AtomicBool = AtomicBool::new(false);

/// An interrupt came. Was it the network adapter's?
pub fn interrupt() -> bool {
    let ours = crate::e1000::interrupt();
    if ours {
        REPORTS.store(true, Ordering::Relaxed);
        sched::wake(sched::Wait::NetWork);
    }
    ours
}

/// They do not work here.
pub fn no_interrupts() {
    REPORTS.store(false, Ordering::Relaxed);
}

fn task() {
    loop {
        let seen = sched::events();
        let quiet = {
            let mut guard = NET.lock();
            let Some(net) = guard.as_mut() else { return };
            net.poll();
            let quiet = (REPORTS.load(Ordering::Relaxed) || net.nic.is_none()) && net.quiet();
            RESTS.store(quiet, Ordering::SeqCst);
            quiet
        };
        if sched::block_until(sched::Wait::NetWork, seen, arch::ticks() + if quiet { 100 } else { 1 }) {
            sched::yield_now();
        }
    }
}

/// Look for a network adapter and, if there is one, start the stack.
/// Returns a description of what was found.
pub fn start() -> Option<String> {
    let nic = Nic::probe();
    let mac = nic.as_ref().map_or([0; 6], |nic| nic.mac);
    let description = nic.as_ref().map(|nic| {
        format!(
            "Intel Ethernet (device {:04x}), address {:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}",
            nic.model, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
        )
    });
    *NET.lock() = Some(Net {
        nic,
        mac,
        ip: [0; 4],
        mask: [0; 4],
        gateway: [0; 4],
        dns: Vec::new(),
        dns_first: 0,
        dhcp: Dhcp::Discovering,
        lease: None,
        dhcp_id: u32::from_le_bytes([mac[2], mac[3], mac[4], mac[5]]) ^ 0x5244_5800,
        dhcp_next_try: 0,
        link: true,
        link_look: 0,
        arp: Vec::new(),
        arp_asked: Vec::new(),
        held: VecDeque::new(),
        backlog: VecDeque::new(),
        nudge_at: 0,
        echo_replies: Vec::new(),
        round: VecDeque::new(),
        log_until: 0,
        log: VecDeque::new(),
        log_first: 0,
        sockets: Vec::new(),
        next_socket: 0,
        next_port: random_u32() as u16 % 16384,
        secret: [random_u32() as u64 | (random_u32() as u64) << 32, random_u32() as u64 | (random_u32() as u64) << 32],
        dns_queries: Vec::new(),
        sent: 0,
        received: 0,
        sent_bytes: 0,
        received_bytes: 0,
        fixed: false,
    });
    sched::spawn("net", task);
    description
}

/// Lines describing the network for the shell's `net` command.
pub fn status() -> Vec<String> {
    let guard = NET.lock();
    let Some(net) = guard.as_ref() else { return Vec::new() };
    let m = net.mac;
    let mut lines = match &net.nic {
        Some(nic) => vec![
            format!("adapter:  Intel Ethernet (device {:04x}), link {}", nic.model, if nic.link_up() { "up" } else { "down" }),
            format!("hardware: {:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}", m[0], m[1], m[2], m[3], m[4], m[5]),
        ],
        None => vec![String::from("No supported network adapter was found.")],
    };
    if net.nic.is_none() {
        lines.push(String::from("address:  127.0.0.1 (this computer only)"));
    } else if net.dhcp == Dhcp::Bound {
        lines.push(format!(
            "address:  {} (mask {}), {}",
            format_ip(net.ip),
            format_ip(net.mask),
            match (net.fixed, net.lease) {
                (true, _) => String::from("fixed"),
                (_, None) => String::from("by DHCP"),
                (_, Some(lease)) => format!("by DHCP, for {} more", duration(lease.until.saturating_sub(arch::ticks()) / ms(1000))),
            }
        ));
        lines.push(format!("gateway:  {}    DNS: {}", format_ip(net.gateway), format_ips(&net.dns)));
    } else {
        lines.push(String::from("address:  none yet (waiting for a DHCP server)"));
    }
    lines.push(format!(
        "packets:  {} sent, {} received ({} / {} bytes)",
        net.sent, net.received, net.sent_bytes, net.received_bytes
    ));
    for socket in &net.sockets {
        lines.push(match &socket.kind {
            Kind::Udp { port, queue } => format!("socket:   UDP port {} ({} datagram(s) waiting)", port, queue.len()),
            Kind::Listener { port, ready } => {
                format!("socket:   TCP listening on port {} ({} connection(s) waiting)", port, ready.len())
            }
            Kind::Tcp(t) => format!(
                "socket:   TCP port {} <-> {}:{} ({})",
                t.local_port,
                format_ip(t.remote),
                t.remote_port,
                match t.state {
                    State::SynSent | State::SynReceived => "connecting",
                    State::Established => "connected",
                    State::Closed => "closed",
                }
            ),
        });
    }
    lines
}

/// /proc/sockets: what is open, a line each: protocol, our port, the other
/// side ("-" if there is none), state, program (its number), bytes in, out.
pub fn sockets() -> Vec<String> {
    let guard = NET.lock();
    let Some(net) = guard.as_ref() else { return Vec::new() };
    net.sockets
        .iter()
        .map(|s| {
            let (kind, port, remote, state) = match &s.kind {
                Kind::Udp { port, .. } => ("udp", *port, String::from("-"), "open"),
                Kind::Listener { port, .. } => ("tcp", *port, String::from("-"), "listening"),
                Kind::Tcp(t) => (
                    "tcp",
                    t.local_port,
                    format!("{}:{}", format_ip(t.remote), t.remote_port),
                    match t.state {
                        State::SynSent | State::SynReceived => "connecting",
                        State::Established if t.orphaned_at.is_some() => "ending",
                        State::Established => "connected",
                        State::Closed => "closed",
                    },
                ),
            };
            format!("{}\t{}\t{}\t{}\t{}\t{}\t{}", kind, port, remote, state, s.owner, s.taken, s.given)
        })
        .collect()
}

/// /proc/packets: the packets of late, "number microseconds in|out length
/// start-in-hex". They are kept while somebody reads this, and for a few
/// seconds after.
pub fn packets() -> Vec<String> {
    let mut guard = NET.lock();
    let Some(net) = guard.as_mut() else { return Vec::new() };
    net.log_until = arch::ticks() + ms(5000);
    let mut lines = Vec::with_capacity(net.log.len());
    for (i, p) in net.log.iter().enumerate() {
        let mut line = format!("{} {} {} {} ", net.log_first + i as u64, p.us, if p.out { "out" } else { "in" }, p.length);
        for b in &p.start {
            for d in [b >> 4, b & 15] {
                line.push(b"0123456789abcdef"[d as usize] as char);
            }
        }
        lines.push(line);
    }
    lines
}

/// /proc/netinfo: the same facts as name=value lines, for programs
/// (the Control panel). "arp" lines are "address hardware-address".
pub fn info() -> Vec<String> {
    let guard = NET.lock();
    let Some(net) = guard.as_ref() else {
        return vec![String::from("adapter=none")];
    };
    let Some(nic) = net.nic.as_ref() else {
        return vec![String::from("adapter=none")];
    };
    let m = net.mac;
    let bound = net.dhcp == Dhcp::Bound;
    let ip = |a: Ip| if bound && a != [0; 4] { format_ip(a) } else { String::new() };
    let mut lines = vec![
        format!("adapter=Intel Ethernet (device {:04x})", nic.model),
        format!("driver=e1000"),
        format!("mac={:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}", m[0], m[1], m[2], m[3], m[4], m[5]),
        format!("link={}", if nic.link_up() { "up" } else { "down" }),
        format!("mode={}", if net.fixed { "fixed" } else { "dhcp" }),
        format!("state={}", if bound { "ready" } else { "waiting" }),
        format!("address={}", ip(net.ip)),
        format!("mask={}", ip(net.mask)),
        format!("gateway={}", ip(net.gateway)),
        format!("dns={}", if bound { format_ips(&net.dns) } else { String::new() }),
        format!("names={}", net.dns_queries.iter().filter(|q| matches!(q.result, Some(Some(_)))).count()),
        format!("sent_packets={}", net.sent),
        format!("received_packets={}", net.received),
        format!("sent_bytes={}", net.sent_bytes),
        format!("received_bytes={}", net.received_bytes),
        format!("sockets={}", net.sockets.len()),
    ];
    for (a, h, _) in &net.arp {
        lines.push(format!(
            "arp={} {:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}",
            format_ip(*a),
            h[0],
            h[1],
            h[2],
            h[3],
            h[4],
            h[5]
        ));
    }
    lines
}

/// Use a fixed address (mask, gateway and DNS server may be zero: none).
pub fn set_fixed(ip: Ip, mask: Ip, gateway: Ip, dns: Vec<Ip>) -> bool {
    let mut guard = NET.lock();
    let Some(net) = guard.as_mut().filter(|net| net.nic.is_some()) else { return false };
    net.fixed = true;
    net.ip = ip;
    net.mask = mask;
    net.gateway = gateway;
    net.lease = None;
    net.use_name_servers(dns);
    net.dhcp = Dhcp::Bound;
    net.arp.clear();
    net.arp_asked.clear();
    serial::log(&format!("[net] fixed address {}\n", format_ip(ip)));
    true
}

/// Get an address from DHCP (again): drops the current one and asks anew.
pub fn renew() -> bool {
    let mut guard = NET.lock();
    let Some(net) = guard.as_mut().filter(|net| net.nic.is_some()) else { return false };
    net.fixed = false;
    net.ip = [0; 4];
    net.mask = [0; 4];
    net.gateway = [0; 4];
    net.use_name_servers(Vec::new());
    net.lease = None;
    net.dhcp = Dhcp::Discovering;
    net.dhcp_next_try = 0;
    net.arp.clear();
    net.arp_asked.clear();
    true
}

/// Address, mask, gateway and DNS server, once DHCP has provided them.
pub fn config() -> Option<[Ip; 4]> {
    let guard = NET.lock();
    let net = guard.as_ref()?;
    (net.dhcp == Dhcp::Bound).then_some([net.ip, net.mask, net.gateway, net.dns.first().copied().unwrap_or([0; 4])])
}

// ---------------------------------------------------------------- ping

pub enum PingError {
    NoAdapter,
    NoAddress,
    /// Nobody answered the ARP request for the next hop.
    Unreachable,
}

/// Try to send one ICMP echo request. Ok(false) means "not yet": the next
/// hop's hardware address is still being looked up, so try again shortly.
/// Use `ping_reply` to see whether (and when) the answer came back.
/// With `hops` it goes over so many routers at most, and the one where it
/// ends says so.
pub fn ping_try(destination: Ip, sequence: u16, hops: u8) -> Result<bool, PingError> {
    let mut guard = NET.lock();
    let net = guard.as_mut().ok_or(PingError::NoAdapter)?;
    if !is_own(net.ip, destination) {
        if net.nic.is_none() {
            return Err(PingError::NoAdapter);
        }
        if net.dhcp != Dhcp::Bound {
            return Err(PingError::NoAddress);
        }
    }
    let mut echo = vec![8, 0, 0, 0, 0x52, 0x44]; // type 8, id "RD"
    echo.extend_from_slice(&sequence.to_be_bytes());
    echo.extend_from_slice(b"RDX ping payload, 32 bytes long!");
    let sum = checksum(&echo);
    echo[2..4].copy_from_slice(&sum.to_be_bytes());
    net.echo_replies.retain(|e| e.sequence != sequence); // (an old one with this number)
    if is_own(net.ip, destination) {
        net.deliver(&Outgoing { to: destination, protocol: PROTO_ICMP, payload: echo });
        net.poll();
        return Ok(true);
    }
    let Some(mac) = net.mac_for(destination) else { return Ok(false) };
    let ip = net.ip;
    net.send_ip_far(mac, ip, destination, PROTO_ICMP, &echo, hops);
    net.poll(); // (it also tells the adapter: the packet would lie there for up to a second)
    Ok(true)
}

/// Send one ICMP echo request, waiting up to a second for the next hop to
/// be found. For kernel threads (it sleeps).
pub fn ping(destination: Ip, sequence: u16) -> Result<(), PingError> {
    let started = arch::ticks();
    loop {
        if ping_try(destination, sequence, 64)? {
            return Ok(());
        }
        if arch::ticks() > started + ms(1000) {
            return Err(PingError::Unreachable);
        }
        sched::sleep_ms(10);
    }
}

/// The tick at which the reply to echo request `sequence` arrived, if it has;
/// who sent it, and whether that is where the request was going.
pub fn ping_reply(sequence: u16) -> Option<(u64, Ip, bool)> {
    NET.lock().as_ref()?.echo_replies.iter().find(|e| e.sequence == sequence).map(|e| (e.tick, e.from, e.there))
}

// ---------------------------------------------------------------- socket API
//
// Used by the system call layer. Each call takes the stack's lock, does its
// work and returns at once.

/// Run `f` on the stack, then process anything that produced or that has
/// arrived in the meantime, so callers see results without waiting a tick.
fn with_net<R>(f: impl FnOnce(&mut Net) -> R) -> Option<R> {
    let mut guard = NET.lock();
    let net = guard.as_mut()?;
    let result = f(net);
    net.poll();
    if RESTS.load(Ordering::SeqCst) && !net.quiet() {
        RESTS.store(false, Ordering::SeqCst);
        sched::wake(sched::Wait::NetWork); // (there is time to be watched now)
    }
    Some(result)
}

/// Turn a host name (or dotted address) into an address.
pub fn lookup(name: &str) -> Lookup {
    with_net(|net| net.lookup(name)).unwrap_or(Lookup::Failed)
}

/// Start connecting to `ip:port`. The handshake proceeds in the background;
/// poll `tcp_connected` for the outcome.
pub fn tcp_open(ip: Ip, port: u16) -> Option<SocketHandle> {
    with_net(|net| {
        if (net.dhcp != Dhcp::Bound && !is_own(net.ip, ip)) || net.full() {
            return None;
        }
        let local_port = net.ephemeral_port(false);
        let iss = net.first_sequence(local_port, ip, port);
        let id = net.new_id();
        net.sockets.push(Socket::new(id, Kind::Tcp(Tcp::new(State::SynSent, local_port, ip, port, iss)), sched::current_pid()));
        Some(SocketHandle(id))
    })?
}

pub fn tcp_connected(id: u32) -> Connect {
    with_net(|net| match net.tcp_mut(id) {
        Some(tcp) if tcp.failed => Connect::Failed,
        Some(tcp) if tcp.state == State::Established => Connect::Connected,
        // Connected and already shut down again still counts as success.
        Some(tcp) if tcp.state == State::Closed => Connect::Connected,
        Some(_) => Connect::Connecting,
        None => Connect::Failed,
    })
    .unwrap_or(Connect::Failed)
}

/// Start accepting TCP connections on a port.
pub fn tcp_listen(port: u16) -> Option<SocketHandle> {
    with_net(|net| {
        let taken = net.sockets.iter().any(|s| matches!(&s.kind, Kind::Listener { port: p, .. } if *p == port));
        if taken || port == 0 || net.full() {
            return None;
        }
        let id = net.new_id();
        net.sockets.push(Socket::new(id, Kind::Listener { port, ready: VecDeque::new() }, sched::current_pid()));
        Some(SocketHandle(id))
    })?
}

/// The next established incoming connection, if one is waiting.
/// `Err(())` means the descriptor is not a listening socket.
pub fn tcp_accept(listener: u32) -> Result<Option<SocketHandle>, ()> {
    with_net(|net| {
        let socket = net.sockets.iter_mut().find(|s| s.id == listener).ok_or(())?;
        let Kind::Listener { ready, .. } = &mut socket.kind else { return Err(()) };
        let Some(id) = ready.pop_front() else { return Ok(None) };
        if let Some(socket) = net.sockets.iter_mut().find(|s| s.id == id) {
            socket.owner = sched::current_pid();
            if let Kind::Tcp(tcp) = &mut socket.kind {
                tcp.listener = None;
            }
        }
        Ok(Some(SocketHandle(id)))
    })
    .unwrap_or(Err(()))
}

/// Finish sending on a connection (the peer sees end-of-input) while still
/// being able to receive.
pub fn tcp_shutdown(id: u32) -> bool {
    with_net(|net| match net.tcp_mut(id) {
        Some(tcp) => {
            tcp.fin_wanted = true;
            true
        }
        None => false,
    })
    .unwrap_or(false)
}

/// Open a UDP port (0 = pick one).
pub fn udp_open(port: u16) -> Option<SocketHandle> {
    with_net(|net| {
        let port = if port == 0 { net.ephemeral_port(true) } else { port };
        let taken = net.sockets.iter().any(|s| matches!(&s.kind, Kind::Udp { port: p, .. } if *p == port));
        if taken || port == 68 || net.full() {
            return None;
        }
        let id = net.new_id();
        net.sockets.push(Socket::new(id, Kind::Udp { port, queue: VecDeque::new() }, sched::current_pid()));
        Some(SocketHandle(id))
    })?
}

/// Send one datagram. `WouldBlock` means the destination's hardware address
/// is still being looked up: try again in a moment.
pub fn udp_send(id: u32, to: Ip, to_port: u16, data: &[u8]) -> Io {
    if data.len() > 1472 {
        return Io::Closed; // would not fit in one packet
    }
    with_net(|net| {
        let Some(port) = net.sockets.iter().find(|s| s.id == id).and_then(|s| match &s.kind {
            Kind::Udp { port, .. } => Some(*port),
            _ => None,
        }) else {
            return Io::Closed;
        };
        if net.dhcp != Dhcp::Bound && !is_own(net.ip, to) {
            return Io::Closed;
        }
        if !net.send_udp(to, port, to_port, data) {
            return Io::WouldBlock;
        }
        net.count(id, 0, data.len());
        Io::Done(data.len())
    })
    .unwrap_or(Io::Closed)
}

/// The next datagram that arrived on a UDP socket: (from, port, data).
pub fn udp_receive(id: u32) -> Result<Option<(Ip, u16, Vec<u8>)>, ()> {
    with_net(|net| match net.sockets.iter_mut().find(|s| s.id == id).map(|s| &mut s.kind) {
        Some(Kind::Udp { queue, .. }) => Ok(queue.pop_front()),
        _ => Err(()),
    })
    .unwrap_or(Err(()))
}

/// (readable, writable, finished) for a socket, for poll.
pub fn readiness(id: u32) -> (bool, bool, bool) {
    let guard = NET.lock();
    let Some(net) = guard.as_ref() else { return (true, false, true) };
    match net.sockets.iter().find(|s| s.id == id).map(|s| &s.kind) {
        Some(Kind::Tcp(tcp)) => {
            let over = tcp.failed || tcp.state == State::Closed;
            let finished = over || tcp.peer_fin;
            let can_send = tcp.has_room();
            (!tcp.recv_buf.is_empty() || finished, can_send || over, finished)
        }
        Some(Kind::Listener { ready, .. }) => (!ready.is_empty(), false, false),
        Some(Kind::Udp { queue, .. }) => (!queue.is_empty(), true, false),
        None => (true, false, true),
    }
}

/// Read from a socket: bytes of a TCP stream, or one whole UDP datagram.
pub fn read(id: u32, buf: &mut [u8]) -> Io {
    with_net(|net| {
        let result = net.read(id, buf);
        if let Io::Done(n) = result {
            net.count(id, n, 0);
        }
        result
    })
    .unwrap_or(Io::Closed)
}

/// Queue bytes for sending on a TCP connection. May take only part of them.
pub fn write(id: u32, data: &[u8]) -> Io {
    with_net(|net| match net.tcp_mut(id) {
        Some(tcp) => {
            if tcp.failed || tcp.fin_wanted || tcp.state == State::Closed {
                return Io::Closed;
            }
            if tcp.state != State::Established {
                return Io::WouldBlock;
            }
            let n = tcp.push(data);
            if n == 0 && !data.is_empty() {
                return Io::WouldBlock;
            }
            net.count(id, 0, n);
            Io::Done(n)
        }
        None => Io::Closed,
    })
    .unwrap_or(Io::Closed)
}

/// The descriptor is gone. TCP connections finish sending and shut down in
/// the background; everything else is removed at once.
fn close(id: u32) {
    with_net(|net| {
        let now = timer::now_us();
        let Some(index) = net.sockets.iter().position(|s| s.id == id) else { return };
        match &mut net.sockets[index].kind {
            Kind::Tcp(tcp) => {
                tcp.orphaned_at = Some(now);
                tcp.recv_buf.clear();
                if tcp.state == State::Established {
                    tcp.fin_wanted = true;
                } else {
                    tcp.state = State::Closed;
                }
            }
            Kind::Listener { ready, .. } => {
                // Connections nobody accepted go with it.
                let abandoned: Vec<u32> = ready.drain(..).collect();
                net.sockets.remove(index);
                for socket in net.sockets.iter_mut() {
                    if let Kind::Tcp(tcp) = &mut socket.kind {
                        if abandoned.contains(&socket.id) || tcp.listener == Some(id) {
                            tcp.orphaned_at = Some(now);
                            tcp.fin_wanted = true;
                        }
                    }
                }
            }
            Kind::Udp { .. } => {
                net.sockets.remove(index);
            }
        }
    });
}
