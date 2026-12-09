//! Draining a blue/green slot (C# `Slots.Tick`, `WatchDrain`): once the drain file exists the
//! server starts no new game, ends the searches still waiting, keeps the running games, and exits
//! with code 0 when nothing is left (games, result posts) or after `DrainMaxMinutes`. Removing the
//! file stops draining. The redirector (and `RedirectorOnly`) is unaffected.

use std::collections::HashSet;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::{Duration, Instant};

use crate::log::{log_info, log_warn};
use crate::state::games::state_name;
use crate::state::Server;

/// Every game here (lobby, in progress or finishing) and every result not yet sent.
fn waiting_for(srv: &Server) -> HashSet<String> {
    let mut list: HashSet<String> = srv.gm.lock().unwrap().games.values()
        .map(|g| format!("game {} ({})", g.id(), state_name(g.data.game_state))).collect();
    let relays = srv.link.relays_alive();
    if relays > 0 {
        list.insert(format!("{relays} relay(s)"));
    }
    let results = srv.results_waiting.load(Ordering::SeqCst);
    if results > 0 {
        list.insert(format!("{results} result post(s)"));
    }
    list
}

pub async fn watch(srv: Arc<Server>) {
    let (file, max) = (srv.cfg.drain_file.clone(), srv.cfg.drain_max_minutes);
    if file.is_empty() {
        return;
    }
    let mut since = Instant::now();
    let mut waiting = HashSet::new();
    loop {
        tokio::time::sleep(Duration::from_secs(1)).await;
        let exists = std::path::Path::new(&file).exists();
        let now = waiting_for(&srv);
        if !srv.draining.load(Ordering::SeqCst) {
            if !exists {
                continue;
            }
            srv.draining.store(true, Ordering::SeqCst);
            since = Instant::now();
            waiting.clear();
            log_warn!("Slots", "drain: started; no new games, {} to wait for, at most {max} min", now.len());
            super::events::server(&srv, "Blaze draining", &format!("no new games; {} to wait for, at most {max} min", now.len()));
            crate::components::matchmaking::end_searches(&srv);
        } else if !exists {
            srv.draining.store(false, Ordering::SeqCst);
            log_warn!("Slots", "drain: stopped, the drain file is gone; new games allowed again");
            super::events::server(&srv, "Blaze drain stopped", "the drain file is gone; new games allowed again");
            continue;
        }
        for w in now.difference(&waiting) {
            log_info!("Slots", "drain: waiting for {w}");
        }
        for w in waiting.difference(&now) {
            log_info!("Slots", "drain: {w} done");
        }
        let reason = if now.is_empty() {
            Some("nothing left in progress".to_string())
        } else if since.elapsed() >= Duration::from_secs(max.max(0) as u64 * 60) {
            let mut items: Vec<&String> = now.iter().collect();
            items.sort();
            Some(format!("DrainMaxMinutes ({max}) passed with {} still going: {}", now.len(),
                items.iter().map(|s| s.as_str()).collect::<Vec<_>>().join(", ")))
        } else {
            None
        };
        if let Some(r) = reason {
            log_warn!("Slots", "drain: exiting: {r}");
            super::events::server(&srv, "Blaze exiting (drained)", &r);
            super::events::flush(&srv, Duration::from_secs(3)).await;
            std::process::exit(0);
        }
        waiting = now;
    }
}
