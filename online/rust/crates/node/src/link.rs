//! Contract C (documentation/servers/orchestrator-design.md section 10): the node dials Blaze, proves its
//! key, then serves Blaze's commands and reports instance events over one connection.

use crate::auth::{self, Channel, FROM_BLAZE, FROM_NODE};
use crate::log::emit;
use crate::node::{lock, Node};
use crate::zprotocol::{self, Command, Reserve, Response, Status, MAX_LINE};
use serde_json::{json, Value};
use std::io::{self, BufRead, BufReader, Read, Write};
use std::net::{IpAddr, Shutdown, TcpStream, ToSocketAddrs};
use std::sync::mpsc::{self, RecvTimeoutError};
use std::sync::Arc;
use std::thread;
use std::time::Duration;

/// Either side declares the other lost after this long without a frame.
pub const LOST: Duration = Duration::from_secs(5);
const BACKOFF_MIN: Duration = Duration::from_secs(1);
const BACKOFF_MAX: Duration = Duration::from_secs(30);

/// Never returns: dials, serves until the link drops, then redials with backoff.
pub fn run(node: Arc<Node>) -> ! {
    let key = node.key.clone().expect("link configured");
    let mut backoff = BACKOFF_MIN;
    loop {
        let mut welcomed = false;
        let err = session(&node, &key, &mut welcomed).unwrap_err();
        *lock(&node.link) = None;
        if welcomed {
            backoff = BACKOFF_MIN;
        }
        emit("warn", "link_down", json!({"error": err, "retry_ms": backoff.as_millis()}));
        thread::sleep(backoff);
        backoff = (backoff * 2).min(BACKOFF_MAX);
    }
}

fn session(node: &Arc<Node>, key: &[u8], welcomed: &mut bool) -> Result<(), String> {
    let cfg = node.cfg.link.as_ref().expect("link configured");
    let addr = cfg.connect.to_socket_addrs().map_err(|e| e.to_string())?.next().ok_or("no address")?;
    let conn = TcpStream::connect_timeout(&addr, LOST).map_err(|e| e.to_string())?;
    conn.set_read_timeout(Some(LOST)).map_err(|e| e.to_string())?;
    conn.set_write_timeout(Some(LOST)).map_err(|e| e.to_string())?;
    let mut reader = BufReader::new(conn.try_clone().map_err(|e| e.to_string())?);
    let mut writer = conn.try_clone().map_err(|e| e.to_string())?;

    let challenge: Value = serde_json::from_slice(&read_line(&mut reader)?).map_err(|e| e.to_string())?;
    let blaze_nonce = challenge["nonce"].as_str().and_then(auth::unhex).filter(|n| n.len() == 16);
    let (Some("challenge"), Some(1), Some(blaze_nonce)) = (challenge["t"].as_str(), challenge["v"].as_i64(), blaze_nonce)
    else {
        return Err("bad challenge".into());
    };
    let node_nonce = auth::nonce();
    let session = auth::session_key(key, &blaze_nonce, &node_nonce);
    let (mut tx, mut rx) = (Channel::new(session, FROM_NODE), Channel::new(session, FROM_BLAZE));
    let hello = json!({
        "t": "hello", "node": cfg.node_id, "site": cfg.site, "nonce": auth::hex(&node_nonce),
        "build": env!("CARGO_PKG_VERSION"), "ports_total": lock(&node.state).ports.total, "instances": node.live_uuids(),
    });
    writer.write_all(tx.seal(&hello.to_string()).as_bytes()).map_err(|e| e.to_string())?;
    // Blaze closes the connection on a wrong key, so this read fails rather than the MAC.
    let welcome = rx.open(&read_line(&mut reader)?)?;
    if welcome["t"] != "welcome" {
        return Err("expected welcome".into());
    }
    let keep: Vec<String> =
        welcome["keep"].as_array().map(|a| a.iter().filter_map(|u| u.as_str().map(str::to_owned)).collect()).unwrap_or_default();
    node.keep_only(&keep);
    let beat = Duration::from_millis(welcome["heartbeat_ms"].as_u64().unwrap_or(1000).clamp(100, 2000));
    *welcomed = true;
    emit("info", "link_up", json!({"blaze": addr.to_string(), "node": cfg.node_id}));

    let (out, frames) = mpsc::channel::<Value>();
    // Results go on this session's own channel: Blaze's request ids restart with each session.
    let results = out.clone();
    *lock(&node.link) = Some(out);
    node.resend(&keep);
    let beats = node.clone();
    let writer_conn = conn.try_clone().map_err(|e| e.to_string())?;
    // Ends when a write fails: the reader below shuts the socket down when it gives up.
    thread::spawn(move || loop {
        let frame = match frames.recv_timeout(beat) {
            Ok(f) => f,
            Err(RecvTimeoutError::Timeout) => beats.heartbeat(),
            Err(RecvTimeoutError::Disconnected) => break,
        };
        if writer.write_all(tx.seal(&frame.to_string()).as_bytes()).is_err() {
            let _ = writer_conn.shutdown(Shutdown::Both);
            break;
        }
    });

    let result = loop {
        let line = match read_line(&mut reader) {
            Ok(l) => l,
            Err(e) => break Err(e),
        };
        match rx.open(&line) {
            Ok(v) => dispatch(node, v, &results),
            Err(e) => break Err(e),
        }
    };
    *lock(&node.link) = None;
    let _ = conn.shutdown(Shutdown::Both);
    result
}

fn read_line(r: &mut BufReader<TcpStream>) -> Result<Vec<u8>, String> {
    let mut buf = Vec::new();
    match r.by_ref().take(MAX_LINE as u64 + 1).read_until(b'\n', &mut buf) {
        Ok(_) if buf.last() == Some(&b'\n') => {
            buf.pop();
            Ok(buf)
        }
        Ok(_) if buf.len() > MAX_LINE => Err("frame over 64 KiB".into()),
        Ok(_) => Err("closed by Blaze".into()),
        Err(e) if matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut) => {
            Err(format!("no frame for {} s", LOST.as_secs()))
        }
        Err(e) => Err(e.to_string()),
    }
}

/// Commands run on their own thread: a reserve waits up to the ready timeout, a join 2 s.
fn dispatch(node: &Arc<Node>, v: Value, results: &mpsc::Sender<Value>) {
    let cmd = match v["t"].as_str() {
        Some("reserve") => reserve(&v),
        Some("join") => join(&v),
        Some("destroy") => uuid(&v).map(|guid| Command::Destroy { guid }),
        Some("drain") => {
            node.drain("blaze");
            let _ = results.send(json!({"t": "result", "id": v["id"], "status": "ok"}));
            return;
        }
        Some("reset") => serde_json::from_value(v["protocols"].clone()).map(|protocols| Command::ResetAll { protocols }).map_err(|e| e.to_string()),
        // Fire and forget, like the in-process ObserverStream.Revoke.
        Some("revoke") => {
            if let (Ok(guid), Some(name)) = (uuid(&v), v["name"].as_str()) {
                node.revoke(&guid, name);
            }
            return;
        }
        // Vote kick: the game's other players voted the player in this slot out. No reply.
        Some("kick") => {
            if let (Ok(guid), Some(slot)) = (uuid(&v), v["slot"].as_u64().filter(|s| *s < 256)) {
                node.kick(&guid, slot as u8);
            }
            return;
        }
        // heartbeat, and types a later Blaze adds: ignored.
        _ => return,
    };
    let id = v["id"].clone();
    let node = node.clone();
    let results = results.clone();
    thread::spawn(move || {
        let peer = IpAddr::from([127, 0, 0, 1]);
        let resp = cmd.ok().and_then(|c| node.handle(c, peer)).unwrap_or(Response::Generic(Status::Error));
        let mut frame = match resp {
            Response::Generic(st) => json!({"status": status(st)}),
            Response::Reserve { host, port, status: st } => json!({"status": status(st), "host": host, "port": port}),
        };
        frame["t"] = json!("result");
        frame["id"] = id;
        let _ = results.send(frame);
    });
}

fn status(s: Status) -> &'static str {
    match s {
        Status::Ok => "ok",
        Status::Error => "error",
        Status::NoCapacity => "no_capacity",
    }
}

fn uuid(v: &Value) -> Result<String, String> {
    zprotocol::guid(v["uuid"].as_str().unwrap_or(""))
}

fn reserve(v: &Value) -> Result<Command, String> {
    let topology = match v["topology"].as_str() {
        Some("relayed") => 1,
        Some("dedicated") => 2,
        _ => return Err("bad topology".into()),
    };
    Ok(Command::Reserve(Reserve {
        game_id: v["game_id"].as_u64().ok_or("bad game_id")?,
        guid: uuid(v)?,
        topology,
        game_protocol_version: v["protocol"].as_str().ok_or("bad protocol")?.into(),
        max_players: v["max_players"].as_i64().and_then(|n| i32::try_from(n).ok()).ok_or("bad max_players")?,
        // Unused under the link: leaves go back over it, not to a ZProtocol port.
        match_maker_z_protocol_port: 0,
    }))
}

fn join(v: &Value) -> Result<Command, String> {
    Ok(Command::PlayerJoining {
        ip: v["ip"].as_str().ok_or("bad ip")?.into(),
        slot: v["slot"].as_u64().and_then(|s| u8::try_from(s).ok()).ok_or("bad slot")?,
        guid: uuid(v)?,
    })
}
