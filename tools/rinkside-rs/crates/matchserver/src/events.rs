//! The embeds the Discord webhook posts (webhook.rs; documentation/servers/discord-webhook.md):
//! one function per event. What a player did is posted under their name and Discord picture (none
//! when no Discord account is linked); what the servers did, as RinkSide. Every player embed ends
//! with the account id and Discord id. Every function returns at once when the webhook is off.

use crate::accounts::Accounts;
use crate::py;
use crate::webhook::{self, escape, Embed, Sender};

/// One color per kind of event, so the channel reads at a glance.
mod color {
    pub const GLOBAL_CHAT: u32 = 0x3B82F6; // blue
    pub const GAME_CHAT: u32 = 0x22C55E; // green
    pub const LOBBY_CHAT: u32 = 0x14B8A6; // teal: lobby rooms and club lobbies
    pub const CHAT_REFUSED: u32 = 0xEF4444; // red
    pub const ACCOUNT_CREATED: u32 = 0xA855F7; // purple
    pub const WENT_ONLINE: u32 = 0x6366F1; // indigo
    pub const DISCORD_LINK: u32 = 0x5865F2; // Discord blurple
    pub const ADMIN: u32 = 0xF43F5E; // rose
    pub const MACHINE_BAN: u32 = 0xB91C1C; // dark red
    pub const UPLOAD: u32 = 0xEAB308; // yellow: reports and desync traces
    pub const GAME_CREATED: u32 = 0xF59E0B; // amber
    pub const PLAYER_JOINED: u32 = 0x84CC16; // lime
    pub const PLAYER_LEFT: u32 = 0xF97316; // orange
    pub const MATCH_STARTED: u32 = 0x06B6D4; // cyan
    pub const GAME_ENDED: u32 = 0x64748B; // slate
    pub const RESULT: u32 = 0x10B981; // emerald
    pub const FORFEIT: u32 = 0xEC4899; // pink
    pub const RELAY_FAILURE: u32 = 0x991B1B; // deep red
    pub const SERVER: u32 = 0x9CA3AF; // light gray
    pub const DROPPED: u32 = 0x7F1D1D; // maroon
}
use serde_json::Value;

/// A player as the embeds show them: the account, and its linked Discord account if any.
struct Who {
    name: String,
    uid: Option<i64>,
    /// Discord id, Discord name, picture.
    discord: Option<(String, String, Option<String>)>,
}

/// The player `uid` (or, without it, the account named `name`: Blaze sends account names).
fn who(accounts: &Accounts, uid: Option<i64>, name: &str) -> Who {
    let uid = uid.or_else(|| accounts.resolve(name).ok().flatten().map(|(u, _)| u));
    let discord = uid.and_then(|u| accounts.discord_info(u).ok()).and_then(|info| {
        let d = info.get("discord")?.as_object()?;
        let id = d.get("id").and_then(Value::as_str).filter(|s| !s.is_empty())?.to_string();
        let dname = d.get("name").and_then(Value::as_str).unwrap_or("").to_string();
        let avatar = d.get("avatar").and_then(Value::as_str).filter(|a| !a.is_empty()).map(String::from);
        Some((id, dname, avatar))
    });
    Who { name: name.to_string(), uid, discord }
}

impl Who {
    /// The message's name and picture: theirs.
    fn sender(&self) -> Sender {
        Sender { name: self.name.clone(), avatar: self.discord.as_ref().and_then(|d| d.2.clone()) }
    }

    fn avatar(&self) -> Option<&str> {
        self.discord.as_ref().and_then(|d| d.2.as_deref())
    }

    /// `<@id>` (clickable, pings nobody), or "not linked".
    fn mention(&self) -> String {
        match &self.discord {
            Some((id, _, _)) => format!("<@{id}>"),
            None => "not linked".into(),
        }
    }

    /// The footer: "Account ID 12 · Discord ID 1234" (the Discord name, which can change, in the mention).
    fn ids(&self) -> String {
        let account = self.uid.map_or_else(|| "no account".into(), |u| format!("Account ID {u}"));
        match &self.discord {
            Some((id, dname, _)) if !dname.is_empty() => format!("{account} · Discord ID {id} (@{dname})"),
            Some((id, _, _)) => format!("{account} · Discord ID {id}"),
            None => format!("{account} · no Discord linked"),
        }
    }

    /// One line of a player list: the name in bold and the mention.
    fn line(&self) -> String {
        match &self.discord {
            Some((id, _, _)) => format!("**{}** <@{id}>", escape(&self.name)),
            None => format!("**{}**", escape(&self.name)),
        }
    }

    /// An embed of theirs: their name and picture, the mention, the ids.
    fn embed(&self, title: &str, color: u32) -> Embed {
        Embed::new(title, color).from(self.sender()).footer(&self.ids())
    }
}

fn s<'a>(v: &'a Value, key: &str) -> &'a str {
    v.get(key).and_then(Value::as_str).unwrap_or("")
}

fn n(v: &Value, key: &str) -> String {
    match v.get(key) {
        Some(Value::Number(x)) => x.to_string(),
        Some(Value::String(x)) => x.clone(),
        _ => String::new(),
    }
}

/// Seconds as m:ss (or h:mm:ss); empty when not a number.
fn clock(secs: &str) -> String {
    let Ok(t) = secs.parse::<f64>() else { return String::new() };
    let t = t.max(0.0).round() as i64;
    if t >= 3600 { format!("{}:{:02}:{:02}", t / 3600, t / 60 % 60, t % 60) } else { format!("{}:{:02}", t / 60, t % 60) }
}

/// A mode as Blaze or the match server names it ("ranked_versus" -> "Ranked Versus").
fn mode_name(mode: &str) -> String {
    mode.split('_').filter(|w| !w.is_empty()).map(capital).collect::<Vec<_>>().join(" ")
}

fn capital(s: &str) -> String {
    let mut c = s.chars();
    match c.next() {
        Some(f) => f.to_uppercase().collect::<String>() + c.as_str(),
        None => String::new(),
    }
}

/// A chat line's embed: where it was said above, the text, the Discord mention, the ids.
fn chat_embed(p: &Who, place: &str, color: u32, text: &str, refused: Option<&str>) -> Embed {
    let (place, color) = match refused {
        Some(_) => (format!("{place} · not sent"), color::CHAT_REFUSED),
        None => (place.to_string(), color),
    };
    let mut e = p.embed("", color).author(&place).description(&escape(text));
    if p.discord.is_some() {
        e = e.field("Discord", &p.mention(), true);
    }
    match refused {
        Some(why) => e.field("Refused", &escape(why), true),
        None => e,
    }
}

// -- chat --------------------------------------------------------------------------------------

/// A global chat line; `refused` says why it reached no one (a mute).
pub fn global_chat(accounts: &Accounts, uid: i64, name: &str, text: &Value, refused: Option<&str>) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, Some(uid), name);
    webhook::send(chat_embed(&p, "Global chat", color::GLOBAL_CHAT, &py::str_of(text), refused));
}

// -- accounts ----------------------------------------------------------------------------------

/// A new account (`how`: password or Discord). Its address is not posted (the admin page has it).
pub fn account_created(accounts: &Accounts, uid: i64, name: &str, how: &str, _ip: &str) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, Some(uid), name);
    webhook::send(p.embed("Created an account", color::ACCOUNT_CREATED).field("Signed up with", how, true).field("Discord", &p.mention(), true));
}

/// A game ticket: the player starts online play.
pub fn online_sign_in(accounts: &Accounts, uid: i64, name: &str, version: &Value, platform: &Value) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, Some(uid), name);
    let version = if py::truthy(version) { py::str_of(version) } else { "?".into() };
    let platform = if py::truthy(platform) { capital(&py::str_of(platform)) } else { "Windows".into() };
    webhook::send(p.embed("Went online", color::WENT_ONLINE).field("Version", &escape(&version), true).field("Platform", &escape(&platform), true));
}

/// Discord linked to an account, or unlinked (`discord`: the mention of the account it had).
pub fn discord_link(accounts: &Accounts, uid: i64, name: &str, linked: bool, discord: Option<String>) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, Some(uid), name);
    let title = if linked { "Linked Discord" } else { "Unlinked Discord" };
    let mention = discord.unwrap_or_else(|| p.mention());
    webhook::send(p.embed(title, color::DISCORD_LINK).field("Discord", &mention, true));
}

/// The Discord account an account has linked now (its mention), before an unlink takes it away.
pub fn linked_discord(accounts: &Accounts, uid: i64) -> Option<String> {
    if !webhook::enabled() {
        return None;
    }
    let p = who(accounts, Some(uid), "");
    p.discord.is_some().then(|| p.mention())
}

// -- moderation --------------------------------------------------------------------------------

/// An admin's action (AdminDashboard::log): bans, mutes, roles, resets, match edits, restart
/// warnings. Posted under the admin's name; a player target's picture at the right.
pub fn admin_action(accounts: &Accounts, admin: &str, action: &str, target: &str, detail: &str) {
    if !webhook::enabled() {
        return;
    }
    let a = who(accounts, None, admin);
    let mut e = Embed::new(&capital(action), color::ADMIN).from(a.sender()).author("Admin action");
    // A player's name (an account of that name), else a match id or "servers".
    let t = who(accounts, None, target);
    e = if t.uid.is_some() {
        e.thumbnail(t.avatar()).field("Target", &escape(target), true).field("Discord", &t.mention(), true).footer(&format!("Target: {}", t.ids()))
    } else {
        e.field("Target", &escape(target), true)
    };
    webhook::send(e.field("Detail", &escape(detail), false));
}

/// A sign-in refused because the machine is banned.
pub fn machine_ban_refused(accounts: &Accounts, uid: i64, name: &str, source: &str) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, Some(uid), name);
    webhook::send(p.embed("Sign-in refused: banned machine", color::MACHINE_BAN).field("Banned through", &escape(source), false));
}

/// A problem report or desync trace uploaded.
pub fn upload(accounts: &Accounts, name: &str, what: &str, file: &str, bytes: usize) {
    if !webhook::enabled() {
        return;
    }
    let p = who(accounts, None, name);
    webhook::send(p.embed(&format!("Sent a {}", what.to_lowercase()), color::UPLOAD).field("File", &escape(file), true).field("Size", &format!("{} KB", bytes.div_ceil(1024)), true));
}

// -- games -------------------------------------------------------------------------------------

/// A finished game Blaze reported (/api/server/results).
pub fn result(accounts: &Accounts, match_id: &str, mode: &Value, host: &str, guest: &str, host_score: &Value, guest_score: &Value) {
    if !webhook::enabled() {
        return;
    }
    let (h, g) = (who(accounts, None, host), who(accounts, None, guest));
    let score = format!("**{}**  {} - {}  **{}**", escape(host), py::str_of(host_score), py::str_of(guest_score), escape(guest));
    let e = Embed::new(&format!("{} result", mode_name(&py::str_of(mode))), color::RESULT)
        .description(&score)
        .field("Players", &format!("{}\n{}", h.line(), g.line()), false)
        .footer(&format!("Match {match_id}"));
    webhook::send(e);
}

/// A forfeit Blaze reported (/api/server/forfeit).
pub fn forfeit(accounts: &Accounts, match_id: &str, mode: &Value, quitter: &str, opponent: &str, elapsed: &Value, voided: bool) {
    if !webhook::enabled() {
        return;
    }
    let (q, o) = (who(accounts, None, quitter), who(accounts, None, opponent));
    let title = if voided { "Game voided (no forfeit)" } else { "Forfeit" };
    let e = Embed::new(title, color::FORFEIT)
        .description(&format!("**{}** left the game against **{}**", escape(quitter), escape(opponent)))
        .field("Mode", &mode_name(&py::str_of(mode)), true)
        .field("Played", &clock(&py::str_of(elapsed)), true)
        .field("Players", &format!("{}\n{}", q.line(), o.line()), false)
        .footer(&format!("Match {match_id}"));
    webhook::send(e);
}

// -- servers -----------------------------------------------------------------------------------

pub fn server(title: &str, detail: &str) {
    if !webhook::enabled() {
        return;
    }
    webhook::send(Embed::new(title, color::SERVER).description(detail));
}

// -- Blaze's events (POST /api/server/events) --------------------------------------------------

const BLAZE_KINDS: &[&str] =
    &["chat", "game_created", "player_joined", "player_left", "match_started", "game_ended", "relay_failure", "server", "dropped"];

/// One event Blaze sent (blazeserver/src/state/events.rs). False (skipped) when it is not an
/// object or its kind is unknown.
pub fn blaze_event(accounts: &Accounts, ev: &Value) -> bool {
    if !BLAZE_KINDS.contains(&s(ev, "kind")) {
        return false;
    }
    if !webhook::enabled() {
        return true;
    }
    let slot = s(ev, "slot");
    let game = n(ev, "game");
    let mode = s(ev, "mode");
    let player = || who(accounts, None, s(ev, "name"));
    let players = || -> String {
        let names = ev.get("players").and_then(Value::as_array).into_iter().flatten().filter_map(Value::as_str);
        names.map(|n| who(accounts, None, n).line()).collect::<Vec<_>>().join("\n")
    };
    let e = match s(ev, "kind") {
        "chat" => {
            let target = n(ev, "target");
            let mut place = match s(ev, "where") {
                "game" if target != "0" && !target.is_empty() => format!("Game chat · Game {target}"),
                "game" => "Game chat".to_string(),
                "room" => format!("Lobby room chat · Room {target}"),
                "club" => format!("Club lobby chat · Lobby {target}"),
                other => format!("{} chat", capital(other)),
            };
            if !mode.is_empty() {
                place = format!("{place} · {mode}");
            }
            let color = if s(ev, "where") == "game" { color::GAME_CHAT } else { color::LOBBY_CHAT };
            let blocked = Some(s(ev, "blocked")).filter(|b| !b.is_empty());
            chat_embed(&player(), &place, color, s(ev, "text"), blocked)
        }
        "game_created" => {
            let how = if ev.get("matchmade") == Some(&Value::Bool(true)) { "Matchmaking" } else { "Created" };
            player().embed(&format!("Opened game {game}"), color::GAME_CREATED)
                .field("Mode", &escape(mode), true)
                .field("How", how, true)
                .field("Network", &escape(s(ev, "topology")), true)
        }
        "player_joined" => player().embed(&format!("Joined game {game}"), color::PLAYER_JOINED)
            .field("Mode", &escape(mode), true)
            .field("Players", &format!("{}/{}", n(ev, "players"), n(ev, "capacity")), true),
        "player_left" => player().embed(&format!("Left game {game}"), color::PLAYER_LEFT)
            .field("Mode", &escape(mode), true)
            .field("Reason", &escape(&s(ev, "reason").replace('_', " ").to_lowercase()), true)
            .field("Players left", &n(ev, "players"), true),
        "match_started" | "game_ended" => {
            let (title, c) = if s(ev, "kind") == "match_started" { ("Match started", color::MATCH_STARTED) } else { ("Game ended", color::GAME_ENDED) };
            Embed::new(&format!("{title} · Game {game}"), c)
                .field("Mode", &escape(mode), true)
                .field("Played", &clock(&n(ev, "played_seconds")), true)
                .field("Players", &players(), false)
        }
        "relay_failure" => Embed::new(&format!("Relay failure · Game {game}"), color::RELAY_FAILURE).description(&escape(s(ev, "why"))),
        "server" => Embed::new(s(ev, "title"), color::SERVER).description(&escape(s(ev, "detail"))).footer(&if slot.is_empty() { String::new() } else { format!("Blaze slot {slot}") }),
        "dropped" => Embed::new("Blaze events dropped", color::DROPPED)
            .description(&format!("{} events did not fit Blaze's queue and were not sent.", n(ev, "count"))),
        _ => return false,
    };
    webhook::send(e);
    true
}
