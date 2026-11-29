//! discordbot.py: RinkSide's Discord bot (/leaderboard, /lobbies, /stats, /status, answered as
//! embeds). Discord sends each slash command to /api/discord/interactions, signed with the
//! application's Ed25519 key; the reply goes back as the answer.
//!
//! Shared by both binaries: `rinkside-match` answers in-process (its `BotData` is the server's
//! own records, `discordbot_local.rs`), `rinkside-bot` is the nhl-bot service (`RemoteBotData`,
//! in `bin/rinkside-bot.rs`). This file may use only `py`, `pyjson` and `log`, which both
//! binaries carry.

use crate::py;
use crate::{error, info};
use serde_json::{json, Map, Value};
use std::sync::{Mutex, RwLock};
use std::time::{Duration, Instant};

pub const PLACEMENT_GAMES: i64 = 5; // the match server's; it sends its own with the leaderboard and profiles
const UNRANKED: &str = "Unranked";
const MAX_AGE: f64 = 5.0 * 60.0; // a signed request older than this is refused (a replay)
const SETUP_RETRY: Duration = Duration::from_secs(30);
const MAX_GAMES: usize = 10; // games listed in /lobbies (Discord allows 25 fields an embed)
const STATUS_TTL: Duration = Duration::from_secs(20);
const SLOW_MS: i64 = 1500;
const POOR_RTT_MS: f64 = 150.0;
const POOR_LOSS_PCT: f64 = 3.0;

pub const RANK_COLORS: &[(&str, i64)] = &[
    ("Rookie", 0x5B6B7C),
    ("Prospect", 0x127A55),
    ("Starter", 0x0B5FC4),
    ("All-Star", 0x7A3FC0),
    ("Hall of Fame", 0xA07000),
];
const BOT_RED: i64 = 0xC8102E;
const BOT_BLURPLE: i64 = 0x5865F2;
const BOT_GREY: i64 = 0x77776F;
const BOT_GREEN: i64 = 0x127A55;
const BOT_AMBER: i64 = 0xA07000;

fn commands() -> Value {
    json!([
        {"name": "leaderboard", "type": 1, "description": "The top 5 RinkSide players by rating"},
        {"name": "lobbies", "type": 1, "description": "The games on now, with their live scores, and who's searching"},
        {"name": "stats", "type": 1, "description": "A RinkSide player's rating and record (yours, without a name)",
         "options": [{"type": 3, "name": "player", "description": "Their RinkSide username", "required": false,
                      "max_length": 40}]},
        {"name": "status", "type": 1, "description": "Whether RinkSide's servers are up, and how they're doing"},
    ])
}

pub type R<T> = Result<T, String>;

/// Where the answers come from (Python's duck-typed `data`).
pub trait BotData {
    /// {"players", "placement_games"}
    fn leaderboard(&self, limit: i64) -> R<Value>;
    /// A profile (/api/players/<name>) or None.
    fn player(&self, name: &str) -> R<Option<Value>>;
    fn name_for_discord(&self, discord_id: &str) -> R<Option<String>>;
    /// /api/lobbies
    fn lobbies(&self) -> R<Value>;
    /// (/api/status, None when the match server didn't answer; milliseconds it took).
    fn status(&self) -> (Option<Value>, i64);
}

/// `urllib.parse.quote(s, safe="")`.
pub fn quote(s: &str) -> String {
    s.bytes()
        .map(|b| match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'.' | b'-' | b'~' => (b as char).to_string(),
            _ => format!("%{b:02X}"),
        })
        .collect()
}

/// `bytes.fromhex`: ASCII whitespace between the pairs is allowed.
pub fn from_hex(s: &str) -> Option<Vec<u8>> {
    let digits: Vec<u8> = s.bytes().filter(|b| !b" \t\n\r\x0b\x0c".contains(b)).collect();
    if digits.len() % 2 != 0 {
        return None;
    }
    digits
        .chunks(2)
        .map(|p| std::str::from_utf8(p).ok().and_then(|h| u8::from_str_radix(h, 16).ok()).filter(|_| p.iter().all(u8::is_ascii_hexdigit)))
        .collect()
}

/// Ed25519 (RFC 8032) verification of `signature` over `message`.
pub fn ed25519_verify(public_key: &[u8], message: &[u8], signature: &[u8]) -> bool {
    let (Ok(pk), Ok(sig)) = (<[u8; 32]>::try_from(public_key), <[u8; 64]>::try_from(signature)) else { return false };
    let Ok(key) = ed25519_dalek::VerifyingKey::from_bytes(&pk) else { return false };
    // RFC 8032's cofactorless check, as discordbot.py's (not verify_strict, which also refuses
    // small-order keys).
    ed25519_dalek::Verifier::verify(&key, message, &ed25519_dalek::Signature::from_bytes(&sig)).is_ok()
}

// --- Python values ------------------------------------------------------------------------------

static NULL: Value = Value::Null;

fn at<'a>(v: &'a Value, k: &str) -> &'a Value {
    v.get(k).unwrap_or(&NULL)
}

fn s(v: &Value) -> String {
    py::str_of(v)
}

/// `int(v)`
fn int(v: &Value) -> R<i64> {
    py::int(v).map(|i| i as i64).ok_or_else(|| format!("int({})", py::repr(v)))
}

/// `int(v or 0)`
fn int0(v: &Value) -> R<i64> {
    if py::truthy(v) { int(v) } else { Ok(0) }
}

fn num(v: &Value) -> R<f64> {
    match v {
        Value::Bool(b) => Ok(*b as i64 as f64),
        Value::Number(n) => n.as_f64().ok_or_else(|| "a number".into()),
        _ => Err(format!("{} is not a number", py::repr(v))),
    }
}

/// `v == n` as Python compares (True == 1, 1.0 == 1).
fn is_n(v: &Value, n: f64) -> bool {
    num(v).is_ok_and(|x| x == n)
}

fn month_year(t: f64) -> String {
    chrono::DateTime::from_timestamp(t.floor() as i64, 0).map(|d| d.format("%B %Y").to_string()).unwrap_or_default()
}

fn span(seconds: &Value) -> R<String> {
    let total = int(seconds)?.max(0);
    let (d, rest) = (total / 86400, total % 86400);
    let (h, m) = (rest / 3600, rest % 3600 / 60);
    let parts = [
        if d != 0 { format!("{d}d") } else { String::new() },
        if h != 0 || d != 0 { format!("{h}h") } else { String::new() },
        format!("{m}m"),
    ];
    Ok(parts.into_iter().filter(|p| !p.is_empty()).collect::<Vec<_>>().join(" "))
}

/// Usernames shown as written, not as Discord formatting.
fn md(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for c in text.chars() {
        if "\\*_`~|>[]()".contains(c) {
            out.push('\\');
        }
        out.push(c);
    }
    out
}

fn record(p: &Value) -> String {
    let draws = at(p, "draws");
    format!("{}-{}{}", s(at(p, "wins")), s(at(p, "losses")), if py::truthy(draws) { format!("-{}", s(draws)) } else { String::new() })
}

fn rank_color(rank: &str) -> Option<i64> {
    RANK_COLORS.iter().find(|(r, _)| *r == rank).map(|(_, c)| *c)
}

// --- the bot ------------------------------------------------------------------------------------

pub struct DiscordBot {
    app_id: String,
    token: Option<String>,
    site: String,
    api: String,
    public_key: RwLock<Option<Vec<u8>>>,
    status_cache: Mutex<Option<(Instant, Value)>>,
}

impl DiscordBot {
    /// Err: `--discord-public-key` is not hex (Python's startup ValueError).
    pub fn new(app_id: Option<&str>, token: Option<String>, public_url: Option<&str>, public_key: Option<&str>, api_base: &str) -> R<Self> {
        let key = match public_key.filter(|k| !k.is_empty()) {
            Some(k) => Some(from_hex(k).ok_or_else(|| format!("--discord-public-key is not hex: {k}"))?),
            None => None,
        };
        Ok(DiscordBot {
            app_id: app_id.unwrap_or("").into(),
            token: token.filter(|t| !t.is_empty()),
            site: public_url.unwrap_or("").trim_end_matches('/').into(),
            api: format!("{api_base}/api/v10"),
            public_key: RwLock::new(key),
            status_cache: Mutex::new(None),
        })
    }

    pub fn enabled(&self) -> bool {
        !self.app_id.is_empty() && self.token.is_some()
    }

    fn discord(&self, method: &str, path: &str, body: Option<&Value>) -> R<Value> {
        let req = ureq::AgentBuilder::new()
            .timeout(Duration::from_secs(10))
            .build()
            .request(method, &format!("{}{path}", self.api))
            .set("Authorization", &format!("Bot {}", self.token.as_deref().unwrap_or("")))
            .set("Content-Type", "application/json")
            .set("User-Agent", "DiscordBot (https://zamboni.gg/rinkside, 1)");
        let r = match body {
            Some(b) => req.send_bytes(&crate::pyjson::dumps(b)),
            None => req.call(),
        }
        .map_err(|e| e.to_string())?;
        let raw = r.into_string().map_err(|e| e.to_string())?;
        if raw.is_empty() {
            return Ok(Value::Null);
        }
        crate::pyjson::loads(raw.as_bytes()).map_err(|_| "Discord answered with no JSON".to_string())
    }

    /// Learns the application's public key and registers the slash commands, trying again
    /// every SETUP_RETRY until it has (blocking: run it on a thread of its own).
    pub fn setup(&self) {
        loop {
            let tried = (|| -> R<()> {
                if self.public_key.read().unwrap().is_none() {
                    let me = self.discord("GET", "/applications/@me", None)?;
                    let key = from_hex(&s(at(&me, "verify_key"))).ok_or("verify_key is not hex")?;
                    *self.public_key.write().unwrap() = Some(key);
                }
                self.discord("PUT", &format!("/applications/{}/commands", self.app_id), Some(&commands()))?;
                Ok(())
            })();
            match tried {
                Ok(()) => {
                    info!("discord bot: /leaderboard, /lobbies, /stats, /status registered");
                    return;
                }
                Err(e) => error!("discord bot: setup failed (again in {} s): {e}", SETUP_RETRY.as_secs()),
            }
            std::thread::sleep(SETUP_RETRY);
        }
    }

    /// A request from Discord: (HTTP status, the answer).
    pub fn handle(&self, data: &dyn BotData, signature: &str, timestamp: &str, raw: &[u8]) -> (u16, Value) {
        let refused = (401, json!({"error": "invalid request signature"}));
        let (Some(sig), Some(ts)) = (from_hex(signature), py::int_str(timestamp)) else { return refused };
        let age = (py::now() - ts as f64).abs();
        let mut message = timestamp.as_bytes().to_vec();
        message.extend_from_slice(raw);
        let key = self.public_key.read().unwrap().clone();
        if !key.is_some_and(|k| age <= MAX_AGE && ed25519_verify(&k, &message, &sig)) {
            return refused;
        }
        let Ok(body) = crate::pyjson::loads(raw) else { return (400, json!({"error": "invalid JSON"})) };
        if !body.is_object() {
            return (500, json!({"error": "internal error"})); // Python's AttributeError
        }
        if is_n(at(&body, "type"), 1.0) {
            // Discord checking the address
            return (200, json!({"type": 1}));
        }
        if !is_n(at(&body, "type"), 2.0) {
            return (400, json!({"error": "unsupported interaction"}));
        }
        let cmd = if py::truthy(at(&body, "data")) { at(&body, "data").clone() } else { json!({}) };
        let mut options = Map::new();
        for o in at(&cmd, "options").as_array().into_iter().flatten() {
            options.insert(s(at(o, "name")), at(o, "value").clone());
        }
        let member_user = at(at(&body, "member"), "user");
        let user = if py::truthy(member_user) { member_user } else { at(&body, "user") };
        let answer = (|| -> R<(Value, bool)> {
            Ok(match at(&cmd, "name").as_str() {
                Some("leaderboard") => (self.leaderboard(data)?, false),
                Some("lobbies") => (self.lobbies(data)?, false),
                Some("status") => (self.status(data)?, false),
                Some("stats") => {
                    let player = options.get("player").filter(|v| py::truthy(v)).map(s).unwrap_or_default();
                    let id = user.get("id").map(s).unwrap_or_default();
                    self.stats(data, py::strip(&player), &id)?
                }
                _ => (note("Unknown command", "Try /leaderboard, /stats, /lobbies or /status.", BOT_GREY, ""), true),
            })
        })();
        let (embed, private) = answer.unwrap_or_else(|e| {
            // an answer even when something broke
            error!("discord bot: {e}");
            (note("Something went wrong", "RinkSide couldn't answer that. Try again soon.", BOT_RED, ""), true)
        });
        (200, json!({"type": 4, "data": {"embeds": [embed], "flags": if private { 64 } else { 0 }, "allowed_mentions": {"parse": []}}}))
    }

    // --- embeds ---------------------------------------------------------------------------------

    fn profile_url(&self, name: &str) -> String {
        if self.site.is_empty() { String::new() } else { format!("{}/player/{}", self.site, quote(name)) }
    }

    fn rank_image(&self, rank: &str) -> String {
        if self.site.is_empty() || rank_color(rank).is_none() {
            return String::new();
        }
        format!("{}/ranks/{}.png", self.site, py::lower(rank).replace(' ', "-"))
    }

    fn leaderboard(&self, data: &dyn BotData) -> R<Value> {
        let board = data.leaderboard(5)?;
        let top = at(&board, "players").as_array().cloned().unwrap_or_default();
        let pg = at(&board, "placement_games");
        let placement = if py::truthy(pg) { s(pg) } else { PLACEMENT_GAMES.to_string() };
        let mut e = Map::new();
        e.insert("title".into(), json!("RinkSide leaderboard"));
        e.insert("color".into(), json!(BOT_RED));
        e.insert("footer".into(), json!({"text": format!("Ranked games only. Players place after {placement} ranked games.")}));
        if !self.site.is_empty() {
            e.insert("url".into(), json!(format!("{}/#standings", self.site)));
        }
        if top.is_empty() {
            e.insert("description".into(), json!(format!("No one has placed yet. Play {placement} ranked games to get on the board.")));
            return Ok(Value::Object(e));
        }
        let mut lines = Vec::new();
        for (i, p) in top.iter().enumerate() {
            let username = s(at(p, "username"));
            let name = md(&username);
            let shown = if self.site.is_empty() { name } else { format!("[{name}]({})", self.profile_url(&username)) };
            lines.push(format!("**{}.** {shown}  **{}**  {}  ({})", i + 1, s(at(p, "rating")), s(at(p, "rank")), record(p)));
        }
        e.insert("description".into(), json!(lines.join("\n")));
        let leader = &top[0];
        let avatar = at(leader, "avatar");
        let thumb = if py::truthy(avatar) { s(avatar) } else { self.rank_image(&s(at(leader, "rank"))) };
        if !thumb.is_empty() {
            e.insert("thumbnail".into(), json!({"url": thumb}));
        }
        Ok(Value::Object(e))
    }

    /// (the embed, whether only the asker sees it).
    fn stats(&self, data: &dyn BotData, name: &str, discord_id: &str) -> R<(Value, bool)> {
        let mut name = name.to_string();
        if name.is_empty() {
            let found = if discord_id.is_empty() { None } else { data.name_for_discord(discord_id)? };
            match found.filter(|f| !f.is_empty()) {
                Some(f) => name = f,
                None => {
                    let site = &self.site;
                    let r#where = if site.is_empty() {
                        String::new()
                    } else {
                        format!("\n**On the website:** [sign in]({site}/#signin), open your profile, then **Link Discord**.")
                    };
                    let text = format!(
                        "Link it once and `/stats` shows your rating and record.\n\n**In the RinkSide launcher:** Settings, then **Link Discord**.{}\n\nOr look anyone up with `/stats player:<name>`.",
                        r#where
                    );
                    let url = if site.is_empty() { String::new() } else { format!("{site}/#signin") };
                    return Ok((note("Your Discord isn't linked to RinkSide", &text, BOT_BLURPLE, &url), true));
                }
            }
        }
        let Some(p) = data.player(&name)? else {
            return Ok((note("No player by that name", &format!("There's no RinkSide player named **{}**.", md(&name)), BOT_GREY, ""), true));
        };
        let rank = s(at(&p, "rank"));
        let placed = rank != UNRANKED;
        let pl = at(&p, "placement");
        let played = if py::truthy(pl) { s(at(pl, "played")) } else { "0".into() };
        let required = at(pl, "required");
        let placement = if py::truthy(required) { s(required) } else { PLACEMENT_GAMES.to_string() };
        let games = num(at(&p, "games"))?;
        let rate = if games != 0.0 { py::round(100.0 * num(at(&p, "wins"))? / games) } else { 0 };
        let me = py::lower(&s(at(&p, "username")));
        let mut form = Vec::new();
        for m in at(&p, "recent").as_array().into_iter().flatten().take(5) {
            let home = py::lower(&s(at(m, "host"))) == me;
            let (a, b) = if home { (at(m, "host_score"), at(m, "guest_score")) } else { (at(m, "guest_score"), at(m, "host_score")) };
            if !a.is_null() && !b.is_null() {
                let (a, b) = (num(a)?, num(b)?);
                form.push(if a > b { "W" } else if a < b { "L" } else { "D" });
            }
        }
        let joined = at(&p, "joined");
        let since = if py::truthy(joined) { month_year(num(joined)?) } else { String::new() };
        let mut fields = vec![
            json!({"name": if placed { "Rating" } else { "Placement" }, "inline": true,
                   "value": if placed { s(at(&p, "rating")) } else { format!("{played}/{placement} games") }}),
            json!({"name": "Rank", "value": if placed { rank.clone() } else { "Not placed yet".into() }, "inline": true}),
            json!({"name": "Record", "value": record(&p), "inline": true}),
            json!({"name": "Games", "value": s(at(&p, "games")), "inline": true}),
            json!({"name": "Win rate", "value": format!("{rate}%"), "inline": true}),
            json!({"name": "Goals", "value": format!("{} for, {} against", s(at(&p, "goals_for")), s(at(&p, "goals_against"))), "inline": true}),
        ];
        if !form.is_empty() {
            fields.push(json!({"name": "Last ranked games", "value": form.join(" "), "inline": false}));
        }
        let mut e = Map::new();
        e.insert("title".into(), at(&p, "username").clone());
        e.insert("color".into(), json!(rank_color(&rank).unwrap_or(BOT_GREY)));
        e.insert("fields".into(), Value::Array(fields));
        if !since.is_empty() {
            e.insert("footer".into(), json!({"text": format!("On RinkSide since {since}")}));
        }
        if !self.site.is_empty() {
            e.insert("url".into(), json!(self.profile_url(&s(at(&p, "username")))));
        }
        let avatar = at(&p, "avatar");
        let thumb = if py::truthy(avatar) { s(avatar) } else { self.rank_image(&rank) };
        if !thumb.is_empty() {
            e.insert("thumbnail".into(), json!({"url": thumb}));
        }
        Ok((Value::Object(e), false))
    }

    /// Who's playing: club against club, one player against another, else the names.
    fn who(g: &Value) -> String {
        let name = |p: &Value| -> String {
            match p {
                Value::String(n) => n.clone(),
                _ => {
                    let u = at(p, "username");
                    if py::truthy(u) { s(u) } else { String::new() }
                }
            }
        };
        let clubs = at(g, "clubs").as_array().cloned().unwrap_or_default();
        if clubs.len() == 2 {
            return clubs
                .iter()
                .map(|c| md(&if py::truthy(at(c, "name")) { s(at(c, "name")) } else { "No club".into() }))
                .collect::<Vec<_>>()
                .join(" vs ");
        }
        let names: Vec<String> =
            at(g, "players").as_array().into_iter().flatten().map(name).filter(|n| !n.is_empty()).map(|n| md(&n)).collect();
        let mode = at(g, "mode");
        if names.len() == 2 && (mode == "Versus" || mode == "Ranked") {
            return format!("{} vs {}", names[0], names[1]);
        }
        let shown = names.iter().take(6).cloned().collect::<Vec<_>>().join(", ");
        if names.len() > 6 { format!("{shown} and {} more", names.len() - 6) } else { shown }
    }

    /// The games on now (the website's Lobbies): each with its live score once a player's game
    /// sent it, who's searching and the drop-ins with open spots.
    fn lobbies(&self, data: &dyn BotData) -> R<Value> {
        let d = data.lobbies()?;
        let games = at(&d, "games").as_array().cloned().unwrap_or_default();
        let mut e = Map::new();
        e.insert("title".into(), json!("Games on now"));
        e.insert("color".into(), json!(BOT_RED));
        if !self.site.is_empty() {
            e.insert("url".into(), json!(format!("{}/#lobbies", self.site)));
        }
        let mut head = Vec::new();
        for q in at(&d, "queues").as_array().into_iter().flatten() {
            let mode = at(q, "mode");
            head.push(format!("**{}** searching for {}", int0(at(q, "players"))?, md(&if py::truthy(mode) { s(mode) } else { String::new() })));
        }
        for g in &games {
            let players = at(g, "players").as_array().map_or(0, Vec::len) as i64;
            let spots = int0(at(g, "capacity"))? - players;
            let mode = if py::truthy(at(g, "mode")) { s(at(g, "mode")) } else { String::new() };
            if !py::truthy(at(g, "playing")) && mode.starts_with("EASHL Drop") && spots > 0 {
                head.push(format!("{}: **{spots}** {}", md(&s(at(g, "mode"))), if spots == 1 { "spot" } else { "spots" } ));
            }
        }
        let playing: Vec<&Value> = games.iter().filter(|g| py::truthy(at(g, "playing"))).collect();
        let mut fields = Vec::new();
        for g in playing.iter().take(MAX_GAMES) {
            let sc = at(g, "score");
            let when = if py::truthy(sc) {
                [at(sc, "period"), at(sc, "clock")]
                    .iter()
                    .map(|x| if py::truthy(x) { s(x) } else { String::new() })
                    .filter(|x| !x.is_empty())
                    .collect::<Vec<_>>()
                    .join(" ")
            } else if int0(at(g, "minutes"))? != 0 {
                format!("started {} min ago", int(at(g, "minutes"))?)
            } else {
                "started just now".into()
            };
            let mut lines = Vec::new();
            if py::truthy(sc) {
                lines.push(format!(
                    "**{} {} - {} {}**",
                    md(&s(at(sc, "away"))),
                    int(at(sc, "away_score"))?,
                    int(at(sc, "home_score"))?,
                    md(&s(at(sc, "home")))
                ));
            }
            let who = Self::who(g);
            lines.push(if who.is_empty() { "-".into() } else { who });
            let mode = if py::truthy(at(g, "mode")) { s(at(g, "mode")) } else { "Game".into() };
            fields.push(json!({"name": format!("{} \u{b7} {when}", md(&mode)), "value": lines.join("\n"), "inline": false}));
        }
        if !fields.is_empty() {
            e.insert("fields".into(), Value::Array(fields));
        }
        let setting_up = games.iter().filter(|g| !py::truthy(at(g, "playing"))).count();
        if playing.is_empty() {
            head.push("No games being played right now.".into());
        }
        if setting_up != 0 {
            head.push(format!("{setting_up} {} being set up.", if setting_up == 1 { "game" } else { "games" }));
        }
        if games.is_empty() && py::truthy(at(&d, "players")) {
            head.push(format!("{} in the game's lobby rooms.", int(at(&d, "players"))?));
        }
        e.insert("description".into(), json!(head.join("\n")));
        let more = playing.len() as i64 - MAX_GAMES as i64;
        let footer = if more > 0 { format!("And {more} more on the website.") } else { "Live on the website's Lobbies.".into() };
        e.insert("footer".into(), json!({"text": footer}));
        Ok(Value::Object(e))
    }

    /// Whether the servers are healthy, from the match server's /api/status; reused for
    /// STATUS_TTL. Answers even when the match server can't be reached.
    fn status(&self, data: &dyn BotData) -> R<Value> {
        let mut cache = self.status_cache.lock().unwrap(); // askers wait for one fetch
        if let Some((t, embed)) = cache.as_ref() {
            if t.elapsed() < STATUS_TTL {
                return Ok(embed.clone());
            }
        }
        let (st, ms) = data.status();
        let embed = status_embed(st.as_ref(), ms)?;
        *cache = Some((Instant::now(), embed.clone()));
        Ok(embed)
    }
}

fn note(title: &str, text: &str, color: i64, url: &str) -> Value {
    let mut e = json!({"title": title, "description": text, "color": color});
    if !url.is_empty() {
        e["url"] = json!(url);
    }
    e
}

/// `s`: /api/status, None when the match server didn't answer; `ms`: how long it took.
fn status_embed(st: Option<&Value>, ms: i64) -> R<Value> {
    let (mut down, mut degraded, mut fields) = (Vec::new(), Vec::new(), Vec::new());
    match st {
        None => {
            down.push("Match server");
            fields.push(json!({"name": "Match server", "value": "Not reachable", "inline": true}));
            for name in ["Blaze (login and lobbies)", "Game tunnel"] {
                fields.push(json!({"name": name, "value": "Unknown while the match server is down", "inline": true}));
            }
        }
        Some(st) => {
            if ms > SLOW_MS {
                degraded.push("Match server is slow");
            }
            fields.push(json!({"name": "Match server", "inline": true,
                               "value": format!("Up {}\nAnswered in {ms} ms", span(at(st, "uptime_s"))?)}));
            let blaze = at(st, "blaze");
            let text = if py::truthy(at(blaze, "up")) {
                let matches = at(st, "matches");
                format!(
                    "Up, reporting for {}\n{} players online, {} {} in progress",
                    span(at(blaze, "reporting_s"))?,
                    s(at(blaze, "players")),
                    s(matches),
                    if is_n(matches, 1.0) { "match" } else { "matches" }
                )
            } else {
                down.push("Blaze (login and lobbies)");
                "Not responding: no report from it lately".into()
            };
            fields.push(json!({"name": "Blaze (login and lobbies)", "value": text, "inline": true}));
            let tg = at(st, "tunnel_games");
            fields.push(json!({"name": "Game tunnel", "inline": true,
                               "value": format!("{} {} connected", s(tg), if is_n(tg, 1.0) { "game" } else { "games" })}));
        }
    }
    let lat = st.map_or(&NULL, |st| at(st, "latency"));
    let ping = if py::truthy(lat) {
        if num(at(lat, "rtt_ms"))? >= POOR_RTT_MS || num(at(lat, "loss_pct"))? >= POOR_LOSS_PCT {
            degraded.push("Players' connections are poor");
        }
        let window = num(at(lat, "window_s"))?;
        let minutes = if at(lat, "window_s").is_f64() { py::float_repr((window / 60.0).floor()) } else { ((window as i64).div_euclid(60)).to_string() };
        format!(
            "**{} ms** average ping, {} ms jitter, {}% loss\n{} players in games, last {minutes} min{}",
            s(at(lat, "rtt_ms")),
            s(at(lat, "jitter_ms")),
            s(at(lat, "loss_pct")),
            s(at(lat, "players")),
            if py::truthy(at(lat, "poor")) { format!(", {} poor", s(at(lat, "poor"))) } else { String::new() }
        )
    } else if st.is_some() {
        "No ping data (no games in the last 5 min)".into()
    } else {
        "Unknown".into()
    };
    fields.push(json!({"name": "Latency", "value": ping, "inline": true}));
    let release = st.map_or(&NULL, |st| at(st, "release"));
    let mut notes = vec![if py::truthy(release) { format!("Release {}", md(&s(release))) } else { "Release unknown".into() }];
    if let Some(at_) = st.map(|st| at(st, "restart_at")).filter(|r| py::truthy(r)) {
        notes.push(format!("Restart announced for <t:{}:R>", int(at_)?));
    }
    fields.push(json!({"name": "Release", "value": notes.join("\n"), "inline": true}));
    let (head, color) = if !down.is_empty() {
        (format!("Down: {}", down.join(", ")), BOT_RED)
    } else if !degraded.is_empty() {
        (format!("Degraded: {}", degraded.join(", ")), BOT_AMBER)
    } else {
        ("All systems normal".into(), BOT_GREEN)
    };
    Ok(json!({"title": "RinkSide servers", "description": format!("**{head}**"), "color": color, "fields": fields,
              "timestamp": chrono::Utc::now().format("%Y-%m-%dT%H:%M:%SZ").to_string(),
              "footer": {"text": "Data taken at the time shown. If this command doesn't answer at all, the whole server is down."}}))
}
