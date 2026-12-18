//! The game side of the relay's UDP wire format (documentation/servers/zamboni.md, "Protocol/"),
//! written from the doc and the captures it describes, not from either relay's code.
//! Header: u32 rawSeq = extra << 28 | meta << 24 | seq (24 bits), u32 ack; big-endian.

pub const SEQ_MAX: u32 = 16_777_215;

pub const CONNECT: u32 = 1;
pub const ACCEPT: u32 = 2;
pub const DISCONNECT: u32 = 3;
pub const RESEND: u32 = 4;

pub const K_SYNC: u8 = 0x00;
pub const K_LOBBY: u8 = 0x01;
pub const K_INPUT: u8 = 0x03;
pub const K_COMBINED: u8 = 0x04;
pub const K_READY: u8 = 0x09;
pub const K_ROSTER: u8 = 0x0B;
pub const SYNC_FLAG: u8 = 0x40;

pub const EMPTY: u8 = 1;
pub const GUARANTEED: u8 = 2;
pub const SUPERSEDABLE: u8 = 3;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Header {
    pub extra: u8,
    pub meta: u8,
    pub seq: u32,
    pub ack: u32,
}

impl Header {
    pub fn parse(d: &[u8]) -> Option<Header> {
        if d.len() < 8 {
            return None;
        }
        let raw = u32::from_be_bytes(d[0..4].try_into().unwrap());
        Some(Header { extra: (raw >> 28) as u8, meta: ((raw >> 24) & 0xF) as u8, seq: raw & 0xFF_FFFF, ack: u32::from_be_bytes(d[4..8].try_into().unwrap()) })
    }
    pub fn is_signal(&self) -> bool {
        (1..=4).contains(&self.seq)
    }
    pub fn is_reliable(&self) -> bool {
        self.seq >= 256
    }
}

pub fn head(extra: u8, seq: u32, ack: u32) -> Vec<u8> {
    let mut v = Vec::with_capacity(64);
    v.extend_from_slice(&(((extra as u32) << 28) | (seq & 0xFF_FFFF)).to_be_bytes());
    v.extend_from_slice(&ack.to_be_bytes());
    v
}

pub fn signal(kind: u32, value: u32) -> Vec<u8> {
    head(0, kind, value)
}

/// One sub-packet as it travels: body, optional 12-byte sync block, kind byte last.
#[derive(Clone, Debug, PartialEq)]
pub struct Entry {
    pub kind: u8,
    pub sync: Option<[u8; 12]>,
    pub body: Vec<u8>,
}

impl Entry {
    pub fn new(kind: u8, body: Vec<u8>) -> Entry {
        Entry { kind, sync: None, body }
    }
    pub fn input(kind: u8, payload: &[u8]) -> Entry {
        let mut body = vec![kind];
        body.extend_from_slice(payload);
        Entry::new(K_INPUT, body)
    }
    pub fn ready() -> Entry {
        Entry::new(K_READY, vec![1, 1, 0, 0, 0, 0, 0])
    }
    pub fn sync(local: u32, reflected: u32) -> Entry {
        Entry { kind: K_SYNC, sync: Some(sync_block(reflected, local, 0, 0)), body: vec![] }
    }
    pub fn bytes(&self) -> Vec<u8> {
        let mut v = self.body.clone();
        let mut k = self.kind;
        if let Some(s) = self.sync {
            v.extend_from_slice(&s);
            k |= SYNC_FLAG;
        }
        v.push(k);
        v
    }
}

pub fn sync_block(reflected: u32, local: u32, latency: i16, since: u8) -> [u8; 12] {
    let mut b = [0u8; 12];
    b[0..4].copy_from_slice(&reflected.to_be_bytes());
    b[4..8].copy_from_slice(&local.to_be_bytes());
    b[8..10].copy_from_slice(&latency.to_be_bytes());
    b[10] = since;
    b[11] = 12;
    b
}

/// A reliable packet. `entries[0]` carries `seq`, entry j carries seq - j; every entry after
/// the first is followed by its size (1 byte up to 250, else 2 bytes).
pub fn reliable(seq: u32, ack: u32, entries: &[Entry]) -> Vec<u8> {
    let mut v = head((entries.len() - 1) as u8, seq, ack);
    for (j, e) in entries.iter().enumerate() {
        let b = e.bytes();
        v.extend_from_slice(&b);
        if j > 0 {
            v.extend_from_slice(&size_field(b.len()));
        }
    }
    v
}

pub fn size_field(n: usize) -> Vec<u8> {
    if n <= 250 {
        vec![n as u8]
    } else {
        let x = n - 251;
        vec![(x & 0xFF) as u8, (251 + (x >> 8)) as u8]
    }
}

/// What the relay sends: one sub-packet per reliable packet (it never bundles).
pub fn single(d: &[u8]) -> Option<(Header, Entry)> {
    let h = Header::parse(d)?;
    if !h.is_reliable() || d.len() < 9 {
        return None;
    }
    let k = d[d.len() - 1];
    let (body, sync) = if k & SYNC_FLAG != 0 {
        if d.len() < 8 + 13 {
            return None;
        }
        let s: [u8; 12] = d[d.len() - 13..d.len() - 1].try_into().unwrap();
        (d[8..d.len() - 13].to_vec(), Some(s))
    } else {
        (d[8..d.len() - 1].to_vec(), None)
    };
    Some((h, Entry { kind: k & !SYNC_FLAG, sync, body }))
}

/// A CombinedInputs body for `n` other players: consumed, roster version, entries (kind, payload).
#[derive(Clone, Debug, PartialEq)]
pub struct Combined {
    pub consumed: u8,
    pub rv: u8,
    pub entries: Vec<(u8, Vec<u8>)>,
}

pub fn combined(body: &[u8], n: usize) -> Option<Combined> {
    if body.len() < 2 {
        return None;
    }
    let nib = n.div_ceil(2);
    let lens_at = 2 + nib;
    let pay_at = lens_at + n.saturating_sub(1);
    if body.len() < pay_at {
        return None;
    }
    let mut entries = Vec::new();
    let mut at = pay_at;
    for i in 0..n {
        let kind = (body[2 + i / 2] >> ((i % 2) * 4)) & 0xF;
        let len = if i + 1 < n { body[lens_at + i] as usize } else { body.len().checked_sub(at)? };
        entries.push((kind, body.get(at..at + len)?.to_vec()));
        at += len;
    }
    (at == body.len()).then_some(Combined { consumed: body[0], rv: body[1], entries })
}

/// A plausible pad input (ZamboniSynth.SynthClient.NextInput): `n` counts this copy's inputs;
/// every 5th is Guaranteed with a sync record whose state is the same for every copy of a match
/// unless `drift`. Bytes 5..9 carry `stamp` (the bench's latency probe).
pub fn synth_input(n: u32, slot: u8, matchn: u32, stamp: u32, drift: bool) -> (u8, Vec<u8>) {
    let record = n % 5 == 4;
    let mut p = vec![0u8; 10 + if record { 12 } else { 0 }];
    p[0] = p.len() as u8;
    p[2] = (n & 0x7F) as u8 | if record { 0x80 } else { 0 };
    p[3] = (n * 2) as u8;
    p[4] = slot;
    p[5..9].copy_from_slice(&stamp.to_be_bytes());
    p[9] = (n % 7) as u8;
    if !record {
        return (SUPERSEDABLE, p);
    }
    let time = n / 5;
    let state = sync_state(matchn, time) ^ if drift { 1 } else { 0 };
    let r = p.len() - 12;
    p[r] = (n * 2) as u8;
    p[r + 1] = 1;
    p[r + 4..r + 8].copy_from_slice(&state.to_be_bytes());
    p[r + 8..r + 12].copy_from_slice(&time.to_be_bytes());
    (GUARANTEED, p)
}

/// A Guaranteed input with only a sync record (state, game time): what SyncVote reads.
pub fn record_input(state: u32, time: u32) -> Vec<u8> {
    let mut p = vec![0u8; 17];
    p[0] = 17;
    p[2] = 0x80;
    p[9..13].copy_from_slice(&state.to_be_bytes());
    p[13..17].copy_from_slice(&time.to_be_bytes());
    p
}

pub fn sync_state(matchn: u32, time: u32) -> u32 {
    (matchn.wrapping_mul(2_654_435_761) ^ time.wrapping_mul(40_503)).rotate_left(7)
}
