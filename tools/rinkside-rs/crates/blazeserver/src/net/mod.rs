//! The Fire listeners: the core server and the redirector (plain TCP; see README for SSL).

pub mod conn;
pub mod dispatch;

use std::net::SocketAddr;
use std::sync::Arc;

use tokio::net::TcpListener;

use crate::state::Server;
use crate::log::{log_error, log_info};
pub use conn::{Conn, Role};

pub async fn listen(srv: Arc<Server>, addr: SocketAddr, role: Role, name: &str) -> std::io::Result<()> {
    let listener = match TcpListener::bind(addr).await {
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
