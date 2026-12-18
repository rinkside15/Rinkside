//! Events for the Discord webhook (documentation/servers/discord-webhook.md): chat lines with who
//! said them and where, games created, joined, left, started and ended, relay failures, and this
//! server's start, drain and stop. Unlike telemetry these carry names and chat text: they go to the
//! match server's `POST /api/server/events` each second, and the match server posts them to the
//! webhook (adding each player's Discord account) or drops them when its webhook is off.
//!
//! `push` never blocks (the game lock may be held); at most MAX_QUEUED wait, the rest are counted
//! and reported. On while a match server and its key are set.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use serde_json::{json, Value as Json};

use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::state::Server;

const MAX_QUEUED: usize = 5000;
/// Events in one post (the match server takes 256 KiB a batch; a chat line is at most 200 characters).
const MAX_BATCH: usize = 200;
const EVERY: Duration = Duration::from_secs(1);

#[derive(Default)]
pub struct Events {
    enabled: AtomicBool,
    queue: Mutex<VecDeque<Json>>,
    dropped: AtomicU64,
    /// The match server has no /api/server/events (an older one): warned once.
    missing: AtomicBool,
}

impl Events {
    pub fn enabled(&self) -> bool {
        self.enabled.load(Ordering::Relaxed)
    }

    /// Queues one event (`kind` and its fields); the slot is added here.
    pub fn push(&self, slot: &str, mut ev: Json) {
        if !self.enabled.load(Ordering::Relaxed) {
            return;
        }
        if !slot.is_empty() {
            ev["slot"] = json!(slot);
        }
        let mut q = self.queue.lock().unwrap();
        if q.len() >= MAX_QUEUED {
            self.dropped.fetch_add(1, Ordering::Relaxed);
        } else {
            q.push_back(ev);
        }
    }

    fn take(&self) -> Vec<Json> {
        let mut q = self.queue.lock().unwrap();
        let mut batch: Vec<Json> = Vec::new();
        let dropped = self.dropped.swap(0, Ordering::Relaxed);
        if dropped > 0 {
            batch.push(json!({"kind": "dropped", "count": dropped}));
        }
        while batch.len() < MAX_BATCH {
            let Some(e) = q.pop_front() else { break };
            batch.push(e);
        }
        batch
    }

    /// A batch that could not be sent goes back to the front (as much as fits).
    fn put_back(&self, batch: Vec<Json>) {
        let mut q = self.queue.lock().unwrap();
        for e in batch.into_iter().rev() {
            if q.len() >= MAX_QUEUED {
                self.dropped.fetch_add(1, Ordering::Relaxed);
            } else {
                q.push_front(e);
            }
        }
    }
}

/// Queues an event on this server's feed.
pub fn push(srv: &Server, ev: Json) {
    srv.events.push(&srv.cfg.slot, ev);
}

/// One post of what is queued; false when the match server did not take it (it is queued again).
async fn send(srv: &Server) -> bool {
    let e = &srv.events;
    let batch = e.take();
    if batch.is_empty() {
        return true;
    }
    let body = json!({"events": batch}).to_string();
    match matchserver::post(&srv.cfg, "/api/server/events", "application/json", body, &[], Duration::from_secs(5)).await {
        Ok(code) if (200..300).contains(&code) => true,
        Ok(404) => {
            if !e.missing.swap(true, Ordering::Relaxed) {
                log_warn!("Events", "events: the match server has no /api/server/events (an older version); events are dropped");
            }
            true
        }
        Ok(code) if (400..500).contains(&code) => {
            log_warn!("Events", "events: the match server refused a batch ({code}); dropped");
            true
        }
        _ => {
            e.put_back(batch);
            false
        }
    }
}

/// Turns the feed on (a match server and its key set) and starts its sender; events pushed from
/// here on are kept.
pub fn start(srv: &Arc<Server>) {
    let cfg = &srv.cfg;
    if cfg.match_server_url.is_empty() || cfg.match_server_key.is_empty() {
        return;
    }
    srv.events.enabled.store(true, Ordering::Relaxed);
    tokio::spawn(run(srv.clone()));
}

async fn run(srv: Arc<Server>) {
    let mut failing = false;
    loop {
        tokio::time::sleep(EVERY).await;
        let ok = send(&srv).await;
        if !ok && !failing {
            log_warn!("Events", "events: the match server cannot be reached; they wait (at most {MAX_QUEUED})");
        } else if ok && failing {
            log_info!("Events", "events: the match server answers again");
        }
        failing = !ok;
    }
}

/// Sends what is queued now, for at most `limit` (before this process exits).
pub async fn flush(srv: &Server, limit: Duration) {
    if !srv.events.enabled.load(Ordering::Relaxed) {
        return;
    }
    let _ = tokio::time::timeout(limit, async {
        while !srv.events.queue.lock().unwrap().is_empty() || srv.events.dropped.load(Ordering::Relaxed) > 0 {
            if !send(srv).await {
                break;
            }
        }
    })
    .await;
}

/// A server event: started, stopping, drain.
pub fn server(srv: &Server, title: &str, detail: &str) {
    push(srv, json!({"kind": "server", "title": title, "detail": detail}));
}
