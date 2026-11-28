//! rinkside-node as a library: the node binary (main.rs) and the Rust Blaze server, which runs
//! the same provider in its own process (StartLocalGameServerProvider) and speaks both ends'
//! wire formats (ZProtocol, the node link) through these modules.

pub mod auth;
pub mod config;
pub mod h2h;
pub mod link;
pub mod log;
pub mod node;
pub mod relay;
pub mod ship;
pub mod zprotocol;

use log::emit;
use node::Node;
use serde_json::json;
use std::io::Write;
use std::net::TcpStream;
use std::sync::Arc;
use std::time::Duration;
use zprotocol::Command;

const IDLE: Duration = Duration::from_secs(5);

/// One ZProtocol command per connection, at most one response, then close (contract A).
pub fn serve(node: &Arc<Node>, mut conn: TcpStream) {
    let Ok(peer) = conn.peer_addr().map(|a| a.ip().to_canonical()) else { return };
    let reject = |reason: String| emit("warn", "control_rejected", json!({"peer": peer.to_string(), "reason": reason}));
    if !node.cfg.control.allow.contains(&peer) {
        return reject("blocked".into());
    }
    let _ = conn.set_read_timeout(Some(IDLE));
    let _ = conn.set_write_timeout(Some(IDLE));
    let cmd = zprotocol::read_frame(&conn).map_err(|e| e.to_string()).and_then(|f| Command::decode(&f));
    match cmd.map(|c| node.handle(c, peer)) {
        Ok(Some(resp)) => {
            let _ = conn.write_all(&resp.encode());
        }
        Ok(None) => reject("unexpected command".into()),
        Err(e) => reject(e),
    }
}
