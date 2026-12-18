//! Relayed topology (parity with the C# H2HRelay): UDP forwarded between the two players
//! Blaze announced. A sender is taken only from an announced player's address; a new port
//! from that address replaces the player's endpoint (a NAT rebinding). Runs as a thread in the node.

use crate::node::{lock, Exit, Node};
use std::io;
use std::net::{IpAddr, SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

/// An announced player: its slot, its address key and the endpoint it sends from once seen.
type Player = (u8, String, Option<SocketAddr>);

#[derive(Default)]
pub struct H2h {
    pub stop: Arc<AtomicBool>,
    /// Announced players, 0 to 2.
    players: Arc<Mutex<Vec<Player>>>,
}

impl H2h {
    /// Blaze's join: false once two other slots are announced.
    pub fn announce(&self, slot: u8, ip: &str) -> bool {
        let k = ip.parse::<IpAddr>().map_or_else(|_| ip.to_owned(), key);
        let mut players = lock(&self.players);
        if let Some(p) = players.iter_mut().find(|p| p.0 == slot) {
            *p = (slot, k, None);
            return true;
        }
        if players.len() >= 2 {
            return false;
        }
        players.push((slot, k, None));
        true
    }
}

pub fn start(node: Arc<Node>, ip: IpAddr, port: u16) -> io::Result<H2h> {
    let sock = UdpSocket::bind((ip, port))?;
    // The stop flag is checked between reads.
    sock.set_read_timeout(Some(Duration::from_millis(200)))?;
    let h = H2h::default();
    let (stop, players) = (h.stop.clone(), h.players.clone());
    thread::spawn(move || {
        forward(&sock, &stop, &players);
        drop(sock);
        node.on_exit(port, Exit { code: Some(0), signal: None });
    });
    Ok(h)
}

fn forward(sock: &UdpSocket, stop: &AtomicBool, players: &Mutex<Vec<Player>>) {
    let mut buf = [0u8; 65535];
    while !stop.load(Ordering::Relaxed) {
        // Errors include the read timeout and Windows' ICMP-unreachable resets.
        let Ok((n, from)) = sock.recv_from(&mut buf) else { continue };
        let to = route(&mut lock(players), from);
        if let Some(to) = to {
            let _ = sock.send_to(&buf[..n], to);
        }
    }
}

/// Where a datagram from `from` goes; None drops it.
fn route(players: &mut [Player], from: SocketAddr) -> Option<SocketAddr> {
    let i = match players.iter().position(|p| p.2 == Some(from)) {
        Some(i) => i,
        None => {
            let k = key(from.ip());
            let same: Vec<usize> = (0..players.len()).filter(|&i| players[i].1 == k).collect();
            // An unbound slot of that address first; with one player there, a new port is its NAT rebinding.
            let i = same.iter().copied().find(|&i| players[i].2.is_none()).or((same.len() == 1).then(|| same[0]))?;
            players[i].2 = Some(from);
            i
        }
    };
    players.iter().enumerate().find(|(j, _)| *j != i).and_then(|(_, p)| p.2)
}

/// As Dedicated.JoinKey: every loopback address is this machine (a same-PC test registers
/// 127.0.0.1 from the Blaze connection while the game sends from 127.0.0.2).
fn key(ip: IpAddr) -> String {
    let ip = ip.to_canonical();
    if ip.is_loopback() {
        "loopback".into()
    } else {
        ip.to_string()
    }
}
