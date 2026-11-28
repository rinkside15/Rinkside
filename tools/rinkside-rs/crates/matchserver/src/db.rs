//! The one SQLite connection and the one lock every table shares (Python's `Accounts._db` and
//! `_lock`, reused by Friends, Records and AdminDashboard). The in-memory state Python keeps
//! under that lock (the sign-in cache, renamed accounts' XUID names) lives beside it.

use crate::error::Result;
use rusqlite::types::ValueRef;
use rusqlite::Connection;
use serde_json::Value;
use std::collections::HashMap;
use std::sync::{Mutex, MutexGuard};

pub struct Inner {
    pub conn: Connection,
    /// token hash -> (user id, username, session expiry, cached at)
    pub auth_cache: HashMap<[u8; 32], (i64, String, f64, f64)>,
    /// renamed accounts: lower-cased username -> the name their XUID is built from
    pub id_names: HashMap<String, String>,
    /// XUID -> account id (an XUID is 32 bits of a name's hash: names collide)
    pub xuids: HashMap<u64, i64>,
}

pub struct Db(Mutex<Inner>);

impl Db {
    pub fn open(path: &str) -> Result<Db> {
        let conn = Connection::open(path)?;
        // sqlite3.connect's default timeout: 5 s waiting on another process's write.
        conn.busy_timeout(std::time::Duration::from_secs(5))?;
        Ok(Db(Mutex::new(Inner { conn, auth_cache: HashMap::new(), id_names: HashMap::new(), xuids: HashMap::new() })))
    }

    pub fn lock(&self) -> MutexGuard<'_, Inner> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }
}

impl Inner {
    /// `with self._db:`: committed when `f` succeeds, rolled back when it fails.
    pub fn tx<T>(&mut self, f: impl FnOnce(&mut Inner) -> Result<T>) -> Result<T> {
        self.conn.execute_batch("BEGIN")?;
        match f(self) {
            Ok(v) => {
                self.conn.execute_batch("COMMIT")?;
                Ok(v)
            }
            Err(e) => {
                let _ = self.conn.execute_batch("ROLLBACK");
                Err(e)
            }
        }
    }

    /// `{r[1] for r in PRAGMA table_info(t)}`
    pub fn columns(&self, table: &str) -> Result<Vec<String>> {
        let mut st = self.conn.prepare(&format!("PRAGMA table_info({table})"))?;
        let cols = st.query_map([], |r| r.get::<_, String>(1))?.collect::<rusqlite::Result<Vec<_>>>()?;
        Ok(cols)
    }
}

/// A column as Python's sqlite3 hands it over (INTEGER -> int, REAL -> float, NULL -> None).
pub fn json(v: ValueRef<'_>) -> Value {
    match v {
        ValueRef::Null => Value::Null,
        ValueRef::Integer(i) => Value::from(i),
        ValueRef::Real(f) => Value::from(f),
        ValueRef::Text(t) => Value::from(String::from_utf8_lossy(t).into_owned()),
        ValueRef::Blob(b) => Value::from(String::from_utf8_lossy(b).into_owned()),
    }
}

/// `dict(zip(keys, row))`
pub fn row_map(row: &rusqlite::Row<'_>, keys: &[&str]) -> rusqlite::Result<serde_json::Map<String, Value>> {
    let mut m = serde_json::Map::with_capacity(keys.len() + 4);
    for (i, k) in keys.iter().enumerate() {
        m.insert((*k).to_string(), json(row.get_ref(i)?));
    }
    Ok(m)
}

/// A float from a column that may hold an int (Python would add them as numbers).
pub fn num(v: ValueRef<'_>) -> f64 {
    match v {
        ValueRef::Integer(i) => i as f64,
        ValueRef::Real(f) => f,
        _ => 0.0,
    }
}
