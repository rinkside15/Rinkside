//! The embeds the Discord webhook posts (webhook.rs; documentation/servers/discord-webhook.md):
//! one function per event, each naming the account and its linked Discord account. Every function
//! returns at once when the webhook is off.

use crate::accounts::Accounts;
use crate::py;
use crate::webhook::{self, escape, Embed, AMBER, BLUE, GRAY, GREEN, PURPLE, RED, TEAL};
use serde_json::Value;

/// `<@id> (name)` of the account's linked Discord account; None when it has none (or the lookup failed).
fn discord_of(accounts: &Accounts, uid: i64) -> Option<String> {
    let info = accounts.discord_info(uid).ok()?;
    let d = info.get("discord")?.as_object()?;
    let id = d.get("id").and_then(Value::as_str).filter(|s| !s.is_empty())?;
    let name = d.get("name").and_then(Value::as_str).unwrap_or("");
    Some(if name.is_empty() { format!("<@{id}>") } else { format!("<@{id}> ({})", escape(name)) })
}

/// The account of a name Blaze sends (its player names are account names).
fn uid_of(accounts: &Accounts, name: &str) -> Option<i64> {
    accounts.resolve(name).ok().flatten().map(|(uid, _)| uid)
}

/// The player and Discord fields.
fn with_player(e: Embed, accounts: &Accounts, label: &str, uid: Option<i64>, name: &str) -> Embed {
    let uid = uid.or_else(|| uid_of(accounts, name));
    let discord = uid.and_then(|u| discord_of(accounts, u)).unwrap_or_else(|| "not linked".into());
    e.field(label, &escape(name), true).field("Discord", &discord, true)
}

/// Several players, one line each with their Discord account.
fn player_lines(accounts: &Accounts, names: &[String]) -> String {
    names
        .iter()
        .map(|n| match uid_of(accounts, n).and_then(|u| discord_of(accounts, u)) {
            Some(d) => format!("{} - {d}", escape(n)),
            None => escape(n),
        })
        .collect::<Vec<_>>()
        .join("\n")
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

// -- chat --------------------------------------------------------------------------------------

/// A global chat line; `refused` says why it reached no one (a mute).
pub fn global_chat(accounts: &Accounts, uid: i64, name: &str, text: &Value, refused: Option<&str>) {
    if !webhook::enabled() {
        return;
    }
    let text = py::str_of(text);
    let (title, color) = match refused {
        Some(_) => ("Global chat (not sent)", RED),
        None => ("Global chat", BLUE),
    };
    let e = with_player(Embed::new(title, color).description(&escape(&text)), accounts, "Player", Some(uid), name);
    webhook::send(match refused {
        Some(why) => e.field("Refused", why, false),
        None => e,
    });
}

// -- accounts ----------------------------------------------------------------------------------

pub fn account_created(accounts: &Accounts, uid: i64, name: &str, how: &str, ip: &str) {
    if !webhook::enabled() {
        return;
    }
    let e = with_player(Embed::new("New account", PURPLE), accounts, "Account", Some(uid), name);
    webhook::send(e.field("Signed up with", how, true).footer(&format!("from {ip}")));
}

/// A game ticket: the player starts online play.
pub fn online_sign_in(accounts: &Accounts, uid: i64, name: &str, version: &Value, platform: &Value) {
    if !webhook::enabled() {
        return;
    }
    let e = with_player(Embed::new("Online sign-in", PURPLE), accounts, "Account", Some(uid), name);
    let version = if py::truthy(version) { py::str_of(version) } else { "?".into() };
    let platform = if py::truthy(platform) { py::str_of(platform) } else { "windows".into() };
    webhook::send(e.field("Version", &escape(&version), true).field("Platform", &escape(&platform), true));
}

/// Discord linked to an account (`discord`: `<@id> (name)`), or unlinked.
pub fn discord_link(accounts: &Accounts, uid: i64, name: &str, linked: bool, discord: Option<String>) {
    if !webhook::enabled() {
        return;
    }
    let title = if linked { "Discord linked" } else { "Discord unlinked" };
    let discord = discord.or_else(|| discord_of(accounts, uid)).unwrap_or_else(|| "?".into());
    webhook::send(Embed::new(title, PURPLE).field("Account", &escape(name), true).field("Discord", &discord, true));
}

/// The Discord account an account has linked now, before an unlink takes it away.
pub fn linked_discord(accounts: &Accounts, uid: i64) -> Option<String> {
    if webhook::enabled() { discord_of(accounts, uid) } else { None }
}

// -- moderation --------------------------------------------------------------------------------

/// An admin's action (AdminDashboard::log): bans, mutes, roles, resets, match edits, restart warnings.
pub fn admin_action(accounts: &Accounts, admin: &str, action: &str, target: &str, detail: &str) {
    if !webhook::enabled() {
        return;
    }
    let mut e = Embed::new(&format!("Admin: {action}"), RED).field("Admin", &escape(admin), true);
    // A player's name (an account of that name), else a match id or "servers".
    e = match uid_of(accounts, target) {
        Some(uid) => with_player(e, accounts, "Target", Some(uid), target),
        None => e.field("Target", &escape(target), true),
    };
    webhook::send(e.field("Detail", &escape(detail), false));
}

/// A sign-in refused because the machine is banned.
pub fn machine_ban_refused(accounts: &Accounts, uid: i64, name: &str, source: &str) {
    if !webhook::enabled() {
        return;
    }
    let e = with_player(Embed::new("Sign-in refused: banned machine", RED), accounts, "Account", Some(uid), name);
    webhook::send(e.field("Banned through", &escape(source), false));
}

/// A problem report or desync trace uploaded.
pub fn upload(accounts: &Accounts, name: &str, what: &str, file: &str, bytes: usize) {
    if !webhook::enabled() {
        return;
    }
    let e = with_player(Embed::new(what, AMBER), accounts, "Player", None, name);
    webhook::send(e.field("File", &escape(file), true).field("Size", &format!("{} KB", bytes.div_ceil(1024)), true));
}

// -- games -------------------------------------------------------------------------------------

/// A finished game Blaze reported (/api/server/results).
pub fn result(accounts: &Accounts, match_id: &str, mode: &Value, host: &str, guest: &str, host_score: &Value, guest_score: &Value) {
    if !webhook::enabled() {
        return;
    }
    let score = format!("{} {} - {} {}", escape(host), py::str_of(host_score), py::str_of(guest_score), escape(guest));
    let e = Embed::new("Game result", TEAL).description(&score).field("Mode", &escape(&py::str_of(mode)), true);
    let players = player_lines(accounts, &[host.to_string(), guest.to_string()]);
    webhook::send(e.field("Players", &players, false).footer(&format!("match {match_id}")));
}

/// A forfeit Blaze reported (/api/server/forfeit).
pub fn forfeit(accounts: &Accounts, match_id: &str, mode: &Value, quitter: &str, opponent: &str, elapsed: &Value, voided: bool) {
    if !webhook::enabled() {
        return;
    }
    let title = if voided { "Game voided (no forfeit)" } else { "Forfeit" };
    let e = Embed::new(title, AMBER)
        .description(&format!("{} left {}", escape(quitter), escape(opponent)))
        .field("Mode", &escape(&py::str_of(mode)), true)
        .field("Played", &format!("{} s", py::str_of(elapsed)), true);
    let players = player_lines(accounts, &[quitter.to_string(), opponent.to_string()]);
    webhook::send(e.field("Players", &players, false).footer(&format!("match {match_id}")));
}

// -- servers -----------------------------------------------------------------------------------

pub fn server(title: &str, detail: &str) {
    if !webhook::enabled() {
        return;
    }
    webhook::send(Embed::new(title, GRAY).description(detail));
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
    let footer = |game: &str| match (game.is_empty(), slot.is_empty()) {
        (false, false) => format!("game {game} - Blaze slot {slot}"),
        (false, true) => format!("game {game}"),
        (true, false) => format!("Blaze slot {slot}"),
        (true, true) => String::new(),
    };
    let game = n(ev, "game");
    let mode = s(ev, "mode");
    let e = match s(ev, "kind") {
        "chat" => {
            let place = s(ev, "where");
            let blocked = s(ev, "blocked");
            let (title, color) = match (place, blocked.is_empty()) {
                (_, false) => (format!("{} chat (not sent)", capital(place)), RED),
                ("game", true) => ("Game chat".to_string(), GREEN),
                (_, true) => (format!("{} chat", capital(place)), TEAL),
            };
            let mut e = with_player(Embed::new(&title, color).description(&escape(s(ev, "text"))), accounts, "Player", None, s(ev, "name"));
            let target = n(ev, "target");
            e = match place {
                "game" => e.field("Game", &target, true),
                "room" => e.field("Room", &target, true),
                "club" => e.field("Club lobby", &target, true),
                _ => e,
            };
            if !mode.is_empty() {
                e = e.field("Mode", &escape(mode), true);
            }
            if !blocked.is_empty() {
                e = e.field("Refused", &escape(blocked), false);
            }
            e.footer(&footer(""))
        }
        "game_created" => {
            let how = if ev.get("matchmade") == Some(&Value::Bool(true)) { "matchmaking" } else { "created" };
            with_player(Embed::new("Game created", AMBER), accounts, "Host", None, s(ev, "name"))
                .field("Mode", &escape(mode), true)
                .field("How", how, true)
                .field("Network", &escape(s(ev, "topology")), true)
                .footer(&footer(&game))
        }
        "player_joined" => with_player(Embed::new("Player joined", AMBER), accounts, "Player", None, s(ev, "name"))
            .field("Mode", &escape(mode), true)
            .field("Players", &format!("{}/{}", n(ev, "players"), n(ev, "capacity")), true)
            .footer(&footer(&game)),
        "player_left" => with_player(Embed::new("Player left", AMBER), accounts, "Player", None, s(ev, "name"))
            .field("Mode", &escape(mode), true)
            .field("Reason", &escape(s(ev, "reason")), true)
            .field("Players left", &n(ev, "players"), true)
            .footer(&footer(&game)),
        "match_started" | "game_ended" => {
            let names: Vec<String> = ev.get("players").and_then(Value::as_array).into_iter().flatten().filter_map(|p| p.as_str().map(String::from)).collect();
            let title = if s(ev, "kind") == "match_started" { "Match started" } else { "Game ended" };
            let mut e = Embed::new(title, AMBER).field("Mode", &escape(mode), true);
            let played = n(ev, "played_seconds");
            if !played.is_empty() {
                e = e.field("Played", &format!("{played} s"), true);
            }
            e.field("Players", &player_lines(accounts, &names), false).footer(&footer(&game))
        }
        "relay_failure" => Embed::new("Relay failure", RED).description(&escape(s(ev, "why"))).footer(&footer(&game)),
        "server" => Embed::new(s(ev, "title"), GRAY).description(&escape(s(ev, "detail"))).footer(&footer("")),
        "dropped" => Embed::new("Blaze events dropped", RED)
            .description(&format!("{} events did not fit Blaze's queue and were not sent.", n(ev, "count")))
            .footer(&footer("")),
        _ => return false,
    };
    webhook::send(e);
    true
}

fn capital(s: &str) -> String {
    let mut c = s.chars();
    match c.next() {
        Some(f) => f.to_uppercase().collect::<String>() + c.as_str(),
        None => String::new(),
    }
}
