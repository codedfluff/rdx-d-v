//! One end of a TCP connection: no adapter, no clock and no sockets, only
//! segments in and segments out, so that tools/nettest can try it on the PC
//! over pretended lines that lose, delay, double and reorder.
//!
//! * What arrives early is kept, and the peer told of it (selective
//!   acknowledgements, RFC 2018), so that only what is missing comes again.
//! * What of ours is lost is found out from what arrived although it was sent
//!   later (as in RACK, RFC 8985) or, from peers without SACK, from repeated
//!   acknowledgements; at the end of what there was to say, by sending the
//!   last piece once more; and if all is silent, after a time that follows
//!   how long answers take (RFC 6298).
//! * How much is on its way at a time follows CUBIC (RFC 9438), after a slow
//!   start that ends when answers begin to take longer (as in HyStart++).
//! * Resets have to be exactly in place (RFC 5961).
//!
//! Times are microseconds. No floating point: the kernel leaves that to
//! programs.

use alloc::collections::VecDeque;
use alloc::vec;
use alloc::vec::Vec;

pub type Ip = [u8; 4];

pub const FIN: u8 = 0x01;
pub const SYN: u8 = 0x02;
pub const RST: u8 = 0x04;
pub const PSH: u8 = 0x08;
pub const ACK: u8 = 0x10;
pub const PROTO_TCP: u8 = 6;

/// How much we accept before the application reads it. More than 64 KiB
/// needs window scaling (RFC 7323): without it, a download can go no faster
/// than 64 KiB per round trip.
pub const RECV_CAPACITY: usize = 1024 * 1024;
/// The window scale we offer: windows we advertise count in units of 2^5.
const OUR_SHIFT: u8 = 5;
/// What a program can hand over before it is acknowledged, and so the most
/// that is on its way at a time.
pub const SEND_CAPACITY: usize = 512 * 1024;
const OUR_MSS: usize = 1460;
/// So many pieces with holes between them are kept.
const PIECES: usize = 256;

const MS: u64 = 1000;
const RTO_FIRST: u64 = 600 * MS;
const RTO_LEAST: u64 = 200 * MS;
const RTO_MOST: u64 = 10_000 * MS;
/// After both sides have finished and we did first, the peer may not have
/// got our last word: answer it for as long as this.
const LINGER: u64 = 2_000 * MS;

/// a < b, for sequence numbers, which go round.
fn before(a: u32, b: u32) -> bool {
    (a.wrapping_sub(b) as i32) < 0
}

/// The Internet checksum: one's-complement sum of 16-bit big-endian words.
pub fn checksum(data: &[u8]) -> u16 {
    let mut sum = 0u32;
    for pair in data.chunks(2) {
        sum += (pair[0] as u32) << 8 | *pair.get(1).unwrap_or(&0) as u32;
    }
    while sum >> 16 != 0 {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    !(sum as u16)
}

#[derive(PartialEq, Clone, Copy, Debug)]
pub enum State {
    /// We sent a SYN and await the peer's SYN+ACK.
    SynSent,
    /// A peer's SYN arrived on a listening port; we answered SYN+ACK.
    SynReceived,
    Established,
    Closed,
}

/// A packet waiting to be handed to the IP layer.
pub struct Outgoing {
    pub to: Ip,
    pub protocol: u8,
    pub payload: Vec<u8>,
}

/// A segment that arrived, taken apart.
#[derive(Clone, Copy)]
pub struct Segment<'a> {
    pub from_port: u16,
    pub to_port: u16,
    pub sequence: u32,
    pub acknowledged: u32,
    pub flags: u8,
    window: usize,
    mss: Option<usize>,
    pub scale: Option<u8>,
    sack_ok: bool,
    sacks: [(u32, u32); 4],
    sack_count: usize,
    pub data: &'a [u8],
}

impl<'a> Segment<'a> {
    pub fn parse(s: &'a [u8]) -> Option<Segment<'a>> {
        if s.len() < 20 {
            return None;
        }
        let u16_at = |i: usize| u16::from_be_bytes([s[i], s[i + 1]]);
        let u32_at = |i: usize| u32::from_be_bytes([s[i], s[i + 1], s[i + 2], s[i + 3]]);
        let header = ((s[12] >> 4) as usize) * 4;
        if header < 20 || header > s.len() {
            return None;
        }
        let mut seg = Segment {
            from_port: u16_at(0),
            to_port: u16_at(2),
            sequence: u32_at(4),
            acknowledged: u32_at(8),
            flags: s[13],
            window: u16_at(14) as usize,
            mss: None,
            scale: None,
            sack_ok: false,
            sacks: [(0, 0); 4],
            sack_count: 0,
            data: &s[header..],
        };
        let syn = seg.flags & SYN != 0;
        let mut i = 20;
        while i < header {
            let kind = s[i];
            if kind == 0 {
                break;
            }
            if kind == 1 {
                i += 1;
                continue;
            }
            if i + 1 >= header {
                break;
            }
            let len = (s[i + 1] as usize).max(2);
            if i + len > header {
                break;
            }
            match (kind, len) {
                (2, 4) if syn => seg.mss = Some(u16_at(i + 2) as usize),
                (3, 3) if syn => seg.scale = Some(s[i + 2]),
                (4, 2) if syn => seg.sack_ok = true,
                (5, _) => {
                    let mut at = i + 2;
                    while at + 8 <= i + len && seg.sack_count < 4 {
                        seg.sacks[seg.sack_count] = (u32_at(at), u32_at(at + 4));
                        seg.sack_count += 1;
                        at += 8;
                    }
                }
                _ => {}
            }
            i += len;
        }
        Some(seg)
    }
}

/// A piece of what we sent, not acknowledged yet. They follow each other
/// without holes from `snd_una` to `snd_nxt`.
struct Sent {
    sequence: u32,
    len: u32,
    /// Our FIN (which takes one sequence number).
    fin: bool,
    at: u64,
    /// Sent more than once; first then.
    again: bool,
    first_at: u64,
    /// The peer has said that it has this one.
    has: bool,
    /// Taken for lost, and not sent again yet.
    lost: bool,
}

impl Sent {
    fn end(&self) -> u32 {
        self.sequence.wrapping_add(self.len)
    }
}

pub struct Tcp {
    pub state: State,
    pub local_port: u16,
    pub remote: Ip,
    pub remote_port: u16,
    /// Our initial sequence number.
    iss: u32,
    /// Oldest sequence number the peer has not acknowledged yet.
    snd_una: u32,
    /// Next sequence number we will send.
    pub snd_nxt: u32,
    /// How much the peer says it can take.
    snd_wnd: usize,
    /// The segment the window was last taken from (an old one that was
    /// under way for longer must not undo it).
    window_from: (u32, u32),
    peer_mss: usize,
    /// Bytes not yet acknowledged, starting at sequence number `snd_una`.
    send_buf: VecDeque<u8>,
    sent: VecDeque<Sent>,

    /// Next sequence number we expect from the peer.
    rcv_nxt: u32,
    pub recv_buf: VecDeque<u8>,
    /// What came early, in order, not touching each other.
    early: Vec<(u32, Vec<u8>)>,
    /// The piece the last early segment went into.
    early_last: u32,
    /// Where the peer's data ends, once its FIN was seen.
    fin_at: Option<u32>,
    /// Something in order arrived that was not acknowledged yet.
    owes_ack: core::cell::Cell<bool>,
    /// What was last acknowledged.
    told: core::cell::Cell<u32>,

    /// The application has finished sending: a FIN should follow the data.
    pub fin_wanted: bool,
    fin_sent: bool,
    fin_acked: bool,
    /// The peer has finished sending.
    pub peer_fin: bool,
    /// The connection was refused, reset or timed out.
    pub failed: bool,

    /// For an incoming connection: the listening socket it belongs to,
    /// until the application accepts it.
    pub listener: Option<u32>,
    /// The application has closed its descriptor; free this when done.
    pub orphaned_at: Option<u64>,
    linger_until: u64,

    /// The receive window we last told the peer about. When reading frees
    /// a good deal more room than that, the peer must be told (a "window
    /// update"): otherwise, after we have said "full", it waits on its own
    /// slow timer before trying again.
    advertised: core::cell::Cell<usize>,
    /// Whether our SYN offers window scaling and selective acknowledgements
    /// (an incoming connection's answer does only if the peer's SYN did).
    offer_scale: bool,
    offer_sack: bool,
    /// Agreed in the handshake.
    sack: bool,
    rcv_shift: u8,
    snd_shift: u8,

    // ---- how long answers take
    srtt: u64,
    rttvar: u64,
    rtt_least: u64,
    rto: u64,
    /// When to give up waiting, and to send the last piece once more.
    rto_at: u64,
    probe_at: u64,
    retries: u32,

    // ---- what was lost
    /// The latest sent of all that arrived: when, up to where, and how long
    /// its answer took.
    newest: (u64, u32),
    newest_rtt: u64,
    /// Look again for lost ones then (they may only be late).
    look_at: u64,
    repeats: u32,
    /// Making up for a loss, until this is acknowledged.
    recovery: Option<u32>,
    /// It began with silence: cwnd grows from the bottom meanwhile.
    from_silence: bool,
    /// By how much packets are overtaken by others on this line.
    lateness: u64,
    /// So many were taken for lost since then, so many of them wrongly, and
    /// what cwnd, ssthresh and w_max were before.
    marked: u32,
    wrongly: u32,
    before_loss: (usize, usize, usize),

    // ---- how much may be on its way
    cwnd: usize,
    ssthresh: usize,
    /// There was more to send than cwnd allowed.
    held_back: bool,
    last_sent: u64,
    w_max: usize,
    w_est: usize,
    origin: usize,
    epoch: Option<(u64, u64)>,
    round_end: u32,
    round_least: (u64, u64),
    round_samples: u32,
}

fn cube_root(n: u64) -> u64 {
    let (mut low, mut high) = (0u64, 2_642_245u64);
    while low < high {
        let middle = (low + high).div_ceil(2);
        if middle * middle * middle <= n {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    low
}

impl Tcp {
    pub fn new(state: State, local_port: u16, remote: Ip, remote_port: u16, iss: u32) -> Tcp {
        Tcp {
            state,
            local_port,
            remote,
            remote_port,
            iss,
            snd_una: iss,
            snd_nxt: iss,
            snd_wnd: 0,
            window_from: (0, 0),
            peer_mss: 536,
            send_buf: VecDeque::new(),
            sent: VecDeque::new(),
            rcv_nxt: 0,
            recv_buf: VecDeque::new(),
            early: Vec::new(),
            early_last: 0,
            fin_at: None,
            owes_ack: core::cell::Cell::new(false),
            told: core::cell::Cell::new(0),
            fin_wanted: false,
            fin_sent: false,
            fin_acked: false,
            peer_fin: false,
            failed: false,
            listener: None,
            orphaned_at: None,
            linger_until: 0,
            advertised: core::cell::Cell::new(RECV_CAPACITY),
            offer_scale: true,
            offer_sack: true,
            sack: false,
            rcv_shift: 0,
            snd_shift: 0,
            srtt: 0,
            rttvar: 0,
            rtt_least: u64::MAX,
            rto: RTO_FIRST,
            rto_at: 0,
            probe_at: u64::MAX,
            retries: 0,
            newest: (0, iss),
            newest_rtt: 0,
            look_at: u64::MAX,
            repeats: 0,
            recovery: None,
            from_silence: false,
            lateness: 0,
            marked: 0,
            wrongly: 0,
            before_loss: (0, 0, 0),
            cwnd: 10 * OUR_MSS,
            ssthresh: usize::MAX,
            held_back: false,
            last_sent: 0,
            w_max: 0,
            w_est: 0,
            origin: 0,
            epoch: None,
            round_end: iss,
            round_least: (u64::MAX, u64::MAX),
            round_samples: 0,
        }
    }

    /// An incoming connection, from its SYN.
    pub fn answer(syn: &Segment, remote: Ip, iss: u32, listener: u32) -> Tcp {
        let mut tcp = Tcp::new(State::SynReceived, syn.to_port, remote, syn.from_port, iss);
        tcp.rcv_nxt = syn.sequence.wrapping_add(1);
        tcp.offer_scale = syn.scale.is_some();
        tcp.offer_sack = syn.sack_ok;
        tcp.agree(syn);
        tcp.listener = Some(listener);
        tcp
    }

    fn agree(&mut self, syn: &Segment) {
        self.peer_mss = syn.mss.unwrap_or(536).clamp(64, OUR_MSS);
        self.cwnd = 10 * self.peer_mss;
        self.snd_wnd = syn.window; // (never scaled in a SYN)
        // They apply only if both SYNs offered them.
        if let (Some(theirs), true) = (syn.scale, self.offer_scale) {
            self.snd_shift = theirs.min(14);
            self.rcv_shift = OUR_SHIFT;
        }
        self.sack = syn.sack_ok && self.offer_sack;
    }

    /// The answer to a segment for a connection that does not exist.
    pub fn refuse(local: Ip, remote: Ip, segment: &Segment, out: &mut Vec<Outgoing>) {
        let mut ghost = Tcp::new(State::Closed, segment.to_port, remote, segment.from_port, 0);
        if segment.flags & ACK != 0 {
            ghost.emit(local, RST, segment.acknowledged, &[], out);
        } else {
            let consumed = segment.data.len() as u32 + (segment.flags & (SYN | FIN) != 0) as u32;
            ghost.rcv_nxt = segment.sequence.wrapping_add(consumed);
            ghost.emit(local, RST | ACK, 0, &[], out);
        }
    }

    /// End it at once, telling the peer.
    pub fn abort(&mut self, local: Ip, out: &mut Vec<Outgoing>) {
        self.emit(local, RST | ACK, self.snd_nxt, &[], out);
        self.fail();
    }

    /// Nothing is under way that depends on the time.
    pub fn quiet(&self) -> bool {
        self.state == State::Closed
            || self.orphaned_at.is_none() && self.state == State::Established && self.sent.is_empty() && self.send_buf.is_empty() && !self.fin_wanted && !self.owes_ack.get()
    }

    /// Nobody needs it any more, once its program has closed it.
    pub fn done(&self, now: u64) -> bool {
        self.state == State::Closed && now >= self.linger_until
    }

    /// Bytes for the peer; how many were taken.
    pub fn push(&mut self, data: &[u8]) -> usize {
        let n = data.len().min(SEND_CAPACITY - self.send_buf.len());
        self.send_buf.extend(&data[..n]);
        n
    }

    pub fn has_room(&self) -> bool {
        self.state == State::Established && !self.fin_wanted && self.send_buf.len() < SEND_CAPACITY
    }

    /// The peer has everything, and only its own end is missing.
    pub fn delivered(&self) -> bool {
        self.fin_acked
    }

    fn fail(&mut self) {
        self.failed = true;
        self.state = State::Closed;
        self.linger_until = 0;
        self.early = Vec::new();
        self.send_buf = VecDeque::new();
        self.sent = VecDeque::new();
    }

    // ------------------------------------------------------------ sending

    /// Build one segment and queue it. `sequence` is where it starts.
    fn emit(&self, local: Ip, flags: u8, sequence: u32, data: &[u8], out: &mut Vec<Outgoing>) {
        let mut s = vec![0u8; 20];
        s[0..2].copy_from_slice(&self.local_port.to_be_bytes());
        s[2..4].copy_from_slice(&self.remote_port.to_be_bytes());
        s[4..8].copy_from_slice(&sequence.to_be_bytes());
        if flags & ACK != 0 {
            s[8..12].copy_from_slice(&self.rcv_nxt.to_be_bytes());
            self.owes_ack.set(false);
            self.told.set(self.rcv_nxt);
        }
        s[13] = flags;
        // (the window in a SYN is never scaled)
        let shift = if flags & SYN != 0 { 0 } else { self.rcv_shift };
        let window = self.window(shift);
        s[14..16].copy_from_slice(&window.to_be_bytes());
        self.advertised.set((window as usize) << shift);
        if flags & SYN != 0 {
            s.extend_from_slice(&[2, 4]); // maximum segment size
            s.extend_from_slice(&(OUR_MSS as u16).to_be_bytes());
            if self.offer_scale {
                s.extend_from_slice(&[1, 3, 3, OUR_SHIFT]);
            }
            if self.offer_sack {
                s.extend_from_slice(&[1, 1, 4, 2]);
            }
        } else if self.sack && !self.early.is_empty() && flags & ACK != 0 && data.is_empty() {
            // What came early: first the piece that grew last, then others.
            let newest = self.early.iter().position(|(at, piece)| !before(self.early_last, *at) && before(self.early_last, at.wrapping_add(piece.len() as u32)));
            let first = newest.unwrap_or(0);
            let count = self.early.len().min(4);
            s.extend_from_slice(&[1, 1, 5, 2 + 8 * count as u8]);
            for i in core::iter::once(first).chain((0..self.early.len()).filter(|&i| i != first)).take(count) {
                let (at, piece) = &self.early[i];
                s.extend_from_slice(&at.to_be_bytes());
                s.extend_from_slice(&at.wrapping_add(piece.len() as u32).to_be_bytes());
            }
        }
        s[12] = ((s.len() / 4) as u8) << 4;
        s.extend_from_slice(data);
        // The checksum also covers a "pseudo header" of the IP addresses.
        let mut pseudo = Vec::with_capacity(12 + s.len());
        pseudo.extend_from_slice(&local);
        pseudo.extend_from_slice(&self.remote);
        pseudo.extend_from_slice(&[0, PROTO_TCP]);
        pseudo.extend_from_slice(&(s.len() as u16).to_be_bytes());
        pseudo.extend_from_slice(&s);
        let sum = checksum(&pseudo);
        s[16..18].copy_from_slice(&sum.to_be_bytes());
        out.push(Outgoing { to: self.remote, protocol: PROTO_TCP, payload: s });
    }

    /// The room there is, as it is told to the peer.
    fn window(&self, shift: u8) -> u16 {
        (RECV_CAPACITY.saturating_sub(self.recv_buf.len()) >> shift).min(65535) as u16
    }

    /// Send a piece (again).
    fn emit_sent(&self, local: Ip, i: usize, out: &mut Vec<Outgoing>) {
        let piece = &self.sent[i];
        if piece.fin {
            return self.emit(local, FIN | ACK, piece.sequence, &[], out);
        }
        let from = piece.sequence.wrapping_sub(self.snd_una) as usize;
        let data: Vec<u8> = self.send_buf.range(from..from + piece.len as usize).copied().collect();
        self.emit(local, ACK | PSH, piece.sequence, &data, out);
    }

    /// How much is on its way, as far as we know.
    fn under_way(&self) -> usize {
        let sum: usize = self.sent.iter().filter(|p| !p.has && !p.lost).map(|p| p.len as usize).sum();
        // (without SACK each repeated acknowledgement says that something arrived)
        if self.sack { sum } else { sum.saturating_sub(self.repeats as usize * self.peer_mss) }
    }

    /// Send whatever can be sent now: handshake retries, new data, the FIN,
    /// acknowledgements, and again what was lost.
    pub fn output(&mut self, local: Ip, now: u64, out: &mut Vec<Outgoing>) {
        match self.state {
            State::Closed => {}
            State::SynSent | State::SynReceived => {
                if now >= self.rto_at {
                    if self.retries >= 5 {
                        return self.fail(); // nobody is answering
                    }
                    let flags = if self.state == State::SynSent { SYN } else { SYN | ACK };
                    self.emit(local, flags, self.iss, &[], out);
                    self.last_sent = now;
                    self.rto_at = now + (RTO_FIRST << self.retries).min(RTO_MOST);
                    self.retries += 1;
                }
            }
            State::Established => self.output_data(local, now, out),
        }
    }

    fn output_data(&mut self, local: Ip, now: u64, out: &mut Vec<Outgoing>) {
        // The application has read enough to reopen a window we said was
        // (nearly) closed: say so straight away.
        let room = (self.window(self.rcv_shift) as usize) << self.rcv_shift;
        if !self.peer_fin && room >= self.advertised.get() + 2 * OUR_MSS {
            self.owes_ack.set(true);
        }
        if now >= self.look_at {
            self.look_for_lost(now);
        }
        if !self.sent.is_empty() && now >= self.rto_at {
            if self.retries >= 10 {
                return self.abort(local, out);
            }
            self.silence(now);
        } else if now >= self.probe_at {
            // The last piece may have been lost, and nothing after it could
            // tell: send it once more.
            self.probe_at = u64::MAX;
            if let Some(i) = self.sent.iter().rposition(|p| !p.has) {
                self.sent[i].again = true;
                self.sent[i].at = now;
                self.sent[i].lost = false;
                self.emit_sent(local, i, out);
            }
        }

        // First what was lost.
        let mut under_way = self.under_way();
        self.held_back = false;
        for i in 0..self.sent.len() {
            if !self.sent[i].lost {
                continue;
            }
            let len = self.sent[i].len as usize;
            if under_way > 0 && under_way + len > self.cwnd {
                self.held_back = true;
                break;
            }
            self.sent[i].lost = false;
            self.sent[i].again = true;
            self.sent[i].at = now;
            under_way += len;
            self.emit_sent(local, i, out);
            self.last_sent = now;
        }

        // Then new data. After a pause what the line can take is not known
        // any more.
        if self.sent.is_empty() && now > self.last_sent + self.rto {
            self.cwnd = self.cwnd.min(10 * self.peer_mss);
            self.epoch = None;
        }
        while !self.fin_sent {
            let offset = self.snd_nxt.wrapping_sub(self.snd_una) as usize;
            let left = self.send_buf.len() - offset;
            if left == 0 {
                break;
            }
            let want = left.min(self.peer_mss);
            // (into a closed window one byte goes now and then, to hear of its opening)
            let window = if self.sent.is_empty() { self.snd_wnd.max(1) } else { self.snd_wnd };
            let n = want.min(window.saturating_sub(offset));
            if n == 0 || (n < want && !self.sent.is_empty()) {
                break; // (no crumbs: wait for more room)
            }
            if under_way > 0 && under_way + n > self.cwnd {
                self.held_back = true;
                break;
            }
            self.put(Sent { sequence: self.snd_nxt, len: n as u32, fin: false, at: now, again: false, first_at: now, has: false, lost: false }, local, now, out);
            under_way += n;
        }
        if self.fin_wanted && !self.fin_sent && self.snd_nxt.wrapping_sub(self.snd_una) as usize == self.send_buf.len() {
            self.fin_sent = true;
            self.put(Sent { sequence: self.snd_nxt, len: 1, fin: true, at: now, again: false, first_at: now, has: false, lost: false }, local, now, out);
        }
        if self.owes_ack.get() {
            self.emit(local, ACK, self.snd_nxt, &[], out);
        }
    }

    fn put(&mut self, piece: Sent, local: Ip, now: u64, out: &mut Vec<Outgoing>) {
        if self.sent.is_empty() {
            self.rto_at = now + self.rto;
        }
        self.snd_nxt = piece.end();
        self.sent.push_back(piece);
        self.emit_sent(local, self.sent.len() - 1, out);
        self.last_sent = now;
        self.arm_probe(now);
    }

    fn arm_probe(&mut self, now: u64) {
        let wait = (2 * self.srtt).max(20 * MS) + if self.sent.len() == 1 { 50 * MS } else { 0 };
        self.probe_at = if self.sent.is_empty() || self.srtt == 0 || self.recovery.is_some() || self.snd_wnd == 0 { u64::MAX } else { now + wait };
    }

    /// No answer at all for too long: begin again, slowly.
    fn silence(&mut self, now: u64) {
        if self.snd_wnd > 0 {
            if self.retries == 0 {
                self.slow_down(self.under_way().max(self.cwnd / 2));
            }
            self.cwnd = self.peer_mss;
        }
        self.retries += 1;
        for piece in self.sent.iter_mut() {
            // (it may have thrown away what it had early)
            piece.has &= self.retries < 3;
            piece.lost = !piece.has;
        }
        self.repeats = 0;
        self.recovery = Some(self.snd_nxt);
        self.from_silence = true;
        self.rto = (self.rto * 2).min(RTO_MOST);
        self.rto_at = now + self.rto;
        self.probe_at = u64::MAX;
        self.look_at = u64::MAX;
    }

    // ------------------------------------------------------------ how much at a time

    /// Something was lost with so much on its way.
    fn slow_down(&mut self, window: usize) {
        self.w_max = if window < self.w_max { window * 17 / 20 } else { window };
        self.ssthresh = (window * 7 / 10).max(2 * self.peer_mss);
        self.epoch = None;
    }

    fn grow(&mut self, acked: usize, now: u64) {
        if !self.held_back || self.recovery.is_some() && !self.from_silence {
            return; // (what is not used proves nothing)
        }
        if self.cwnd < self.ssthresh {
            self.cwnd += acked;
        } else {
            let mss = self.peer_mss as i64;
            let (start, k) = *self.epoch.get_or_insert_with(|| {
                self.w_est = self.cwnd;
                self.origin = self.w_max.max(self.cwnd);
                let missing = (self.origin - self.cwnd) as u64 / self.peer_mss as u64;
                (now, cube_root(missing * 2_500_000_000)) // milliseconds: K^3 = missing / 0.4
            });
            let t = ((now - start + self.srtt) / MS) as i64 - k as i64;
            let t = t.clamp(-1_000_000, 1_000_000);
            let target = self.origin as i64 + ((t as i128 * t as i128 * t as i128 * 4 * mss as i128) / 10_000_000_000) as i64;
            // As fast as the older ways would be, at least.
            let share = if self.w_est < self.w_max { 53 } else { 100 };
            self.w_est += self.peer_mss * acked * share / 100 / self.cwnd.max(1);
            let target = target.clamp(self.cwnd as i64, self.cwnd as i64 * 3 / 2) as usize;
            self.cwnd = (self.cwnd + (target - self.cwnd) * acked / self.cwnd).max(self.w_est);
        }
        self.cwnd = self.cwnd.min(SEND_CAPACITY);
    }

    fn answered(&mut self, rtt: u64) {
        let rtt = rtt.max(1);
        self.rtt_least = self.rtt_least.min(rtt);
        if self.srtt == 0 {
            self.srtt = rtt;
            self.rttvar = rtt / 2;
        } else {
            self.rttvar = (3 * self.rttvar + self.srtt.abs_diff(rtt)) / 4;
            self.srtt = (7 * self.srtt + rtt) / 8;
        }
        self.rto = (self.srtt + (4 * self.rttvar).max(10 * MS)).clamp(RTO_LEAST, RTO_MOST);
        // Answers that take longer than a round ago: a queue is building up.
        self.round_least.1 = self.round_least.1.min(rtt);
        self.round_samples += 1;
        let (was, is) = self.round_least;
        if self.cwnd < self.ssthresh && self.round_samples >= 8 && was != u64::MAX && is >= was + (was / 8).clamp(4 * MS, 16 * MS) {
            self.ssthresh = self.cwnd;
        }
    }

    // ------------------------------------------------------------ receiving

    /// Process one arriving segment; `output` is to follow. Returns true if
    /// this segment completed an incoming connection's handshake.
    pub fn input(&mut self, local: Ip, now: u64, s: &Segment, out: &mut Vec<Outgoing>) -> bool {
        let mut just_established = false;
        if s.flags & RST != 0 {
            match self.state {
                State::Closed => {}
                // During connect, only a reset that answers our SYN counts.
                State::SynSent => {
                    if s.flags & ACK != 0 && s.acknowledged == self.iss.wrapping_add(1) {
                        self.fail();
                    }
                }
                _ if s.sequence == self.rcv_nxt => self.fail(),
                // Somebody guessing, or something before it was lost: the
                // peer, if it is the peer, will answer with the right one.
                _ if s.sequence.wrapping_sub(self.rcv_nxt) as usize <= RECV_CAPACITY => self.emit(local, ACK, self.snd_nxt, &[], out),
                _ => {}
            }
            return false;
        }
        match self.state {
            State::Closed => {
                if now < self.linger_until && (s.flags & FIN != 0 || !s.data.is_empty()) {
                    self.emit(local, ACK, self.snd_nxt, &[], out);
                }
                return false;
            }
            State::SynSent => {
                if s.flags & (SYN | ACK) == SYN | ACK && s.acknowledged == self.iss.wrapping_add(1) {
                    self.rcv_nxt = s.sequence.wrapping_add(1);
                    self.agree(s);
                    self.established(now, s);
                    self.owes_ack.set(true);
                } else if s.flags & ACK != 0 && s.acknowledged != self.iss.wrapping_add(1) {
                    Tcp::refuse(local, self.remote, s, out); // (from an earlier connection)
                }
                return false;
            }
            State::SynReceived => {
                if s.flags & SYN != 0 {
                    self.rto_at = now; // (it has not got our answer)
                    return false;
                }
                if s.flags & ACK == 0 || s.acknowledged != self.iss.wrapping_add(1) {
                    return false;
                }
                self.established(now, s);
                self.snd_wnd = s.window << self.snd_shift;
                just_established = true;
                // Fall through: the same segment may carry data.
            }
            State::Established => {
                if s.flags & SYN != 0 {
                    self.emit(local, ACK, self.snd_nxt, &[], out); // (our last word of the handshake was lost)
                    return false;
                }
            }
        }
        if s.flags & ACK != 0 {
            self.input_ack(now, s);
        }
        self.input_data(local, now, s, out);
        if self.fin_acked && self.peer_fin {
            self.state = State::Closed; // both directions finished cleanly
            self.linger_until = now + LINGER;
            if self.owes_ack.get() {
                self.emit(local, ACK, self.snd_nxt, &[], out);
            } else {
                self.linger_until = now; // (the peer knows everything)
            }
        }
        just_established
    }

    fn established(&mut self, now: u64, s: &Segment) {
        self.snd_una = s.acknowledged;
        self.snd_nxt = s.acknowledged;
        self.round_end = s.acknowledged;
        self.newest = (0, s.acknowledged);
        self.window_from = (s.sequence, s.acknowledged);
        self.state = State::Established;
        if self.retries <= 1 {
            self.answered(now.saturating_sub(self.last_sent));
        }
        self.retries = 0;
    }

    /// What of ours has the peer received?
    fn input_ack(&mut self, now: u64, s: &Segment) {
        if before(self.snd_nxt, s.acknowledged) {
            self.owes_ack.set(true); // (what we never sent)
            return;
        }
        let window = s.window << self.snd_shift;
        let old = before(s.acknowledged, self.snd_una);
        let same_window = window == self.snd_wnd;
        if !old && (before(self.window_from.0, s.sequence) || self.window_from.0 == s.sequence && !before(s.acknowledged, self.window_from.1)) {
            if self.snd_wnd == 0 && window > 0 {
                self.rto_at = now; // (open again: what was tried at the closed one goes once more)
                self.rto = (self.srtt + (4 * self.rttvar).max(10 * MS)).clamp(RTO_LEAST, RTO_MOST) / 2;
            }
            self.snd_wnd = window;
            self.window_from = (s.sequence, s.acknowledged);
        }
        if old {
            return;
        }
        let was_under_way = self.sent.len();
        let mut rtt = None;
        let mut newest = self.newest;
        let mut newest_rtt = self.newest_rtt;
        let mut lateness = self.lateness;
        let mut wrongly = 0;
        let usual = self.srtt;
        let mut arrived = |p: &Sent, rtt_least: u64| {
            let took = now.saturating_sub(p.at);
            // Sent twice, and answered sooner than possible: that was the
            // first one, which was only late.
            let first = p.again && took < rtt_least;
            if first || p.lost && !p.again {
                wrongly += 1;
            }
            if first || !p.again && p.at < newest.0 {
                lateness = lateness.max((now - p.first_at).saturating_sub(usual).min(usual));
            }
            if first {
                return;
            }
            if !p.again {
                rtt = Some(rtt.map_or(took, |r: u64| r.min(took)));
            }
            if p.at > newest.0 || p.at == newest.0 && before(newest.1, p.end()) {
                newest = (p.at, p.end());
                newest_rtt = took;
            }
        };
        let least = self.rtt_least;
        let newly = s.acknowledged.wrapping_sub(self.snd_una) as usize;
        let mut filled = false;
        while let Some(first) = self.sent.front_mut() {
            if !before(s.acknowledged, first.end()) {
                filled |= first.again;
                if !first.has {
                    arrived(first, least);
                }
                if first.fin {
                    self.fin_acked = true;
                }
                self.sent.pop_front();
            } else {
                // A part of it.
                let part = s.acknowledged.wrapping_sub(first.sequence);
                if (part as i32) > 0 {
                    first.sequence = s.acknowledged;
                    first.len -= part;
                }
                break;
            }
        }
        if self.sack {
            for &(from, to) in &s.sacks[..s.sack_count] {
                if !before(from, to) || before(from, self.snd_una) || before(self.snd_nxt, to) {
                    continue;
                }
                for p in self.sent.iter_mut().filter(|p| !p.has) {
                    if !before(p.sequence, from) && !before(to, p.end()) {
                        arrived(p, least);
                        p.has = true;
                        p.lost = false;
                    }
                }
            }
        }
        if filled && !self.sack {
            rtt = None; // (the others waited there for this one: that says nothing)
        }
        self.newest = newest;
        self.newest_rtt = newest_rtt;
        if self.sack {
            self.lateness = lateness;
            self.wrongly += wrongly;
            if wrongly > 0 && self.wrongly >= self.marked && self.marked > 0 {
                // Nothing was lost at all: as if nothing had been.
                let (cwnd, ssthresh, w_max) = self.before_loss;
                self.cwnd = self.cwnd.max(cwnd);
                self.ssthresh = self.ssthresh.max(ssthresh);
                self.w_max = w_max;
                self.epoch = None;
                self.recovery = None;
                self.marked = 0;
            }
        }
        if let Some(rtt) = rtt {
            self.answered(rtt);
        }

        if newly > 0 {
            let bytes = newly - self.fin_acked as usize * (s.acknowledged == self.snd_nxt) as usize;
            self.send_buf.drain(..bytes.min(self.send_buf.len()));
            self.snd_una = s.acknowledged;
            self.retries = 0;
            if rtt.is_none() && self.srtt > 0 {
                self.rto = (self.srtt + (4 * self.rttvar).max(10 * MS)).clamp(RTO_LEAST, RTO_MOST);
            }
            self.rto_at = now + self.rto;
            let partly = self.recovery.is_some_and(|point| before(self.snd_una, point));
            if !partly {
                self.recovery = None;
            }
            self.grow(bytes, now);
            if !self.sack {
                self.repeats = self.repeats.saturating_sub((newly / self.peer_mss) as u32);
                if !partly {
                    self.repeats = 0;
                } else if let Some(first) = self.sent.front_mut() {
                    // Up to here, and no further: the next one is missing, too.
                    if !first.lost && (!first.again || now >= first.at + self.srtt) {
                        first.lost = true;
                    }
                }
            }
            if !before(self.snd_una, self.round_end) {
                self.round_end = self.snd_nxt;
                self.round_least = (self.round_least.1, u64::MAX);
                self.round_samples = 0;
            }
            self.arm_probe(now);
        } else if was_under_way > 0 && s.data.is_empty() && same_window && s.flags & FIN == 0 {
            if self.snd_wnd == 0 {
                self.retries = 0; // (it is there, and has no room)
            }
            if !self.sack {
                self.repeats += 1;
                if self.repeats == 3 && self.recovery.is_none() {
                    if let Some(first) = self.sent.front_mut() {
                        first.lost = true;
                    }
                    self.begin_recovery();
                }
            }
        }
        if self.sack {
            self.look_for_lost(now);
        }
    }

    fn begin_recovery(&mut self) {
        self.from_silence = false;
        self.before_loss = (self.cwnd, self.ssthresh, self.w_max);
        self.lateness -= self.lateness / 16;
        self.recovery = Some(self.snd_nxt);
        self.slow_down(self.cwnd);
        self.cwnd = self.ssthresh;
        self.probe_at = u64::MAX;
    }

    /// Something sent later has arrived: what has not by now is lost, or, if
    /// little came after it, perhaps only overtaken.
    fn look_for_lost(&mut self, now: u64) {
        self.look_at = u64::MAX;
        let mut after: u32 = self.sent.iter().filter(|p| p.has).count() as u32;
        if after == 0 && self.newest.0 == 0 {
            return;
        }
        let patience = if self.lateness > 0 {
            self.lateness + self.lateness / 4
        } else if self.recovery.is_some() {
            0
        } else {
            (self.srtt / 4).min(self.rtt_least / 2)
        };
        let mut found = 0;
        for p in self.sent.iter_mut() {
            if p.has {
                after -= 1;
                continue;
            }
            let earlier = p.at < self.newest.0 || p.at == self.newest.0 && before(p.end(), self.newest.1);
            if p.lost || !earlier {
                continue;
            }
            let until = p.at + self.newest_rtt + if after >= 3 && self.lateness == 0 { 0 } else { patience };
            if now >= until {
                p.lost = true;
                found += 1;
            } else {
                self.look_at = self.look_at.min(until);
            }
        }
        if found > 0 && self.recovery.is_none() {
            self.begin_recovery();
            (self.marked, self.wrongly) = (0, 0);
        }
        self.marked += found;
    }

    /// What has the peer sent us?
    fn input_data(&mut self, local: Ip, _now: u64, s: &Segment, out: &mut Vec<Outgoing>) {
        let fin = s.flags & FIN != 0;
        if s.data.is_empty() && !fin {
            // (one with an old number wants to know whether we are there)
            if s.sequence == self.rcv_nxt.wrapping_sub(1) {
                self.owes_ack.set(true);
            }
            return;
        }
        if (s.sequence.wrapping_sub(self.rcv_nxt) as i32).unsigned_abs() > 1 << 30 {
            // (so far away that before and after mean nothing)
            return self.emit(local, ACK, self.snd_nxt, &[], out);
        }
        let end = s.sequence.wrapping_add(s.data.len() as u32);
        let room = RECV_CAPACITY.saturating_sub(self.recv_buf.len());
        let edge = self.rcv_nxt.wrapping_add(room as u32);
        if fin && self.fin_at.is_none() && !before(end, self.rcv_nxt) && !before(edge, end) {
            self.fin_at = Some(end);
        }
        // Only the part that is new and fits.
        let from = if before(s.sequence, self.rcv_nxt) { self.rcv_nxt } else { s.sequence };
        let to = if before(edge, end) { edge } else { end };
        let next = self.rcv_nxt;
        if before(from, to) && !self.peer_fin {
            let data = &s.data[from.wrapping_sub(s.sequence) as usize..to.wrapping_sub(s.sequence) as usize];
            if from == self.rcv_nxt {
                self.recv_buf.extend(data);
                self.rcv_nxt = to;
                self.take_early();
            } else {
                self.keep_early(from, data);
            }
        }
        if self.fin_at == Some(self.rcv_nxt) && !self.peer_fin {
            self.rcv_nxt = self.rcv_nxt.wrapping_add(1);
            self.peer_fin = true;
            self.early = Vec::new();
        }
        if self.rcv_nxt != next {
            self.owes_ack.set(true); // (one answer for all that came together, if it is not very much)
            if self.rcv_nxt.wrapping_sub(self.told.get()) as usize >= 8 * OUR_MSS {
                self.emit(local, ACK, self.snd_nxt, &[], out);
            }
        } else {
            self.emit(local, ACK, self.snd_nxt, &[], out); // something is missing, or was here already: say so now
        }
    }

    /// The hole is filled: what came after it follows.
    fn take_early(&mut self) {
        let mut used = 0;
        for (at, piece) in &self.early {
            if before(self.rcv_nxt, *at) {
                break;
            }
            let have = self.rcv_nxt.wrapping_sub(*at) as usize;
            if have < piece.len() {
                self.recv_buf.extend(&piece[have..]);
                self.rcv_nxt = at.wrapping_add(piece.len() as u32);
            }
            used += 1;
        }
        self.early.drain(..used);
    }

    fn keep_early(&mut self, mut from: u32, mut data: &[u8]) {
        self.early_last = from;
        let mut i = 0;
        while !data.is_empty() {
            // The first piece that does not end before this.
            while i < self.early.len() && before(self.early[i].0.wrapping_add(self.early[i].1.len() as u32), from) {
                i += 1;
            }
            let Some((at, piece)) = self.early.get_mut(i) else {
                if self.early.len() < PIECES {
                    self.early.push((from, data.to_vec()));
                }
                return;
            };
            let (at, end) = (*at, at.wrapping_add(piece.len() as u32));
            if before(from, at) {
                // Up to that piece it is new.
                let n = data.len().min(at.wrapping_sub(from) as usize);
                if n == data.len() && from.wrapping_add(n as u32) != at {
                    if self.early.len() < PIECES {
                        self.early.insert(i, (from, data.to_vec()));
                    }
                    return;
                }
                let mut joined = data[..n].to_vec();
                joined.extend_from_slice(piece);
                self.early[i] = (from, joined);
                continue;
            }
            // Within it, or right behind: only what goes beyond it is new,
            // up to the next one.
            let inside = (end.wrapping_sub(from) as usize).min(data.len());
            from = from.wrapping_add(inside as u32);
            data = &data[inside..];
            if data.is_empty() {
                return;
            }
            let n = match self.early.get(i + 1) {
                Some((next, _)) => data.len().min(next.wrapping_sub(from) as usize),
                None => data.len(),
            };
            self.early[i].1.extend_from_slice(&data[..n]);
            from = from.wrapping_add(n as u32);
            data = &data[n..];
            if i + 1 < self.early.len() && self.early[i + 1].0 == from {
                let (_, next) = self.early.remove(i + 1);
                self.early[i].1.extend_from_slice(&next);
            }
        }
    }
}
