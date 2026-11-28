//! The Fire listeners: the core server and the redirector (plain TCP; see README for SSL).

pub mod conn;
pub mod dispatch;

use std::net::SocketAddr;
use std::sync::Arc;

use tokio::net::{TcpListener, TcpSocket};

use crate::state::Server;
use crate::log::{log_error, log_info};
pub use conn::{Conn, Role};

/// A listener with the system's accept backlog (SOMAXCONN; 200 on Windows, which is also what C#'s
/// `Listen(-1)` gets): `bind`'s 128 refused a burst of sign-ins past that, and Windows retries a
/// refused connect only after 500 ms.
/// ponytail: a larger backlog on Windows needs SOMAXCONN_HINT (a negative value tokio cannot pass);
/// add it through socket2 if bursts of more than 200 connects matter.
pub fn bind(addr: SocketAddr) -> std::io::Result<TcpListener> {
    let s = if addr.is_ipv4() { TcpSocket::new_v4()? } else { TcpSocket::new_v6()? };
    s.bind(addr)?;
    s.listen(i32::MAX as u32)
}

pub async fn listen(srv: Arc<Server>, addr: SocketAddr, role: Role, name: &str) -> std::io::Result<()> {
    let listener = match bind(addr) {
        Ok(l) => l,
        Err(e) => {
            log_error!("ProtoFireServer", "Failed to start insecure ProtoFireServer({name}) on port {}: {e}", addr.port());
            return Err(e);
        }
    };
    log_info!("ProtoFireServer", "ProtoFireServer({name}) started on {addr}.");
    loop {
        let (stream, _) = match listener.accept().await {
            Ok(x) => x,
            // A failed accept (out of handles, a reset before accept) ends that one only.
            Err(_) => {
                tokio::time::sleep(std::time::Duration::from_millis(10)).await;
                continue;
            }
        };
        tokio::spawn(conn::serve(srv.clone(), stream, role));
    }
}
