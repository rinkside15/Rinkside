//! Seam: ticklogs.py (`TickLogs`, `--node-keys`). Until ported `open` returns None, so
//! `POST /api/ticklog/<uuid>` doesn't match, as in Python without `--node-keys`.
//!
//! Port contract: `max_chunk()` (64 KB) and
//! `append(node, mac, uuid, offset (-1 when not digits), body) -> (status, answer)` with the
//! 400/403/409/413/507 answers of ticklogs.py; keys from `parse_keys(NodeKeysFile lines)`.
#![allow(dead_code)]

use serde_json::Value;
use std::path::PathBuf;

pub struct TickLogs {
    folder: PathBuf,
}

impl TickLogs {
    pub fn open(folder: PathBuf, _keys_file: &str, _days: i64, _max_bytes: u64) -> Option<TickLogs> {
        let _ = TickLogs { folder };
        None
    }

    pub fn max_chunk(&self) -> usize {
        64 * 1024
    }

    pub fn append(&self, _node: &str, _mac: &str, _uuid: &str, _offset: i64, _body: &[u8]) -> (u16, Value) {
        (404, serde_json::json!({"error": "not found"}))
    }
}
