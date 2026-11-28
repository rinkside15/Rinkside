//! Presence to the match server (C# `Presence.cs`): every 5 s when it changed, else every 20 s,
//! `{players, rooms, games, slot, draining}`. Without games, rooms or searches (phase 4.3) every
//! player is "In menus". The answer's `outdated` names are kept and those players signed out.

use std::collections::BTreeMap;
use std::sync::Arc;
use std::time::{Duration, Instant};

use blaze_proto::types::{DisconnectReason, UserSessionDisconnectReason};
use serde_json::{json, Value as Json};

use crate::state::{Server, NOTIFY_USER_SESSION_DISCONNECTED, USER_SESSIONS};
use crate::links::matchserver;
use crate::log::{log_info, log_warn};

const RESEND: Duration = Duration::from_secs(20);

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
        let players: BTreeMap<String, &str> = srv.players().iter()
            .filter(|p| !p.name.is_empty() && !p.name.starts_with('@'))
            .map(|p| (p.name.clone(), "In menus")).collect();
        let body = json!({"players": players, "rooms": [], "games": [], "slot": srv.cfg.slot, "draining": false}).to_string();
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

/// Slots.SetOutdated and Presence.SignOutOutdated: anything but a list of names is nobody. Nobody
/// is in a game yet, so each outdated player signed in is told "signed out" (the game leaves
/// online), then disconnected 2 s later.
fn outdated(srv: &Arc<Server>, reply: &str) {
    let names: Vec<String> = serde_json::from_str::<Json>(reply).ok()
        .and_then(|j| j.get("outdated").and_then(Json::as_array).cloned())
        .map(|a| a.iter().filter_map(|x| x.as_str()).filter(|s| !s.is_empty()).map(String::from).collect())
        .unwrap_or_default();
    *srv.outdated.lock().unwrap() = names.iter().map(|n| n.to_uppercase()).collect();
    for name in names {
        let Some(p) = srv.player_by_name(&name) else { continue };
        log_info!("Presence", "{name}: signed out, a newer release of RinkSide is out");
        tokio::spawn(async move {
            let why = UserSessionDisconnectReason { disconnect_reason: DisconnectReason::DUPLICATE_LOGIN };
            p.conn.notify(USER_SESSIONS, NOTIFY_USER_SESSION_DISCONNECTED, &why, true);
            tokio::time::sleep(Duration::from_secs(2)).await;
            p.conn.close();
        });
    }
}
