//! rinkside-node: runs on a game host, starts and supervises match server instances
//! for Blaze. Design: documentation/servers/orchestrator-design.md. M1 speaks ZProtocol v3; with `link`
//! configured (M2) the node dials Blaze instead and opens no control port.

use rinkside_node::config::Config;
use rinkside_node::log::emit;
use rinkside_node::node::{self, Node};
use rinkside_node::{auth, link, serve};
use serde_json::json;
use std::net::{SocketAddr, TcpListener};
use std::process::exit;
use std::thread;
use std::time::Duration;

const STATUS_EVERY: Duration = Duration::from_secs(60);
const DRAIN_POLL: Duration = Duration::from_millis(250);

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [flag, path] = args.as_slice() else {
        eprintln!("usage: rinkside-node --config <path>");
        exit(2)
    };
    if flag != "--config" {
        eprintln!("usage: rinkside-node --config <path>");
        exit(2)
    }
    let cfg = std::fs::read_to_string(path).map_err(|e| e.to_string()).and_then(|t| Config::load(&t));
    let cfg = cfg.unwrap_or_else(|e| {
        eprintln!("{path}: {e}");
        exit(2)
    });
    let key = cfg.link.as_ref().map(|l| {
        auth::read_key(&l.key_file).unwrap_or_else(|e| {
            eprintln!("{e}");
            exit(2)
        })
    });
    let addr = SocketAddr::new(cfg.control.bind, cfg.control.port);
    let listener = match key {
        Some(_) => None,
        None => Some(TcpListener::bind(addr).unwrap_or_else(|e| {
            eprintln!("control {addr}: {e}");
            exit(3)
        })),
    };
    let node = Node::new(cfg, key);
    emit(
        "info",
        "node_started",
        json!({
            "version": env!("CARGO_PKG_VERSION"),
            "public_host": node.cfg.public_host,
            "control": listener.as_ref().map(|_| addr.to_string()),
            "link": node.cfg.link.as_ref().map(|l| &l.connect),
            "ports_total": node::lock(&node.state).ports.total,
        }),
    );
    let status = node.clone();
    thread::spawn(move || loop {
        status.status();
        thread::sleep(STATUS_EVERY);
    });
    let drain = node.clone();
    thread::spawn(move || loop {
        if drain.cfg.drain_file.as_ref().is_some_and(|f| f.exists()) {
            drain.drain("drain_file");
        }
        if drain.drained() {
            emit("info", "drained", json!({}));
            // Lets frames already queued (the last destroy's result) reach Blaze.
            thread::sleep(DRAIN_POLL);
            // A reserve may have slipped in while waiting.
            if !drain.drained() {
                continue;
            }
            // Deleted, so the next node started with this config does not drain at once.
            if let Some(f) = &drain.cfg.drain_file {
                let _ = std::fs::remove_file(f);
            }
            exit(0);
        }
        thread::sleep(DRAIN_POLL);
    });
    let Some(listener) = listener else { link::run(node) };
    for conn in listener.incoming() {
        match conn {
            Ok(conn) => {
                let node = node.clone();
                thread::spawn(move || serve(&node, conn));
            }
            Err(e) => {
                // Persistent errors (out of file handles) must not spin the loop.
                emit("warn", "accept_failed", json!({"error": e.to_string()}));
                thread::sleep(Duration::from_millis(100));
            }
        }
    }
}
