//! The Discord webhook: every chat line and the servers' notable events, as embeds, posted to one
//! channel (documentation/servers/discord-webhook.md). Off unless a URL is configured.
//!
//! `send` only queues; one thread posts. A message carries up to 10 embeds and 5800 characters,
//! waits up to BATCH_WAIT to fill, and follows Discord's rate limits (the bucket headers, and a 429's
//! `retry_after`, after which the same message goes again). Nothing here is written anywhere else.

use crate::{info, warn};
use serde_json::{json, Map, Value};
use std::collections::VecDeque;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

/// Embeds waiting; beyond this new ones are dropped and counted.
pub const MAX_QUEUED: usize = 2000;
const MAX_EMBEDS: usize = 10;
/// Discord allows 6000 characters across a message's embeds; this leaves room for rounding.
const MAX_CHARS: usize = 5800;
const BATCH_WAIT: Duration = Duration::from_secs(1);
const TRIES: u32 = 3;
const WARN_EVERY: Duration = Duration::from_secs(60);

pub const BLUE: u32 = 0x3B82F6; // global chat
pub const GREEN: u32 = 0x22C55E; // game chat
pub const TEAL: u32 = 0x14B8A6; // room and club lobby chat, results
pub const PURPLE: u32 = 0x8B5CF6; // accounts
pub const AMBER: u32 = 0xF59E0B; // games
pub const RED: u32 = 0xEF4444; // moderation, failures, refused chat
pub const GRAY: u32 = 0x6B7280; // servers

/// One embed, built field by field.
pub struct Embed(Map<String, Value>);

impl Embed {
    pub fn new(title: &str, color: u32) -> Embed {
        let mut m = Map::new();
        m.insert("title".into(), json!(cut(title, 256)));
        m.insert("color".into(), json!(color));
        m.insert("timestamp".into(), json!(chrono::Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Secs, true)));
        Embed(m)
    }

    /// The text under the title (cut to Discord's 4096).
    pub fn description(mut self, text: &str) -> Embed {
        if !text.is_empty() {
            self.0.insert("description".into(), json!(cut(text, 4096)));
        }
        self
    }

    /// A field (at most 25; an empty value is skipped, Discord refuses one).
    pub fn field(mut self, name: &str, value: &str, inline: bool) -> Embed {
        if value.trim().is_empty() {
            return self;
        }
        let fields = self.0.entry("fields").or_insert_with(|| json!([])).as_array_mut().unwrap();
        if fields.len() < 25 {
            fields.push(json!({"name": cut(name, 256), "value": cut(value, 1024), "inline": inline}));
        }
        self
    }

    pub fn footer(mut self, text: &str) -> Embed {
        if !text.is_empty() {
            self.0.insert("footer".into(), json!({"text": cut(text, 2048)}));
        }
        self
    }

    /// The characters Discord counts toward a message's 6000.
    fn chars(&self) -> usize {
        let s = |v: Option<&Value>| v.and_then(Value::as_str).map_or(0, |t| t.chars().count());
        let mut n = s(self.0.get("title")) + s(self.0.get("description"));
        n += self.0.get("footer").map_or(0, |f| s(f.get("text")));
        for f in self.0.get("fields").and_then(Value::as_array).into_iter().flatten() {
            n += s(f.get("name")) + s(f.get("value"));
        }
        n
    }
}

/// At most `max` characters, "..." marking a cut.
pub fn cut(s: &str, max: usize) -> String {
    if s.chars().count() <= max {
        return s.to_string();
    }
    let mut out: String = s.chars().take(max.saturating_sub(3)).collect();
    out.push_str("...");
    out
}

/// A player's own text, shown as typed: Markdown escaped, and no mention can form (`@` gets a
/// zero-width space after it; `allowed_mentions` is empty as well).
pub fn escape(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 8);
    for (i, c) in text.chars().enumerate() {
        match c {
            '\\' | '*' | '_' | '~' | '|' | '`' | '[' | ']' | '(' | ')' | '<' | '>' => {
                out.push('\\');
                out.push(c);
            }
            '#' | '-' | '+' if i == 0 => {
                out.push('\\');
                out.push(c);
            }
            '@' => out.push_str("@\u{200B}"),
            '\n' | '\r' => out.push(' '),
            _ => out.push(c),
        }
    }
    out
}

struct Hook {
    url: String,
    queue: Mutex<VecDeque<Embed>>,
    ready: Condvar,
    dropped: AtomicU64,
    /// Messages posted, for the stop flush to wait on.
    in_flight: Mutex<bool>,
}

static HOOK: OnceLock<Hook> = OnceLock::new();

/// Starts the sender for `url` (None or empty: off). Once per process.
pub fn init(url: Option<String>) {
    let Some(url) = url.map(|u| u.trim().to_string()).filter(|u| !u.is_empty()) else {
        info!("discord webhook: off (no --discord-webhook-file or RINKSIDE_DISCORD_WEBHOOK)");
        return;
    };
    let host = url.split("://").nth(1).and_then(|r| r.split('/').next()).unwrap_or("?").to_string();
    let hook = Hook { url, queue: Mutex::new(VecDeque::new()), ready: Condvar::new(), dropped: AtomicU64::new(0), in_flight: Mutex::new(false) };
    if HOOK.set(hook).is_err() {
        return;
    }
    info!("discord webhook: on ({host})");
    std::thread::Builder::new().name("discord-webhook".into()).spawn(run).ok();
}

pub fn enabled() -> bool {
    HOOK.get().is_some()
}

/// Queues an embed; never waits on Discord.
pub fn send(e: Embed) {
    let Some(h) = HOOK.get() else { return };
    let mut q = h.queue.lock().unwrap();
    if q.len() >= MAX_QUEUED {
        h.dropped.fetch_add(1, Ordering::Relaxed);
        return;
    }
    q.push_back(e);
    h.ready.notify_one();
}

/// Waits until everything queued was posted, for at most `limit` (the stop path).
pub fn flush(limit: Duration) {
    let Some(h) = HOOK.get() else { return };
    let until = Instant::now() + limit;
    while Instant::now() < until {
        let idle = h.queue.lock().unwrap().is_empty() && !*h.in_flight.lock().unwrap();
        if idle {
            return;
        }
        h.ready.notify_one();
        std::thread::sleep(Duration::from_millis(50));
    }
}

/// The next message's embeds: up to 10 and MAX_CHARS, after waiting up to BATCH_WAIT for more.
fn take(h: &Hook) -> Vec<Embed> {
    let mut q = h.queue.lock().unwrap();
    while q.is_empty() {
        q = h.ready.wait(q).unwrap();
    }
    let first = Instant::now();
    while q.len() < MAX_EMBEDS {
        let left = BATCH_WAIT.saturating_sub(first.elapsed());
        if left.is_zero() {
            break;
        }
        q = h.ready.wait_timeout(q, left).unwrap().0;
    }
    *h.in_flight.lock().unwrap() = true;
    let mut batch = Vec::new();
    let mut chars = 0;
    let dropped = h.dropped.swap(0, Ordering::Relaxed);
    if dropped > 0 {
        let note = Embed::new("Events dropped", RED).description(&format!("{dropped} embeds did not fit the queue ({MAX_QUEUED}) and were not posted."));
        chars += note.chars();
        batch.push(note);
    }
    while let Some(e) = q.front() {
        let n = e.chars();
        if batch.len() == MAX_EMBEDS || (!batch.is_empty() && chars + n > MAX_CHARS) {
            break;
        }
        chars += n;
        batch.push(q.pop_front().unwrap());
    }
    batch
}

/// The wait a rate limit asks for: a 429's `retry_after` (seconds) or its Retry-After header.
fn retry_after(r: ureq::Response) -> Duration {
    let header = r.header("Retry-After").and_then(|v| v.parse::<f64>().ok());
    let body = r.into_string().ok().and_then(|b| serde_json::from_str::<Value>(&b).ok()).and_then(|v| v["retry_after"].as_f64());
    Duration::from_secs_f64(body.or(header).unwrap_or(1.0).clamp(0.05, 60.0))
}

fn run() {
    let h = HOOK.get().unwrap();
    let agent = ureq::AgentBuilder::new().timeout(Duration::from_secs(10)).build();
    let mut last_warn: Option<Instant> = None;
    let mut warn_limited = |msg: String| {
        if last_warn.is_none_or(|t| t.elapsed() >= WARN_EVERY) {
            warn!("discord webhook: {msg}");
            last_warn = Some(Instant::now());
        }
    };
    loop {
        let batch = take(h);
        let embeds: Vec<Value> = batch.into_iter().map(|e| Value::Object(e.0)).collect();
        let body = json!({"username": "RinkSide", "embeds": embeds, "allowed_mentions": {"parse": []}}).to_string();
        let mut tries = 0;
        loop {
            match agent.post(&h.url).set("Content-Type", "application/json").send_string(&body) {
                Ok(r) => {
                    // The bucket is empty: wait it out before the next message.
                    if r.header("X-RateLimit-Remaining") == Some("0") {
                        let wait = r.header("X-RateLimit-Reset-After").and_then(|v| v.parse::<f64>().ok()).unwrap_or(1.0);
                        std::thread::sleep(Duration::from_secs_f64(wait.clamp(0.0, 60.0)));
                    }
                    break;
                }
                Err(ureq::Error::Status(429, r)) => std::thread::sleep(retry_after(r)), // the same message again
                Err(ureq::Error::Status(code @ (401 | 403 | 404), _)) => {
                    warn_limited(format!("Discord answered {code}: the webhook is gone or the URL is wrong; messages are dropped"));
                    break;
                }
                Err(ureq::Error::Status(code, r)) if code < 500 => {
                    let why = r.into_string().unwrap_or_default();
                    warn_limited(format!("Discord refused a message ({code}): {}", cut(&why, 300)));
                    break;
                }
                Err(e) => {
                    tries += 1;
                    if tries >= TRIES {
                        let why = match e {
                            ureq::Error::Status(code, _) => format!("Discord answered {code}"),
                            ureq::Error::Transport(t) => t.kind().to_string(),
                        };
                        warn_limited(format!("a message was dropped after {TRIES} tries ({why})"));
                        break;
                    }
                    std::thread::sleep(Duration::from_secs(2u64 << (tries - 1)));
                }
            }
        }
        *h.in_flight.lock().unwrap() = false;
    }
}

