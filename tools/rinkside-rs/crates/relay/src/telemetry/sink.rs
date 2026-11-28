//! TelemetrySink.cs and TelemetryUploader.cs: NDJSON lines for the match server's
//! /api/server/telemetry. Off unless the test-only NHL_DEDICATED_TELEMETRY_URL turns it on (a
//! relay process has nobody else to send them; under Blaze the forwarder did). Never blocks, never
//! grows past MAX_QUEUED; when the match server can't be reached what was queued is dropped.

use crate::json;
use crate::log::Level;
use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicI64, Ordering};
use std::sync::{Condvar, Mutex};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const MAX_QUEUED: usize = 20000;
pub const MAX_BATCH_BYTES: usize = 256 * 1024;

pub static ENABLED: AtomicBool = AtomicBool::new(false);
static LINES: Mutex<VecDeque<String>> = Mutex::new(VecDeque::new());
static DROPPED: AtomicI64 = AtomicI64::new(0);
static WAKE: (Mutex<bool>, Condvar) = (Mutex::new(false), Condvar::new());

pub fn enabled() -> bool {
    ENABLED.load(Ordering::Relaxed)
}

pub fn post(line: String) {
    if !enabled() {
        return;
    }
    let mut q = LINES.lock().unwrap();
    if q.len() >= MAX_QUEUED {
        DROPPED.fetch_add(1, Ordering::Relaxed);
    } else {
        q.push_back(line);
    }
}

pub fn wake_sender() {
    *WAKE.0.lock().unwrap() = true;
    WAKE.1.notify_all();
}

/// A field value; None fields are left out of the line.
pub enum V {
    I(i64),
    F(f64),
    S(String),
    /// Already JSON (a detail object).
    Raw(String),
}

/// The contract's common fields first, then `fields` in order, nulls left out.
pub fn line(src: &str, game: u64, kind: &str, fields: Vec<(&str, Option<V>)>) -> String {
    let ts = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_millis() as i64;
    let mut o = json::Obj::new().int("v", 1).str("src", src).int("game", game).int("ts", ts).str("kind", kind);
    for (k, v) in fields {
        o = match v {
            None => o,
            Some(V::I(i)) => o.int(k, i),
            Some(V::F(f)) => o.f(k, f),
            Some(V::S(s)) => o.str(k, &s),
            Some(V::Raw(r)) => o.raw(k, &r),
        };
    }
    o.done()
}

fn take_batch() -> Option<String> {
    let mut q = LINES.lock().unwrap();
    let mut body = String::new();
    while let Some(line) = q.front() {
        let size = line.len() + 1;
        if size > MAX_BATCH_BYTES {
            q.pop_front();
            DROPPED.fetch_add(1, Ordering::Relaxed);
            continue;
        }
        if body.len() + size > MAX_BATCH_BYTES {
            break;
        }
        body.push_str(line);
        body.push('\n');
        q.pop_front();
    }
    (!body.is_empty()).then_some(body)
}

fn drop_queued() {
    let mut q = LINES.lock().unwrap();
    DROPPED.fetch_add(q.len() as i64, Ordering::Relaxed);
    q.clear();
}

pub struct Uploader {
    url: String,
    key: String,
    agent: ureq::Agent,
    failing: bool,
}

impl Uploader {
    /// Test only: posts to `<base>/api/server/telemetry`, every 10 s or when woken.
    pub fn start(base: &str, key: String) -> (thread::JoinHandle<()>, &'static AtomicBool) {
        static END: AtomicBool = AtomicBool::new(false);
        ENABLED.store(true, Ordering::SeqCst);
        let mut u = Uploader {
            url: format!("{}/api/server/telemetry", base.trim_end_matches('/')),
            key,
            agent: ureq::AgentBuilder::new().timeout(Duration::from_secs(2)).build(),
            failing: false,
        };
        let h = thread::Builder::new().name("Telemetry".into()).spawn(move || {
            while !END.load(Ordering::SeqCst) {
                let mut woken = WAKE.0.lock().unwrap();
                if !*woken {
                    woken = WAKE.1.wait_timeout(woken, Duration::from_secs(10)).unwrap().0;
                }
                *woken = false;
                drop(woken);
                u.flush();
            }
            u.flush();
        }).unwrap();
        (h, &END)
    }

    /// Ends the loop, which flushes once more.
    pub fn end(handle: thread::JoinHandle<()>, end: &AtomicBool) {
        end.store(true, Ordering::SeqCst);
        wake_sender();
        let deadline = std::time::Instant::now() + Duration::from_secs(2);
        while !handle.is_finished() && std::time::Instant::now() < deadline {
            thread::sleep(Duration::from_millis(10));
        }
    }

    fn flush(&mut self) {
        while let Some(body) = take_batch() {
            if self.send(&body) {
                continue;
            }
            DROPPED.fetch_add(body.matches('\n').count() as i64, Ordering::Relaxed);
            drop_queued();
            break;
        }
    }

    fn send(&mut self, body: &str) -> bool {
        let r = self.agent.post(&self.url).set("X-Server-Key", &self.key).set("Content-Type", "application/x-ndjson; charset=utf-8").send_string(body);
        match r {
            Ok(resp) => {
                if self.failing {
                    crate::log!(Level::Info, "telemetry: the match server answers again ({} lines dropped so far)", DROPPED.load(Ordering::Relaxed));
                }
                self.failing = false;
                if let Ok(v) = resp.into_json::<serde_json::Value>() {
                    if let Some(n) = v["rejected"].as_i64().filter(|n| *n > 0) {
                        crate::log!(Level::Warn, "telemetry: the match server rejected {n} line(s)");
                    }
                }
                true
            }
            Err(e) => {
                if !self.failing {
                    crate::log!(Level::Warn, "telemetry not sent, dropping it until the match server answers: {e}");
                }
                self.failing = true;
                false
            }
        }
    }
}
