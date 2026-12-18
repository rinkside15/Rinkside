//! Friends: an accepted friendship is two rows (a->b, b->a), a request one pending row
//! (matchserver.py `class Friends`). Also the XUID -> account map the tunnel and Blaze use.

use crate::accounts::{xuid_for, Accounts};
use crate::db::Inner;
use crate::error::{api, Result};
use crate::py::now;
use rusqlite::{params, OptionalExtension};
use std::collections::HashMap;
use std::sync::{Arc, Mutex};

pub const MAX_FRIENDS: i64 = 100;

const SCHEMA: &str = "
                CREATE TABLE IF NOT EXISTS friends (
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    friend_id INTEGER NOT NULL REFERENCES users(id),
                    accepted INTEGER NOT NULL DEFAULT 0,
                    created REAL NOT NULL,
                    PRIMARY KEY (user_id, friend_id)
                );
                ";

pub struct Listing {
    pub friends: Vec<String>,
    pub incoming: Vec<String>,
    pub outgoing: Vec<String>,
}

pub struct Friends {
    pub accounts: Arc<Accounts>,
    /// (xuid -> (user id, username), built at)
    by_xuid: Mutex<(HashMap<u64, (i64, String)>, f64)>,
}

fn id_of(g: &Inner, username: &str) -> Result<i64> {
    let row: Option<i64> =
        g.conn.query_row("SELECT id, username FROM users WHERE username = ?", [username], |r| r.get(0)).optional()?;
    match row {
        Some(id) => Ok(id),
        None => api(404, "no player with that name"),
    }
}

fn names(g: &Inner, sql: &str, user_id: i64) -> Result<Vec<String>> {
    let mut st = g.conn.prepare_cached(sql)?;
    let v = st.query_map([user_id], |r| r.get(0))?.collect::<rusqlite::Result<Vec<String>>>()?;
    Ok(v)
}

impl Friends {
    pub fn open(accounts: Arc<Accounts>) -> Result<Friends> {
        accounts.db.lock().tx(|g| Ok(g.conn.execute_batch(SCHEMA)?))?;
        Ok(Friends { accounts, by_xuid: Mutex::new((HashMap::new(), 0.0)) })
    }

    pub fn request(&self, user_id: i64, username: &str) -> Result<&'static str> {
        self.accounts.db.lock().tx(|g| {
            let other = id_of(g, username)?;
            if other == user_id {
                return api(400, "that's you");
            }
            let accepted = |g: &Inner, a: i64, b: i64| -> Result<Option<i64>> {
                Ok(g.conn
                    .query_row("SELECT accepted FROM friends WHERE user_id = ? AND friend_id = ?", [a, b], |r| r.get(0))
                    .optional()?)
            };
            if accepted(g, user_id, other)?.is_some_and(|a| a != 0) {
                return Ok("friends");
            }
            let count: i64 = g.conn.query_row(
                "SELECT COUNT(*) FROM friends WHERE user_id = ? AND accepted = 1",
                [user_id],
                |r| r.get(0),
            )?;
            if count >= MAX_FRIENDS {
                return api(400, format!("you already have {MAX_FRIENDS} friends"));
            }
            let now = now();
            if accepted(g, other, user_id)?.is_some() {
                // they asked first: this accepts
                g.conn.execute("UPDATE friends SET accepted = 1 WHERE user_id = ? AND friend_id = ?", [other, user_id])?;
                g.conn.execute("INSERT OR REPLACE INTO friends VALUES (?, ?, 1, ?)", params![user_id, other, now])?;
                return Ok("friends");
            }
            g.conn.execute("INSERT OR IGNORE INTO friends VALUES (?, ?, 0, ?)", params![user_id, other, now])?;
            Ok("requested")
        })
    }

    pub fn remove(&self, user_id: i64, username: &str) -> Result<()> {
        self.accounts.db.lock().tx(|g| {
            let other = id_of(g, username)?;
            g.conn.execute(
                "DELETE FROM friends WHERE (user_id = ? AND friend_id = ?) OR (user_id = ? AND friend_id = ?)",
                [user_id, other, other, user_id],
            )?;
            Ok(())
        })
    }

    pub fn listing(&self, user_id: i64) -> Result<Listing> {
        let g = self.accounts.db.lock();
        Ok(Listing {
            friends: names(
                &g,
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.friend_id \
                 WHERE f.user_id = ? AND f.accepted = 1 ORDER BY u.username COLLATE NOCASE",
                user_id,
            )?,
            incoming: names(
                &g,
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.user_id \
                 WHERE f.friend_id = ? AND f.accepted = 0 ORDER BY f.created",
                user_id,
            )?,
            outgoing: names(
                &g,
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.friend_id \
                 WHERE f.user_id = ? AND f.accepted = 0 ORDER BY f.created",
                user_id,
            )?,
        })
    }

    /// The account a game's XUID belongs to (XUIDs are derived from names); the map is built
    /// again on a miss at most every 5 s.
    pub fn user_for_xuid(&self, xuid: u64) -> Result<Option<(i64, String)>> {
        let mut cache = self.by_xuid.lock().unwrap();
        if let Some(hit) = cache.0.get(&xuid) {
            return Ok(Some(hit.clone()));
        }
        if now() - cache.1 > 5.0 {
            let rows: Vec<(i64, String, Option<String>)> = {
                let g = self.accounts.db.lock();
                let mut st = g.conn.prepare("SELECT id, username, id_name FROM users")?;
                let v = st.query_map([], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)))?.collect::<rusqlite::Result<Vec<_>>>()?;
                v
            };
            cache.0 = rows
                .into_iter()
                .map(|(uid, name, id_name)| {
                    let x = xuid_for(id_name.as_deref().filter(|s| !s.is_empty()).unwrap_or(&name));
                    (x, (uid, name))
                })
                .collect();
            cache.1 = now();
            return Ok(cache.0.get(&xuid).cloned());
        }
        Ok(None)
    }

    /// After a username change: the XUID map holds names, so it's built again.
    pub fn forget_names(&self) {
        *self.by_xuid.lock().unwrap() = (HashMap::new(), 0.0);
    }

    pub fn are_friends(&self, a: i64, b: i64) -> Result<bool> {
        let g = self.accounts.db.lock();
        Ok(g.conn
            .query_row("SELECT 1 FROM friends WHERE user_id = ? AND friend_id = ? AND accepted = 1", [a, b], |_| Ok(()))
            .optional()?
            .is_some())
    }
}
