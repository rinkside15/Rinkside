//! A Versus player who leaves a match in play (C# `ResultForwarder.Forfeit`): decided after 30 s,
//! then posted to the match server's `/api/server/forfeit` with the match UUID as its
//! Idempotency-Key, retried until it is answered (ResultQueue, kept in memory: the queue folder
//! comes with the results port, phase 4.4). Reports (and a report that already started a forfeit)
//! are phase 4.4 too.

use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::Duration;

use serde_json::json;

use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::state::games::Game;
use crate::state::{Player, Server};

/// A crash or an outage often takes both games down within a second or two, and a player leaving
/// right after the horn is still followed by the other game's report.
const FORFEIT_WAIT: Duration = Duration::from_secs(30);

pub fn forfeit(srv: &Arc<Server>, game: &Game, quitter: &str, opponent: Arc<Player>, played: f64) {
    let cfg = &srv.cfg;
    if game.is_ultimate_team() || game.is_eashl() || cfg.match_server_url.is_empty() || cfg.match_server_key.is_empty()
        || quitter.is_empty() || opponent.name.is_empty() {
        return;
    }
    let (game_id, ranked) = (game.id(), game.is_ranked());
    let match_id = game.data.uuid.clone().unwrap_or_default();
    let elapsed = (played.max(0.0) * 10.0).round() / 10.0;
    let (srv, quitter) = (srv.clone(), quitter.to_string());
    tokio::spawn(async move {
        tokio::time::sleep(FORFEIT_WAIT).await;
        // Its game server failed (ServerFailures): the match is void, no forfeit, no result.
        if srv.link.failed(&match_id) {
            log_info!("ResultForwarder", "{quitter} left game {game_id}: no forfeit, its game server failed");
            return;
        }
        // Both games went down: nobody forfeits.
        let still = srv.player_by_id(opponent.id()).is_some_and(|p| Arc::ptr_eq(&p, &opponent)) && opponent.conn.is_open();
        if !still {
            log_info!("ResultForwarder", "{quitter} left {}'s game {game_id}: no forfeit, both players dropped", opponent.name);
        }
        let body = json!({
            "match_id": match_id, "mode": if ranked { "ranked_versus" } else { "versus" },
            "quitter": quitter, "opponent": opponent.name, "elapsed": elapsed, "no_forfeit": !still,
        });
        post_result(&srv, "/api/server/forfeit", &match_id, body.to_string()).await;
    });
}

/// ResultQueue.Deliver: sent again (2 s, doubling to 5 min) until the match server answers it; a
/// refusal is an answer too. A draining server waits for these.
pub async fn post_result(srv: &Server, path: &str, key: &str, body: String) {
    srv.results_waiting.fetch_add(1, Ordering::SeqCst);
    let mut delay = Duration::from_secs(2);
    loop {
        match matchserver::post(&srv.cfg, path, "application/json", body.clone(), &[("Idempotency-Key", key)], Duration::from_secs(10)).await {
            Ok(code) => {
                log_info!("ResultForwarder", "result {path} {key} -> {code}");
                if code < 500 && code != 408 && code != 429 {
                    break;
                }
            }
            Err(e) => log_warn!("ResultForwarder", "result not sent to the match server: {e}"),
        }
        if !srv.cfg.result_retries {
            break;
        }
        log_warn!("ResultForwarder", "result retried in {} s", delay.as_secs());
        tokio::time::sleep(delay).await;
        delay = (delay * 2).min(Duration::from_secs(300));
    }
    srv.results_waiting.fetch_sub(1, Ordering::SeqCst);
}
