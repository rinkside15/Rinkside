//! AdminList and AdminDashboard (matchserver.py). Ported: the `online_samples` / `admin_log`
//! schema, who is an admin (`--admins-file`, re-read on mtime change), and the online sampler.
//! Seam: `route` (the `/api/admin/...` answers) is not ported and answers 404; without an
//! admins file nobody gets that far (403 "admins only"), as in Python.
//!
//! Port contract for `route(method, path_after_/api/admin/, query, body, admin_name)`:
//! me, overview, history?days=, matches?..., POST matches/<id> (`Records::admin_edit`), club-games,
//! players?q=&sort=&limit=, POST players/<name>/{role,verified,reset-username,reset-avatar},
//! POST restart (`RestartWarning::set`), log; each change logged in `admin_log`.

use crate::accounts::Accounts;
use crate::error::{api, Result};
use crate::presence::Presence;
use crate::py::{self, now};
use crate::tunnel::Tunnel;
use rusqlite::{params, OptionalExtension};
use serde_json::{json, Map, Value};
use std::collections::{HashMap, HashSet};
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::SystemTime;

pub const SAMPLE_EVERY: u64 = 60;
const SAMPLES_KEPT: f64 = 90.0 * 24.0 * 3600.0;

const SCHEMA: &str = "
                CREATE TABLE IF NOT EXISTS online_samples (
                    t REAL PRIMARY KEY,
                    online INTEGER NOT NULL,
                    in_game INTEGER NOT NULL,
                    games INTEGER NOT NULL,
                    searching INTEGER NOT NULL
                );
                CREATE TABLE IF NOT EXISTS admin_log (
                    id INTEGER PRIMARY KEY,
                    t REAL NOT NULL,
                    admin TEXT NOT NULL,
                    action TEXT NOT NULL,
                    target TEXT NOT NULL,
                    detail TEXT NOT NULL DEFAULT ''
                );
                ";

/// The Discord ids allowed into the admin dashboard: a file, one id per line ('#' starts a
/// comment), read again whenever it changes. No file, no admins.
pub struct AdminList {
    path: Option<PathBuf>,
    cache: Mutex<(Option<SystemTime>, HashSet<String>)>,
}

impl AdminList {
    pub fn new(path: Option<&str>) -> Self {
        AdminList { path: path.filter(|p| !p.is_empty()).map(PathBuf::from), cache: Mutex::new((None, HashSet::new())) }
    }

    pub fn contains(&self, discord_id: &str) -> bool {
        let Some(path) = &self.path else { return false };
        let Ok(stamp) = std::fs::metadata(path).and_then(|m| m.modified()) else { return false };
        let mut cache = self.cache.lock().unwrap();
        if cache.0 != Some(stamp) {
            let raw = std::fs::read(path).unwrap_or_default();
            let ids = String::from_utf8_lossy(&raw)
                .lines()
                .map(|l| py::strip(l.split('#').next().unwrap_or("")).to_string())
                .filter(|l| py::isdigit(l))
                .collect();
            *cache = (Some(stamp), ids);
        }
        cache.1.contains(discord_id)
    }
}

pub struct AdminDashboard {
    accounts: Arc<Accounts>,
    presence: Arc<Presence>,
    tunnel: Arc<dyn Tunnel>,
    admins: AdminList,
    pruned: Mutex<f64>,
}

impl AdminDashboard {
    pub fn open(accounts: Arc<Accounts>, presence: Arc<Presence>, tunnel: Arc<dyn Tunnel>, admins_file: Option<&str>) -> Result<Self> {
        accounts.db.lock().tx(|g| Ok(g.conn.execute_batch(SCHEMA)?))?;
        Ok(AdminDashboard { accounts, presence, tunnel, admins: AdminList::new(admins_file), pruned: Mutex::new(0.0) })
    }

    pub fn is_admin(&self, user_id: i64) -> Result<bool> {
        let id: Option<Option<String>> = {
            let g = self.accounts.db.lock();
            g.conn.query_row("SELECT discord_id FROM users WHERE id = ?", [user_id], |r| r.get(0)).optional()?
        };
        Ok(id.flatten().is_some_and(|id| !id.is_empty() && self.admins.contains(&id)))
    }

    /// Who's online right now (the samples' numbers).
    pub fn now(&self) -> Map<String, Value> {
        let in_game: HashSet<String> = self.tunnel.online_users().iter().map(|n| py::lower(n)).collect();
        let mut online = in_game.clone();
        online.extend(self.accounts.seen_recently().iter().map(|n| py::lower(n)));
        let games = self.presence.games();
        let mut m = Map::new();
        m.insert("online".into(), json!(online.len()));
        m.insert("in_game".into(), json!(in_game.len()));
        m.insert("games".into(), json!(games.iter().filter(|g| g.playing).count()));
        m.insert("setting_up".into(), json!(games.iter().filter(|g| !g.playing).count()));
        m.insert("searching".into(), json!(self.presence.queues().values().sum::<i64>()));
        m
    }

    /// One sample of who's online (every SAMPLE_EVERY seconds).
    pub fn sample(&self) -> Result<()> {
        let n = self.now();
        let t = now();
        let mut pruned = self.pruned.lock().unwrap();
        self.accounts.db.lock().tx(|g| {
            g.conn.execute(
                "INSERT OR REPLACE INTO online_samples VALUES (?, ?, ?, ?, ?)",
                params![t, n["online"].as_i64(), n["in_game"].as_i64(), n["games"].as_i64(), n["searching"].as_i64()],
            )?;
            if t - *pruned > 3600.0 {
                g.conn.execute("DELETE FROM online_samples WHERE t < ?", [t - SAMPLES_KEPT])?;
                *pruned = t;
            }
            Ok(())
        })
    }

    pub fn route(&self, _method: &str, _path: &str, _q: &HashMap<String, String>, _body: &Map<String, Value>, _admin: &str) -> Result<(u16, Value)> {
        api(404, "not found")
    }
}
