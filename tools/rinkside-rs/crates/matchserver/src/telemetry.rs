//! Seam: telemetry.py (`Telemetry`). Python turns it on by default (`--telemetry-dir`, off with
//! `off`); until it is ported `open` returns None, so this server answers as Python does with
//! `--telemetry-dir off`: no `/api/netstats` or `/api/server/telemetry` routes, no "quality" or
//! "events" on `/api/lobbies`, `"latency": null` on `/api/status`.
//!
//! Port contract (what the router and listings call, all synchronous and short):
//! `max_body()` (MAX_BODY 256 KB), `ingest(raw) -> (accepted, rejected)`,
//! `netstats(account, &body) -> bool` (false: "expected an object of numbers"), `admin() -> Value`,
//! `quality(game_id) -> Option<Value>`, `events(players, LIVE_SCORE_TTL) -> Vec<Value>`,
//! `board(username, &board)`, `recent_quality() -> Option<Value>`.
#![allow(dead_code)]

use serde_json::{Map, Value};
use std::path::PathBuf;

pub struct Telemetry {
    folder: PathBuf,
    days: i64,
}

impl Telemetry {
    pub fn open(folder: PathBuf, days: i64) -> Option<Telemetry> {
        let _ = Telemetry { folder, days };
        None
    }

    pub fn max_body(&self) -> usize {
        256 * 1024
    }

    pub fn ingest(&self, _raw: &[u8]) -> (i64, i64) {
        (0, 0)
    }

    pub fn netstats(&self, _account: i64, _body: &Map<String, Value>) -> bool {
        false
    }

    pub fn admin(&self) -> Value {
        Value::Null
    }

    pub fn quality(&self, _game: i64) -> Option<Value> {
        None
    }

    pub fn events(&self, _players: &[String], _ttl: f64) -> Vec<Value> {
        Vec::new()
    }

    pub fn board(&self, _username: &str, _board: &Map<String, Value>) {}

    pub fn recent_quality(&self) -> Option<Value> {
        None
    }
}
