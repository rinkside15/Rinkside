//! The console commands (C# `Program.StartCommandListener`): `help` and `status`, answered in the
//! log. Only with a console: as a service (stdin redirected) there is nothing to read them from.

use std::io::{BufRead, IsTerminal};
use std::sync::Arc;

use crate::components::util::SERVER_NAME;
use crate::log::{log_info, log_warn};
use crate::state::games::state_name;
use crate::state::Server;

const LOGGER: &str = "Program";

pub fn start(srv: &Arc<Server>) {
    if !std::io::stdin().is_terminal() {
        return;
    }
    let srv = srv.clone();
    // A blocking read: its own thread, which ends with the process.
    std::thread::spawn(move || {
        log_info!(LOGGER, "Type 'help' or 'status'.");
        for line in std::io::stdin().lock().lines() {
            let Ok(line) = line else { return };
            match line.trim().to_lowercase().as_str() {
                "" => {}
                "help" => log_warn!(LOGGER, "Available commands: help, status"),
                "status" => status(&srv),
                _ => log_info!(LOGGER, "Unknown command: {line}"),
            }
        }
    });
}

fn status(srv: &Server) {
    log_info!(LOGGER, "{SERVER_NAME}");
    log_info!(LOGGER, "Server running on ip: {}", srv.game_server_ip);
    log_info!(LOGGER, "GameServerPort port: {}", srv.cfg.core_server_port);
    log_info!(LOGGER, "Redirector port: {}", crate::REDIRECTOR_PORT);
    let players = srv.players();
    log_info!(LOGGER, "Online Players: {}", players.len());
    for p in &players {
        log_info!(LOGGER, "{} {} {}", p.name, p.id(), p.conn.id);
    }
    let gm = srv.gm.lock().unwrap();
    log_info!(LOGGER, "Queued Total Players: {}", gm.queue.len());
    for q in &gm.queue {
        log_info!(LOGGER, "{}", q.player.name);
    }
    log_info!(LOGGER, "Server Games: {}", gm.games.len());
    for g in gm.games.values() {
        let names: Vec<&str> = g.members.iter().map(|m| m.player.name.as_str()).collect();
        log_info!(LOGGER, "Players: {} gameId:{} state: {} OSDK_gameMode: {} ZamboniTopology: {:?}", names.join(", "), g.id(),
            state_name(g.data.game_state), g.attr("OSDK_gameMode").unwrap_or(""), g.topology);
    }
}
