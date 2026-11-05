//! rinkside-node over contract C: a fake Blaze accepts the node's link, checks its key and
//! drives fake-relay children through it. Each test has its own UDP port range.

#[path = "../src/auth.rs"]
#[allow(dead_code)]
mod auth;

use auth::{Channel, FROM_BLAZE, FROM_NODE};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{SocketAddr, TcpListener, TcpStream, UdpSocket};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

const KEY: [u8; 32] = [0x5a; 32];

fn guid(n: u32) -> String {
    format!("00000000-0000-4000-8000-{n:012}")
}

fn udp(port: u16, msg: &str) {
    UdpSocket::bind("127.0.0.1:0").unwrap().send_to(msg.as_bytes(), ("127.0.0.1", port)).unwrap();
}

struct Node {
    child: Child,
    events: Receiver<Value>,
    blaze: TcpListener,
    files: Vec<std::path::PathBuf>,
}

impl Node {
    fn start(name: &str, ports: (u16, u16)) -> Node {
        Node::start_with(name, ports, json!({}))
    }

    /// `extra`: more top-level config fields.
    fn start_with(name: &str, ports: (u16, u16), extra: Value) -> Node {
        let blaze = TcpListener::bind("127.0.0.1:0").unwrap();
        let dir = std::env::temp_dir();
        let key = dir.join(format!("rinkside-link-{}-{name}.key", std::process::id()));
        std::fs::write(&key, auth::hex(&KEY)).unwrap();
        let mut cfg = json!({
            "public_host": "127.0.0.1",
            "port_range_start": ports.0,
            "port_range_end": ports.1,
            "relay": {"command": env!("CARGO_BIN_EXE_fake-relay")},
            "link": {"connect": blaze.local_addr().unwrap().to_string(), "node_id": "test-1", "key_file": key, "site": "eu"},
        });
        if let (Value::Object(c), Value::Object(e)) = (&mut cfg, extra) {
            c.extend(e);
        }
        let path = dir.join(format!("rinkside-link-{}-{name}.json", std::process::id()));
        std::fs::write(&path, cfg.to_string()).unwrap();
        let mut child = Command::new(env!("CARGO_BIN_EXE_rinkside-node"))
            .arg("--config")
            .arg(&path)
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        let out = child.stdout.take().unwrap();
        let (tx, events) = mpsc::channel();
        thread::spawn(move || {
            for line in BufReader::new(out).lines().map_while(Result::ok) {
                let _ = tx.send(serde_json::from_str::<Value>(&line).unwrap());
            }
        });
        let node = Node { child, events, blaze, files: vec![key, path] };
        let started = node.expect("node_started", |_| true);
        assert_eq!(started["control"], Value::Null, "no inbound control port under the link");
        node
    }

    fn expect(&self, event: &str, pred: impl Fn(&Value) -> bool) -> Value {
        let deadline = Instant::now() + Duration::from_secs(15);
        while let Some(left) = deadline.checked_duration_since(Instant::now()) {
            match self.events.recv_timeout(left) {
                Ok(v) if v["event"] == event && pred(&v) => return v,
                Ok(_) => {}
                Err(_) => break,
            }
        }
        panic!("no {event} event");
    }

    /// The node's exit code, once it has exited by itself within 5 s.
    fn exit_code(&mut self) -> Option<i32> {
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if let Some(status) = self.child.try_wait().unwrap() {
                return status.code();
            }
            thread::sleep(Duration::from_millis(20));
        }
        None
    }

    /// Accepts the node's next dial and runs Blaze's half of the handshake under `key`.
    fn accept(&self, key: &[u8]) -> (Blaze, Value) {
        let (conn, _) = self.blaze.accept().unwrap();
        conn.set_read_timeout(Some(Duration::from_secs(15))).unwrap();
        let mut b = Blaze { r: BufReader::new(conn.try_clone().unwrap()), w: conn, tx: None, rx: None };
        let nonce = [9u8; 16];
        b.w.write_all(format!("{{\"t\":\"challenge\",\"v\":1,\"nonce\":\"{}\"}}\n", auth::hex(&nonce)).as_bytes()).unwrap();
        let line = b.line();
        let json: Value = serde_json::from_slice(&line[65..]).unwrap();
        let node_nonce = auth::unhex(json["nonce"].as_str().unwrap()).unwrap();
        let session = auth::session_key(key, &nonce, &node_nonce);
        let mut rx = Channel::new(session, FROM_NODE);
        let hello = rx.open(&line);
        b.tx = Some(Channel::new(session, FROM_BLAZE));
        b.rx = Some(rx);
        (b, hello.unwrap_or_else(|e| json!({"error": e})))
    }
}

impl Drop for Node {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
        for f in &self.files {
            let _ = std::fs::remove_file(f);
        }
    }
}

struct Blaze {
    r: BufReader<TcpStream>,
    w: TcpStream,
    tx: Option<Channel>,
    rx: Option<Channel>,
}

impl Blaze {
    fn line(&mut self) -> Vec<u8> {
        let mut buf = Vec::new();
        self.r.read_until(b'\n', &mut buf).unwrap();
        assert_eq!(buf.pop(), Some(b'\n'), "a frame, not EOF");
        buf
    }

    fn send(&mut self, v: Value) -> String {
        let frame = self.tx.as_mut().unwrap().seal(&v.to_string());
        self.w.write_all(frame.as_bytes()).unwrap();
        frame
    }

    /// The next frame of type `t`, skipping others (heartbeats).
    fn recv(&mut self, t: &str) -> Value {
        loop {
            let line = self.line();
            let v = self.rx.as_mut().unwrap().open(&line).expect("frame MAC verifies");
            if v["t"] == t {
                return v;
            }
        }
    }

    fn closed(&mut self) -> bool {
        let mut buf = Vec::new();
        matches!(self.r.read_until(b'\n', &mut buf), Ok(0) | Err(_))
    }
}

fn welcome(keep: &[&str]) -> Value {
    json!({"t": "welcome", "heartbeat_ms": 200, "keep": keep})
}

fn reserve(id: u32, g: &str) -> Value {
    json!({"t": "reserve", "id": id, "game_id": 7, "uuid": g, "topology": "dedicated", "protocol": "P", "max_players": 12})
}

#[test]
fn reserve_join_events_and_heartbeats_over_the_link() {
    let node = Node::start("basic", (47720, 47722));
    let (mut b, hello) = node.accept(&KEY);
    assert_eq!((hello["t"].as_str(), hello["node"].as_str(), hello["site"].as_str()), (Some("hello"), Some("test-1"), Some("eu")));
    assert_eq!((hello["ports_total"].as_u64(), hello["instances"].clone()), (Some(2), json!([])));
    b.send(welcome(&[]));
    node.expect("link_up", |_| true);

    let g = guid(1);
    b.send(reserve(1, &g));
    assert_eq!(b.recv("result"), json!({"t": "result", "id": 1, "status": "ok", "host": "127.0.0.1", "port": 47720}));
    b.send(json!({"t": "join", "id": 2, "uuid": g, "slot": 3, "ip": "192.0.2.10"}));
    assert_eq!(b.recv("result")["status"], "ok");
    b.send(json!({"t": "join", "id": 3, "uuid": g, "slot": 12, "ip": "192.0.2.10"}));
    assert_eq!(b.recv("result"), json!({"t": "result", "id": 3, "status": "error"}));
    b.send(json!({"t": "some_later_type", "id": 4}));

    let hb = b.recv("heartbeat");
    assert_eq!((hb["in_use"].as_u64(), hb["total"].as_u64(), hb["instances"].clone()), (Some(1), Some(2), json!([g])));

    udp(47720, "play");
    assert_eq!(b.recv("play_started")["uuid"], g.as_str());
    udp(47720, "leave 3");
    assert_eq!(b.recv("player_leaving"), json!({"t": "player_leaving", "uuid": g, "slot": 3}));
    node.expect("player_leaving", |v| v["delivered"] == true);
    udp(47720, "crash");
    assert_eq!(b.recv("instance_ended"), json!({"t": "instance_ended", "uuid": g, "abnormal": true, "code": 7}));

    b.send(json!({"t": "destroy", "id": 5, "uuid": g}));
    assert_eq!(b.recv("result")["status"], "ok");
    b.send(reserve(6, &guid(2)));
    assert_eq!(b.recv("result")["port"], 47721, "FIFO: the freed port went to the back");
    udp(47721, "end");
    assert_eq!(b.recv("instance_ended")["abnormal"], false, "a self-stop is a normal end");
}

#[test]
fn wrong_key_is_rejected_both_ways() {
    let node = Node::start("wrongkey", (47723, 47724));
    // Blaze holding another key cannot verify the hello.
    let (mut b, hello) = node.accept(&[1; 32]);
    assert_eq!(hello["error"], "bad MAC");
    // And the node will not take a welcome sealed under it.
    b.send(welcome(&[]));
    node.expect("link_down", |v| v["error"] == "bad MAC");
    assert!(b.closed());
}

#[test]
fn replayed_frame_is_rejected() {
    let node = Node::start("replay", (47725, 47726));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let frame = b.send(reserve(1, &guid(1)));
    assert_eq!(b.recv("result")["status"], "ok");
    b.w.write_all(frame.as_bytes()).unwrap();
    node.expect("link_down", |v| v["error"] == "bad MAC");

    // Nor does it verify in the next session (a fresh nonce, so a fresh key).
    let (mut b2, hello) = node.accept(&KEY);
    assert_eq!(hello["instances"], json!([guid(1)]), "instances survive a lost link");
    b2.w.write_all(frame.as_bytes()).unwrap();
    node.expect("link_down", |v| v["error"] == "bad MAC");
}

#[test]
fn silent_blaze_is_lost_after_5s_and_welcome_keep_decides() {
    let node = Node::start("silent", (47727, 47729));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let (kept, dropped) = (guid(1), guid(2));
    b.send(reserve(1, &kept));
    b.recv("result");
    b.send(reserve(2, &dropped));
    b.recv("result");
    let t0 = Instant::now();
    // Blaze says nothing more: no heartbeats.
    node.expect("link_down", |v| v["error"] == "no frame for 5 s");
    let silent = t0.elapsed();
    assert!(silent >= Duration::from_millis(4500) && silent < Duration::from_secs(8), "lost after {silent:?}");

    let (mut b2, hello) = node.accept(&KEY);
    let mut listed: Vec<String> = serde_json::from_value(hello["instances"].clone()).unwrap();
    listed.sort();
    assert_eq!(listed, [kept.clone(), dropped.clone()]);
    b2.send(welcome(&[&kept]));
    node.expect("link_keep", |v| v["kept"] == 1 && v["stopped"] == 1);
    node.expect("instance_stopped", |v| v["uuid"] == dropped.as_str() && v["requested"] == true);
    let hb = b2.recv("heartbeat");
    assert_eq!(hb["instances"], json!([kept]));
}

#[test]
fn relay_crash_while_link_is_down_is_not_listed_on_reconnect() {
    let node = Node::start("crashdown", (47730, 47732));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let g = guid(1);
    b.send(reserve(1, &g));
    b.recv("result");
    // Blaze goes silent; the crash happens once the link is down, so instance_ended is dropped.
    node.expect("link_down", |v| v["error"] == "no frame for 5 s");
    udp(47730, "crash");
    node.expect("instance_exit", |v| v["uuid"] == g.as_str());
    let (mut b2, hello) = node.accept(&KEY);
    assert_eq!(hello["instances"], json!([]), "a crashed relay is not claimed alive");
    b2.send(welcome(&[]));
    node.expect("link_keep", |v| v["stopped"] == 1);
}

fn scratch(name: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("rinkside-link-{}-{name}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

#[test]
fn drain_file_refuses_new_games_and_the_node_exits_once_idle() {
    let dir = scratch("drainfile");
    let drain = dir.join("drain");
    let mut node = Node::start_with("drainfile", (47733, 47735), json!({"drain_file": drain}));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let g = guid(1);
    b.send(reserve(1, &g));
    assert_eq!(b.recv("result")["status"], "ok");

    std::fs::write(&drain, "").unwrap();
    node.expect("drain_started", |v| v["by"] == "drain_file" && v["instances"] == 1);
    b.send(reserve(2, &guid(2)));
    assert_eq!(b.recv("result"), json!({"t": "result", "id": 2, "status": "no_capacity"}));
    assert_eq!(b.recv("heartbeat")["draining"], true, "Blaze is told, so it places elsewhere");
    // The running game goes on.
    b.send(json!({"t": "join", "id": 3, "uuid": g, "slot": 1, "ip": "192.0.2.10"}));
    assert_eq!(b.recv("result")["status"], "ok");
    udp(47733, "end");
    assert_eq!(b.recv("instance_ended")["abnormal"], false);
    thread::sleep(Duration::from_millis(600));
    assert!(node.child.try_wait().unwrap().is_none(), "still up until Blaze destroys the game");

    b.send(json!({"t": "destroy", "id": 4, "uuid": g}));
    assert_eq!(b.recv("result")["status"], "ok");
    node.expect("drained", |_| true);
    assert_eq!(node.exit_code(), Some(0));
    assert!(!drain.exists(), "the trigger is cleared for the next node on this config");
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn blaze_drain_frame_drains_an_idle_node_at_once() {
    let mut node = Node::start("drainframe", (47738, 47739));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    b.send(json!({"t": "drain", "id": 1}));
    assert_eq!(b.recv("result"), json!({"t": "result", "id": 1, "status": "ok"}));
    node.expect("drain_started", |v| v["by"] == "blaze" && v["instances"] == 0);
    node.expect("drained", |_| true);
    assert_eq!(node.exit_code(), Some(0));
}

/// The match server's /api/ticklog (tools/matchserver/ticklogs.py): checks the node's MAC and
/// appends at the offset. While `up` is false it answers 503.
struct Store {
    addr: SocketAddr,
    up: Arc<AtomicBool>,
    logs: Arc<Mutex<HashMap<String, Vec<u8>>>>,
}

impl Store {
    fn start() -> Store {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let store = Store { addr: listener.local_addr().unwrap(), up: Arc::default(), logs: Arc::default() };
        let (up, logs) = (store.up.clone(), store.logs.clone());
        thread::spawn(move || {
            for conn in listener.incoming().map_while(Result::ok) {
                Store::serve(conn, &up, &logs);
            }
        });
        store
    }

    fn serve(conn: TcpStream, up: &AtomicBool, logs: &Mutex<HashMap<String, Vec<u8>>>) {
        let mut r = BufReader::new(conn.try_clone().unwrap());
        let mut line = String::new();
        r.read_line(&mut line).unwrap();
        let target = line.split_whitespace().nth(1).unwrap().to_string();
        let (mut len, mut mac) = (0, String::new());
        loop {
            line.clear();
            r.read_line(&mut line).unwrap();
            let Some((name, value)) = line.trim_end().split_once(": ") else { break };
            match name.to_ascii_lowercase().as_str() {
                "content-length" => len = value.parse().unwrap(),
                "x-node-mac" => mac = value.to_string(),
                _ => {}
            }
        }
        let mut body = vec![0; len];
        r.read_exact(&mut body).unwrap();
        let (path, query) = target.split_once('?').unwrap();
        let uuid = path.rsplit('/').next().unwrap();
        let offset: u64 = query.strip_prefix("offset=").unwrap().parse().unwrap();
        let (code, answer) = if !up.load(Ordering::SeqCst) {
            (503, json!({}))
        } else if mac != auth::ticklog_mac(&KEY, uuid, offset, &body) {
            (403, json!({}))
        } else {
            let mut logs = logs.lock().unwrap();
            let log = logs.entry(uuid.to_string()).or_default();
            if offset > log.len() as u64 {
                (409, json!({"size": log.len()}))
            } else {
                let have = log.len() - offset as usize;
                log.extend_from_slice(&body[have.min(body.len())..]);
                (200, json!({"size": log.len()}))
            }
        };
        let answer = answer.to_string();
        let mut w = conn;
        let _ = write!(w, "HTTP/1.1 {code} X\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{answer}", answer.len());
    }
}

#[test]
fn tick_log_ships_through_a_store_outage() {
    let store = Store::start();
    let dir = scratch("ship");
    let node = Node::start_with("ship", (47741, 47742), json!({"ticklog": {"dir": dir, "url": format!("http://{}", store.addr)}}));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let g = guid(1);
    b.send(reserve(1, &g));
    assert_eq!(b.recv("result")["status"], "ok");
    udp(47741, "ticks 100");
    node.expect("ticklog_store_down", |v| v["uuid"] == g.as_str());
    assert!(dir.join(&g).join("tick-0-20261104-120000-0.jsonl").exists(), "the relay wrote into its own directory");
    store.up.store(true, Ordering::SeqCst);
    node.expect("ticklog_store_up", |v| v["uuid"] == g.as_str());
    udp(47741, "end");
    assert_eq!(b.recv("instance_ended")["abnormal"], false);
    let shipped = node.expect("ticklog_shipped", |v| v["uuid"] == g.as_str());
    assert_eq!(shipped["dropped"], 0);
    let log = store.logs.lock().unwrap()[&g].clone();
    let lines: Vec<Value> = log.split(|&c| c == b'\n').filter(|l| !l.is_empty()).map(|l| serde_json::from_slice(l).unwrap()).collect();
    assert_eq!(lines.len(), 102, "setup, 100 ticks, end");
    assert_eq!((lines[0]["k"].as_str(), lines[101]["k"].as_str()), (Some("setup"), Some("end")));
    assert_eq!(shipped["bytes"], log.len());
    assert!(!dir.join(&g).exists(), "the instance directory goes once shipped");
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn observer_hello_goes_up_and_revoke_goes_down() {
    let node = Node::start("observer", (47744, 47746));
    let (mut b, _) = node.accept(&KEY);
    b.send(welcome(&[]));
    let g = guid(1);
    b.send(reserve(1, &g));
    assert_eq!(b.recv("result")["status"], "ok");
    // The relay got Blaze's game id (the reserve's 7), and NHL_DEDICATED_OBSERVER_KEY only if the node has it.
    node.expect("relay_log", |v| v["line"].as_str().is_some_and(|l| l.contains(r#""ev":"observer_args","game_id":7"#)));

    udp(47744, "observer @Observer1 192.0.2.10");
    assert_eq!(b.recv("observer_hello"), json!({"t": "observer_hello", "uuid": g, "name": "@Observer1", "ip": "192.0.2.10"}));
    node.expect("observer_hello", |v| v["delivered"] == true);

    b.send(json!({"t": "revoke", "uuid": g, "name": "@Observer1"}));
    node.expect("relay_log", |v| v["line"].as_str().is_some_and(|l| l.contains(r#""ev":"revoked","name":"@Observer1""#)));
    // An unknown game is ignored, not answered.
    b.send(json!({"t": "revoke", "uuid": guid(9), "name": "@Observer1"}));
}
