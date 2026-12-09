//! Moderation (matchserver.py `class Moderation`): admins' bans (by account and by machine) and
//! chat / voice mutes. Owns the schema of `sanctions` and `hwids`.
//!
//! The launcher sends a hardware ID with every request (X-RinkSide-Hwid, built in
//! tools/rinkside-rs/crates/core/src/hwid.rs): "v1;tpm=<hash>;smb=<hash>;dsk=<hash>;mac=<hash>",
//! each a 128-bit hash (32 hex digits) of one part of the machine read from the hardware. Two
//! machines are one when the weights of the parts they share add up to HWID_MATCH, so changing
//! one part does not get round a ban.

use crate::accounts::{resolve_locked, Accounts};
use crate::admin::AdminList;
use crate::db::{self, Inner};
use crate::error::{api, Error, Result};
use crate::info;
use crate::py::{self, now};
use rusqlite::types::Value as SqlValue;
use rusqlite::{params, OptionalExtension};
use serde_json::{json, Map, Value};
use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex};

pub const HWID_HEADER: &str = "X-RinkSide-Hwid";
pub const HWID_WEIGHTS: &[(&str, i64)] = &[("tpm", 3), ("smb", 2), ("dsk", 2), ("mac", 1)];
pub const HWID_MATCH: i64 = 3;
/// A part hash on more accounts than this is a generic value (a VM image, an OEM default), not
/// one machine: it never counts.
pub const HWID_SHARED_MAX: usize = 8;
pub const SANCTION_KINDS: &[&str] = &["ban", "chat", "voice"];
pub const SANCTION_MAX_MINUTES: i64 = 10 * 365 * 24 * 60;
const SANCTION_COLS: &[&str] = &["id", "kind", "hwid", "reason", "created", "until", "admin", "linked_to", "lifted", "lifted_by"];
const UPDATE_LAUNCHER: &str = "Update RinkSide to sign in: this server needs the newest launcher.";

const SCHEMA: &str = "
                CREATE TABLE IF NOT EXISTS sanctions (
                    id INTEGER PRIMARY KEY,
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    kind TEXT NOT NULL,
                    hwid INTEGER NOT NULL DEFAULT 0,
                    reason TEXT NOT NULL DEFAULT '',
                    created REAL NOT NULL,
                    until REAL,
                    admin TEXT NOT NULL,
                    linked_to INTEGER,
                    lifted REAL,
                    lifted_by TEXT
                );
                CREATE INDEX IF NOT EXISTS sanctions_user ON sanctions(user_id, kind);
                CREATE TABLE IF NOT EXISTS hwids (
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    kind TEXT NOT NULL,
                    hash TEXT NOT NULL,
                    first_seen REAL NOT NULL,
                    last_seen REAL NOT NULL,
                    PRIMARY KEY (user_id, kind, hash)
                );
                CREATE INDEX IF NOT EXISTS hwids_hash ON hwids(kind, hash);
                ";

/// The parts of a machine, in the order the header named them (a repeated kind keeps its first
/// place and takes the last value, as a Python dict).
pub type Parts = Vec<(String, String)>;

fn weight(kind: &str) -> i64 {
    HWID_WEIGHTS.iter().find(|(k, _)| *k == kind).map_or(0, |(_, w)| *w)
}

/// `parse_hwid`: the parts of an X-RinkSide-Hwid header; empty when it is absent or not v1.
/// Unknown kinds and malformed hashes are dropped, not refused.
pub fn parse_hwid(text: &str) -> Parts {
    let mut out: Parts = Vec::new();
    if text.is_empty() || text.chars().count() > 512 {
        return out;
    }
    let mut fields = py::strip(text).split(';');
    if fields.next() != Some("v1") {
        return out;
    }
    for field in fields {
        let (kind, value) = field.split_once('=').unwrap_or((field, ""));
        if weight(kind) > 0 && value.len() == 32 && value.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)) {
            match out.iter_mut().find(|(k, _)| k == kind) {
                Some(p) => p.1 = value.to_string(),
                None => out.push((kind.to_string(), value.to_string())),
            }
        }
    }
    out
}

/// `_until_text`
pub fn until_text(until: Option<f64>) -> String {
    match until {
        Some(t) if t != 0.0 => chrono::DateTime::from_timestamp(t.floor() as i64, 0)
            .map(|d| d.format("%Y-%m-%d %H:%M UTC").to_string())
            .unwrap_or_default(),
        _ => String::new(),
    }
}

/// `ban_message`
pub fn ban_message(reason: &str, until: Option<f64>, what: &str) -> String {
    let text = match until {
        Some(t) if t != 0.0 => format!("This {what} is banned until {}.", until_text(until)),
        _ => format!("This {what} is banned."),
    };
    if reason.is_empty() { text } else { format!("{text} Reason: {reason}") }
}

/// Python's `str.isprintable` for one character.
fn printable(c: char) -> bool {
    if c == ' ' {
        return true;
    }
    !(c.is_control() || c.is_whitespace() || matches!(c as u32, 0xAD | 0x600..=0x605 | 0x61C | 0x6DD | 0x70F | 0x180E
        | 0x200B..=0x200F | 0x202A..=0x202E | 0x2060..=0x2064 | 0x2066..=0x206F | 0xFEFF | 0xFFF9..=0xFFFB
        | 0xE000..=0xF8FF | 0xF0000..=0x10FFFF))
}

/// `_reason`: printable text, stripped, at most 200 characters.
pub fn reason(v: &Value) -> Result<String> {
    let text = match v {
        Value::Null => String::new(),
        Value::String(s) => s.clone(),
        _ => return api(400, "reason must be text"),
    };
    let kept: String = text.chars().filter(|c| printable(*c)).collect();
    Ok(py::cut(py::strip(&kept), 200).to_string())
}

/// `_until`: the end of a sanction `minutes` from now; None for no end (missing, null, 0, false).
fn until_of(minutes: &Value) -> Result<Option<f64>> {
    let refused = || api(400, format!("minutes must be 1 to {SANCTION_MAX_MINUTES}, or 0 / null for no end"));
    match minutes {
        Value::Null | Value::Bool(false) => Ok(None),
        Value::Number(n) => {
            let m = n.as_f64().unwrap_or(f64::NAN);
            if m == 0.0 {
                Ok(None)
            } else if m > 0.0 && m <= SANCTION_MAX_MINUTES as f64 {
                Ok(Some(now() + m * 60.0))
            } else {
                refused()
            }
        }
        _ => refused(),
    }
}

#[derive(Default, Clone)]
struct State {
    /// kind -> user id -> lower-case name, in the database's row order
    ban: Vec<(i64, String)>,
    chat: Vec<(i64, String)>,
    voice: Vec<(i64, String)>,
}

impl State {
    fn kind(&self, kind: &str) -> &Vec<(i64, String)> {
        match kind {
            "ban" => &self.ban,
            "chat" => &self.chat,
            _ => &self.voice,
        }
    }
    fn has(&self, kind: &str, uid: i64) -> bool {
        self.kind(kind).iter().any(|(u, _)| *u == uid)
    }
}

type Listener = Box<dyn Fn(HashSet<i64>) + Send + Sync>;

pub struct Moderation {
    accounts: Arc<Accounts>,
    /// The admins (--admins-file): an admin is never banned along with another account on the
    /// same machine (an admin who signed in on a player's computer, or tested with an alt on
    /// their own), only by a ban of their own account.
    admins: AdminList,
    state: Mutex<(State, f64)>,
    listeners: Mutex<Vec<Listener>>,
}

/// One sanction row as JSON (SANCTION_COLS, hwid as a bool).
fn sanction_row(r: &rusqlite::Row<'_>) -> rusqlite::Result<Map<String, Value>> {
    let mut m = db::row_map(r, SANCTION_COLS)?;
    let hwid = py::truthy(&m["hwid"]);
    m.insert("hwid".into(), json!(hwid));
    Ok(m)
}

fn active_locked(g: &Inner, user_id: i64, kind: &str) -> Result<Option<Map<String, Value>>> {
    Ok(g.conn
        .query_row(
            &format!(
                "SELECT {} FROM sanctions WHERE user_id = ? AND kind = ? AND lifted IS NULL \
                 AND (until IS NULL OR until > ?) ORDER BY id DESC LIMIT 1",
                SANCTION_COLS.join(", ")
            ),
            params![user_id, kind, now()],
            sanction_row,
        )
        .optional()?)
}

fn opt_f64(v: &Value) -> Option<f64> {
    v.as_f64()
}

fn users_with(g: &Inner, kind: &str, value: &str) -> Result<Vec<i64>> {
    let mut st = g.conn.prepare_cached("SELECT DISTINCT user_id FROM hwids WHERE kind = ? AND hash = ?")?;
    let users = st.query_map([kind, value], |r| r.get(0))?.collect::<rusqlite::Result<Vec<i64>>>()?;
    Ok(users)
}

/// `_sharing_locked`: (user id, score) of the other accounts seen on a machine with these parts.
fn sharing_locked(g: &Inner, parts: &Parts, exclude: i64) -> Result<Vec<(i64, i64)>> {
    let mut scores: Vec<(i64, i64)> = Vec::new();
    for (kind, value) in parts {
        let users = users_with(g, kind, value)?;
        if users.len() > HWID_SHARED_MAX {
            continue;
        }
        for uid in users {
            if uid != exclude {
                match scores.iter_mut().find(|(u, _)| *u == uid) {
                    Some(s) => s.1 += weight(kind),
                    None => scores.push((uid, weight(kind))),
                }
            }
        }
    }
    Ok(scores)
}

/// `_linked_locked`: (user id, score) of the accounts on one of this account's machines.
fn linked_locked(g: &Inner, user_id: i64) -> Result<Vec<(i64, i64)>> {
    let mut parts: Vec<(String, Vec<String>)> = Vec::new();
    {
        let mut st = g.conn.prepare("SELECT kind, hash FROM hwids WHERE user_id = ?")?;
        let rows = st.query_map([user_id], |r| Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?)))?;
        for row in rows {
            let (kind, value) = row?;
            match parts.iter_mut().find(|(k, _)| *k == kind) {
                Some(p) => p.1.push(value),
                None => parts.push((kind, vec![value])),
            }
        }
    }
    let mut scores: Vec<(i64, i64)> = Vec::new();
    for (kind, values) in &parts {
        let mut seen: Vec<i64> = Vec::new();
        for value in values {
            let users = users_with(g, kind, value)?;
            if users.len() <= HWID_SHARED_MAX {
                for u in users {
                    if u != user_id && !seen.contains(&u) {
                        seen.push(u);
                    }
                }
            }
        }
        for uid in seen {
            // a kind counts once, however many of its hashes match
            match scores.iter_mut().find(|(u, _)| *u == uid) {
                Some(s) => s.1 += weight(kind),
                None => scores.push((uid, weight(kind))),
            }
        }
    }
    scores.retain(|(_, s)| *s >= HWID_MATCH);
    Ok(scores)
}

/// `_hardware_ban_locked`: the hardware ban in force on a machine with these parts:
/// (sanction id, reason, until, banned user's name).
/// A hardware ban hit: (sanction id, reason, until, banned user's name).
type BanHit = (i64, String, Option<f64>, String);

fn hardware_ban_locked(g: &Inner, parts: &Parts, exclude: i64) -> Result<Option<BanHit>> {
    let mut scores = sharing_locked(g, parts, exclude)?;
    scores.sort_by_key(|(_, s)| -s);
    for (uid, score) in scores {
        if score < HWID_MATCH {
            continue;
        }
        let row = g
            .conn
            .query_row(
                "SELECT s.id, s.reason, s.until, u.username FROM sanctions s JOIN users u ON u.id = s.user_id \
                 WHERE s.user_id = ? AND s.kind = 'ban' AND s.hwid != 0 AND s.lifted IS NULL \
                 AND (s.until IS NULL OR s.until > ?) ORDER BY s.id DESC LIMIT 1",
                params![uid, now()],
                |r| Ok((r.get(0)?, r.get(1)?, opt_f64(&db::json(r.get_ref(2)?)), r.get(3)?)),
            )
            .optional()?;
        if row.is_some() {
            return Ok(row);
        }
    }
    Ok(None)
}

fn user_locked(g: &Inner, name: &str) -> Result<(i64, String)> {
    match resolve_locked(g, name)? {
        Some(u) => Ok(u),
        None => api(404, "no such player"),
    }
}

fn lift_locked(g: &Inner, user_id: i64, kind: &str, admin: &str, t: f64) -> Result<usize> {
    Ok(g.conn.execute(
        "UPDATE sanctions SET lifted = ?, lifted_by = ? WHERE user_id = ? AND kind = ? AND lifted IS NULL \
         AND (until IS NULL OR until > ?)",
        params![t, admin, user_id, kind, t],
    )?)
}

fn username_of(g: &Inner, uid: i64) -> Result<Option<String>> {
    Ok(g.conn.query_row("SELECT username FROM users WHERE id = ?", [uid], |r| r.get(0)).optional()?)
}

fn placeholders(n: usize) -> String {
    vec!["?"; n].join(",")
}

impl Moderation {
    pub fn open(accounts: Arc<Accounts>, admins_file: Option<&str>) -> Result<Moderation> {
        accounts.db.lock().tx(|g| Ok(g.conn.execute_batch(SCHEMA)?))?;
        let m = Moderation { accounts, admins: AdminList::new(admins_file), state: Mutex::new((State::default(), f64::INFINITY)), listeners: Mutex::new(Vec::new()) };
        m.refresh()?;
        Ok(m)
    }

    /// `_is_admin_locked`
    fn is_admin_locked(&self, g: &Inner, user_id: i64) -> Result<bool> {
        let id: Option<Option<String>> = g.conn.query_row("SELECT discord_id FROM users WHERE id = ?", [user_id], |r| r.get(0)).optional()?;
        Ok(id.flatten().is_some_and(|id| !id.is_empty() && self.admins.contains(&id)))
    }

    /// Called with the voice-muted account ids after each change (the in-process tunnel).
    pub fn listen(&self, f: impl Fn(HashSet<i64>) + Send + Sync + 'static) {
        self.listeners.lock().unwrap().push(Box::new(f));
    }

    /// Reloads the sanctions in force (after a change, a rename, or one running out).
    pub fn refresh(&self) -> Result<()> {
        let t = now();
        let rows: Vec<(String, i64, String, Option<f64>)> = {
            let g = self.accounts.db.lock();
            let mut st = g.conn.prepare(
                "SELECT s.kind, s.user_id, u.username, s.until FROM sanctions s JOIN users u ON u.id = s.user_id \
                 WHERE s.lifted IS NULL AND (s.until IS NULL OR s.until > ?)",
            )?;
            let rows = st
                .query_map([t], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, opt_f64(&db::json(r.get_ref(3)?)))))?
                .collect::<rusqlite::Result<Vec<_>>>()?;
            rows
        };
        let mut state = State::default();
        let mut next_expiry = f64::INFINITY;
        for (kind, uid, name, until) in rows {
            let list = match kind.as_str() {
                "ban" => Some(&mut state.ban),
                "chat" => Some(&mut state.chat),
                "voice" => Some(&mut state.voice),
                _ => None,
            };
            if let Some(list) = list {
                let lower = py::lower(&name);
                match list.iter_mut().find(|(u, _)| *u == uid) {
                    Some(e) => e.1 = lower,
                    None => list.push((uid, lower)),
                }
            }
            if let Some(u) = until.filter(|u| *u != 0.0) {
                next_expiry = next_expiry.min(u);
            }
        }
        let voice: HashSet<i64> = state.voice.iter().chain(&state.ban).map(|(u, _)| *u).collect();
        *self.state.lock().unwrap() = (state, next_expiry);
        for listener in self.listeners.lock().unwrap().iter() {
            listener(voice.clone());
        }
        Ok(())
    }

    fn current(&self) -> State {
        let expired = now() >= self.state.lock().unwrap().1;
        if expired {
            if let Err(e) = self.refresh() {
                crate::error!("moderation refresh: {e:?}");
            }
        }
        self.state.lock().unwrap().0.clone()
    }

    pub fn banned(&self, user_id: i64) -> bool {
        self.current().has("ban", user_id)
    }

    pub fn chat_muted(&self, user_id: i64) -> bool {
        let st = self.current();
        st.has("chat", user_id) || st.has("ban", user_id)
    }

    pub fn voice_muted_ids(&self) -> Vec<i64> {
        let st = self.current();
        let mut ids: Vec<i64> = st.voice.iter().chain(&st.ban).map(|(u, _)| *u).collect::<HashSet<_>>().into_iter().collect();
        ids.sort();
        ids
    }

    pub fn chat_muted_names(&self) -> Vec<String> {
        let st = self.current();
        let mut names: Vec<String> = st.chat.iter().chain(&st.ban).map(|(_, n)| n.clone()).collect::<HashSet<_>>().into_iter().collect();
        names.sort();
        names
    }

    pub fn banned_names(&self) -> Vec<String> {
        let mut names: Vec<String> = self.current().ban.into_iter().map(|(_, n)| n).collect();
        names.sort();
        names
    }

    /// The error for a chat line from a muted account, else None.
    pub fn chat_refusal(&self, user_id: i64) -> Result<Option<Error>> {
        if !self.chat_muted(user_id) {
            return Ok(None);
        }
        let row = {
            let g = self.accounts.db.lock();
            match active_locked(&g, user_id, "chat")? {
                Some(r) => Some(r),
                None => active_locked(&g, user_id, "ban")?,
            }
        };
        let until = row.as_ref().and_then(|r| opt_f64(&r["until"])).filter(|u| *u != 0.0);
        Ok(Some(Error::Api(
            403,
            match until {
                Some(_) => format!("You are muted in chat until {}.", until_text(until)),
                None => "You are muted in chat.".into(),
            },
        )))
    }

    // -- the machine -------------------------------------------------------------------------
    pub fn record(&self, user_id: i64, parts: &Parts) -> Result<()> {
        if parts.is_empty() {
            return Ok(());
        }
        let t = now();
        self.accounts.db.lock().tx(|g| {
            for (kind, value) in parts {
                g.conn.execute(
                    "INSERT INTO hwids (user_id, kind, hash, first_seen, last_seen) VALUES (?, ?, ?, ?, ?) \
                     ON CONFLICT (user_id, kind, hash) DO UPDATE SET last_seen = excluded.last_seen",
                    params![user_id, kind, value, t, t],
                )?;
            }
            Ok(())
        })
    }

    // -- the gates ---------------------------------------------------------------------------
    /// Before an account is made: refuses a banned machine (and, with --require-hwid, none).
    pub fn check_machine(&self, parts: &Parts, require: bool) -> Result<()> {
        if require && parts.is_empty() {
            return api(403, UPDATE_LAUNCHER);
        }
        if parts.is_empty() {
            return Ok(());
        }
        let hit = hardware_ban_locked(&self.accounts.db.lock(), parts, 0)?;
        if let Some((_, reason, until, source)) = hit {
            info!("moderation: sign-up refused on a machine banned with {source}");
            return api(403, ban_message(&reason, until, "computer"));
        }
        Ok(())
    }

    /// A sign-in or game ticket for an account: records the machine, then refuses a banned
    /// account, or a machine under a hardware ban (banning this account along with it).
    pub fn admit(&self, user_id: i64, parts: &Parts, require: bool) -> Result<()> {
        if require && parts.is_empty() {
            return api(403, UPDATE_LAUNCHER);
        }
        self.record(user_id, parts)?;
        let found = self.accounts.db.lock().tx(|g| {
            if let Some(row) = active_locked(g, user_id, "ban")? {
                return api(403, ban_message(&py::str_of(&row["reason"]), opt_f64(&row["until"]), "account"));
            }
            let hit = if parts.is_empty() { None } else { hardware_ban_locked(g, parts, user_id)? };
            let Some((sid, reason, until, source)) = hit else { return Ok(None) };
            if self.is_admin_locked(g, user_id)? {
                return Ok(None);
            }
            g.conn.execute(
                "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin, linked_to) \
                 VALUES (?, 'ban', 1, ?, ?, ?, 'RinkSide', ?)",
                params![user_id, reason, now(), until, sid],
            )?;
            let name = username_of(g, user_id)?;
            Ok(Some((reason, until, source, name)))
        })?;
        let Some((reason, until, source, name)) = found else { return Ok(()) };
        let name = name.unwrap_or_else(|| user_id.to_string());
        info!("moderation: {name} banned: signed in on a machine banned with {source}");
        crate::events::machine_ban_refused(&self.accounts, user_id, &name, &source);
        self.accounts.end_sessions(user_id)?;
        self.refresh()?;
        api(403, ban_message(&reason, until, "account"))
    }

    // -- the admins' actions -----------------------------------------------------------------
    /// Bans an account (a ban in force is replaced); with `hwid` its machines too, and every
    /// other account seen on them.
    pub fn ban(&self, name: &str, minutes: &Value, why: &Value, hwid: &Value, admin: &str) -> Result<Value> {
        let until = until_of(minutes)?;
        let why = reason(why)?;
        let Some(hwid) = hwid.as_bool() else { return api(400, "hwid must be true or false") };
        let t = now();
        let (uid, username, linked) = self.accounts.db.lock().tx(|g| {
            let (uid, username) = user_locked(g, name)?;
            lift_locked(g, uid, "ban", admin, t)?;
            g.conn.execute(
                "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin) VALUES (?, 'ban', ?, ?, ?, ?, ?)",
                params![uid, hwid as i64, why, t, until, admin],
            )?;
            let sid = g.conn.last_insert_rowid();
            let mut linked: Vec<(i64, String)> = Vec::new();
            if hwid {
                for (other, _) in linked_locked(g, uid)? {
                    if active_locked(g, other, "ban")?.is_some() || self.is_admin_locked(g, other)? {
                        continue; // banned already (that ban stays as it is), or an admin
                    }
                    g.conn.execute(
                        "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin, linked_to) \
                         VALUES (?, 'ban', 1, ?, ?, ?, ?, ?)",
                        params![other, why, t, until, admin, sid],
                    )?;
                    linked.push((other, username_of(g, other)?.unwrap_or_else(|| other.to_string())));
                }
            }
            Ok((uid, username, linked))
        })?;
        self.accounts.end_sessions(uid)?;
        for (other, _) in &linked {
            self.accounts.end_sessions(*other)?;
        }
        self.refresh()?;
        let mut names: Vec<String> = linked.into_iter().map(|(_, n)| n).collect();
        py::sort_lower(&mut names);
        Ok(json!({"username": username, "until": until, "linked": names}))
    }

    /// Lifts an account's ban and the bans that followed from it on other accounts.
    pub fn unban(&self, name: &str, admin: &str) -> Result<Value> {
        let t = now();
        let (username, mut linked) = self.accounts.db.lock().tx(|g| {
            let (uid, username) = user_locked(g, name)?;
            let ids: Vec<i64> = {
                let mut st = g.conn.prepare(
                    "SELECT id FROM sanctions WHERE user_id = ? AND kind = 'ban' AND lifted IS NULL \
                     AND (until IS NULL OR until > ?)",
                )?;
                let ids = st.query_map(params![uid, t], |r| r.get(0))?.collect::<rusqlite::Result<Vec<i64>>>()?;
                ids
            };
            if ids.is_empty() {
                return api(400, format!("{username} is not banned"));
            }
            let marks = placeholders(ids.len());
            let mut args: Vec<SqlValue> = ids.iter().map(|i| SqlValue::from(*i)).collect();
            args.push(t.into());
            let linked: Vec<String> = {
                let mut st = g.conn.prepare(&format!(
                    "SELECT u.username FROM sanctions s JOIN users u ON u.id = s.user_id WHERE s.linked_to IN ({marks}) \
                     AND s.lifted IS NULL AND (s.until IS NULL OR s.until > ?)"
                ))?;
                let names = st.query_map(rusqlite::params_from_iter(args), |r| r.get(0))?.collect::<rusqlite::Result<Vec<String>>>()?;
                names
            };
            let mut args: Vec<SqlValue> = vec![t.into(), admin.to_string().into()];
            args.extend(ids.iter().map(|i| SqlValue::from(*i)));
            g.conn.execute(
                &format!("UPDATE sanctions SET lifted = ?, lifted_by = ? WHERE linked_to IN ({marks}) AND lifted IS NULL"),
                rusqlite::params_from_iter(args),
            )?;
            lift_locked(g, uid, "ban", admin, t)?;
            Ok((username, linked))
        })?;
        self.refresh()?;
        py::sort_lower(&mut linked);
        Ok(json!({"username": username, "linked": linked}))
    }

    fn kinds(chat: &Value, voice: &Value) -> Result<(bool, bool)> {
        match (chat.as_bool(), voice.as_bool()) {
            (Some(c), Some(v)) if c || v => Ok((c, v)),
            _ => api(400, "say chat, voice or both (true / false)"),
        }
    }

    /// Mutes an account's chat, voice or both (a mute of that kind in force is replaced).
    pub fn mute(&self, name: &str, chat: &Value, voice: &Value, minutes: &Value, why: &Value, admin: &str) -> Result<Value> {
        let (chat, voice) = Self::kinds(chat, voice)?;
        let until = until_of(minutes)?;
        let why = reason(why)?;
        let t = now();
        let username = self.accounts.db.lock().tx(|g| {
            let (uid, username) = user_locked(g, name)?;
            for kind in [("chat", chat), ("voice", voice)].into_iter().filter(|k| k.1).map(|k| k.0) {
                lift_locked(g, uid, kind, admin, t)?;
                g.conn.execute(
                    "INSERT INTO sanctions (user_id, kind, reason, created, until, admin) VALUES (?, ?, ?, ?, ?, ?)",
                    params![uid, kind, why, t, until, admin],
                )?;
            }
            Ok(username)
        })?;
        self.refresh()?;
        Ok(json!({"username": username, "chat": chat, "voice": voice, "until": until}))
    }

    pub fn unmute(&self, name: &str, chat: &Value, voice: &Value, admin: &str) -> Result<Value> {
        let (chat, voice) = Self::kinds(chat, voice)?;
        let t = now();
        let (username, lifted) = self.accounts.db.lock().tx(|g| {
            let (uid, username) = user_locked(g, name)?;
            let mut lifted = 0;
            for kind in [("chat", chat), ("voice", voice)].into_iter().filter(|k| k.1).map(|k| k.0) {
                lifted += lift_locked(g, uid, kind, admin, t)?;
            }
            Ok((username, lifted))
        })?;
        if lifted == 0 {
            return api(400, format!("{username} is not muted"));
        }
        self.refresh()?;
        Ok(json!({"username": username, "chat": chat, "voice": voice}))
    }

    // -- what admins see ---------------------------------------------------------------------
    /// One account's sanctions in force, its history and the accounts on its machines.
    pub fn player(&self, name: &str) -> Result<Value> {
        let t = now();
        let (username, rows, linked, names, parts, seen) = {
            let g = self.accounts.db.lock();
            let (uid, username) = user_locked(&g, name)?;
            let rows = {
                let mut st = g.conn.prepare(&format!(
                    "SELECT {} FROM sanctions WHERE user_id = ? ORDER BY id DESC LIMIT 100",
                    SANCTION_COLS.join(", ")
                ))?;
                let rows = st.query_map([uid], sanction_row)?.collect::<rusqlite::Result<Vec<_>>>()?;
                rows
            };
            let linked = linked_locked(&g, uid)?;
            let mut names: HashMap<i64, String> = HashMap::new();
            if !linked.is_empty() {
                let mut st = g.conn.prepare(&format!("SELECT id, username FROM users WHERE id IN ({})", placeholders(linked.len())))?;
                let ids: Vec<SqlValue> = linked.iter().map(|(u, _)| SqlValue::from(*u)).collect();
                for row in st.query_map(rusqlite::params_from_iter(ids), |r| Ok((r.get::<_, i64>(0)?, r.get::<_, String>(1)?)))? {
                    let (u, n) = row?;
                    names.insert(u, n);
                }
            }
            let (parts, seen) = g.conn.query_row(
                "SELECT COUNT(DISTINCT kind || hash), MAX(last_seen) FROM hwids WHERE user_id = ?",
                [uid],
                |r| Ok((db::json(r.get_ref(0)?), db::json(r.get_ref(1)?))),
            )?;
            (username, rows, linked, names, parts, seen)
        };
        let banned_now = self.state.lock().unwrap().0.clone();
        let mut history = Vec::with_capacity(rows.len());
        let mut active: Map<String, Value> = Map::new();
        for k in SANCTION_KINDS {
            active.insert((*k).into(), Value::Null);
        }
        for mut s in rows {
            let is_active = s["lifted"].is_null() && opt_f64(&s["until"]).is_none_or(|u| u > t);
            s.insert("active".into(), json!(is_active));
            let kind = py::str_of(&s["kind"]);
            if is_active && active.get(&kind).is_some_and(Value::is_null) {
                active.insert(kind, Value::Object(s.clone()));
            }
            history.push(Value::Object(s));
        }
        let mut out: Vec<(String, Value)> = linked
            .iter()
            .map(|(u, sc)| {
                let n = names.get(u).cloned().unwrap_or_else(|| u.to_string());
                (n.clone(), json!({"username": n, "score": sc, "banned": banned_now.has("ban", *u)}))
            })
            .collect();
        out.sort_by_key(|(n, _)| py::lower(n));
        Ok(json!({"username": username, "active": active, "history": history,
                  "linked": out.into_iter().map(|(_, v)| v).collect::<Vec<_>>(),
                  "hardware_parts": parts, "hardware_seen": seen}))
    }

    /// lower name -> {"ban", "chat", "voice"} of every account with a sanction in force, in
    /// first-seen order.
    pub fn summary(&self) -> Vec<(String, Map<String, Value>)> {
        let st = self.current();
        let mut out: Vec<(String, Map<String, Value>)> = Vec::new();
        for kind in SANCTION_KINDS {
            for (_, name) in st.kind(kind) {
                let idx = match out.iter().position(|(n, _)| n == name) {
                    Some(i) => i,
                    None => {
                        let mut m = Map::new();
                        for k in SANCTION_KINDS {
                            m.insert((*k).into(), json!(false));
                        }
                        out.push((name.clone(), m));
                        out.len() - 1
                    }
                };
                out[idx].1.insert((*kind).into(), json!(true));
            }
        }
        out
    }
}
