//! Off-host tick logs (plan 7.6 rule 2): each relay writes its tick log into its own
//! directory, `<ticklog.dir>/<uuid>`, and a thread per instance tails it and POSTs whole lines
//! to the match server (`/api/ticklog/<uuid>?offset=N`, tools/matchserver/ticklogs.py).
//! The relay never waits on this: it writes its file and the node only reads it. While the
//! store is down the unshipped part stays in that file, at most `backlog_bytes` of it: older
//! lines are skipped, counted and marked in the stream with a `ship_gap` line.

use crate::auth;
use crate::log::emit;
use crate::node::Node;
use serde_json::{json, Value};
use std::fs::File;
use std::io::{self, BufRead, BufReader, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

pub const CHUNK: usize = 64 * 1024;
const POLL: Duration = Duration::from_millis(500);
const BACKOFF_MAX: Duration = Duration::from_secs(30);
const POST_TIMEOUT: Duration = Duration::from_secs(5);
/// After the relay exits, how long an unreachable store is retried before the log is given up.
const LINGER: Duration = Duration::from_secs(600);

pub enum Post {
    /// 409: the store has less than the offset sent; what it lost is counted and marked.
    Behind(u64),
    /// 400, 403 or 413: retrying cannot help (bad request, key not accepted, match log full).
    Rejected(u16),
    Failed(String),
}

/// One relay's tick log: `pos` is how far the file has been read, `sent` how much the store
/// holds (they differ by the gap lines and skipped bytes).
pub struct Tail {
    dir: PathBuf,
    backlog: u64,
    pos: u64,
    pub sent: u64,
    pending: Option<Vec<u8>>,
    pub dropped: u64,
    /// Set by step when the store refused the log for good.
    pub rejected: Option<u16>,
}

impl Tail {
    pub fn new(dir: PathBuf, backlog: u64) -> Tail {
        Tail { dir, backlog, pos: 0, sent: 0, pending: None, dropped: 0, rejected: None }
    }

    /// The relay names it tick-<game>-<start>-<port>.jsonl; there is one per directory.
    fn file(&self) -> Option<PathBuf> {
        std::fs::read_dir(&self.dir).ok()?.filter_map(Result::ok).map(|e| e.path()).find(|p| {
            p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with("tick-") && n.ends_with(".jsonl"))
        })
    }

    /// Bytes not yet acknowledged: the pending chunk and what is left in the file.
    pub fn unshipped(&self) -> u64 {
        let left = self.file().and_then(|f| f.metadata().ok()).map_or(0, |m| m.len().saturating_sub(self.pos));
        left + self.pending.as_ref().map_or(0, |p| p.len() as u64)
    }

    /// What to send next: the pending chunk, else the next whole lines (None: nothing new).
    fn next(&mut self) -> io::Result<Option<&[u8]>> {
        if self.pending.is_none() {
            let Some(path) = self.file() else { return Ok(None) };
            let mut f = File::open(path)?;
            let len = f.metadata()?.len();
            if len.saturating_sub(self.pos) > self.backlog {
                // Keep the newest `backlog` bytes, from the first line that starts in them.
                let from = len - self.backlog - 1;
                f.seek(SeekFrom::Start(from))?;
                let mut skip = Vec::new();
                BufReader::new(&mut f).read_until(b'\n', &mut skip)?;
                if skip.last() == Some(&b'\n') {
                    let start = from + skip.len() as u64;
                    self.dropped += start - self.pos;
                    let uuid = self.dir.file_name().and_then(|n| n.to_str());
                    emit("warn", "ticklog_gap", json!({"uuid": uuid, "dropped": start - self.pos}));
                    self.pending = Some(format!("{{\"k\":\"ship_gap\",\"dropped\":{}}}\n", start - self.pos).into_bytes());
                    self.pos = start;
                    return Ok(self.pending.as_deref());
                }
            }
            f.seek(SeekFrom::Start(self.pos))?;
            let mut buf = Vec::with_capacity(CHUNK);
            f.take(CHUNK as u64).read_to_end(&mut buf)?;
            // Whole lines only; a line longer than a chunk goes in pieces rather than never.
            match buf.iter().rposition(|&b| b == b'\n') {
                Some(i) => buf.truncate(i + 1),
                None if buf.len() < CHUNK => buf.clear(),
                None => {}
            }
            if buf.is_empty() {
                return Ok(None);
            }
            self.pos += buf.len() as u64;
            self.pending = Some(buf);
        }
        Ok(self.pending.as_deref())
    }

    /// Sends everything there is. Ok once caught up; Err when the store must be retried later.
    pub fn step(&mut self, mut post: impl FnMut(u64, &[u8]) -> Result<u64, Post>) -> Result<(), String> {
        loop {
            let sent = self.sent;
            let Some(chunk) = self.next().map_err(|e| e.to_string())? else { return Ok(()) };
            match post(sent, chunk) {
                Ok(size) => {
                    self.sent = size;
                    self.pending = None;
                }
                Err(Post::Behind(size)) => {
                    // The store lost bytes it had acknowledged: count them, and mark the gap.
                    let lost = self.sent.saturating_sub(size);
                    self.sent = size;
                    if lost > 0 {
                        self.dropped += lost;
                        let uuid = self.dir.file_name().and_then(|n| n.to_str());
                        emit("warn", "ticklog_gap", json!({"uuid": uuid, "dropped": lost}));
                        let mut p = format!("{{\"k\":\"ship_gap\",\"dropped\":{lost}}}\n").into_bytes();
                        p.extend(self.pending.take().unwrap_or_default());
                        self.pending = Some(p);
                    }
                    return Err(format!("store holds {size} bytes; resending from there"));
                }
                Err(Post::Rejected(code)) => {
                    self.rejected = Some(code);
                    return Err(format!("store answered {code}"));
                }
                Err(Post::Failed(e)) => return Err(e),
            }
        }
    }
}

/// Ships `dir` until the relay has ended and its log is in the store, then deletes it.
/// The caller has already counted this shipper in `node.shippers`.
pub fn start(node: Arc<Node>, uuid: String, dir: PathBuf) {
    thread::spawn(move || {
        let (level, event, fields) = run(&node, &uuid, &dir);
        let _ = std::fs::remove_dir_all(&dir);
        emit(level, event, fields);
        node.shippers.fetch_sub(1, Ordering::SeqCst);
    });
}

/// The outcome as an event: shipped, or given up.
fn run(node: &Node, uuid: &str, dir: &Path) -> (&'static str, &'static str, Value) {
    let (Some(cfg), Some(link), Some(key)) = (&node.cfg.ticklog, &node.cfg.link, &node.key) else {
        unreachable!("config: ticklog needs link, and the key is read with it")
    };
    let url = format!("{}/api/ticklog/{uuid}", cfg.url.trim_end_matches('/'));
    let mut tail = Tail::new(dir.to_path_buf(), cfg.backlog_bytes);
    let (mut wait, mut failing, mut ended) = (POLL, false, None::<Instant>);
    loop {
        // Read before the file: a relay seen exited has written all it will.
        let exited = !node.running(uuid);
        let result = tail.step(|offset, body| post(&url, &link.node_id, key, uuid, offset, body));
        if let Some(code) = tail.rejected {
            let unshipped = tail.unshipped();
            return ("error", "ticklog_rejected", json!({"uuid": uuid, "code": code, "bytes": tail.sent, "unshipped": unshipped, "dropped": tail.dropped + unshipped}));
        }
        match result {
            Ok(()) if exited => {
                return ("info", "ticklog_shipped", json!({"uuid": uuid, "bytes": tail.sent, "dropped": tail.dropped}));
            }
            Ok(()) => {
                if failing {
                    emit("info", "ticklog_store_up", json!({"uuid": uuid}));
                }
                (wait, failing) = (POLL, false);
            }
            Err(e) => {
                if !failing {
                    emit("warn", "ticklog_store_down", json!({"uuid": uuid, "error": e}));
                }
                failing = true;
                wait = (wait * 2).min(BACKOFF_MAX);
            }
        }
        if exited && ended.get_or_insert_with(Instant::now).elapsed() > LINGER {
            let unshipped = tail.unshipped();
            return ("warn", "ticklog_dropped", json!({"uuid": uuid, "bytes": tail.sent, "unshipped": unshipped, "dropped": tail.dropped + unshipped}));
        }
        thread::sleep(wait);
    }
}

fn post(url: &str, node_id: &str, key: &[u8], uuid: &str, offset: u64, body: &[u8]) -> Result<u64, Post> {
    let size = |r: ureq::Response| r.into_json::<Value>().ok().and_then(|v| v["size"].as_u64());
    let resp = ureq::post(&format!("{url}?offset={offset}"))
        .timeout(POST_TIMEOUT)
        .set("X-Node", node_id)
        .set("X-Node-Mac", &auth::ticklog_mac(key, uuid, offset, body))
        .set("Content-Type", "application/x-ndjson")
        .send_bytes(body);
    match resp {
        Ok(r) => size(r).ok_or_else(|| Post::Failed("no size in the answer".into())),
        Err(ureq::Error::Status(409, r)) => size(r).map(Post::Behind).map_or_else(|| Err(Post::Failed("409 without a size".into())), Err),
        Err(ureq::Error::Status(code @ (400 | 403 | 413), _)) => Err(Post::Rejected(code)),
        Err(e) => Err(Post::Failed(e.to_string())),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;

    /// The match server's append rule (ticklogs.py), or a store that is down.
    struct Store {
        data: Vec<u8>,
        up: bool,
        posts: usize,
    }

    impl Store {
        fn post(&mut self, offset: u64, body: &[u8]) -> Result<u64, Post> {
            self.posts += 1;
            if !self.up {
                return Err(Post::Failed("connection refused".into()));
            }
            let size = self.data.len() as u64;
            if offset > size {
                return Err(Post::Behind(size));
            }
            self.data.extend_from_slice(&body[(size - offset) as usize..]);
            Ok(self.data.len() as u64)
        }
    }

    fn setup(name: &str) -> (PathBuf, File) {
        let dir = std::env::temp_dir().join(format!("rinkside-ship-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let f = File::create(dir.join("tick-0-20261104-120000-17600.jsonl")).unwrap();
        (dir, f)
    }

    #[test]
    fn ships_whole_lines_as_they_are_written() {
        let (dir, mut f) = setup("lines");
        let mut tail = Tail::new(dir.clone(), 1 << 20);
        let mut store = Store { data: Vec::new(), up: true, posts: 0 };
        f.write_all(b"{\"k\":\"setup\"}\n{\"k\":\"ti").unwrap();
        tail.step(|o, b| store.post(o, b)).unwrap();
        assert_eq!(store.data, b"{\"k\":\"setup\"}\n", "a half-written line waits");
        f.write_all(b"ck\"}\n").unwrap();
        tail.step(|o, b| store.post(o, b)).unwrap();
        assert_eq!(store.data, b"{\"k\":\"setup\"}\n{\"k\":\"tick\"}\n");
        let posts = store.posts;
        tail.step(|o, b| store.post(o, b)).unwrap();
        assert_eq!(store.posts, posts, "nothing new: no post");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn store_down_then_up_loses_nothing() {
        let (dir, mut f) = setup("down");
        let mut tail = Tail::new(dir.clone(), 1 << 20);
        let mut store = Store { data: Vec::new(), up: false, posts: 0 };
        let mut lines = Vec::new();
        for n in 0..3000 {
            let line = format!("{{\"k\":\"tick\",\"n\":{n}}}\n");
            f.write_all(line.as_bytes()).unwrap();
            lines.extend_from_slice(line.as_bytes());
            if n % 1000 == 0 {
                assert!(tail.step(|o, b| store.post(o, b)).is_err());
            }
        }
        assert!(store.data.is_empty());
        store.up = true;
        tail.step(|o, b| store.post(o, b)).unwrap();
        assert_eq!(store.data, lines);
        assert_eq!((tail.sent, tail.dropped, tail.unshipped()), (lines.len() as u64, 0, 0));
        assert!(store.posts > 4, "more than one chunk: {}", store.posts);
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn backlog_is_bounded_and_drops_are_counted() {
        let (dir, mut f) = setup("backlog");
        let backlog = CHUNK as u64;
        let mut tail = Tail::new(dir.clone(), backlog);
        let mut store = Store { data: Vec::new(), up: true, posts: 0 };
        f.write_all(b"{\"k\":\"setup\"}\n").unwrap();
        tail.step(|o, b| store.post(o, b)).unwrap();
        store.up = false;
        let mut written = 0u64;
        for n in 0..20000 {
            let line = format!("{{\"k\":\"tick\",\"n\":{n}}}\n");
            f.write_all(line.as_bytes()).unwrap();
            written += line.len() as u64;
        }
        assert!(written > 4 * backlog);
        assert!(tail.step(|o, b| store.post(o, b)).is_err());
        store.up = true;
        tail.step(|o, b| store.post(o, b)).unwrap();
        let text = String::from_utf8(store.data.clone()).unwrap();
        let mut lines = text.lines();
        assert_eq!(lines.next(), Some("{\"k\":\"setup\"}"));
        let gap: Value = serde_json::from_str(lines.next().unwrap()).unwrap();
        assert_eq!((gap["k"].as_str(), gap["dropped"].as_u64()), (Some("ship_gap"), Some(tail.dropped)));
        let kept: Vec<&str> = lines.collect();
        let kept_bytes: u64 = kept.iter().map(|l| l.len() as u64 + 1).sum();
        assert!(kept_bytes <= backlog, "kept {kept_bytes} of a {backlog} backlog");
        assert_eq!(tail.dropped + kept_bytes, written, "every byte is shipped or counted");
        assert_eq!(kept.last(), Some(&"{\"k\":\"tick\",\"n\":19999}"));
        assert!(kept.iter().all(|l| serde_json::from_str::<Value>(l).is_ok()), "whole lines only");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn store_behind_resends_from_its_size() {
        let (dir, mut f) = setup("behind");
        let mut tail = Tail::new(dir.clone(), 1 << 20);
        let mut store = Store { data: Vec::new(), up: true, posts: 0 };
        f.write_all(b"a\n").unwrap();
        tail.step(|o, b| store.post(o, b)).unwrap();
        store.data.clear(); // the store lost the file (retention, or a restore)
        f.write_all(b"b\n").unwrap();
        assert!(tail.step(|o, b| store.post(o, b)).is_err());
        tail.step(|o, b| store.post(o, b)).unwrap();
        assert_eq!(store.data, b"{\"k\":\"ship_gap\",\"dropped\":2}\nb\n");
        assert_eq!(tail.dropped, 2);
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_refusal_is_final_and_counted() {
        let (dir, mut f) = setup("rejected");
        let mut tail = Tail::new(dir.clone(), 1 << 20);
        f.write_all(b"a\n").unwrap();
        assert!(tail.step(|_, _| Err(Post::Rejected(403))).is_err());
        assert_eq!((tail.rejected, tail.unshipped()), (Some(403), 2));
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn no_log_file_is_nothing_to_ship() {
        let dir = std::env::temp_dir().join(format!("rinkside-ship-{}-none", std::process::id()));
        let mut tail = Tail::new(dir, 1 << 20);
        assert!(tail.step(|_, _| panic!("no post")).is_ok());
    }
}
