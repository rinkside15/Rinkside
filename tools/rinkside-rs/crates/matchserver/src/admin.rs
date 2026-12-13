//! AdminList and AdminDashboard (matchserver.py): who is an admin (`--admins-file`, re-read on
//! mtime change), the online sampler (samples kept 90 days), and the `/api/admin/...` routes:
//! me, overview, history?days=, matches?..., POST matches/<id>, club-games, players?q=&sort=&limit=,
//! POST players/<name>/{role,verified,username,reset-username,reset-avatar}, GET players/<name>/moderation,
//! POST players/<name>/{ban,unban,mute,unmute} (Moderation), POST restart, log. Each change is
//! written to `admin_log`.

use crate::accounts::Accounts;
use crate::db;
use crate::error::{api, internal, Result};
use crate::handler::App;
use crate::presence::Presence;
use crate::py::{self, now};
use crate::records::{PLACEMENT_GAMES, START_RATING};
use crate::tunnel::Tunnel;
use rusqlite::types::Value as SqlValue;
use rusqlite::{params, OptionalExtension};
use serde_json::{json, Map, Value};
use std::collections::{HashMap, HashSet};
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::SystemTime;

pub const SAMPLE_EVERY: u64 = 60;
const SAMPLES_KEPT: f64 = 90.0 * 24.0 * 3600.0;
const MATCH_STATUSES: &[&str] = &["playing", "reported", "confirmed", "disputed", "voided"];
const ADMIN_MATCH_COLS: &[&str] = &[
    "id", "mode", "host", "guest", "status", "host_score", "guest_score", "created",
    "resolved_at", "host_elo_change", "guest_elo_change", "forfeit_by",
];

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

    /// The samples of the last `days`, at most ~720 points (each the busiest minute of its
    /// stretch), and the peaks.
    fn history(&self, days: f64) -> Result<Value> {
        let days = days.max(1.0 / 24.0).min(90.0);
        let since = now() - days * 86400.0;
        let rows: Vec<Sample> = {
            let g = self.accounts.db.lock();
            let mut st = g.conn.prepare("SELECT t, online, in_game, games FROM online_samples WHERE t >= ? ORDER BY t")?;
            let v = st.query_map([since], |r| Ok((db::json(r.get_ref(0)?), r.get(1)?, r.get(2)?, r.get(3)?)))?;
            v.collect::<rusqlite::Result<_>>()?
        };
        let step = (rows.len() / 720).max(1);
        let points: Vec<Value> = rows
            .chunks(step)
            .map(|chunk| {
                let b = busiest(chunk).expect("chunks are not empty");
                json!({"t": b.0, "online": b.1, "in_game": chunk.iter().map(|r| r.2).max(), "games": chunk.iter().map(|r| r.3).max()})
            })
            .collect();
        let peak = busiest(&rows).map(|p| json!({"online": p.1, "t": p.0}));
        Ok(json!({"days": days, "every": SAMPLE_EVERY as usize * step, "points": points, "peak": peak,
                  "peak_in_game": rows.iter().map(|r| r.2).max().unwrap_or(0)}))
    }

    fn overview(&self, app: &App) -> Result<Value> {
        let now = now();
        let (day, week, month) = (now - 86400.0, now - 7.0 * 86400.0, now - 30.0 * 86400.0);
        let (totals, modes, per_day, club_day) = {
            let g = self.accounts.db.lock();
            let mut totals = Map::new();
            for (k, sql, args) in [
                ("accounts", "SELECT COUNT(*) FROM users", &[][..]),
                ("new_24h", "SELECT COUNT(*) FROM users WHERE created >= ?", &[day][..]),
                ("new_7d", "SELECT COUNT(*) FROM users WHERE created >= ?", &[week][..]),
                ("discord_linked", "SELECT COUNT(*) FROM users WHERE discord_id IS NOT NULL", &[][..]),
                ("ranked_placed", "SELECT COUNT(*) FROM stats WHERE ranked_games >= ?", &[PLACEMENT_GAMES as f64][..]),
                ("matches", "SELECT COUNT(*) FROM matches WHERE status = 'confirmed'", &[][..]),
                ("matches_24h", "SELECT COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ?", &[day][..]),
                ("matches_7d", "SELECT COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ?", &[week][..]),
                ("reported", "SELECT COUNT(*) FROM matches WHERE status = 'reported'", &[][..]),
                ("disputed", "SELECT COUNT(*) FROM matches WHERE status = 'disputed'", &[][..]),
                ("voided_7d", "SELECT COUNT(*) FROM matches WHERE status = 'voided' AND created >= ?", &[week][..]),
                ("club_games_7d", "SELECT COUNT(*) FROM eashl_games WHERE created >= ?", &[week][..]),
            ] {
                let n: i64 = g.conn.query_row(sql, rusqlite::params_from_iter(args), |r| r.get(0))?;
                totals.insert(k.into(), json!(n));
            }
            let pairs = |sql: &str, arg: f64| -> Result<Vec<(Value, i64)>> {
                let mut st = g.conn.prepare(sql)?;
                let v = st.query_map([arg], |r| Ok((db::json(r.get_ref(0)?), r.get(1)?)))?;
                Ok(v.collect::<rusqlite::Result<_>>()?)
            };
            let modes = pairs(
                "SELECT mode, COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ? GROUP BY mode ORDER BY COUNT(*) DESC",
                week,
            )?;
            let per_day = pairs(
                "SELECT date(created, 'unixepoch') AS d, COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ? GROUP BY d ORDER BY d",
                month,
            )?;
            let club_day =
                pairs("SELECT date(created, 'unixepoch') AS d, COUNT(*) FROM eashl_games WHERE created >= ? GROUP BY d", month)?;
            (totals, modes, per_day, club_day)
        };
        let count = |rows: &[(Value, i64)], d: &str| rows.iter().rev().find(|(k, _)| k == d).map_or(0, |r| r.1);
        let per_day: Vec<Value> = (0..30)
            .rev()
            .map(|i| {
                let d = utc(now - i as f64 * 86400.0, "%Y-%m-%d");
                json!({"day": d, "matches": count(&per_day, &d), "club_games": count(&club_day, &d)})
            })
            .collect();
        let live: Vec<Value> = self
            .presence
            .games()
            .iter()
            .map(|g| {
                let mut m = g.to_json(&|n| json!(n));
                let score = if g.playing { self.presence.score_of(&g.players).map(Value::Object) } else { None };
                m.insert("score".into(), score.unwrap_or(Value::Null));
                Value::Object(m)
            })
            .collect();
        let queues: Map<String, Value> = self.presence.queues().into_iter().map(|(m, n)| (m, json!(n))).collect();
        let modes: Vec<Value> = modes.into_iter().map(|(m, n)| json!({"mode": m, "matches": n})).collect();
        Ok(json!({"now": self.now(), "restart_at": app.restart.at(), "totals": totals, "modes_7d": modes,
                  "per_day": per_day, "games_on": live, "queues": queues}))
    }

    fn matches(&self, q: &HashMap<String, String>) -> Result<Value> {
        let (mut wh, mut args): (Vec<&str>, Vec<String>) = (Vec::new(), Vec::new());
        if let Some(s) = q.get("status").filter(|s| MATCH_STATUSES.contains(&s.as_str())) {
            wh.push("m.status = ?");
            args.push(s.clone());
        }
        if let Some(m) = q.get("mode") {
            wh.push("m.mode = ?");
            args.push(py::cut(m, 32).into());
        }
        if let Some(p) = q.get("player") {
            wh.push("(h.username = ? COLLATE NOCASE OR g.username = ? COLLATE NOCASE)");
            args.extend([py::cut(p, 32).to_string(), py::cut(p, 32).to_string()]);
        }
        let clause = if wh.is_empty() { String::new() } else { format!(" WHERE {}", wh.join(" AND ")) };
        let limit = int_or(q, "limit", 50)?.clamp(1, 200) as i64;
        let offset = int_or(q, "offset", 0)?.clamp(0, i64::MAX as i128) as i64;
        let sql = "SELECT m.id, m.mode, h.username, g.username, m.status, m.host_score, m.guest_score, m.created, \
                   m.resolved_at, m.host_elo_change, m.guest_elo_change, f.username FROM matches m \
                   JOIN users h ON h.id = m.host_id JOIN users g ON g.id = m.guest_id \
                   LEFT JOIN users f ON f.id = m.forfeit_by";
        let g = self.accounts.db.lock();
        let total: i64 = g.conn.query_row(
            &format!("SELECT COUNT(*) FROM matches m JOIN users h ON h.id = m.host_id JOIN users g ON g.id = m.guest_id{clause}"),
            rusqlite::params_from_iter(&args),
            |r| r.get(0),
        )?;
        let mut all: Vec<SqlValue> = args.into_iter().map(Into::into).collect();
        all.extend([limit.into(), offset.into()]);
        let mut st = g.conn.prepare(&format!("{sql}{clause} ORDER BY m.created DESC LIMIT ? OFFSET ?"))?;
        let rows = st
            .query_map(rusqlite::params_from_iter(all), |r| db::row_map(r, ADMIN_MATCH_COLS).map(Value::Object))?
            .collect::<rusqlite::Result<Vec<_>>>()?;
        Ok(json!({"total": total, "matches": rows}))
    }

    fn club_games(&self, limit: i64) -> Result<Value> {
        let g = self.accounts.db.lock();
        let mut st = g.conn.prepare(
            "SELECT id, home_name, home_score, away_name, away_score, overtime, created FROM eashl_games ORDER BY created DESC LIMIT ?",
        )?;
        let keys = ["id", "home", "home_score", "away", "away_score", "overtime", "created"];
        let rows =
            st.query_map([limit.min(500)], |r| db::row_map(r, &keys).map(Value::Object))?.collect::<rusqlite::Result<Vec<_>>>()?;
        Ok(json!({"games": rows}))
    }

    fn players(&self, app: &App, q: &HashMap<String, String>) -> Result<Value> {
        let search = py::cut(py::strip(q.get("q").map(String::as_str).unwrap_or("")), 32).to_string();
        let order = match q.get("sort").map(String::as_str) {
            Some("rating") => "COALESCE(s.rating, ?) DESC",
            Some("games") => "COALESCE(s.ranked_games, 0) DESC",
            _ => "u.created DESC",
        };
        let mut args: Vec<SqlValue> = vec![START_RATING.into(), PLACEMENT_GAMES.into()];
        let mut wh = String::new();
        if !search.is_empty() {
            wh = " WHERE (u.username LIKE ? ESCAPE '\\' OR u.discord_name LIKE ? ESCAPE '\\')".into();
            let like = format!("%{}%", search.replace('\\', "\\\\").replace('%', "\\%").replace('_', "\\_"));
            args.extend([like.clone().into(), like.into()]);
        }
        let sanctions = app.moderation.summary();
        if q.get("only").map(String::as_str) == Some("sanctioned") {
            // accounts with a ban or mute in force
            let marks = vec!["?"; sanctions.len()].join(",");
            let marks = if marks.is_empty() { "NULL".to_string() } else { marks };
            wh += &format!("{}LOWER(u.username) IN ({marks})", if wh.is_empty() { " WHERE " } else { " AND " });
            args.extend(sanctions.iter().map(|(n, _)| SqlValue::from(n.clone())));
        }
        if order.starts_with("COALESCE(s.rating") {
            args.push(START_RATING.into());
        }
        args.push((int_or(q, "limit", 100)?.clamp(1, 500) as i64).into());
        let keys = ["username", "joined", "rating", "ranked_games", "wins", "losses", "draws", "role", "discord", "avatar", "placed", "verified"];
        let (total, rows) = {
            let g = self.accounts.db.lock();
            let total: i64 = g.conn.query_row("SELECT COUNT(*) FROM users", [], |r| r.get(0))?;
            let mut st = g.conn.prepare(&format!(
                "SELECT u.username, u.created, COALESCE(s.rating, ?), COALESCE(s.ranked_games, 0), \
                 COALESCE(s.wins, 0), COALESCE(s.losses, 0), COALESCE(s.draws, 0), u.role, u.discord_name, \
                 u.discord_avatar, COALESCE(s.ranked_games, 0) >= ?, u.verified FROM users u \
                 LEFT JOIN stats s ON s.user_id = u.id{wh} ORDER BY {order} LIMIT ?"
            ))?;
            let rows = st.query_map(rusqlite::params_from_iter(args), |r| db::row_map(r, &keys))?.collect::<rusqlite::Result<Vec<_>>>()?;
            (total, rows)
        };
        let in_game: HashSet<String> = self.tunnel.online_users().iter().map(|n| py::lower(n)).collect();
        let seen: HashSet<String> = self.accounts.seen_recently().iter().map(|n| py::lower(n)).collect();
        let out: Vec<Value> = rows
            .into_iter()
            .map(|mut p| {
                if p["rating"].is_f64() {
                    let r = p["rating"].as_f64().unwrap_or(0.0);
                    p.insert("rating".into(), json!(py::round(r)));
                }
                p.insert("placed".into(), json!(py::truthy(&p["placed"])));
                p.insert("verified".into(), json!(py::truthy(&p["verified"])));
                let name = py::lower(&py::str_of(&p["username"]));
                let flags = sanctions.iter().find(|(n, _)| *n == name).map(|(_, f)| Value::Object(f.clone()));
                p.insert("sanctions".into(), flags.unwrap_or_else(|| json!({"ban": false, "chat": false, "voice": false})));
                let online = if in_game.contains(&name) { "game" } else if seen.contains(&name) { "launcher" } else { "" };
                p.insert("online".into(), json!(online));
                Value::Object(p)
            })
            .collect();
        Ok(json!({"total": total, "players": out}))
    }

    /// `_moderate`: an admin's ban, unban, mute or unmute, logged.
    fn moderate(&self, app: &App, name: &str, action: &str, body: &Map<String, Value>, admin: &str) -> Result<Value> {
        let moderation = &app.moderation;
        let get = |k: &str| body.get(k).cloned().unwrap_or(Value::Null);
        let reason = crate::moderation::reason(&get("reason"))?;
        let why = if reason.is_empty() { String::new() } else { format!(": {reason}") };
        let until_of = |out: &Value| match out["until"].as_f64() {
            Some(u) if u != 0.0 => format!("until {}", crate::moderation::until_text(Some(u))),
            _ => "no end".to_string(),
        };
        let what = |out: &Value| match (out["chat"] == json!(true), out["voice"] == json!(true)) {
            (true, true) => "chat and voice",
            (true, false) => "chat",
            _ => "voice",
        };
        let names = |out: &Value| out["linked"].as_array().map(|a| a.iter().map(py::str_of).collect::<Vec<_>>().join(", ")).unwrap_or_default();
        let out = match action {
            "ban" => {
                let hwid = body.get("hwid").cloned().unwrap_or(Value::Bool(true));
                let out = moderation.ban(name, &get("minutes"), &json!(reason), &hwid, admin)?;
                let mut detail = format!("{}{}", if py::truthy(&hwid) { "hardware, " } else { "account only, " }, until_of(&out));
                if out["linked"].as_array().is_some_and(|a| !a.is_empty()) {
                    detail += &format!("; also {}", names(&out));
                }
                self.log(admin, "ban", &py::str_of(&out["username"]), &format!("{detail}{why}"))?;
                out
            }
            "unban" => {
                let out = moderation.unban(name, admin)?;
                let linked = names(&out);
                let detail = if linked.is_empty() { String::new() } else { format!("also {linked}") };
                self.log(admin, "unban", &py::str_of(&out["username"]), &detail)?;
                out
            }
            "mute" => {
                let out = moderation.mute(name, &get("chat"), &get("voice"), &get("minutes"), &json!(reason), admin)?;
                self.log(admin, "mute", &py::str_of(&out["username"]), &format!("{}, {}{why}", what(&out), until_of(&out)))?;
                out
            }
            _ => {
                let out = moderation.unmute(name, &get("chat"), &get("voice"), admin)?;
                self.log(admin, "unmute", &py::str_of(&out["username"]), what(&out))?;
                out
            }
        };
        Ok(out)
    }

    fn log(&self, admin: &str, action: &str, target: &str, detail: &str) -> Result<()> {
        self.accounts.db.lock().tx(|g| {
            g.conn.execute(
                "INSERT INTO admin_log (t, admin, action, target, detail) VALUES (?, ?, ?, ?, ?)",
                params![now(), admin, action, target, py::cut(detail, 500)],
            )?;
            Ok(())
        })?;
        crate::events::admin_action(&self.accounts, admin, action, target, detail);
        Ok(())
    }

    fn entries(&self, limit: i64) -> Result<Value> {
        let g = self.accounts.db.lock();
        let mut st = g.conn.prepare("SELECT t, admin, action, target, detail FROM admin_log ORDER BY id DESC LIMIT ?")?;
        let keys = ["t", "admin", "action", "target", "detail"];
        let rows =
            st.query_map([limit.min(1000)], |r| db::row_map(r, &keys).map(Value::Object))?.collect::<rusqlite::Result<Vec<_>>>()?;
        Ok(json!({"entries": rows}))
    }

    /// (status, reply) for /api/admin/<path>; the caller checked is_admin.
    pub fn route(
        &self,
        app: &App,
        method: &str,
        path: &str,
        q: &HashMap<String, String>,
        body: &Map<String, Value>,
        admin: &str,
    ) -> Result<(u16, Value)> {
        let body_get = |k: &str| body.get(k).unwrap_or(&Value::Null);
        if method == "GET" {
            let answer = match path {
                "me" => json!({"admin": true, "username": admin}),
                "overview" => self.overview(app)?,
                "history" => {
                    let days = match q.get("days") {
                        None => 1.0,
                        Some(d) => match parse_float(d) {
                            Some(d) => d,
                            None => return api(400, "days must be a number"),
                        },
                    };
                    self.history(days)?
                }
                "matches" => self.matches(q)?,
                "club-games" => self.club_games(100)?,
                "players" => self.players(app, q)?,
                "log" => self.entries(200)?,
                "roles" => json!({"roles": self.accounts.roles()?}),
                "scorer-cards" => json!({"cards": crate::accounts::SCORER_CARDS}),
                _ if path.strip_prefix("ips/").is_some_and(|n| ident(n, 32, false)) => {
                    app.accounts.ip_report(&path["ips/".len()..])?
                }
                _ => match path.strip_prefix("players/").and_then(|p| p.strip_suffix("/moderation")).filter(|n| ident(n, 32, false)) {
                    Some(name) => app.moderation.player(name)?,
                    None => return api(404, "not found"),
                },
            };
            return Ok((200, answer));
        }
        if method != "POST" {
            return api(404, "not found");
        }
        if path == "roles" {
            // Add a role or edit one (`old`: its name before; empty adds).
            let rgb = |k: &str| -> Result<Option<i64>> {
                match body.get(k) {
                    None | Some(Value::Null) => Ok(None),
                    Some(v) => match v.as_i64() {
                        Some(n) => Ok(Some(n)),
                        None => api(400, "colours are 0xRRGGBB"),
                    },
                }
            };
            let Some(color) = rgb("color")? else { return api(400, "a role needs a colour") };
            let glow = rgb("glow")?;
            let old = body.get("old").map(py::str_of).unwrap_or_default();
            let name = self.accounts.save_role(&old, &py::str_of(body_get("name")), color, glow)?;
            let glow_text = glow.map_or_else(|| "no glow".to_string(), |g| format!("glow #{g:06X}"));
            let what = if old.is_empty() { "add role".to_string() } else if py::lower(&old) != py::lower(&name) { format!("edit role (was {old})") } else { "edit role".to_string() };
            self.log(admin, &what, &name, &format!("#{color:06X}, {glow_text}"))?;
            return Ok((200, json!({"name": name, "roles": self.accounts.roles()?})));
        }
        if path == "roles/delete" {
            let name = py::str_of(body_get("name"));
            let n = self.accounts.delete_role(&name)?;
            self.log(admin, "delete role", &name, &format!("taken from {n} player(s)"))?;
            return Ok((200, json!({"removed_from": n, "roles": self.accounts.roles()?})));
        }
        if path == "restart" {
            // Warn the games of a server restart in `minutes` (0 takes the warning back).
            let at = app.restart.set(body_get("minutes"))?;
            let detail = at.map_or_else(|| "cancelled".into(), |at| utc(at, "%H:%M UTC"));
            self.log(admin, "restart warning", "servers", &detail)?;
            return Ok((200, json!({"restart_at": at})));
        }
        if let Some(id) = path.strip_prefix("matches/").filter(|id| ident(id, 64, true)) {
            let action = body_get("action");
            let before = app.records.admin_match(id)?;
            let after = app.records.admin_edit(id, action, body_get("host_score"), body_get("guest_score"))?;
            let s = |m: &Map<String, Value>, k: &str| py::str_of(m.get(k).unwrap_or(&Value::Null));
            let was = format!(
                "{} {}-{} {} ({})",
                s(&before, "host"),
                s(&before, "host_score"),
                s(&before, "guest_score"),
                s(&before, "guest"),
                s(&before, "status")
            );
            let now = format!("{}-{} ({})", s(&after, "host_score"), s(&after, "guest_score"), s(&after, "status"));
            self.log(admin, if action == "void" { "void match" } else { "set score" }, id, &format!("{was} -> {now}"))?;
            return Ok((200, json!({"match": after})));
        }
        let player = path.strip_prefix("players/").and_then(|p| p.split_once('/')).filter(|(n, _)| ident(n, 32, false));
        let Some((name, what)) = player else { return api(404, "not found") };
        match what {
            "role" => {
                let role = body.get("role").filter(|r| py::truthy(r)).map(py::str_of).unwrap_or_default();
                let name = self.accounts.set_role(name, &role)?;
                self.log(admin, "set role", &name, if role.is_empty() { "none" } else { &role })?;
                Ok((200, json!({"username": name, "role": role})))
            }
            "grant-card" | "revoke-card" => {
                let card = body.get("card").map(py::str_of).unwrap_or_default();
                let grant = what == "grant-card";
                let (name, cards) = self.accounts.grant_card(name, &card, grant)?;
                self.log(admin, if grant { "grant scorer card" } else { "revoke scorer card" }, &name, &card)?;
                Ok((200, json!({"username": name, "scorer_cards": cards})))
            }
            "verified" => {
                let Some(v) = body_get("verified").as_bool() else { return api(400, "verified must be true or false") };
                let name = self.accounts.set_verified(name, v)?;
                self.log(admin, "set verified", &name, if v { "yes" } else { "no" })?;
                Ok((200, json!({"username": name, "verified": v})))
            }
            "username" => {
                let Some((uid, old)) = self.accounts.resolve(name)?.filter(|(_, n)| py::lower(n) == py::lower(name)) else {
                    return api(404, "no such player");
                };
                let wanted = body.get("username").filter(|v| py::truthy(v)).map(py::str_of).unwrap_or_default();
                let out = self.accounts.rename_as(uid, &wanted, true)?;
                let new = py::str_of(&out["username"]);
                self.tunnel.renamed(uid, &new);
                app.friends.forget_names();
                app.otp_lines.sign_out(&old);
                self.log(admin, "set username", &old, &format!("now {new}"))?;
                Ok((200, json!({"username": new, "old": old})))
            }
            "reset-username" => {
                let (uid, old, new) = self.accounts.admin_reset_username(name)?;
                self.tunnel.renamed(uid, &new);
                app.friends.forget_names();
                app.otp_lines.sign_out(&old);
                self.log(admin, "reset username", &old, &format!("now {new}"))?;
                Ok((200, json!({"username": new, "old": old})))
            }
            "reset-avatar" => {
                let name = self.accounts.admin_reset_avatar(name)?;
                self.log(admin, "reset picture", &name, "")?;
                Ok((200, json!({"username": name})))
            }
            "ban" | "unban" | "mute" | "unmute" => Ok((200, self.moderate(app, name, what, body, admin)?)),
            _ => api(404, "not found"),
        }
    }
}

type Sample = (Value, i64, i64, i64);

/// The sample with the most online; the first of equals, as Python's max().
fn busiest(rows: &[Sample]) -> Option<&Sample> {
    rows.iter().fold(None, |best: Option<&Sample>, r| match best {
        Some(b) if b.1 >= r.1 => Some(b),
        _ => Some(r),
    })
}

/// `[A-Za-z0-9_]{1,max}` (and `-` when `dash`).
fn ident(s: &str, max: usize, dash: bool) -> bool {
    !s.is_empty() && s.len() <= max && s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || (dash && b == b'-'))
}

/// `int(q.get(key) or default)`; a ValueError is Python's 500.
fn int_or(q: &HashMap<String, String>, key: &str, default: i128) -> Result<i128> {
    match q.get(key) {
        None => Ok(default),
        Some(v) => py::int_str(v).map_or_else(|| internal(format!("int({v:?})")), Ok),
    }
}

/// `float(s)`: surrounding whitespace, inf/nan words, underscores between digits.
fn parse_float(s: &str) -> Option<f64> {
    let t = py::strip(s);
    if t.contains("__") || t.starts_with('_') || t.ends_with('_') {
        return None;
    }
    t.replace('_', "").parse::<f64>().ok()
}

fn utc(t: f64, fmt: &str) -> String {
    chrono::DateTime::from_timestamp(t.floor() as i64, 0).map(|d| d.format(fmt).to_string()).unwrap_or_default()
}
