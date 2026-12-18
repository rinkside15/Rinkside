//! The wire format (documentation/servers/zamboni.md, "Protocol/"). Big-endian. Decoding
//! rejects exactly what the C# PacketDecoder threw on, so the same datagrams are dropped.

pub const SEQUENCE_MAX: u32 = 16_777_215;
pub const SYNC_FLAG: u8 = 0x40;

pub const CONNECTION_REQUEST: u32 = 1;
pub const CONNECTION_ACCEPT: u32 = 2;
pub const DISCONNECT: u32 = 3;
pub const RESEND_REQUEST: u32 = 4;

pub const K_SYNC: u8 = 0x00;
pub const K_LOBBY: u8 = 0x01;
pub const K_INPUT: u8 = 0x03;
pub const K_COMBINED: u8 = 0x04;
pub const K_READY: u8 = 0x09;
pub const K_ROSTER: u8 = 0x0B;

pub const EMPTY: u8 = 1;
pub const SUPERSEDABLE: u8 = 3;

#[derive(Clone, Copy, Debug)]
pub struct Header {
    pub extra: u8,
    pub seq: u32,
    pub ack: u32,
}

impl Header {
    pub fn is_signal(&self) -> bool {
        (1..=4).contains(&self.seq)
    }
    pub fn is_reliable(&self) -> bool {
        self.seq >= 256
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SyncBlock {
    pub reflected: u32,
    pub local: u32,
    pub latency: i16,
    pub since: u8,
}

impl SyncBlock {
    fn decode(d: &[u8]) -> SyncBlock {
        SyncBlock {
            reflected: u32::from_be_bytes(d[0..4].try_into().unwrap()),
            local: u32::from_be_bytes(d[4..8].try_into().unwrap()),
            latency: i16::from_be_bytes(d[8..10].try_into().unwrap()),
            since: d[10],
        }
    }
    fn encode(&self, out: &mut Vec<u8>) {
        out.extend_from_slice(&self.reflected.to_be_bytes());
        out.extend_from_slice(&self.local.to_be_bytes());
        out.extend_from_slice(&self.latency.to_be_bytes());
        out.push(self.since);
        out.push(12);
    }
}

/// An input: its kind byte and payload (game-defined bytes).
#[derive(Clone, Debug, PartialEq)]
pub struct Input {
    pub kind: u8,
    pub payload: Vec<u8>,
}

impl Input {
    pub fn empty() -> Input {
        Input { kind: EMPTY, payload: vec![] }
    }
}

#[derive(Clone, Debug)]
pub enum Sub {
    Sync,
    Lobby(Vec<u8>),
    Input(Input),
    Ready(bool),
}

#[derive(Clone, Debug)]
pub struct SubPacket {
    pub sub: Sub,
    pub sync: Option<SyncBlock>,
}

#[derive(Debug)]
pub struct Packet {
    pub header: Header,
    pub subs: Vec<SubPacket>,
}

pub fn decode(d: &[u8]) -> Result<Packet, &'static str> {
    if d.len() < 8 {
        return Err("shorter than a header");
    }
    let raw = u32::from_be_bytes(d[0..4].try_into().unwrap());
    let header = Header { extra: (raw >> 28) as u8, seq: raw & 0xFF_FFFF, ack: u32::from_be_bytes(d[4..8].try_into().unwrap()) };
    if header.is_signal() {
        return Ok(Packet { header, subs: vec![] });
    }
    let body = &d[8..];
    if body.is_empty() {
        return Ok(Packet { header, subs: vec![] });
    }
    // Entries after the first carry a trailing size and are read last-first.
    let n = header.extra as usize;
    let mut subs = vec![None; n + 1];
    let mut rest = body;
    for index in (1..=n).rev() {
        let (size, field) = trailing_size(rest)?;
        rest = &rest[..rest.len() - field];
        if size > rest.len() {
            return Err("an entry larger than the packet");
        }
        subs[index] = Some(entry(&rest[rest.len() - size..])?);
        rest = &rest[..rest.len() - size];
    }
    subs[0] = Some(entry(rest)?);
    Ok(Packet { header, subs: subs.into_iter().map(|s| s.unwrap()).collect() })
}

fn trailing_size(d: &[u8]) -> Result<(usize, usize), &'static str> {
    let last = *d.last().ok_or("no size byte")?;
    if last <= 0xFA {
        return Ok((last as usize, 1));
    }
    if d.len() < 2 {
        return Err("no size byte");
    }
    Ok((251 + (d[d.len() - 2] as usize | ((last as usize - 251) << 8)), 2))
}

fn entry(e: &[u8]) -> Result<SubPacket, &'static str> {
    let kind = *e.last().ok_or("an empty entry")?;
    let (payload, sync) = if kind & SYNC_FLAG != 0 {
        if e.len() < 13 {
            return Err("a sync block longer than its entry");
        }
        let at = e.len() - 13;
        (&e[..at], Some(SyncBlock::decode(&e[at..at + 12])))
    } else {
        (&e[..e.len() - 1], None)
    };
    let sub = match kind & !SYNC_FLAG {
        K_SYNC if payload.is_empty() => Sub::Sync,
        K_SYNC => return Err("a Sync sub-packet with a body"),
        K_LOBBY => Sub::Lobby(payload.to_vec()),
        K_INPUT => {
            let (&k, p) = payload.split_first().ok_or("an input without its kind")?;
            Sub::Input(Input { kind: k, payload: p.to_vec() })
        }
        K_READY if payload.len() >= 2 => Sub::Ready(payload[0] != 0 && payload[1] != 0),
        K_READY => return Err("a short Readiness"),
        K_COMBINED => return Err("CombinedInputs is outbound only"),
        K_ROSTER => return Err("RosterUpdate is outbound only"),
        _ => return Err("an unknown sub-packet type"),
    };
    Ok(SubPacket { sub, sync })
}

/// A header only: the value rides in the ack field.
pub fn signal(kind: u32, value: u32) -> Vec<u8> {
    let mut v = Vec::with_capacity(8);
    v.extend_from_slice(&kind.to_be_bytes());
    v.extend_from_slice(&value.to_be_bytes());
    v
}

/// What the relay sends: one sub-packet per reliable packet.
pub enum Out<'a> {
    Sync(SyncBlock),
    Lobby(&'a [u8]),
    Ready,
    Roster { version: u8, mask: u32 },
    /// consumed count, roster version, the other players' inputs in slot order.
    Combined { consumed: u8, rv: u8, others: &'a [&'a Input] },
}

pub fn encode(seq: u32, ack: u32, out: &Out) -> Vec<u8> {
    let mut v = Vec::with_capacity(64);
    v.extend_from_slice(&seq.to_be_bytes());
    v.extend_from_slice(&ack.to_be_bytes());
    let kind = match out {
        Out::Sync(s) => {
            s.encode(&mut v);
            K_SYNC | SYNC_FLAG
        }
        Out::Lobby(p) => {
            v.extend_from_slice(p);
            K_LOBBY
        }
        Out::Ready => {
            v.extend_from_slice(&[1, 1, 0, 0, 0, 0, 0]);
            K_READY
        }
        Out::Roster { version, mask } => {
            v.push(*version);
            v.extend_from_slice(&mask.to_be_bytes());
            K_ROSTER
        }
        Out::Combined { consumed, rv, others } => {
            v.push(*consumed);
            v.push(*rv);
            let n = others.len();
            let kinds = v.len();
            v.resize(kinds + n.div_ceil(2), 0);
            for (i, o) in others.iter().enumerate() {
                v[kinds + i / 2] |= o.kind << ((i % 2) * 4);
            }
            // A length per entry but the last; the cast is the C# one (inputs over 252 bytes are kicked).
            for o in others.iter().take(n.saturating_sub(1)) {
                v.push(o.payload.len() as u8);
            }
            for o in others.iter() {
                v.extend_from_slice(&o.payload);
            }
            K_COMBINED
        }
    };
    v.push(kind);
    v
}
