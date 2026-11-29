//! A game's side of the UDP tunnel: "NHLT", u8 kind, 3 zero bytes, then the kind's body
//! (little-endian; addresses as 4 bytes). Layouts: the comment above TUNNEL_MAGIC in matchserver.py.

use crate::util::{Fail, R};
use std::net::UdpSocket;
use std::time::Duration;

pub const QUIET: Duration = Duration::from_millis(150);

pub fn packet(kind: u8, body: &[u8]) -> Vec<u8> {
    let mut p = b"NHLT".to_vec();
    p.extend_from_slice(&[kind, 0, 0, 0]);
    p.extend_from_slice(body);
    p
}

/// HELLO body: u32 nonce, u64 xuid, then the game ticket's ASCII bytes (if any).
pub fn hello(nonce: u32, xuid: u64, ticket: &str) -> Vec<u8> {
    let mut b = nonce.to_le_bytes().to_vec();
    b.extend_from_slice(&xuid.to_le_bytes());
    b.extend_from_slice(ticket.as_bytes());
    packet(1, &b)
}

pub fn u16_at(d: &[u8], at: usize) -> u16 {
    u16::from_le_bytes(d[at..at + 2].try_into().unwrap())
}
pub fn u32_at(d: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(d[at..at + 4].try_into().unwrap())
}
pub fn u64_at(d: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(d[at..at + 8].try_into().unwrap())
}
/// A NUL-padded name field.
pub fn name_at(d: &[u8], at: usize, len: usize) -> String {
    let f = &d[at..at + len];
    String::from_utf8_lossy(&f[..f.iter().position(|&c| c == 0).unwrap_or(len)]).into_owned()
}

/// One game: a UDP socket on 127.0.0.1 talking to the tunnel at `port`.
pub struct Game {
    pub sock: UdpSocket,
    pub port: u16,
    pub xuid: u64,
    /// Its virtual address from WELCOME (10.66.x.y).
    pub vip: [u8; 4],
}

impl Game {
    /// A socket that has not registered yet.
    pub fn socket(port: u16) -> R<Game> {
        let sock = UdpSocket::bind(("127.0.0.1", 0))?;
        sock.set_read_timeout(Some(Duration::from_secs(3)))?;
        Ok(Game { sock, port, xuid: 0, vip: [0; 4] })
    }

    /// Registers (HELLO with nonce 7) and waits for WELCOME.
    pub fn join(port: u16, xuid: u64, ticket: &str) -> R<Game> {
        let mut g = Game::socket(port)?;
        g.xuid = xuid;
        g.vip = g.hello(7, ticket)?;
        Ok(g)
    }

    /// Sends HELLO and returns WELCOME's address (checking kind 2 and the nonce).
    pub fn hello(&self, nonce: u32, ticket: &str) -> R<[u8; 4]> {
        self.sock.send_to(&hello(nonce, self.xuid, ticket), ("127.0.0.1", self.port))?;
        let d = self.recv().ok_or("no WELCOME")?;
        if d.len() < 16 || &d[..5] != b"NHLT\x02" || u32_at(&d, 8) != nonce {
            return Err(Fail(format!("bad WELCOME {d:?}")));
        }
        Ok(d[12..16].try_into().unwrap())
    }

    pub fn send(&self, kind: u8, body: &[u8]) -> R {
        self.sock.send_to(&packet(kind, body), ("127.0.0.1", self.port))?;
        Ok(())
    }

    pub fn send_raw(&self, data: &[u8]) -> R {
        self.sock.send_to(data, ("127.0.0.1", self.port))?;
        Ok(())
    }

    /// The next datagram (3 s at most).
    pub fn recv(&self) -> Option<Vec<u8>> {
        self.recv_within(Duration::from_secs(3))
    }

    pub fn recv_within(&self, t: Duration) -> Option<Vec<u8>> {
        let _ = self.sock.set_read_timeout(Some(t));
        let mut buf = [0u8; 2048];
        let got = self.sock.recv_from(&mut buf).ok().map(|(n, _)| buf[..n].to_vec());
        let _ = self.sock.set_read_timeout(Some(Duration::from_secs(3)));
        got
    }

    /// The next datagram, which must be of `kind`.
    pub fn expect(&self, kind: u8) -> R<Vec<u8>> {
        let d = self.recv().ok_or_else(|| Fail(format!("no kind {kind} packet")))?;
        if d.len() < 8 || d[4] != kind {
            return Err(Fail(format!("wanted kind {kind}, got {:?}", &d[..d.len().min(24)])));
        }
        Ok(d)
    }

    /// Nothing arrives for QUIET.
    pub fn silent(&self) -> R {
        match self.recv_within(QUIET) {
            None => Ok(()),
            Some(d) => Err(Fail(format!("expected silence, got kind {} ({} bytes)", d.get(4).copied().unwrap_or(0), d.len()))),
        }
    }

    /// Reads and drops whatever is waiting.
    pub fn drain(&self) {
        while self.recv_within(Duration::from_millis(30)).is_some() {}
    }
}
