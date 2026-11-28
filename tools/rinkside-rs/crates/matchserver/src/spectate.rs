//! spectate.py. `RemoteSpectate` (website Watch -> the account's running game) is ported: it is
//! on in every configuration. `Observers` (Blaze's spectatable list) and `RinkFeed` (the 2D
//! rink) are seams: they answer as Python does with no --blaze-api / observer key / rink key.

use crate::py::now;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tokio::sync::Notify;

pub const SPECTATE_TTL: f64 = 60.0;
const CLIENT_TTL: f64 = 15.0;
pub const SPECTATE_HOLD: u64 = 25;
const SPECTATE_MAX_HELD: usize = 400;
pub const SPECTATE_RESULTS: &[&str] = &["joined", "busy", "not_online", "failed"];
pub const RINK_MAX_BODY: usize = 64 * 1024;

/// What Blaze's spectatable list says of one game.
pub struct Watchable {
    pub delay: i64,
    pub mode: String,
    pub watchers: Vec<String>,
}

/// Seam: Observers / SlotObservers (`--blaze-api`, `--observer-key-file`). Port polls
/// `GET <blaze api>/spectatable` every WATCHERS_POLL while `Presence::any_games`.
pub struct Observers {
    base: String,
    key: String,
}

impl Observers {
    pub fn new(blaze_api: Option<&str>, key: Option<&str>) -> Self {
        Observers { base: blaze_api.unwrap_or("").trim_end_matches('/').to_string(), key: key.unwrap_or("").to_string() }
    }

    /// Python: `bool(base and key)`. Off until ported, so the router and listings answer as
    /// they do without watcher lists.
    pub fn enabled(&self) -> bool {
        false
    }

    pub fn configured(&self) -> bool {
        !self.base.is_empty() && !self.key.is_empty()
    }

    pub fn watchable(&self, _game_id: &str) -> Option<Watchable> {
        None
    }

    pub fn can_watch(&self, game_id: &str) -> bool {
        self.watchable(game_id).is_some()
    }

    pub fn watchers(&self, game_id: &str) -> Vec<String> {
        self.watchable(game_id).map(|w| w.watchers).unwrap_or_default()
    }

    pub fn delay(&self, game_id: &str) -> i64 {
        self.watchable(game_id).map(|w| w.delay).unwrap_or(0)
    }
}

/// Seam: RinkFeed (`--rink-key-file`). Off until ported: the `/api/rink/...` routes don't match
/// and `/api/lobbies` has no "rink" key, as in Python without a rink key.
pub struct RinkFeed {
    key: String,
}

impl RinkFeed {
    pub fn new(key: Option<&str>) -> Self {
        RinkFeed { key: key.unwrap_or("").to_string() }
    }

    pub fn enabled(&self) -> bool {
        false
    }

    pub fn configured(&self) -> bool {
        !self.key.is_empty()
    }

    pub fn live(&self, _game_id: &str) -> bool {
        false
    }
}

struct Request {
    id: String,
    game_id: String,
    mode: String,
    created: f64,
    taken: bool,
}

#[derive(Default)]
struct State {
    pending: HashMap<i64, Request>,
    results: HashMap<i64, (String, String)>,
    seen: HashMap<i64, f64>,
    held: HashMap<i64, usize>,
    wake: HashMap<i64, Arc<Notify>>,
    held_total: usize,
}

impl State {
    fn client_open(&self, uid: i64, now: f64) -> bool {
        // A held long-poll is an open game, however long ago it started.
        self.held.get(&uid).copied().unwrap_or(0) > 0 || now - self.seen.get(&uid).copied().unwrap_or(0.0) <= CLIENT_TTL
    }

    fn take(&mut self, uid: i64, now: f64) -> Option<Value> {
        let p = self.pending.get_mut(&uid)?;
        if p.taken || now - p.created > SPECTATE_TTL {
            return None;
        }
        p.taken = true;
        Some(json!({"id": p.id, "gameId": p.game_id, "mode": p.mode}))
    }
}

/// Website Watch -> the account's running game. One request per account; the game takes it
/// once (a long-poll), then acks the outcome. In memory.
#[derive(Default)]
pub struct RemoteSpectate(Arc<Mutex<State>>);

/// Undoes a held poll's counts however its future ends.
struct Held(Arc<Mutex<State>>, i64);

impl Drop for Held {
    fn drop(&mut self) {
        let mut st = self.0.lock().unwrap();
        let n = st.held.get(&self.1).copied().unwrap_or(1) - 1;
        st.held_total -= 1;
        if n == 0 {
            st.held.remove(&self.1);
            st.wake.remove(&self.1);
        } else {
            st.held.insert(self.1, n);
        }
        st.seen.insert(self.1, now());
    }
}

impl RemoteSpectate {
    /// Stores the request (replacing an earlier one) and wakes that account's held poll.
    pub fn request(&self, uid: i64, game_id: &str, mode: &str) -> Value {
        let now = now();
        let rid = format!("{:x}-{uid}", (now * 1000.0) as i64);
        let mut st = self.0.lock().unwrap();
        st.pending.insert(
            uid,
            Request { id: rid.clone(), game_id: game_id.into(), mode: mode.into(), created: now, taken: false },
        );
        st.results.remove(&uid);
        if let Some(n) = st.wake.get(&uid) {
            n.notify_waiters();
        }
        let sent = st.client_open(uid, now);
        json!({"status": if sent { "sent" } else { "no_client" }, "id": rid})
    }

    /// The game's poll: marks its client open; the request once, then None. Held up to `wait`
    /// seconds until a request comes (no more than SPECTATE_MAX_HELD at once server-wide).
    pub async fn pending(&self, uid: i64, wait: u64) -> Option<Value> {
        let notify = {
            let mut st = self.0.lock().unwrap();
            let now = now();
            st.seen.insert(uid, now);
            let taken = st.take(uid, now);
            if taken.is_some() || wait == 0 || st.held_total >= SPECTATE_MAX_HELD {
                return taken;
            }
            *st.held.entry(uid).or_insert(0) += 1;
            st.held_total += 1;
            st.wake.entry(uid).or_insert_with(|| Arc::new(Notify::new())).clone()
        };
        let _held = Held(self.0.clone(), uid);
        let end = Instant::now() + Duration::from_secs(wait);
        loop {
            let notified = notify.notified();
            tokio::pin!(notified);
            notified.as_mut().enable();
            // Taken after enabling: a request made in between is not missed.
            if let Some(t) = self.0.lock().unwrap().take(uid, now()) {
                return Some(t);
            }
            let left = end.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return None;
            }
            let _ = tokio::time::timeout(left, notified).await;
        }
    }

    pub fn ack(&self, uid: i64, rid: &str, result: &str) -> bool {
        let mut st = self.0.lock().unwrap();
        if !SPECTATE_RESULTS.contains(&result) || st.pending.get(&uid).is_none_or(|p| p.id != rid) {
            return false;
        }
        st.results.insert(uid, (rid.into(), result.into()));
        true
    }

    /// {"id", "gameId", "state", "client"}
    pub fn status(&self, uid: i64) -> Value {
        let now = now();
        let st = self.0.lock().unwrap();
        let client = st.client_open(uid, now);
        let Some(p) = st.pending.get(&uid) else {
            return json!({"id": null, "gameId": null, "state": "none", "client": client});
        };
        let state = match st.results.get(&uid) {
            Some((rid, result)) if *rid == p.id => result.as_str(),
            _ if p.taken => {
                if now - p.created <= SPECTATE_TTL + 30.0 { "joining" } else { "failed" }
            }
            _ => {
                if now - p.created <= SPECTATE_TTL { "waiting" } else { "expired" }
            }
        };
        json!({"id": p.id, "gameId": p.game_id, "state": state, "client": client})
    }
}
