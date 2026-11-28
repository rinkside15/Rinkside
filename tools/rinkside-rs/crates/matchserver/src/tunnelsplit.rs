//! Seam: tunnelsplit.py. `TunnelClient` is the api process's view of the tunnel processes
//! (`--role api`, `--tunnel-url`); `--role tunnel` (TunnelServer, ApiLink, PulledGate) is not
//! ported and refuses to start.
//!
//! Port contract: `TunnelClient` asks each tunnel's control HTTP (`GET /state`, `GET /verify`,
//! `POST /renamed`, header `X-Server-Key`), caches state STATE_TTL = 1 s, merges tunnels, and a
//! silent tunnel counts for TUNNEL_ONLINE_TTL. Until then it answers as a tunnel with no games.

use crate::tunnel::Tunnel;

pub struct TunnelClient {
    pub urls: Vec<String>,
}

impl TunnelClient {
    pub fn new(urls: Vec<String>, _server_key: &str) -> Self {
        TunnelClient { urls }
    }
}

impl Tunnel for TunnelClient {
    fn online_users(&self) -> Vec<String> {
        Vec::new()
    }
    fn online_count(&self) -> usize {
        0
    }
    fn online(&self, _xuid: u64) -> bool {
        false
    }
    fn verify(&self, _xuid: u64, _ip: &str) -> Option<String> {
        None
    }
    fn outdated_users(&self) -> Vec<String> {
        Vec::new()
    }
    fn renamed(&self, _user_id: i64, _username: &str) {}
}
