//! telemetry.py (`Telemetry`): the relay's and Blaze's JSON lines (POST /api/server/telemetry),
//! the website's live view of a game (connection quality per player, goals from the scoreboard
//! pushes) and the players' own netstats (POST /api/netstats). On by default (`--telemetry-dir`,
//! off with `off`).
//!
//! Raw lines are kept as JSONL, one file per UTC day, for `days` days, written byte for byte as
//! Python's `json.dumps(o, separators=(",", ":"))` writes them (other tools read these files).
//! Recent games are also kept in memory. No line ever holds an address, a port, a name or an
//! account id: slots only (lines with other fields are refused).

use crate::py;
use crate::pyjson;
use indexmap::IndexMap;
use serde_json::{json, Map, Value};
use std::collections::{BTreeMap, HashMap, VecDeque};
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

pub const MAX_BODY: usize = 256 * 1024;
const SOURCES: &[&str] = &["relay", "blaze"];
const EVENTS: &[&str] =
    &["join", "leave", "kick", "ready", "start", "end", "syncvote", "topology", "roster_order", "port_alert"];
const COMMON: &[&str] = &["v", "src", "game", "ts", "kind"];
const EVENT_FIELDS: &[&str] = &["event", "slot", "reason", "detail"];
const PLAYER: &[&str] = &[
    "slot", "interval_s", "rtt_ms", "jitter_ms", "uplink_gap_max_ms", "resend_requests", "retransmits",
    "arrival_offset_ms_p50", "arrival_offset_ms_p95", "backlog_max", "folds", "empty_ticks", "catchup_ticks_caused",
    "silences", "endpoint_changes",
];
const TICKS: &[&str] = &["interval_s", "ticks", "interval_ms_p50", "interval_ms_p99", "interval_ms_max", "back_to_back"];
const SIGNED: &[&str] = &["arrival_offset_ms_p50", "arrival_offset_ms_p95"]; // early arrivals are negative
const MAX_DETAIL: usize = 2048;
const NET_KEYS: &[&str] = &["port", "host", "hostname", "ip", "addr", "address"];
const TICK_HZ: f64 = 30.0;
const QUALITY_TTL: f64 = 60.0;
const GAME_TTL: f64 = 3600.0;
const MAX_GAMES: usize = 500;
const STREAM_IDLE: f64 = 600.0;
const MAX_EVENTS: usize = 30;
const CLIENT_ONLY: &[&str] =
    &["frame_ms_p50", "frame_ms_p99", "frame_ms_max", "stalls", "catchup_ticks", "desyncs", "mispredictions"];
const STATS: &[&str] = &["mean", "p50", "p95", "p99", "max"];
const DIGEST_FIELDS: &[&str] = &["digest_ticks", "digest_last_index", "digest_chain48"];
const MAX_DIGESTS: usize = 50;
const NETSTATS_TTL: f64 = 24.0 * 3600.0;
const MAX_NETSTATS: usize = 20000;
const RECENT_TTL: f64 = 300.0;

/// NETSTAT_FIELDS: the relay's per-player and per-match names (but "slot"), a few only the
/// client has, and the probe build's per-match summary (L1b stages, R3 sim cost, the D8 chain).
fn netstat_field(k: &str) -> bool {
    if k != "slot" && (PLAYER.contains(&k) || TICKS.contains(&k) || CLIENT_ONLY.contains(&k)) {
        return true;
    }
    if ["l1b_presses", "l1b_dropped", "r3_idle_passes"].contains(&k) || DIGEST_FIELDS.contains(&k) {
        return true;
    }
    let stat = |stages: &[&str], extra: bool| {
        stages.iter().any(|s| {
            k.strip_prefix(s).and_then(|r| r.strip_prefix('_')).is_some_and(|x| STATS.contains(&x) || (extra && x == "ci95"))
        })
    };
    stat(&["l1b_sampled_ms", "l1b_consumed_ms", "l1b_recorded_ms", "l1b_presented_ms"], true)
        || stat(&["r3_a_ms", "r3_b_ms", "r3_pass_ms", "r3_frames_per_pass"], false)
}

// --- Python semantics ------------------------------------------------------------------------

/// `json.dumps(v, separators=(",", ":"))`
pub fn compact(v: &Value) -> Vec<u8> {
    let mut out = Vec::with_capacity(128);
    compact_into(&mut out, v);
    out
}

fn compact_into(out: &mut Vec<u8>, v: &Value) {
    match v {
        Value::Array(a) => {
            out.push(b'[');
            for (i, x) in a.iter().enumerate() {
                if i > 0 {
                    out.push(b',');
                }
                compact_into(out, x);
            }
            out.push(b']');
        }
        Value::Object(o) => {
            out.push(b'{');
            for (i, (k, x)) in o.iter().enumerate() {
                if i > 0 {
                    out.push(b',');
                }
                pyjson::write_str(out, k);
                out.push(b':');
                compact_into(out, x);
            }
            out.push(b'}');
        }
        _ => pyjson::write(out, v),
    }
}

/// `round(x, n)` of a float: the correctly rounded decimal, ties to even (as Python's dtoa).
pub fn round_n(x: f64, n: usize) -> f64 {
    format!("{x:.n$}").parse().unwrap_or(x)
}

/// `isinstance(v, int) and not isinstance(v, bool)`. Integers past 64 bits read as floats here
/// (serde_json), where Python keeps them exact.
fn int_of(v: &Value) -> Option<i128> {
    match v {
        Value::Number(n) if !n.is_f64() => n.as_i64().map(i128::from).or_else(|| n.as_u64().map(i128::from)),
        _ => None,
    }
}

/// `_number`: an int or a finite float, not a bool (serde_json never holds NaN or infinity).
fn num(v: &Value) -> Option<f64> {
    match v {
        Value::Number(n) => n.as_f64(),
        _ => None,
    }
}

/// Python's `sum()` (3.12+): ints exactly, then floats with Neumaier's compensation.
fn py_sum<'a>(items: impl Iterator<Item = &'a Value>) -> Value {
    let mut i: i128 = 0;
    let mut f: Option<(f64, f64)> = None; // (sum, compensation) once a float came
    for v in items {
        match (int_of(v), &mut f) {
            (Some(x), None) => i += x,
            (Some(x), Some((s, _))) => *s += x as f64,
            (None, None) => f = Some((i as f64 + num(v).unwrap_or(0.0), 0.0)),
            (None, Some((s, c))) => {
                let x = num(v).unwrap_or(0.0);
                let t = *s + x;
                *c += if s.abs() >= x.abs() { (*s - t) + x } else { (x - t) + *s };
                *s = t;
            }
        }
    }
    match f {
        None => json!(i as i64),
        Some((s, c)) => json!(if c != 0.0 && c.is_finite() { s + c } else { s }),
    }
}

fn as_f(v: &Value) -> f64 {
    num(v).unwrap_or(0.0)
}

/// a + b as Python adds two numbers, then / d (true division).
fn add_div(a: &Value, b: &Value, d: f64) -> f64 {
    match (int_of(a), int_of(b)) {
        (Some(x), Some(y)) => (x + y) as f64 / d,
        _ => (as_f(a) + as_f(b)) / d,
    }
}

/// `statistics.median`: the middle element itself (an int stays an int), or the mean of the two.
fn median(data: &[Value]) -> Value {
    let mut d: Vec<&Value> = data.iter().collect();
    d.sort_by(|a, b| as_f(a).partial_cmp(&as_f(b)).unwrap_or(std::cmp::Ordering::Equal));
    let n = d.len();
    if n % 2 == 1 {
        d[n / 2].clone()
    } else {
        json!(add_div(d[n / 2 - 1], d[n / 2], 2.0))
    }
}

/// `max(data)`: the first of the largest.
fn py_max(data: &[&Value]) -> Value {
    let mut best = data[0];
    for v in &data[1..] {
        if as_f(v) > as_f(best) {
            best = v;
        }
    }
    best.clone()
}

/// `math.fsum`: the correctly rounded sum (Shewchuk's partials, as CPython's mathmodule.c).
fn fsum(data: &[f64]) -> f64 {
    let mut partials: Vec<f64> = Vec::new();
    for &v in data {
        let mut x = v;
        let mut i = 0;
        for j in 0..partials.len() {
            let mut y = partials[j];
            if x.abs() < y.abs() {
                std::mem::swap(&mut x, &mut y);
            }
            let hi = x + y;
            let lo = y - (hi - x);
            if lo != 0.0 {
                partials[i] = lo;
                i += 1;
            }
            x = hi;
        }
        partials.truncate(i);
        partials.push(x);
    }
    let mut n = partials.len();
    let mut hi = 0.0;
    if n > 0 {
        n -= 1;
        hi = partials[n];
        let mut lo = 0.0;
        while n > 0 {
            let x = hi;
            n -= 1;
            let y = partials[n];
            hi = x + y;
            let yr = hi - x;
            lo = y - yr;
            if lo != 0.0 {
                break;
            }
        }
        if n > 0 && ((lo < 0.0 && partials[n - 1] < 0.0) || (lo > 0.0 && partials[n - 1] > 0.0)) {
            let y = lo * 2.0;
            let x = hi + y;
            if y == x - hi {
                hi = x;
            }
        }
    }
    hi
}

/// `robust_summary`: one value per account (its median), then accounts beyond 3 interquartile
/// ranges dropped, so no single account's uploads move the aggregate.
fn robust_summary(by_account: &IndexMap<i64, Vec<Value>>) -> Value {
    let medians: Vec<Value> = by_account.values().filter(|v| !v.is_empty()).map(|v| median(v)).collect();
    let mut kept = medians.clone();
    if medians.len() >= 4 {
        // statistics.quantiles(n=4, method="inclusive")
        let mut d: Vec<&Value> = medians.iter().collect();
        d.sort_by(|a, b| as_f(a).partial_cmp(&as_f(b)).unwrap_or(std::cmp::Ordering::Equal));
        let m = d.len() - 1;
        let q = |i: usize| {
            let (j, delta) = ((i * m) / 4, (i * m) % 4);
            match (int_of(d[j]), int_of(d[j + 1])) {
                (Some(a), Some(b)) => (a * (4 - delta) as i128 + b * delta as i128) as f64 / 4.0,
                _ => (as_f(d[j]) * (4 - delta) as f64 + as_f(d[j + 1]) * delta as f64) / 4.0,
            }
        };
        let (q1, q3) = (q(1), q(3));
        // IQR 0: most accounts share one value, and a fence of width 0 would drop every account
        // that has any. Keep all then.
        let fence = if q3 > q1 { 3.0 * (q3 - q1) } else { f64::INFINITY };
        kept.retain(|v| q1 - fence <= as_f(v) && as_f(v) <= q3 + fence);
    }
    let (p50, mean) = if kept.is_empty() {
        (Value::Null, Value::Null)
    } else {
        let f: Vec<f64> = kept.iter().map(as_f).collect();
        (median(&kept), json!(fsum(&f) / f.len() as f64))
    };
    json!({"accounts": kept.len(), "dropped": medians.len() - kept.len(), "p50": p50, "mean": mean})
}

// --- the line contract -----------------------------------------------------------------------

/// `ADDRESS_RE.search(s)` on ASCII text:
/// `\b\d{1,3}(?:\.\d{1,3}){3}\b|[0-9A-Fa-f]{0,4}(?::[0-9A-Fa-f]{0,4}){3,7}`.
fn has_address(s: &[u8]) -> bool {
    let word = |c: u8| c.is_ascii_alphanumeric() || c == b'_';
    // IPv4: 4 whole runs of 1-3 digits joined by single dots, a word boundary each side
    // (backtracking to a shorter run always leaves a digit where a dot or boundary must be).
    for start in 0..s.len() {
        if !s[start].is_ascii_digit() || (start > 0 && word(s[start - 1])) {
            continue;
        }
        let mut i = start;
        let mut groups = 0;
        loop {
            let run = s[i..].iter().take_while(|c| c.is_ascii_digit()).count();
            if run == 0 || run > 3 {
                break;
            }
            i += run;
            groups += 1;
            if groups == 4 {
                if i == s.len() || !word(s[i]) {
                    return true;
                }
                break;
            }
            if i < s.len() && s[i] == b'.' {
                i += 1;
            } else {
                break;
            }
        }
    }
    // IPv6-ish: three colons in a row with at most 4 hex digits between each.
    for (c1, _) in s.iter().enumerate().filter(|(_, c)| **c == b':') {
        let mut at = c1;
        let mut chain = 1;
        while chain < 3 {
            let hex = s[at + 1..].iter().take(5).take_while(|c| c.is_ascii_hexdigit()).count();
            if hex <= 4 && s.get(at + 1 + hex) == Some(&b':') {
                at += 1 + hex;
                chain += 1;
            } else {
                break;
            }
        }
        if chain == 3 {
            return true;
        }
    }
    false
}

fn slot_ok(v: &Value) -> bool {
    int_of(v).is_some_and(|s| (0..64).contains(&s))
}

/// `valid`: a line as the telemetry contract has it (documentation/archive/netcode-plan-detail.md, Phase 0).
pub fn valid(v: &Value) -> bool {
    let Some(o) = v.as_object() else { return false };
    let get = |k: &str| o.get(k).unwrap_or(&Value::Null);
    if int_of(get("v")) != Some(1) || !get("src").as_str().is_some_and(|s| SOURCES.contains(&s)) {
        return false;
    }
    if !(int_of(get("game")).is_some_and(|g| g > 0) && int_of(get("ts")).is_some_and(|t| t > 0)) {
        return false;
    }
    let extra = |allowed: &[&str]| o.keys().any(|k| !COMMON.contains(&k.as_str()) && !allowed.contains(&k.as_str()));
    // Python: a list or object "kind" raises TypeError (unhashable) and answers 500; refused here.
    match get("kind").as_str() {
        Some("event") => {
            if extra(EVENT_FIELDS) || !get("event").as_str().is_some_and(|e| EVENTS.contains(&e)) {
                return false;
            }
            if o.contains_key("slot") && !slot_ok(&o["slot"]) {
                return false;
            }
            if let Some(r) = o.get("reason") {
                if !r.as_str().is_some_and(|r| r.chars().count() <= 200) {
                    return false;
                }
            }
            if let Some(d) = o.get("detail") {
                let Some(dm) = d.as_object() else { return false };
                if pyjson::dumps(d).len() > MAX_DETAIL || dm.keys().any(|k| NET_KEYS.contains(&py::lower(k).as_str())) {
                    return false;
                }
            }
            !has_address(&pyjson::dumps(&json!([get("reason"), get("detail")])))
        }
        Some(kind @ ("player" | "ticks")) => {
            let fields = if kind == "player" { PLAYER } else { TICKS };
            if extra(fields) || (kind == "player" && !slot_ok(get("slot"))) {
                return false;
            }
            fields.iter().filter_map(|k| o.get(*k).map(|v| (k, v))).all(|(k, v)| {
                num(v).is_some_and(|x| x >= 0.0 || SIGNED.contains(k))
            })
        }
        _ => false,
    }
}

fn grade(rtt: f64, jitter: f64, loss: f64) -> &'static str {
    if rtt < 80.0 && jitter < 10.0 && loss < 1.0 {
        "good"
    } else if rtt < 150.0 && jitter < 25.0 && loss < 3.0 {
        "fair"
    } else {
        "poor"
    }
}

/// The relay counts no lost packets, only the resend requests a lossy client sends: one per
/// missing tick it notices, so requests per expected tick stand in for downlink loss.
fn loss_pct(p: &Map<String, Value>) -> f64 {
    let interval = p.get("interval_s").filter(|v| py::truthy(v));
    match (interval, p.get("resend_requests")) {
        (Some(i), Some(r)) => (100.0 * as_f(r) / (as_f(i) * TICK_HZ)).min(100.0),
        _ => 0.0,
    }
}

/// `round(x)` of an int or float: an int.
fn round_int(v: &Value) -> Value {
    match int_of(v) {
        Some(i) => json!(i as i64),
        None => json!(py::round(as_f(v))),
    }
}

// --- the store -------------------------------------------------------------------------------

#[derive(Default)]
struct Game {
    seen: f64,
    /// slot -> (received, latest line)
    players: BTreeMap<i64, (f64, Value)>,
    /// slot -> its last line with rtt_ms
    measured: HashMap<i64, Value>,
    teams: HashMap<i64, String>,
    ticks: VecDeque<Value>,
}

impl Game {
    fn players(&self, now: f64, ttl: f64) -> Vec<Map<String, Value>> {
        let mut out = Vec::new();
        for (slot, (at, p)) in &self.players {
            // A line without rtt_ms (an interval with no RTT sample, such as the relay's short
            // final flush) keeps the last measured RTT and jitter rather than hiding the player.
            let Some(m) = self.measured.get(slot) else { continue };
            if now - at > ttl {
                continue;
            }
            let zero = json!(0);
            let (rtt, jitter) = (&m["rtt_ms"], m.get("jitter_ms").unwrap_or(&zero));
            let loss = loss_pct(p.as_object().unwrap());
            let mut e = Map::new();
            e.insert("slot".into(), json!(slot));
            e.insert("team".into(), json!(self.teams.get(slot)));
            e.insert("grade".into(), json!(grade(as_f(rtt), as_f(jitter), loss)));
            e.insert("rtt_ms".into(), round_int(rtt));
            e.insert("jitter_ms".into(), round_int(jitter));
            e.insert("loss_pct".into(), json!(round_n(loss, 1)));
            out.push(e);
        }
        out
    }
}

struct Board {
    teams: (String, String),
    score: (i64, i64),
    seen: f64,
    goals: Vec<Value>,
}

struct NetLine {
    ts: i64,
    account: i64,
    stats: Map<String, Value>,
    game: Option<Value>,
}

#[derive(Default)]
struct State {
    pruned: String,
    games: IndexMap<u64, Game>,
    /// lower-case username -> its game's scoreboard timeline
    streams: HashMap<String, Board>,
    netstats: VecDeque<NetLine>,
    /// prefix -> (today's file, open to append)
    files: HashMap<String, (PathBuf, std::fs::File)>,
}

pub struct Telemetry {
    folder: PathBuf,
    days: i64,
    st: Mutex<State>,
}

impl Telemetry {
    pub fn open(folder: PathBuf, days: i64) -> Option<Telemetry> {
        Some(Telemetry { folder, days, st: Mutex::default() })
    }

    pub fn max_body(&self) -> usize {
        MAX_BODY
    }

    /// `_append`: lines to `<prefix>-<UTC day>.jsonl`; on the first write of a day, our own files
    /// older than `days` are deleted (only ours: the folder may be shared).
    fn append(&self, st: &mut State, prefix: &str, lines: &[Vec<u8>], now: f64) {
        let day = chrono::DateTime::from_timestamp_micros((now * 1e6) as i64).unwrap_or_default().date_naive();
        let iso = day.format("%Y-%m-%d").to_string();
        if st.pruned != iso {
            st.pruned = iso.clone();
            let oldest = (day - chrono::Duration::days(self.days)).format("%Y-%m-%d").to_string();
            for entry in std::fs::read_dir(&self.folder).into_iter().flatten().flatten() {
                let name = entry.file_name().to_string_lossy().into_owned();
                // glob "<prefix>-????-??-??.jsonl"
                for p in ["telemetry-", "netstats-"] {
                    let Some(mid) = name.strip_prefix(p).and_then(|r| r.strip_suffix(".jsonl")) else { continue };
                    let c: Vec<char> = mid.chars().collect();
                    if c.len() == 10 && c[4] == '-' && c[7] == '-' && mid < oldest.as_str() {
                        let _ = std::fs::remove_file(entry.path());
                    }
                }
            }
        }
        let mut buf = Vec::with_capacity(lines.iter().map(|l| l.len() + 1).sum());
        for l in lines {
            buf.extend_from_slice(l);
            buf.push(b'\n');
        }
        // ponytail: the day's file stays open (opening one per post cost ~0.9 ms on Windows, and
        // it is done under the lock); a file deleted by hand mid-day takes the day's later lines
        // with it until the next day. Python opens it for every write.
        let path = self.folder.join(format!("{prefix}-{iso}.jsonl"));
        if st.files.get(prefix).is_none_or(|(p, _)| *p != path) {
            match std::fs::create_dir_all(&self.folder).and_then(|_| std::fs::OpenOptions::new().create(true).append(true).open(&path)) {
                Ok(f) => {
                    st.files.insert(prefix.to_string(), (path.clone(), f));
                }
                Err(e) => {
                    crate::error!("telemetry: {}: {e}", path.display());
                    return;
                }
            }
        }
        if let Err(e) = st.files.get_mut(prefix).unwrap().1.write_all(&buf) {
            crate::error!("telemetry: {}: {e}", path.display());
            st.files.remove(prefix);
        }
    }

    /// Stores a batch of lines; (accepted, rejected).
    pub fn ingest(&self, raw: &[u8]) -> (i64, i64) {
        let now = py::now();
        let mut good = Vec::new();
        let mut rejected = 0;
        // bytes.splitlines(): \n, \r and \r\n end a line
        for line in raw.split(|c| *c == b'\n' || *c == b'\r') {
            if line.iter().all(|c| c.is_ascii_whitespace() || *c == 0x0b) {
                continue;
            }
            // serde_json refuses NaN and Infinity, as parse_constant=_refuse does.
            match crate::pyjson::loads(line) {
                Ok(o) if valid(&o) => good.push(o),
                _ => rejected += 1,
            }
        }
        if good.is_empty() {
            return (0, rejected);
        }
        let lines: Vec<Vec<u8>> = good.iter().map(compact).collect();
        let mut st = self.st.lock().unwrap();
        self.append(&mut st, "telemetry", &lines, now);
        for o in &good {
            let game = int_of(&o["game"]).unwrap() as u64;
            let g = st.games.entry(game).or_default();
            g.seen = now;
            let slot = o.get("slot").and_then(int_of).map(|s| s as i64);
            if o.get("event").and_then(Value::as_str) == Some("leave") {
                if let Some(s) = slot {
                    g.measured.remove(&s); // a reused slot is a new player
                }
            }
            match o["kind"].as_str() {
                Some("player") => {
                    let s = slot.unwrap();
                    g.players.insert(s, (now, o.clone()));
                    if o.get("rtt_ms").is_some() {
                        g.measured.insert(s, o.clone());
                    }
                }
                Some("ticks") => {
                    if g.ticks.len() == 30 {
                        g.ticks.pop_front();
                    }
                    g.ticks.push_back(o.clone());
                }
                _ => {
                    // Slots carry no side; a Blaze event that names one maps the slot for the live view.
                    let team = o.get("detail").and_then(|d| d.get("team")).and_then(Value::as_str);
                    if let (Some(s), Some(t @ ("home" | "away"))) = (slot, team) {
                        g.teams.insert(s, t.to_string());
                    }
                }
            }
        }
        st.games.retain(|_, g| now - g.seen <= GAME_TTL);
        st.games.sort_by(|_, a, _, b| a.seen.partial_cmp(&b.seen).unwrap_or(std::cmp::Ordering::Equal));
        let over = st.games.len().saturating_sub(MAX_GAMES);
        if over > 0 {
            st.games.drain(..over);
        }
        (good.len() as i64, rejected)
    }

    /// The live view's "quality" of a Blaze game: each player's latest relay report.
    pub fn quality(&self, game: u64) -> Option<Value> {
        let st = self.st.lock().unwrap();
        let g = st.games.get(&game)?;
        let players = g.players(py::now(), QUALITY_TTL);
        if players.is_empty() {
            return None;
        }
        let updated = g.players.values().map(|(at, _)| *at).fold(f64::MIN, f64::max);
        Some(json!({"updated_ms": (updated * 1000.0) as i64, "players": players}))
    }

    /// GET /api/status's latency: the average of every player's latest relay report from the
    /// last RECENT_TTL seconds, or None. Counts and averages only.
    pub fn recent_quality(&self) -> Option<Value> {
        let now = py::now();
        let players: Vec<Map<String, Value>> = {
            let st = self.st.lock().unwrap();
            st.games.values().flat_map(|g| g.players(now, RECENT_TTL)).collect()
        };
        if players.is_empty() {
            return None;
        }
        let n = players.len() as f64;
        let mean = |k: &str| as_f(&py_sum(players.iter().map(|p| &p[k]))) / n;
        Some(json!({"players": players.len(), "window_s": RECENT_TTL as i64,
                    "rtt_ms": py::round(mean("rtt_ms")), "jitter_ms": py::round(mean("jitter_ms")),
                    "loss_pct": round_n(mean("loss_pct"), 1),
                    "poor": players.iter().filter(|p| p["grade"] == "poor").count()}))
    }

    /// A player's scoreboard push (POST /api/live): a goal when exactly one side's score rose
    /// since that player's previous push. A drop is a new game (or a reset): a new baseline.
    pub fn board(&self, username: &str, board: &Map<String, Value>) {
        let now = py::now();
        let s_ = |k: &str| board.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        let i_ = |k: &str| board.get(k).and_then(Value::as_i64).unwrap_or(0);
        let (score, teams) = ((i_("home_score"), i_("away_score")), (s_("home"), s_("away")));
        let mut st = self.st.lock().unwrap();
        st.streams.retain(|_, s| now - s.seen <= STREAM_IDLE);
        let key = py::lower(username);
        let s = match st.streams.get_mut(&key) {
            Some(s) if s.teams == teams && score.0 >= s.score.0 && score.1 >= s.score.1 => s,
            _ => {
                st.streams.insert(key, Board { teams, score, seen: now, goals: Vec::new() });
                return;
            }
        };
        let rise = (score.0 > s.score.0, score.1 > s.score.1);
        if rise.0 != rise.1 {
            let period = s_("period");
            let period = if py::isdigit(&period) { period.parse::<i64>().map(|p| json!(p)).unwrap_or(json!(period)) } else { json!(period) };
            s.goals.push(json!({"t_ms": (now * 1000.0) as i64, "type": "goal", "team": if rise.0 { "home" } else { "away" },
                                "home_score": score.0, "away_score": score.1, "period": period, "clock": s_("clock")}));
            if s.goals.len() > MAX_EVENTS {
                s.goals.remove(0);
            }
        }
        s.score = score;
        s.seen = now;
    }

    /// The goals of the game these players are in, from any of their pushes in the last `ttl`
    /// seconds: each score reached once (the earliest report of it), oldest first.
    pub fn events(&self, players: &[String], ttl: f64) -> Vec<Value> {
        let now = py::now();
        let mut seen: IndexMap<(String, i64, i64), Value> = IndexMap::new();
        {
            let st = self.st.lock().unwrap();
            for p in players {
                let Some(s) = st.streams.get(&py::lower(p)) else { continue };
                if now - s.seen > ttl {
                    continue;
                }
                for e in &s.goals {
                    let key = (e["team"].as_str().unwrap_or("").to_string(), e["home_score"].as_i64().unwrap_or(0),
                               e["away_score"].as_i64().unwrap_or(0));
                    let t = e["t_ms"].as_i64().unwrap_or(0);
                    if seen.get(&key).is_none_or(|old| t < old["t_ms"].as_i64().unwrap_or(0)) {
                        seen.insert(key, e.clone());
                    }
                }
            }
        }
        let mut out: Vec<Value> = seen.into_values().collect();
        out.sort_by_key(|e| e["t_ms"].as_i64().unwrap_or(0));
        let skip = out.len().saturating_sub(MAX_EVENTS);
        out.split_off(skip)
    }

    /// A player's own connection stats (POST /api/netstats): the numbers kept, by account.
    /// False when none of `body` is one (the route's 400).
    pub fn netstats(&self, account: i64, body: &Map<String, Value>) -> bool {
        let now = py::now();
        // Bounded: JSON allows 300-digit integers. 2**53 leaves digest_chain48 (48 bits) whole.
        let stats: Map<String, Value> = body
            .iter()
            .filter(|(k, v)| netstat_field(k) && num(v).is_some_and(|x| x.abs() <= 9007199254740992.0))
            .map(|(k, v)| (k.clone(), v.clone()))
            .collect();
        if stats.is_empty() {
            return false;
        }
        let game = body.get("game").filter(|g| int_of(g).is_some_and(|g| g > 0 && g < 1 << 64)).cloned();
        let line = NetLine { ts: (now * 1000.0) as i64, account, stats, game };
        let mut v = json!({"ts": line.ts, "account": account, "stats": line.stats});
        if let Some(g) = &line.game {
            v["game"] = g.clone();
        }
        let mut st = self.st.lock().unwrap();
        self.append(&mut st, "netstats", &[compact(&v)], now);
        if st.netstats.len() == MAX_NETSTATS {
            st.netstats.pop_front();
        }
        st.netstats.push_back(line);
        // admin() reads the last day only
        while st.netstats.front().is_some_and(|l| now * 1000.0 - l.ts as f64 > NETSTATS_TTL * 1000.0) {
            st.netstats.pop_front();
        }
        true
    }

    /// GET /api/server/telemetry: tick stats and player quality of the recent games, and the
    /// last day's netstats with per-account outliers dropped.
    pub fn admin(&self) -> Value {
        let now = py::now();
        let st = self.st.lock().unwrap();
        let mut order: Vec<(&u64, &Game)> = st.games.iter().collect();
        order.sort_by(|a, b| b.1.seen.partial_cmp(&a.1.seen).unwrap_or(std::cmp::Ordering::Equal));
        let mut games = Vec::new();
        for (game, g) in order.into_iter().take(50) {
            let field = |k: &str| -> Vec<&Value> { g.ticks.iter().filter_map(|x| x.get(k)).collect() };
            let zero = json!(0);
            fn or<'a>(v: Vec<&'a Value>, d: &'a Value) -> Vec<&'a Value> {
                if v.is_empty() { vec![d] } else { v }
            }
            let or0 = |v| or(v, &zero);
            let p50: Vec<Value> = or0(field("interval_ms_p50")).into_iter().cloned().collect();
            let ticks = json!({"intervals": g.ticks.len(), "ticks": py_sum(g.ticks.iter().map(|x| x.get("ticks").unwrap_or(&zero))),
                               "interval_ms_p50": median(&p50), "interval_ms_p99": py_max(&or0(field("interval_ms_p99"))),
                               "interval_ms_max": py_max(&or0(field("interval_ms_max"))),
                               "back_to_back": py_sum(g.ticks.iter().map(|x| x.get("back_to_back").unwrap_or(&zero)))});
            let players: Vec<Value> = g
                .players(now, GAME_TTL)
                .into_iter()
                .map(|mut p| {
                    let slot = p["slot"].as_i64().unwrap_or(0);
                    p.insert("last".into(), g.players[&slot].1.clone());
                    Value::Object(p)
                })
                .collect();
            games.push(json!({"game": game, "updated_ms": (g.seen * 1000.0) as i64, "ticks": ticks, "players": players}));
        }
        let mut by_field: BTreeMap<&str, IndexMap<i64, Vec<Value>>> = BTreeMap::new();
        let mut digests = Vec::new();
        for line in &st.netstats {
            if now * 1000.0 - line.ts as f64 > NETSTATS_TTL * 1000.0 {
                continue;
            }
            let mut d = Map::new();
            for (k, v) in &line.stats {
                if DIGEST_FIELDS.contains(&k.as_str()) {
                    d.insert(k.clone(), v.clone());
                } else {
                    by_field.entry(k).or_default().entry(line.account).or_default().push(v.clone());
                }
            }
            if !d.is_empty() {
                let mut e = Map::new();
                e.insert("ts".into(), json!(line.ts));
                if let Some(g) = &line.game {
                    e.insert("game".into(), g.clone());
                }
                e.extend(d);
                digests.push(Value::Object(e));
            }
        }
        let netstats: Map<String, Value> = by_field.iter().map(|(k, v)| (k.to_string(), robust_summary(v))).collect();
        let skip = digests.len().saturating_sub(MAX_DIGESTS);
        json!({"games": games, "netstats": netstats, "digests": digests.split_off(skip)})
    }
}
