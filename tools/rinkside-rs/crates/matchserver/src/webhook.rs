//! The Discord webhook: every chat line and the servers' notable events, as embeds, posted to one
//! channel (documentation/servers/discord-webhook.md). Off unless a URL is configured.
//!
//! `send` only queues; one thread posts. Each embed has a sender, shown as the message's name and
//! picture (a player with their Discord avatar, or RinkSide with its logo); a message carries up to
//! 10 consecutive embeds of one sender and 5800 characters, waits up to BATCH_WAIT to fill, and
//! follows Discord's rate limits (the bucket headers, and a 429's `retry_after`, after which the same
//! message goes again). Nothing here is written anywhere else.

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

/// This file's own note (embeds dropped); the events' colors are in events.rs.
pub const RED: u32 = 0xEF4444;

/// Who a message shows as: a name and a picture (none: the webhook's own, Discord's default).
#[derive(Clone, PartialEq, Debug)]
pub struct Sender {
    pub name: String,
    pub avatar: Option<String>,
}

/// One embed, built field by field; RinkSide sends it unless `from` names a player.
pub struct Embed {
    m: Map<String, Value>,
    sender: Option<Sender>,
    /// A chat line: goes to the chat webhook when one is set.
    chat: bool,
}

impl Embed {
    /// An embed with a title (none when empty).
    pub fn new(title: &str, color: u32) -> Embed {
        let mut m = Map::new();
        if !title.is_empty() {
            m.insert("title".into(), json!(cut(title, 256)));
        }
        m.insert("color".into(), json!(color));
        m.insert("timestamp".into(), json!(chrono::Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Secs, true)));
        Embed { m, sender: None, chat: false }
    }

    /// A chat line, for the chat webhook (the events' one when no chat webhook is set).
    pub fn chat(mut self) -> Embed {
        self.chat = true;
        self
    }

    /// Posted under this sender's name and picture.
    pub fn from(mut self, sender: Sender) -> Embed {
        self.sender = Some(sender);
        self
    }

    /// The small line above the title or text.
    pub fn author(mut self, name: &str) -> Embed {
        if !name.is_empty() {
            self.m.insert("author".into(), json!({"name": cut(name, 256)}));
        }
        self
    }

    /// A small picture at the top right (a Discord CDN picture only).
    pub fn thumbnail(mut self, url: Option<&str>) -> Embed {
        if let Some(u) = url.filter(|u| is_picture(u)) {
            self.m.insert("thumbnail".into(), json!({"url": u}));
        }
        self
    }

    /// The text under the title (cut to Discord's 4096).
    pub fn description(mut self, text: &str) -> Embed {
        if !text.is_empty() {
            self.m.insert("description".into(), json!(cut(text, 4096)));
        }
        self
    }

    /// A field (at most 25; an empty value is skipped, Discord refuses one).
    pub fn field(mut self, name: &str, value: &str, inline: bool) -> Embed {
        if value.trim().is_empty() {
            return self;
        }
        let fields = self.m.entry("fields").or_insert_with(|| json!([])).as_array_mut().unwrap();
        if fields.len() < 25 {
            fields.push(json!({"name": cut(name, 256), "value": cut(value, 1024), "inline": inline}));
        }
        self
    }

    pub fn footer(mut self, text: &str) -> Embed {
        if !text.is_empty() {
            self.m.insert("footer".into(), json!({"text": cut(text, 2048)}));
        }
        self
    }

    /// The characters Discord counts toward a message's 6000.
    fn chars(&self) -> usize {
        let s = |v: Option<&Value>| v.and_then(Value::as_str).map_or(0, |t| t.chars().count());
        let mut n = s(self.m.get("title")) + s(self.m.get("description"));
        n += self.m.get("author").map_or(0, |a| s(a.get("name")));
        n += self.m.get("footer").map_or(0, |f| s(f.get("text")));
        for f in self.m.get("fields").and_then(Value::as_array).into_iter().flatten() {
            n += s(f.get("name")) + s(f.get("value"));
        }
        n
    }
}

/// A picture Discord will show: its own CDN, or this server's site (the RinkSide logo).
fn is_picture(u: &str) -> bool {
    u.starts_with("https://cdn.discordapp.com/") || LOGO.get().is_some_and(|l| l.as_deref() == Some(u))
}

/// A name Discord takes as a webhook's: 1-80 characters, without "discord" or "clyde", not
/// "everyone" or "here" (it refuses the whole message otherwise).
fn webhook_name(name: &str) -> String {
    let lower = name.to_lowercase();
    let bad = lower.contains("discord") || lower.contains("clyde") || lower == "everyone" || lower == "here";
    if bad || name.trim().is_empty() { "RinkSide player".into() } else { cut(name, 80) }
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
    /// "events" or "chat", for the log.
    name: &'static str,
    url: String,
    queue: Mutex<VecDeque<Embed>>,
    ready: Condvar,
    dropped: AtomicU64,
    /// Messages posted, for the stop flush to wait on.
    in_flight: Mutex<bool>,
}

/// Everything but chat (and chat too while no chat webhook is set).
static HOOK: OnceLock<Hook> = OnceLock::new();
/// Chat lines only: global, game, lobby room and club lobby chat.
static CHAT_HOOK: OnceLock<Hook> = OnceLock::new();
/// RinkSide's picture: the site's logo (`--public-url`/rinkside-discord.png), None without a site.
static LOGO: OnceLock<Option<String>> = OnceLock::new();

/// RinkSide as a sender: the server's own events.
pub fn rinkside() -> Sender {
    Sender { name: "RinkSide".into(), avatar: LOGO.get().cloned().flatten() }
}

/// Starts the senders: `url` for the events, `chat_url` for chat lines (None or empty: chat goes
/// with the events; both None: off), with the site's address for the logo. Once per process.
pub fn init(url: Option<String>, chat_url: Option<String>, public_url: Option<&str>) {
    let _ = LOGO.set(public_url.map(|u| u.trim_end_matches('/')).filter(|u| u.starts_with("https://")).map(|u| format!("{u}/rinkside-discord.png")));
    start(&HOOK, "events", url, "--discord-webhook-file or RINKSIDE_DISCORD_WEBHOOK");
    start(&CHAT_HOOK, "chat", chat_url, "--discord-chat-webhook-file or RINKSIDE_DISCORD_CHAT_WEBHOOK");
}

fn start(cell: &'static OnceLock<Hook>, name: &'static str, url: Option<String>, how: &str) {
    let Some(url) = url.map(|u| u.trim().to_string()).filter(|u| !u.is_empty()) else {
        info!("discord {name} webhook: off (no {how})");
        return;
    };
    let host = url.split("://").nth(1).and_then(|r| r.split('/').next()).unwrap_or("?").to_string();
    let hook = Hook { name, url, queue: Mutex::new(VecDeque::new()), ready: Condvar::new(), dropped: AtomicU64::new(0), in_flight: Mutex::new(false) };
    if cell.set(hook).is_err() {
        return;
    }
    info!("discord {name} webhook: on ({host})");
    std::thread::Builder::new().name(format!("discord-{name}")).spawn(move || run(cell.get().unwrap())).ok();
}

pub fn enabled() -> bool {
    HOOK.get().is_some() || CHAT_HOOK.get().is_some()
}

/// Queues an embed on its webhook; never waits on Discord.
pub fn send(e: Embed) {
    let hook = if e.chat { CHAT_HOOK.get().or(HOOK.get()) } else { HOOK.get() };
    let Some(h) = hook else { return };
    let mut q = h.queue.lock().unwrap();
    if q.len() >= MAX_QUEUED {
        h.dropped.fetch_add(1, Ordering::Relaxed);
        return;
    }
    q.push_back(e);
    h.ready.notify_one();
}

/// Waits until everything queued on both webhooks was posted, for at most `limit` (the stop path).
pub fn flush(limit: Duration) {
    let until = Instant::now() + limit;
    while Instant::now() < until {
        let hooks = [HOOK.get(), CHAT_HOOK.get()];
        let busy: Vec<&Hook> = hooks.into_iter().flatten().filter(|h| !h.queue.lock().unwrap().is_empty() || *h.in_flight.lock().unwrap()).collect();
        if busy.is_empty() {
            return;
        }
        busy.iter().for_each(|h| h.ready.notify_one());
        std::thread::sleep(Duration::from_millis(50));
    }
}

/// The next message: its sender and embeds (up to 10 consecutive ones of that sender, and
/// MAX_CHARS), after waiting up to BATCH_WAIT for more.
fn take(h: &Hook) -> (Sender, Vec<Embed>) {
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
    let dropped = h.dropped.swap(0, Ordering::Relaxed);
    if dropped > 0 {
        let note = Embed::new("Events dropped", RED).description(&format!("{dropped} embeds did not fit the queue ({MAX_QUEUED}) and were not posted."));
        return (rinkside(), vec![note]);
    }
    let sender_of = |e: &Embed| e.sender.clone().unwrap_or_else(rinkside);
    let sender = sender_of(q.front().unwrap());
    let mut batch = Vec::new();
    let mut chars = 0;
    while let Some(e) = q.front() {
        let n = e.chars();
        if batch.len() == MAX_EMBEDS || (!batch.is_empty() && (chars + n > MAX_CHARS || sender_of(e) != sender)) {
            break;
        }
        chars += n;
        batch.push(q.pop_front().unwrap());
    }
    (sender, batch)
}

/// A message's body: the sender's name and picture, the embeds, no mentions.
fn body(sender: &Sender, embeds: &[Value]) -> String {
    let mut b = json!({"username": webhook_name(&sender.name), "embeds": embeds, "allowed_mentions": {"parse": []}});
    if let Some(a) = sender.avatar.as_deref().filter(|a| is_picture(a)) {
        b["avatar_url"] = json!(a);
    }
    b.to_string()
}

/// The wait a rate limit asks for: a 429's `retry_after` (seconds) or its Retry-After header.
fn retry_after(r: ureq::Response) -> Duration {
    let header = r.header("Retry-After").and_then(|v| v.parse::<f64>().ok());
    let body = r.into_string().ok().and_then(|b| serde_json::from_str::<Value>(&b).ok()).and_then(|v| v["retry_after"].as_f64());
    Duration::from_secs_f64(body.or(header).unwrap_or(1.0).clamp(0.05, 60.0))
}

fn run(h: &'static Hook) {
    let agent = ureq::AgentBuilder::new().timeout(Duration::from_secs(10)).build();
    let mut last_warn: Option<Instant> = None;
    let mut warn_limited = |msg: String| {
        if last_warn.is_none_or(|t| t.elapsed() >= WARN_EVERY) {
            warn!("discord {} webhook: {msg}", h.name);
            last_warn = Some(Instant::now());
        }
    };
    loop {
        let (sender, batch) = take(h);
        let embeds: Vec<Value> = batch.into_iter().map(|e| Value::Object(e.m)).collect();
        let mut body = body(&sender, &embeds);
        let mut plain = false;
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
                Err(ureq::Error::Status(400, r)) if !plain => {
                    // A name or picture Discord would not take: the same embeds again as RinkSide.
                    let why = r.into_string().unwrap_or_default();
                    warn_limited(format!("Discord refused a message (400), sent again as RinkSide: {}", cut(&why, 300)));
                    body = self::body(&Sender { name: "RinkSide".into(), avatar: None }, &embeds);
                    plain = true;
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

