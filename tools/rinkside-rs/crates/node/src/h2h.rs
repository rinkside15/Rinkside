//! Relayed topology (parity with the C# H2HRelay): UDP forwarded between the first
//! two senders. Runs as a thread in the node.

use crate::node::{Exit, Node};
use std::io;
use std::net::{IpAddr, SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, AtomicU8, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::Duration;

#[derive(Default)]
pub struct H2h {
    pub stop: Arc<AtomicBool>,
    /// Endpoints seen so far, 0 to 2.
    pub peers: Arc<AtomicU8>,
}

pub fn start(node: Arc<Node>, ip: IpAddr, port: u16) -> io::Result<H2h> {
    let sock = UdpSocket::bind((ip, port))?;
    // The stop flag is checked between reads.
    sock.set_read_timeout(Some(Duration::from_millis(200)))?;
    let h = H2h::default();
    let (stop, peers) = (h.stop.clone(), h.peers.clone());
    thread::spawn(move || {
        forward(&sock, &stop, &peers);
        drop(sock);
        node.on_exit(port, Exit { code: Some(0), signal: None });
    });
    Ok(h)
}

fn forward(sock: &UdpSocket, stop: &AtomicBool, peers: &AtomicU8) {
    let (mut a, mut b): (Option<SocketAddr>, Option<SocketAddr>) = (None, None);
    let mut buf = [0u8; 65535];
    while !stop.load(Ordering::Relaxed) {
        // Errors include the read timeout and Windows' ICMP-unreachable resets.
        let Ok((n, from)) = sock.recv_from(&mut buf) else { continue };
        if a.is_none() {
            a = Some(from);
        } else if b.is_none() && a != Some(from) {
            b = Some(from);
        }
        peers.store(a.is_some() as u8 + b.is_some() as u8, Ordering::Relaxed);
        let to = if a == Some(from) { b } else if b == Some(from) { a } else { None };
        if let Some(to) = to {
            let _ = sock.send_to(&buf[..n], to);
        }
    }
}
