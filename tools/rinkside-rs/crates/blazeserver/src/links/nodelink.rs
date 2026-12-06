//! Blaze's end of the node link (C# `NodeLink.cs`; documentation/servers/orchestrator-design.md section 10, contract
//! C): rinkside-node hosts dial in on NodeLinkPort, prove their per-node key (NodeKeysFile: "<node
//! id> <64 hex>" per line) and take reserve, join, destroy, reset, revoke and kick commands; they
//! report heartbeats, play starting, players leaving, observers' relay hellos and instance ends. A
//! node silent for 5 s is lost, and every game on it is a server failure. The frames and their MACs
//! are rinkside-node's own code (`auth.rs`), so both ends cannot drift apart.

use std::collections::{HashMap, HashSet};
use std::net::SocketAddr;
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use rinkside_node::auth::{self, Channel, FROM_BLAZE, FROM_NODE};
use rinkside_node::zprotocol::{guid, MAX_LINE};
use serde_json::{json, Value as Json};
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::net::tcp::OwnedReadHalf;
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::{mpsc, oneshot, watch};

use super::gameserver;
use crate::log::{log_error, log_info};
use crate::state::Server;

const HEARTBEAT: Duration = Duration::from_millis(1000);
const LOST_AFTER: Duration = Duration::from_secs(5);
/// A reserve waits for the relay to start (the node gives it 5 s).
const REPLY_TIMEOUT: Duration = Duration::from_secs(10);

struct Node {
    id: String,
    site: String,
    out: mpsc::UnboundedSender<String>,
    pending: Mutex<HashMap<i64, oneshot::Sender<Json>>>,
    next: AtomicI64,
    /// (in use, total, draining), from its heartbeats.
    load: Mutex<(i64, i64, bool)>,
    last_frame: Mutex<Instant>,
    closed: watch::Sender<bool>,
}

impl Node {
    fn send(&self, frame: Json) {
        let _ = self.out.send(frame.to_string());
    }

    fn close(&self) {
        self.closed.send_replace(true);
    }
}

#[derive(Default)]
struct State {
    nodes: HashMap<String, Arc<Node>>,
    /// Which node runs each game (by UUID): events about a game are taken from that node only.
    games: HashMap<String, String>,
    /// Games whose reserve has not returned yet.
    reserving: HashSet<String>,
}

pub struct NodeLink {
    keys: HashMap<String, Vec<u8>>,
    st: Mutex<State>,
}

/// "<node id> <64 hex key>" per line; blank lines and '#' comments are skipped. The line itself is
/// never echoed: it holds a key.
pub fn parse_keys(text: &str) -> Result<HashMap<String, Vec<u8>>, String> {
    let mut keys = HashMap::new();
    for (n, raw) in text.lines().enumerate() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let parts: Vec<&str> = line.split_whitespace().collect();
        let key = (parts.len() == 2 && parts[1].len() == 64).then(|| auth::unhex(parts[1])).flatten();
        let Some(key) = key else { return Err(format!("node keys line {}: expected <node id> <64 hex characters>", n + 1)) };
        keys.insert(parts[0].to_string(), key);
    }
    Ok(keys)
}

async fn read_line(r: &mut BufReader<OwnedReadHalf>) -> Option<Vec<u8>> {
    let mut buf = Vec::new();
    let read = tokio::time::timeout(LOST_AFTER, r.take(MAX_LINE as u64 + 1).read_until(b'\n', &mut buf)).await;
    match (read, buf.pop()) {
        (Ok(Ok(_)), Some(b'\n')) => Some(buf),
        _ => None,
    }
}

fn status(r: &Option<Json>) -> String {
    r.as_ref().and_then(|r| r["status"].as_str()).unwrap_or("error").to_string()
}

impl NodeLink {
    pub fn new(keys: HashMap<String, Vec<u8>>) -> NodeLink {
        NodeLink { keys, st: Mutex::default() }
    }

    pub async fn listen(self: Arc<Self>, srv: Arc<Server>, addr: SocketAddr) -> std::io::Result<()> {
        let listener = TcpListener::bind(addr).await.inspect_err(|e| log_error!("NodeLink", "node link not started on {addr}: {e}"))?;
        log_info!("NodeLink", "node link on {addr}, {} node key(s)", self.keys.len());
        loop {
            let Ok((s, peer)) = listener.accept().await else {
                tokio::time::sleep(Duration::from_millis(100)).await;
                continue;
            };
            let (link, srv) = (self.clone(), srv.clone());
            tokio::spawn(async move { link.serve(&srv, s, peer).await });
        }
    }

    async fn serve(self: &Arc<Self>, srv: &Arc<Server>, s: TcpStream, peer: SocketAddr) {
        let (r, mut w) = s.into_split();
        let mut r = BufReader::new(r);
        let nonce = auth::nonce();
        if w.write_all(format!("{{\"t\":\"challenge\",\"v\":1,\"nonce\":\"{}\"}}\n", auth::hex(&nonce)).as_bytes()).await.is_err() {
            return;
        }
        let Some(line) = read_line(&mut r).await else { return };
        // The node's name and nonce come before the MAC is checked: the key depends on them.
        let hello: Json = serde_json::from_slice(&line[line.len().min(65)..]).unwrap_or(Json::Null);
        let id = hello["node"].as_str().filter(|_| hello["t"] == "hello");
        let node_nonce = hello["nonce"].as_str().and_then(auth::unhex).filter(|n| n.len() == 16);
        let (Some(id), Some(node_nonce), Some(key)) = (id, node_nonce, id.and_then(|i| self.keys.get(i))) else {
            return log_info!("NodeLink", "node link: refused {peer}: no hello from a known node");
        };
        let session = auth::session_key(key, &nonce, &node_nonce);
        let mut rx = Channel::new(session, FROM_NODE);
        if rx.open(&line).is_err() {
            return log_info!("NodeLink", "node link: refused {peer}: node {id} failed authentication");
        }
        let listed: HashSet<String> = hello["instances"].as_array().into_iter().flatten().filter_map(|u| guid(u.as_str()?).ok()).collect();
        let total = hello["ports_total"].as_i64().unwrap_or(0);
        let (out, mut frames) = mpsc::unbounded_channel::<String>();
        let (closed, mut closed_rx) = watch::channel(false);
        let node = Arc::new(Node {
            id: id.to_string(),
            site: hello["site"].as_str().unwrap_or("").to_string(),
            out,
            pending: Mutex::default(),
            next: AtomicI64::new(0),
            load: Mutex::new((listed.len() as i64, total, false)),
            last_frame: Mutex::new(Instant::now()),
            closed,
        });
        // The writer: sealed frames in order, a heartbeat whenever a second passes without one.
        let mut tx = Channel::new(session, FROM_BLAZE);
        let writer = node.clone();
        tokio::spawn(async move {
            loop {
                let frame = match tokio::time::timeout(HEARTBEAT, frames.recv()).await {
                    Ok(Some(f)) => f,
                    Ok(None) => break,
                    Err(_) => json!({"t": "heartbeat"}).to_string(),
                };
                if w.write_all(tx.seal(&frame).as_bytes()).await.is_err() {
                    writer.close();
                    break;
                }
            }
        });
        // Under the state lock, so a reconnect sees its games either before an old connection's
        // loss failed them or not at all.
        let (old, keep, gone) = {
            let mut st = self.st.lock().unwrap();
            let old = st.nodes.insert(id.to_string(), node.clone());
            let (mut keep, mut gone) = (Vec::new(), Vec::new());
            for (game, owner) in &st.games {
                if owner != id {
                    continue;
                }
                if listed.contains(game) {
                    keep.push(game.clone());
                } else if !st.reserving.contains(game) {
                    // A game placed here that the node no longer runs ended while the link was down.
                    gone.push(game.clone());
                }
            }
            for g in &gone {
                st.games.remove(g);
            }
            (old, keep, gone)
        };
        for g in gone {
            gameserver::server_failure(srv, &g, &format!("node {id} reconnected without it"));
        }
        if let Some(old) = old {
            old.close();
        }
        node.send(json!({"t": "welcome", "heartbeat_ms": HEARTBEAT.as_millis() as u64, "keep": keep}));
        log_info!("NodeLink", "node link: node {id} (site '{}', {total} ports) connected from {peer}; kept {} games", node.site, keep.len());

        loop {
            let line = tokio::select! {
                l = read_line(&mut r) => l,
                _ = closed_rx.wait_for(|c| *c) => None,
            };
            let Some(line) = line else { break };
            let Ok(frame) = rx.open(&line) else {
                log_info!("NodeLink", "node link: node {id}: bad MAC; closing");
                break;
            };
            *node.last_frame.lock().unwrap() = Instant::now();
            self.handle(srv, &node, &frame);
        }
        self.closed(srv, &node).await;
    }

    /// The connection is gone. The node is lost unless it reconnects within 5 s of its last frame.
    async fn closed(&self, srv: &Arc<Server>, node: &Arc<Node>) {
        node.close();
        node.pending.lock().unwrap().clear();
        let left = (*node.last_frame.lock().unwrap() + LOST_AFTER).saturating_duration_since(Instant::now());
        tokio::time::sleep(left).await;
        let gone: Vec<String> = {
            let mut st = self.st.lock().unwrap();
            if !st.nodes.get(&node.id).is_some_and(|n| Arc::ptr_eq(n, node)) {
                return; // it reconnected
            }
            st.nodes.remove(&node.id);
            log_info!("NodeLink", "node link: node {} lost: no frame for {} s", node.id, LOST_AFTER.as_secs());
            let gone: Vec<String> = st.games.iter().filter(|(_, o)| **o == node.id).map(|(g, _)| g.clone()).collect();
            for g in &gone {
                st.games.remove(g);
            }
            gone
        };
        for g in gone {
            gameserver::server_failure(srv, &g, &format!("node {} lost", node.id));
        }
    }

    /// The game a frame names, when this node runs it.
    fn owns(&self, node: &Node, frame: &Json) -> Option<String> {
        let g = guid(frame["uuid"].as_str()?).ok()?;
        (self.st.lock().unwrap().games.get(&g) == Some(&node.id)).then_some(g)
    }

    fn handle(&self, srv: &Arc<Server>, node: &Node, f: &Json) {
        match f["t"].as_str() {
            Some("result") => {
                if let Some(reply) = f["id"].as_i64().and_then(|i| node.pending.lock().unwrap().remove(&i)) {
                    let _ = reply.send(f.clone());
                }
            }
            Some("heartbeat") => {
                *node.load.lock().unwrap() = (f["in_use"].as_i64().unwrap_or(0), f["total"].as_i64().unwrap_or(0), f["draining"] == true);
            }
            Some("player_leaving") => {
                if let (Some(g), Some(slot)) = (self.owns(node, f), f["slot"].as_u64().and_then(|s| u8::try_from(s).ok())) {
                    gameserver::player_leaving(srv, &g, slot);
                }
            }
            Some("play_started") => {
                if let Some(g) = self.owns(node, f) {
                    gameserver::play_started(srv, &g);
                }
            }
            Some("observer_hello") => {
                if let (Some(g), Some(name), Some(ip)) = (self.owns(node, f), f["name"].as_str(), f["ip"].as_str()) {
                    gameserver::observer_hello(srv, &g, name, ip);
                }
            }
            Some("instance_ended") => {
                // Still mapped: the node holds the crashed instance's port until Blaze destroys it.
                if let (Some(g), true) = (self.owns(node, f), f["abnormal"] == true) {
                    gameserver::server_failure(srv, &g, &format!("its relay on node {} ended abnormally (code {})", node.id, f["code"]));
                }
            }
            Some("alert") => log_info!("NodeLink", "node link: node {}: {f}", node.id),
            // Unknown types are ignored: that is how the protocol grows.
            _ => {}
        }
    }

    /// A command and its result frame; None when the node did not answer or the link dropped.
    async fn request(node: &Arc<Node>, mut frame: Json) -> Option<Json> {
        let id = node.next.fetch_add(1, Ordering::Relaxed) + 1;
        let (tx, rx) = oneshot::channel();
        node.pending.lock().unwrap().insert(id, tx);
        frame["id"] = json!(id);
        node.send(frame);
        let mut closed = node.closed.subscribe();
        let r = tokio::select! {
            r = tokio::time::timeout(REPLY_TIMEOUT, rx) => r.ok().and_then(Result::ok),
            _ = closed.wait_for(|c| *c) => None,
        };
        node.pending.lock().unwrap().remove(&id);
        r
    }

    fn node_of(&self, uuid: &str) -> Option<Arc<Node>> {
        let st = self.st.lock().unwrap();
        st.games.get(uuid).and_then(|id| st.nodes.get(id)).cloned()
    }

    /// Placement: a node on the creator's best ping site first, then the emptiest; full and
    /// draining nodes are skipped. Ok(host, port), else the last status ("no_capacity", "error").
    pub async fn reserve(&self, site: Option<&str>, game_id: u64, uuid: &str, topology: &str, protocol: &str, max: i32)
        -> Result<(String, u16), String> {
        let uuid = uuid.to_ascii_lowercase();
        let mut candidates: Vec<Arc<Node>> = {
            let mut st = self.st.lock().unwrap();
            st.reserving.insert(uuid.clone());
            st.nodes.values().filter(|n| {
                let (used, total, draining) = *n.load.lock().unwrap();
                !draining && used < total
            }).cloned().collect()
        };
        let fill = |n: &Node| {
            let (used, total, _) = *n.load.lock().unwrap();
            used as f64 / total.max(1) as f64
        };
        candidates.sort_by(|a, b| ((Some(a.site.as_str()) != site), fill(a)).partial_cmp(&((Some(b.site.as_str()) != site), fill(b))).unwrap());
        let mut last = "no_capacity".to_string();
        let mut placed = None;
        for node in candidates {
            // Mapped first: the node may report on the game as soon as it starts.
            self.st.lock().unwrap().games.insert(uuid.clone(), node.id.clone());
            let r = Self::request(&node, json!({"t": "reserve", "game_id": game_id, "uuid": uuid, "topology": topology,
                "protocol": protocol, "max_players": max})).await;
            last = status(&r);
            let at = r.as_ref().and_then(|r| Some((r["host"].as_str()?.to_string(), u16::try_from(r["port"].as_u64()?).ok()?)));
            if let (true, Some(at)) = (last == "ok", at) {
                placed = Some(at);
                break;
            }
            {
                let mut st = self.st.lock().unwrap();
                if st.games.get(&uuid) == Some(&node.id) {
                    st.games.remove(&uuid);
                }
            }
            // No answer: the node may still start the instance, and nothing else would release it.
            if r.is_none() {
                if let Some(current) = self.st.lock().unwrap().nodes.get(&node.id).cloned() {
                    let u = uuid.clone();
                    tokio::spawn(async move { Self::request(&current, json!({"t": "destroy", "uuid": u})).await; });
                }
            }
        }
        self.st.lock().unwrap().reserving.remove(&uuid);
        placed.ok_or(if last == "ok" { "error".to_string() } else { last })
    }

    pub async fn join(&self, uuid: &str, slot: u8, ip: &str) -> String {
        let uuid = uuid.to_ascii_lowercase();
        let Some(node) = self.node_of(&uuid) else { return "error".into() };
        status(&Self::request(&node, json!({"t": "join", "uuid": uuid, "slot": slot, "ip": ip})).await)
    }

    pub async fn destroy(&self, uuid: &str) {
        let uuid = uuid.to_ascii_lowercase();
        let node = {
            let mut st = self.st.lock().unwrap();
            st.games.remove(&uuid).and_then(|id| st.nodes.get(&id).cloned())
        };
        if let Some(node) = node {
            Self::request(&node, json!({"t": "destroy", "uuid": uuid})).await;
        }
    }

    /// C11: the node's relay for this game closes that observer's stream. No reply.
    pub async fn revoke(&self, uuid: &str, name: &str) {
        let uuid = uuid.to_ascii_lowercase();
        if let Some(node) = self.node_of(&uuid) {
            node.send(json!({"t": "revoke", "uuid": uuid, "name": name}));
        }
    }

    /// Vote kick: the node's relay for this game drops the player in this slot. No reply.
    pub async fn kick(&self, uuid: &str, slot: u8) {
        let uuid = uuid.to_ascii_lowercase();
        if let Some(node) = self.node_of(&uuid) {
            node.send(json!({"t": "kick", "uuid": uuid, "slot": slot}));
        }
    }

    pub async fn reset(&self, protocols: &[String]) {
        let nodes: Vec<Arc<Node>> = self.st.lock().unwrap().nodes.values().cloned().collect();
        for node in nodes {
            Self::request(&node, json!({"t": "reset", "protocols": protocols})).await;
        }
    }
}
