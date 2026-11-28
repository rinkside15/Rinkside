//! Presence to the match server (C# `Presence.cs`): every 5 s when it changed, else every 20 s,
//! `{players, rooms, games, slot, draining}`: each signed-in player's status ("In menus",
//! "Queue: Ranked", "Lobby: Team Play", "Playing Versus"), the lobby rooms with who is in them,
//! and the games going on. The answer's `outdated` names are kept and those
//! players signed out, unless they are playing.

use std::collections::BTreeMap;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::{Duration, Instant};

use blaze_proto::types::{DisconnectReason, GameSettings, GameState, UserSessionDisconnectReason};
use serde_json::{json, Value as Json};

use crate::components::matchmaking::rule;
use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::state::games::Gm;
use crate::state::{Player, Server, NOTIFY_USER_SESSION_DISCONNECTED, USER_SESSIONS};

const RESEND: Duration = Duration::from_secs(20);

/// A search's or a game's mode. A game's Drop-In says its format (Skaters); a search's says none.
fn mode_name(mode: &str, club_rules: &str, ranked: bool, skaters: Option<&str>) -> &'static str {
    match mode {
        "1" => if ranked { "Ranked" } else { "Versus" },
        "3" if club_rules.is_empty() || club_rules == "abstain" => "Team Play",
        "3" => match skaters {
            None => "EASHL Drop-In",
            Some("3") => "EASHL Drop-In (3v3)",
            Some(_) => "EASHL Drop-In (5v5)",
        },
        "5" => "EASHL Club",
        "6" => "HUT",
        _ => "Online",
    }
}

pub fn status_of(gm: &Gm, p: &Player) -> String {
    if let Some(q) = gm.queued(p) {
        let ranked = q.req.game_settings.0 & GameSettings::Ranked.0 != 0;
        return format!("Queue: {}", mode_name(&rule(&q.req, "OSDK_gameMode"), &rule(&q.req, "ClubRules"), ranked, None));
    }
    if let Some(g) = gm.game_of(p).and_then(|id| gm.games.get(&id)) {
        let mode = mode_name(g.attr("OSDK_gameMode").unwrap_or(""), g.attr("ClubRules").unwrap_or(""), g.is_ranked(), Some(g.attr("Skaters").unwrap_or("")));
        return if g.data.game_state == GameState::IN_GAME { format!("Playing {mode}") } else { format!("Lobby: {mode}") };
    }
    "In menus".to_string()
}

/// The games going on, for the website. Club games' players by club need the database (off).
fn games(gm: &Gm) -> Vec<Json> {
    gm.games.values().filter_map(|g| {
        let mut players: Vec<&str> = g.members.iter().filter_map(|m| m.entry.player_name.as_deref()).filter(|n| !n.is_empty()).collect();
        if players.is_empty() {
            return None;
        }
        players.sort_by_key(|n| n.to_lowercase());
        let d = &g.data;
        let caps: u32 = d.slot_capacities.iter().flatten().map(|&c| c as u32).sum();
        Some(json!({
            "id": d.game_id.to_string(),
            "mode": mode_name(g.attr("OSDK_gameMode").unwrap_or(""), g.attr("ClubRules").unwrap_or(""), g.is_ranked(), Some(g.attr("Skaters").unwrap_or(""))),
            "playing": d.game_state == GameState::IN_GAME,
            "minutes": g.in_game_since.map_or(0, |t| t.elapsed().as_secs() / 60),
            "capacity": if d.slot_capacities.as_ref().is_some_and(|c| !c.is_empty()) { caps } else { d.max_player_capacity as u32 },
            "players": players,
            "clubs": null,
        }))
    }).collect()
}

pub async fn run(srv: Arc<Server>) {
    if srv.cfg.match_server_url.is_empty() || srv.cfg.match_server_key.is_empty() {
        return;
    }
    let mut last = String::new();
    let mut last_at: Option<Instant> = None;
    let mut tick = tokio::time::interval(Duration::from_secs(5));
    tick.tick().await;
    loop {
        tick.tick().await;
        let body = {
            let gm = srv.gm.lock().unwrap();
            // Observers are no players.
            let players: BTreeMap<String, String> = srv.players().iter()
                .filter(|p| !p.name.is_empty() && !p.name.starts_with('@'))
                .map(|p| (p.name.clone(), status_of(&gm, p))).collect();
            json!({"players": players, "rooms": crate::components::rooms::presence_snapshot(), "games": games(&gm), "slot": srv.cfg.slot,
                "draining": srv.draining.load(Ordering::SeqCst)}).to_string()
        };
        if body == last && last_at.is_some_and(|t| t.elapsed() < RESEND) {
            continue;
        }
        match matchserver::post_presence(&srv.cfg, body.clone()).await {
            Ok(reply) => {
                last = body;
                last_at = Some(Instant::now());
                outdated(&srv, &reply);
            }
            Err(e) => log_warn!("Presence", "presence not sent: {e}"),
        }
    }
}

/// Slots.SetOutdated and Presence.SignOutOutdated: anything but a list of names is nobody. Each
/// outdated player signed in and not playing is told "signed out" (the game leaves online), then
/// disconnected 2 s later; one playing goes once its match ends.
fn outdated(srv: &Arc<Server>, reply: &str) {
    let names: Vec<String> = serde_json::from_str::<Json>(reply).ok()
        .and_then(|j| j.get("outdated").and_then(Json::as_array).cloned())
        .map(|a| a.iter().filter_map(|x| x.as_str()).filter(|s| !s.is_empty()).map(String::from).collect())
        .unwrap_or_default();
    *srv.outdated.lock().unwrap() = names.iter().map(|n| n.to_uppercase()).collect();
    for name in names {
        let Some(p) = srv.player_by_name(&name) else { continue };
        let playing = {
            let gm = srv.gm.lock().unwrap();
            gm.game_of(&p).and_then(|id| gm.games.get(&id)).is_some_and(|g| g.data.game_state == GameState::IN_GAME)
        };
        if playing {
            continue;
        }
        log_info!("Presence", "{name}: signed out, a newer release of RinkSide is out");
        tokio::spawn(async move {
            let why = UserSessionDisconnectReason { disconnect_reason: DisconnectReason::DUPLICATE_LOGIN };
            p.conn.notify(USER_SESSIONS, NOTIFY_USER_SESSION_DISCONNECTED, &why, true);
            tokio::time::sleep(Duration::from_secs(2)).await;
            p.conn.close();
        });
    }
}
