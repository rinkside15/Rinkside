//! The embeds the Discord webhook posts (webhook.rs; documentation/servers/discord-webhook.md):
//! one function per event. What a player did is posted under their name and Discord picture (none
//! when no Discord account is linked); what the servers did, as RinkSide. Every player embed ends
//! with the account id and Discord id. Every function returns at once when the webhook is off.

use crate::accounts::Accounts;
use crate::presence::Presence;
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

    /// The footer, plain text (a mention does not work there; it is the first field): "Account ID
    /// 12 · Discord ID 1234".
    fn ids(&self) -> String {
        let account = self.uid.map_or_else(|| "no account".into(), |u| format!("Account ID {u}"));
        match &self.discord {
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

    /// An embed of theirs: their name and picture, the ids, and the Discord mention as its first
    /// inline field (the event's own fields follow it on the same row).
    fn embed(&self, title: &str, color: u32) -> Embed {
        Embed::new(title, color).from(self.sender()).footer(&self.ids()).field("Discord", &self.mention(), true)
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

/// "Joined game 78 · Versus": what happened, the game and its mode (left out when not known).
fn game_title(what: &str, game: &str, mode: &str) -> String {
    let mut t = what.to_string();
    if !game.is_empty() && game != "0" {
        t = format!("{t} {game}");
    }
    if !mode.is_empty() {
        t = format!("{t} · {mode}");
    }
    t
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
    let e = p.embed("", color).chat().author(&place).description(&escape(text));
    match refused {
        Some(why) => e.field("Refused", &escape(why), true),
        None => e,
    }
}

/// Two sides of a game as inline columns, each headed by its team (and goals when known) with its
/// players under it. `sides`: the players' own scoreboards (presence), when fresh; else two players
/// are a column each and more are one list.
fn team_columns(e: Embed, accounts: &Accounts, presence: &Presence, players: &[String], with_score: bool) -> Embed {
    let score = presence.score_of(players);
    let lines = |names: &[String]| names.iter().map(|n| who(accounts, None, n).line()).collect::<Vec<_>>().join("\n");
    if let (Some(sc), Some((away, home))) = (score.as_ref(), presence.sides_of(players, score.as_ref())) {
        let head = |side: &str| {
            let team = sc.get(side).and_then(Value::as_str).unwrap_or(side);
            match sc.get(&format!("{side}_score")).filter(|_| with_score) {
                Some(g) => format!("{team} · {g}"),
                None => team.to_string(),
            }
        };
        let rest: Vec<String> = players.iter().filter(|p| !away.contains(p) && !home.contains(p)).cloned().collect();
        let e = e.field(&format!("Away · {}", head("away")), &lines(&away), true).field(&format!("Home · {}", head("home")), &lines(&home), true);
        return if rest.is_empty() { e } else { e.field("Side not known", &lines(&rest), false) };
    }
    match players {
        [a, b] => e.field("Team 1", &lines(std::slice::from_ref(a)), true).field("Team 2", &lines(std::slice::from_ref(b)), true),
        _ => e.field("Players", &lines(players), false),
    }
}

/// The team a player's own scoreboard has them on ("DET"), when fresh.
fn team_of(presence: &Presence, player: &str) -> Option<String> {
    let names = [player.to_string()];
    let score = presence.score_of(&names)?;
    let (away, home) = presence.sides_of(&names, Some(&score))?;
    let side = if !away.is_empty() { "away" } else if !home.is_empty() { "home" } else { return None };
    score.get(side).and_then(Value::as_str).map(String::from)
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
    webhook::send(p.embed("Created an account", color::ACCOUNT_CREATED).field("Signed up with", how, true));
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
    webhook::send(Embed::new(title, color::DISCORD_LINK).from(p.sender()).footer(&p.ids()).field("Discord", &mention, true));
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
    webhook::send(p.embed("Sign-in refused: banned machine", color::MACHINE_BAN).field("Banned through", &escape(source), true));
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
pub fn result(accounts: &Accounts, presence: &Presence, match_id: &str, mode: &Value, host: &str, guest: &str, host_score: &Value, guest_score: &Value) {
    if !webhook::enabled() {
        return;
    }
    let (h, g) = (who(accounts, None, host), who(accounts, None, guest));
    let (hs, gs) = (py::str_of(host_score), py::str_of(guest_score));
    let line = match (hs.parse::<i64>(), gs.parse::<i64>()) {
        (Ok(a), Ok(b)) if a > b => format!("**{}** won {a}-{b}", escape(host)),
        (Ok(a), Ok(b)) if b > a => format!("**{}** won {b}-{a}", escape(guest)),
        _ => format!("Tied {hs}-{gs}"),
    };
    // A column per side: its team (from the players' scoreboards, when fresh) and goals, the player under it.
    let head = |name: &str, n: usize, goals: &str| match team_of(presence, name) {
        Some(team) => format!("{team} · {goals}"),
        None => format!("Team {n} · {goals}"),
    };
    let e = Embed::new(format!("{} result", mode_name(&py::str_of(mode))).trim_start(), color::RESULT)
        .description(&line)
        .field(&head(host, 1, &hs), &h.line(), true)
        .field(&head(guest, 2, &gs), &g.line(), true)
        .footer(&format!("Match {match_id}"));
    webhook::send(e);
}

/// A forfeit Blaze reported (/api/server/forfeit).
pub fn forfeit(accounts: &Accounts, presence: &Presence, match_id: &str, mode: &Value, quitter: &str, opponent: &str, elapsed: &Value, voided: bool) {
    if !webhook::enabled() {
        return;
    }
    let (q, o) = (who(accounts, None, quitter), who(accounts, None, opponent));
    let mode = mode_name(&py::str_of(mode));
    let title = if voided { format!("{mode} game voided (no forfeit)") } else { format!("{mode} forfeit") };
    let head = |what: &str, name: &str| match team_of(presence, name) {
        Some(team) => format!("{what} · {team}"),
        None => what.to_string(),
    };
    let e = Embed::new(title.trim_start(), color::FORFEIT)
        .description(&format!("**{}** left the game against **{}**", escape(quitter), escape(opponent)))
        .field(&head("Left", quitter), &q.line(), true)
        .field(&head("Stayed", opponent), &o.line(), true)
        .field("Played", &clock(&py::str_of(elapsed)), true)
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
pub fn blaze_event(accounts: &Accounts, presence: &Presence, ev: &Value) -> bool {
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
    let names: Vec<String> = ev.get("players").and_then(Value::as_array).into_iter().flatten().filter_map(Value::as_str).map(String::from).collect();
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
            let what = if ev.get("matchmade") == Some(&Value::Bool(true)) { "Matchmade into game" } else { "Opened game" };
            player().embed(&game_title(what, &game, mode), color::GAME_CREATED).field("Network", &escape(s(ev, "topology")), true)
        }
        "player_joined" => player().embed(&game_title("Joined game", &game, mode), color::PLAYER_JOINED)
            .field("Players", &format!("{}/{}", n(ev, "players"), n(ev, "capacity")), true),
        "player_left" => player().embed(&game_title("Left game", &game, mode), color::PLAYER_LEFT)
            .field("Reason", &capital(&s(ev, "reason").replace('_', " ").to_lowercase()), true)
            .field("Players left", &n(ev, "players"), true),
        "match_started" | "game_ended" => {
            let ended = s(ev, "kind") == "game_ended";
            let (what, c) = if ended { ("Game ended: game", color::GAME_ENDED) } else { ("Match started: game", color::MATCH_STARTED) };
            // The teams side by side (the final score in their heads once it ended), then how long.
            team_columns(Embed::new(&game_title(what, &game, mode), c), accounts, presence, &names, ended)
                .field("Played", &clock(&n(ev, "played_seconds")), true)
        }
        "relay_failure" => Embed::new(&game_title("Relay failure: game", &game, ""), color::RELAY_FAILURE).description(&escape(s(ev, "why"))),
        "server" => Embed::new(s(ev, "title"), color::SERVER).description(&escape(s(ev, "detail"))).footer(&if slot.is_empty() { String::new() } else { format!("Blaze slot {slot}") }),
        "dropped" => Embed::new("Blaze events dropped", color::DROPPED)
            .description(&format!("{} events did not fit Blaze's queue and were not sent.", n(ev, "count"))),
        _ => return false,
    };
    webhook::send(e);
    true
}
