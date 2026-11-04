//! Contract C framing and authentication (docs/orchestrator-design.md section 10):
//! `<64 hex MAC> <json>\n`, MAC = HMAC-SHA256(session_key, dir || seq_be64 || json).
//! The session key is fresh per connection (both nonces), and seq is implicit per
//! direction, so a frame replayed within a session or into another one fails its MAC.

use hmac::{Hmac, Mac};
use serde_json::Value;
use sha2::Sha256;

type HmacSha256 = Hmac<Sha256>;

pub const FROM_NODE: u8 = 1;
pub const FROM_BLAZE: u8 = 2;

pub fn session_key(node_key: &[u8], blaze_nonce: &[u8], node_nonce: &[u8]) -> [u8; 32] {
    let mut m = HmacSha256::new_from_slice(node_key).expect("HMAC takes any key length");
    m.update(b"rinkside-link-v1");
    m.update(blaze_nonce);
    m.update(node_nonce);
    m.finalize().into_bytes().into()
}

/// One direction of a session: seals frames going out, or opens frames coming in.
pub struct Channel {
    key: [u8; 32],
    dir: u8,
    seq: u64,
}

impl Channel {
    pub fn new(key: [u8; 32], dir: u8) -> Channel {
        Channel { key, dir, seq: 0 }
    }

    fn mac(&self, json: &[u8]) -> HmacSha256 {
        let mut m = HmacSha256::new_from_slice(&self.key).unwrap();
        m.update(&[self.dir]);
        m.update(&self.seq.to_be_bytes());
        m.update(json);
        m
    }

    pub fn seal(&mut self, json: &str) -> String {
        let tag = self.mac(json.as_bytes()).finalize().into_bytes();
        self.seq += 1;
        format!("{} {json}\n", hex(&tag))
    }

    /// A frame without its LF. Any failure ends the connection, so seq only moves on success.
    pub fn open(&mut self, line: &[u8]) -> Result<Value, String> {
        let (tag, json) = match line.iter().position(|&b| b == b' ') {
            Some(64) => (&line[..64], &line[65..]),
            _ => return Err("bad frame".into()),
        };
        let tag = std::str::from_utf8(tag).ok().and_then(unhex).ok_or("bad frame")?;
        self.mac(json).verify_slice(&tag).map_err(|_| "bad MAC")?;
        self.seq += 1;
        serde_json::from_slice(json).map_err(|e| e.to_string())
    }
}

/// X-Node-Mac of a tick-log chunk (tools/matchserver/ticklogs.py): the offset is signed, so a
/// chunk is only ever accepted where the node put it.
pub fn ticklog_mac(node_key: &[u8], uuid: &str, offset: u64, body: &[u8]) -> String {
    let mut m = HmacSha256::new_from_slice(node_key).expect("HMAC takes any key length");
    m.update(b"rinkside-ticklog-v1");
    m.update(uuid.as_bytes());
    m.update(&offset.to_be_bytes());
    m.update(body);
    hex(&m.finalize().into_bytes())
}

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

pub fn unhex(s: &str) -> Option<Vec<u8>> {
    if !s.len().is_multiple_of(2) || !s.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).ok()).collect()
}

/// The node's key file: 64 hex characters (32 bytes), surrounding whitespace allowed.
pub fn read_key(path: &std::path::Path) -> Result<Vec<u8>, String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("{}: {e}", path.display()))?;
    match unhex(text.trim()) {
        Some(k) if k.len() == 32 => Ok(k),
        _ => Err(format!("{}: the key must be 64 hex characters", path.display())),
    }
}

pub fn nonce() -> [u8; 16] {
    let mut n = [0u8; 16];
    getrandom::fill(&mut n).expect("OS random source");
    n
}

#[cfg(test)]
mod tests {
    use super::*;

    const KEY: [u8; 32] = [7; 32];

    fn pair(node_key: &[u8], blaze_key: &[u8]) -> (Channel, Channel) {
        let (bn, nn) = ([1u8; 16], [2u8; 16]);
        (Channel::new(session_key(node_key, &bn, &nn), FROM_NODE), Channel::new(session_key(blaze_key, &bn, &nn), FROM_NODE))
    }

    fn body(frame: &str) -> &[u8] {
        frame.trim_end_matches('\n').as_bytes()
    }

    #[test]
    fn frames_round_trip_in_order() {
        let (mut tx, mut rx) = pair(&KEY, &KEY);
        for n in 0..3 {
            let f = tx.seal(&format!(r#"{{"t":"heartbeat","n":{n}}}"#));
            assert_eq!(rx.open(body(&f)).unwrap()["n"], n);
        }
    }

    #[test]
    fn wrong_key_is_rejected() {
        let (mut tx, mut rx) = pair(&KEY, &[8; 32]);
        assert_eq!(rx.open(body(&tx.seal(r#"{"t":"hello"}"#))).unwrap_err(), "bad MAC");
    }

    #[test]
    fn replayed_and_reordered_frames_are_rejected() {
        let (mut tx, mut rx) = pair(&KEY, &KEY);
        let (a, b) = (tx.seal(r#"{"t":"a"}"#), tx.seal(r#"{"t":"b"}"#));
        assert_eq!(rx.open(body(&b)).unwrap_err(), "bad MAC", "out of order");
        rx.open(body(&a)).unwrap();
        assert_eq!(rx.open(body(&a)).unwrap_err(), "bad MAC", "replayed");
        rx.open(body(&b)).unwrap();
    }

    #[test]
    fn a_frame_from_another_session_or_direction_is_rejected() {
        let mut old = Channel::new(session_key(&KEY, &[1; 16], &[2; 16]), FROM_NODE);
        let mut new = Channel::new(session_key(&KEY, &[3; 16], &[2; 16]), FROM_NODE);
        assert_eq!(new.open(body(&old.seal(r#"{"t":"hello"}"#))).unwrap_err(), "bad MAC");
        let k = session_key(&KEY, &[1; 16], &[2; 16]);
        let mut reflected = Channel::new(k, FROM_BLAZE);
        assert_eq!(reflected.open(body(&Channel::new(k, FROM_NODE).seal("{}"))).unwrap_err(), "bad MAC");
    }

    #[test]
    fn tampered_and_malformed_frames_are_rejected() {
        let (mut tx, mut rx) = pair(&KEY, &KEY);
        let f = tx.seal(r#"{"t":"result","status":"ok"}"#).replace("ok", "no");
        assert_eq!(rx.open(body(&f)).unwrap_err(), "bad MAC");
        for bad in ["", "abc {}", &format!("{} {{}}", "zz".repeat(32))] {
            assert_eq!(rx.open(bad.as_bytes()).unwrap_err(), "bad frame");
        }
    }

    #[test]
    fn hex_round_trips_and_rejects_junk() {
        assert_eq!(hex(&[0, 0xab, 0xff]), "00abff");
        assert_eq!(unhex("00ABff"), Some(vec![0, 0xab, 0xff]));
        assert_eq!(unhex("abc"), None);
        assert_eq!(unhex("zz"), None);
    }

    /// Python's ticklogs.mac gives the same (tools/matchserver/test_ticklogs.py).
    #[test]
    fn ticklog_mac_matches_the_match_server() {
        let mac = ticklog_mac(&[0x11; 32], "00000000-0000-4000-8000-000000000001", 5, b"{}
");
        assert_eq!(mac, "77cee667755e9e6956f5f81945c1a2eca55e20b34691de6f3f1dafd440224dda");
    }

    /// Line 1 is the session key, line 2 the node's first frame under it; both computed with
    /// Python's hmac module and shared with the C# side's test (tools/test_node_link.cs).
    #[test]
    fn matches_the_golden_vectors() {
        let golden = include_str!("../tests/golden/link_v1.txt");
        let mut lines = golden.lines();
        let k = session_key(&[0x11; 32], &[0x22; 16], &[0x33; 16]);
        assert_eq!(hex(&k), lines.next().unwrap());
        assert_eq!(Channel::new(k, FROM_NODE).seal(r#"{"t":"hello"}"#).trim_end(), lines.next().unwrap());
    }
}
