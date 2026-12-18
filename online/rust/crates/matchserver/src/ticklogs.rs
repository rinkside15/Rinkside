//! ticklogs.py (`TickLogs`, `--node-keys`): relay tick logs shipped off the game hosts.
//!
//! rinkside-node POSTs each managed relay's tick log as it is written:
//! POST /api/ticklog/<uuid>?offset=N, a body of whole JSON lines, appended to <dir>/<uuid>.jsonl.
//! Each POST carries X-Node and X-Node-Mac: hex HMAC-SHA256(node key, "rinkside-ticklog-v1" |
//! uuid | offset as 8 bytes big-endian | body), under the key Blaze's NodeKeysFile holds for that
//! node. Bytes already stored at `offset` are acknowledged and not written again; an offset past
//! the end gets 409 with the size. Files older than `days` go hourly; the folder is capped at
//! `max_total` bytes, oldest other files first, else 507.

use hmac::{Hmac, Mac};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::UNIX_EPOCH;

const MAX_CHUNK: usize = 64 * 1024;
const MAX_FILE: u64 = 64 * 1024 * 1024; // a match's log is 1.5-9 MB; past this it is refused

/// Blaze's NodeKeysFile: "<node id> <64 hex key>" per line; blank lines and # comments skipped.
/// The error never echoes the line: it holds a key.
fn parse_keys(text: &str) -> Result<HashMap<String, Vec<u8>>, String> {
    let mut keys = HashMap::new();
    for (n, raw) in text.lines().enumerate() {
        let line = crate::py::strip(raw);
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let parts: Vec<&str> = line.split_whitespace().collect();
        let key = (parts.len() == 2 && parts[1].len() == 64)
            .then(|| (0..32).map(|i| u8::from_str_radix(parts[1].get(i * 2..i * 2 + 2)?, 16).ok()).collect::<Option<Vec<u8>>>())
            .flatten();
        match key {
            Some(k) => {
                keys.insert(parts[0].to_string(), k);
            }
            None => return Err(format!("node keys line {}: expected <node id> <64 hex characters>", n + 1)),
        }
    }
    Ok(keys)
}

fn mac(key: &[u8], uuid: &str, offset: u64, body: &[u8]) -> String {
    let mut m = Hmac::<sha2::Sha256>::new_from_slice(key).expect("any key length");
    m.update(b"rinkside-ticklog-v1");
    m.update(uuid.as_bytes());
    m.update(&offset.to_be_bytes());
    m.update(body);
    m.finalize().into_bytes().iter().map(|b| format!("{b:02x}")).collect()
}

/// UUID_RE: a lowercase GUID, nothing else (it is the file name).
fn uuid_ok(u: &str) -> bool {
    let b = u.as_bytes();
    b.len() == 36
        && b.iter().enumerate().all(|(i, c)| if [8, 13, 18, 23].contains(&i) { *c == b'-' } else { matches!(c, b'0'..=b'9' | b'a'..=b'f') })
}

fn mtime(m: &std::fs::Metadata) -> f64 {
    m.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map(|d| d.as_secs_f64()).unwrap_or(0.0)
}

struct State {
    pruned: f64,
    /// the folder's bytes as last counted plus what was written since
    total: Option<u64>,
}

pub struct TickLogs {
    folder: PathBuf,
    keys: HashMap<String, Vec<u8>>,
    days: i64,
    max_total: u64,
    // ponytail: one lock for every match, as Python; per-match locks if many hosts post at once.
    st: Mutex<State>,
}

impl TickLogs {
    /// Err (the server won't start) when the keys file can't be read or has a bad line.
    pub fn open(folder: PathBuf, keys_file: &str, days: i64, max_total: u64) -> Result<TickLogs, String> {
        let text = std::fs::read_to_string(keys_file).map_err(|e| format!("can't read {keys_file}: {e}"))?;
        let keys = parse_keys(&text)?;
        Ok(TickLogs { folder, keys, days, max_total, st: Mutex::new(State { pruned: 0.0, total: None }) })
    }

    pub fn max_chunk(&self) -> usize {
        MAX_CHUNK
    }

    /// (HTTP status, answer) for one POST; `offset` -1 when it wasn't digits.
    pub fn append(&self, node: &str, given_mac: &str, uuid: &str, offset: i64, body: &[u8]) -> (u16, Value) {
        let now = crate::py::now();
        if !uuid_ok(uuid) || offset < 0 {
            return (400, json!({"error": "bad uuid or offset"}));
        }
        let offset = offset as u64;
        // hmac.compare_digest
        let same = |a: &[u8], b: &[u8]| a.len() == b.len() && a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0;
        let good = self.keys.get(node).is_some_and(|k| same(given_mac.as_bytes(), mac(k, uuid, offset, body).as_bytes()));
        if !good {
            return (403, json!({"error": "bad node MAC"}));
        }
        if body.len() > MAX_CHUNK {
            return (413, json!({"error": "chunk too large"}));
        }
        let path = self.folder.join(format!("{uuid}.jsonl"));
        let mut st = self.st.lock().unwrap();
        self.prune(&mut st, now);
        let mut size = std::fs::metadata(&path).map(|m| m.len()).unwrap_or(0);
        if offset > size {
            return (409, json!({"size": size}));
        }
        let tail = body.get((size - offset) as usize..).unwrap_or(&[]);
        if size + tail.len() as u64 > MAX_FILE {
            return (413, json!({"error": "match log too large", "size": size}));
        }
        if tail.is_empty() {
            return (200, json!({"size": size}));
        }
        if !self.room(&mut st, &path, tail.len() as u64) {
            return (507, json!({"error": "tick log store full", "size": size}));
        }
        let wrote = std::fs::create_dir_all(&self.folder)
            .and_then(|_| std::fs::OpenOptions::new().create(true).append(true).open(&path))
            .and_then(|mut f| f.write_all(tail));
        if let Err(e) = wrote {
            crate::error!("ticklog {uuid}: {e}");
            return (500, json!({"error": "internal error"}));
        }
        size += tail.len() as u64;
        if let Some(t) = st.total.as_mut() {
            *t += tail.len() as u64;
        }
        (200, json!({"size": size}))
    }

    /// The folder's *.jsonl files (glob skips dot files): (mtime, size, path).
    fn files(&self) -> Vec<(f64, u64, PathBuf)> {
        let mut out = Vec::new();
        for e in std::fs::read_dir(&self.folder).into_iter().flatten().flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if name.starts_with('.') || !name.ends_with(".jsonl") {
                continue;
            }
            if let Ok(m) = e.metadata() {
                if m.is_file() {
                    out.push((mtime(&m), m.len(), e.path()));
                }
            }
        }
        out
    }

    /// True if `need` more bytes fit under max_total, deleting the oldest other files to make
    /// room. The folder is listed only when the running count says it may be full (or isn't known).
    fn room(&self, st: &mut State, keep: &std::path::Path, need: u64) -> bool {
        if st.total.is_some_and(|t| t + need <= self.max_total) {
            return true;
        }
        let mut files = self.files();
        let mut total: u64 = files.iter().map(|f| f.1).sum::<u64>() + need;
        files.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal).then(a.1.cmp(&b.1)).then(a.2.cmp(&b.2)));
        for (_, size, f) in files {
            if total <= self.max_total {
                break;
            }
            if f.file_name() != keep.file_name() && std::fs::remove_file(&f).is_ok() {
                total -= size;
            }
        }
        st.total = Some(total - need);
        total <= self.max_total
    }

    /// Hourly: deletes the files of matches last written over `days` days ago.
    fn prune(&self, st: &mut State, now: f64) {
        if now - st.pruned < 3600.0 {
            return;
        }
        st.pruned = now;
        st.total = None; // counted again at the next write
        for (at, _, f) in self.files() {
            if at < now - self.days as f64 * 86400.0 {
                let _ = std::fs::remove_file(f);
            }
        }
    }
}
