//! Seam: the UDP game tunnel (matchserver.py `class Tunnel`, `--role all`) and what the HTTP
//! side asks of it. `tunnelsplit::TunnelClient` (`--role api`) is the other implementation.
//!
//! Until the UDP tunnel is ported, `--role all` runs `NoTunnel`: the HTTP side answers as
//! Python does with no game in the tunnel (nobody "in game", verify unverified).

pub trait Tunnel: Send + Sync {
    /// Usernames of the verified games in the tunnel right now, sorted by lower-case name.
    fn online_users(&self) -> Vec<String>;
    /// Games in the tunnel right now (registered within TUNNEL_ONLINE_TTL), signed in or not.
    fn online_count(&self) -> usize;
    /// A game of this XUID is in the tunnel now.
    fn online(&self, xuid: u64) -> bool;
    /// The username of a verified game of `xuid` online from `ip` (Blaze sign-in), else None.
    fn verify(&self, xuid: u64, ip: &str) -> Option<String>;
    /// Verified games online on an older release than the newest (sorted by lower-case name).
    fn outdated_users(&self) -> Vec<String>;
    /// An account was renamed: its games in the tunnel go by the new name.
    fn renamed(&self, user_id: i64, username: &str);
}

pub struct NoTunnel;

impl Tunnel for NoTunnel {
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
