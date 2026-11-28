//! Who played a game (C# `ReportTrust` rosters) and a Versus game's result from its reports (C#
//! `ResultForwarder.Add`): each player's line counts from their own report (Log and Enforce), the
//! result goes out once both players' own lines are in, as `/api/server/results` through
//! `forfeit::post_result`, the one path that posts results (retries in memory; `ResultQueuePath`
//! is not ported).
//! ponytail: no 30 s grace that fills a missing own line from the other report, and a report that
//! names a quitter does not start the forfeit (the leave does); add with the report-forfeit port.

use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use blaze_proto::{Struct, Value};
use serde_json::json;

use crate::log::log_info;
use crate::state::forfeit::post_result;
use crate::state::Server;

const KEEP: Duration = Duration::from_secs(3600);

fn rosters() -> &'static Mutex<HashMap<u64, (Instant, HashSet<i64>)>> {
    static R: OnceLock<Mutex<HashMap<u64, (Instant, HashSet<i64>)>>> = OnceLock::new();
    R.get_or_init(Default::default)
}

/// A player joined the game: they stay its participant an hour after it was last seen.
pub fn note_participant(game: u64, player: i64) {
    let mut r = rosters().lock().unwrap();
    r.retain(|_, (seen, _)| seen.elapsed() < KEEP);
    let e = r.entry(game).or_insert_with(|| (Instant::now(), HashSet::new()));
    e.0 = Instant::now();
    e.1.insert(player);
}

/// Everyone who joined the game; None for a game this server does not know.
pub fn players(game: u64) -> Option<HashSet<i64>> {
    let mut r = rosters().lock().unwrap();
    r.retain(|_, (seen, _)| seen.elapsed() < KEEP);
    r.get(&game).map(|(_, p)| p.clone())
}

#[derive(Clone, PartialEq)]
struct Line {
    name: String,
    score: i128,
    home: bool,
}

#[derive(Default)]
struct Pending {
    players: HashMap<u64, Line>,
    foreign: HashMap<u64, Line>,
    match_id: String,
    ranked: bool,
    sent: bool,
    interrupted: bool,
    disputed: bool,
    seen: Option<Instant>,
}

fn pending() -> &'static Mutex<HashMap<u64, Pending>> {
    static P: OnceLock<Mutex<HashMap<u64, Pending>>> = OnceLock::new();
    P.get_or_init(Default::default)
}

/// A finished Blaze 3 report's player lines (PLYR), keyed by account id.
pub fn add(srv: &Arc<Server>, game: u64, game_type: &str, finished: bool, lines: Option<&[(Value, Value)]>, reporter: i64) {
    let cfg = &srv.cfg;
    if cfg.match_server_url.is_empty() || cfg.match_server_key.is_empty() || !finished || game_type == "gameType6" {
        return;
    }
    let Some(lines) = lines else { return };
    let (live, eashl) = {
        let gm = srv.gm.lock().unwrap();
        let g = gm.games.get(&game);
        (g.map(|g| (g.data.uuid.clone().unwrap_or_default(), g.is_ranked())), g.is_some_and(|g| g.is_eashl()))
    };
    if eashl {
        return;
    }
    let Some(roster) = players(game).filter(|r| r.contains(&reporter)) else {
        log_info!("ResultForwarder", "game {game}: result report from a player not in the game ignored");
        return;
    };
    let enforce = !cfg.game_report_trust.eq_ignore_ascii_case("Off");
    // Names as the players signed in: a report's ids and gamertags are its sender's word.
    let name = |id: i64| srv.player_by_id(id).map(|p| p.name.clone())
        .or_else(|| srv.known.lock().unwrap().get(&id).and_then(|u| u.name.clone())).filter(|n| !n.is_empty());
    let mut named = Vec::new();
    for (k, v) in lines {
        let (Some(id), Value::Struct(s)) = (k.as_int().map(|i| i as i64), v) else { continue };
        if let Some(n) = roster.contains(&id).then(|| name(id)).flatten() {
            named.push((id as u64, n, s));
        }
    }
    let int = |s: &Struct, t: &str| s.int(t).unwrap_or(0);
    let leaving = named.iter().any(|(id, _, s)| (int(s, "DISC") != 0 || int(s, "QUIT") != 0) && (!enforce || *id as i64 == reporter));
    let payload = {
        let mut all = pending().lock().unwrap();
        all.retain(|_, p| p.seen.is_some_and(|s| s.elapsed() < KEEP));
        let p = all.entry(game).or_insert_with(|| {
            let (match_id, ranked) = live.clone().unwrap_or_default();
            Pending { match_id, ranked, ..Default::default() }
        });
        p.seen = Some(Instant::now());
        if leaving && !p.interrupted {
            p.interrupted = true;
            log_info!("ResultForwarder", "game {game}: a player quit or dropped; the forfeit decides the result");
        }
        if p.interrupted {
            return;
        }
        for (id, n, s) in &named {
            if s.str("GTAG").is_none_or(str::is_empty) {
                continue; // a partial copy
            }
            let line = Line { name: n.clone(), score: int(s, "SCOR"), home: int(s, "HOME") != 0 };
            let own = *id as i64 == reporter;
            let known = p.players.get(id).or(p.foreign.get(id));
            let differs = known.is_some_and(|k| (k.score, k.home) != (line.score, line.home));
            if own || !enforce { p.players.insert(*id, line) } else { p.foreign.insert(*id, line) };
            if differs && enforce && !p.disputed {
                p.disputed = true;
                log_info!("ResultForwarder", "game {game}: reports disagree on a player's line; no result counts");
            }
        }
        let home = p.players.values().find(|l| l.home);
        let away = p.players.values().find(|l| !l.home);
        match (home, away) {
            (Some(h), Some(a)) if !p.sent && !p.disputed && p.players.len() >= 2 && !p.match_id.is_empty() => {
                p.sent = true;
                Some((p.match_id.clone(), json!({
                    "match_id": p.match_id, "mode": if p.ranked { "ranked_versus" } else { "versus" },
                    "host": h.name, "guest": a.name, "host_score": h.score, "guest_score": a.score,
                })))
            }
            _ => None,
        }
    };
    if let Some((key, body)) = payload {
        let srv = srv.clone();
        tokio::spawn(async move { post_result(&srv, "/api/server/results", &key, body.to_string()).await });
    }
}
