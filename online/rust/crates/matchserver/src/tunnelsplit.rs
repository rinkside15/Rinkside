//! tunnelsplit.py: the UDP side as a process of its own (`--role tunnel`: `run_tunnel`, ApiLink,
//! the pulled release gate, the control HTTP), and the api process's view of the tunnel
//! processes (`--role api`: `TunnelClient`, several tunnels merged).
//!
//!   tunnel -> api   POST <api>/api/server/tunnel {"op", ...} (ApiLink), and every PULL_EVERY s
//!                   the Blaze presence and the newest releases
//!   api -> tunnel   GET /state, GET /verify?xuid=&ip=, POST /renamed (TunnelClient)
//!
//! Both with the server key (X-Server-Key). Forwarding needs no lookup: with the api down every
//! verified game keeps forwarding; only lookups fail, and the games ask again.

use crate::accounts::{xuid_for, Accounts};
use crate::presence::Presence;
use crate::release::ReleaseGate;
use crate::tunnel::{Looked, Lookups, TicketUser, Tunnel, UdpTunnel, PROBE_WAIT, TUNNEL_ONLINE_TTL};
use crate::{info, py, pyjson, warn};
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet};
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const PULL_EVERY: Duration = Duration::from_secs(2);
const LOOKUP_TIMEOUT: Duration = Duration::from_secs(5);
const CONTROL_TIMEOUT: Duration = Duration::from_secs(2);
const STATE_TTL: Duration = Duration::from_secs(1);
/// The most of an answer read (a presence snapshot is the largest: well under this).
const MAX_ANSWER: u64 = 32 << 20;
/// Control connections served at once; past it a connection is closed unanswered.
const CONTROL_CONNECTIONS: usize = 64;

/// `_request`: a JSON call with the server key (GET without a body, else POST).
fn request(agent: &ureq::Agent, url: &str, key: &str, body: Option<&Value>) -> Result<Value, String> {
    let r = match body {
        None => agent.get(url).set("X-Server-Key", key).set("Content-Type", "application/json").call(),
        Some(b) => agent
            .post(url)
            .set("X-Server-Key", key)
            .set("Content-Type", "application/json")
            .send_bytes(&pyjson::dumps(b)),
    }
    .map_err(|e| e.to_string())?;
    let mut raw = Vec::new();
    r.into_reader().take(MAX_ANSWER).read_to_end(&mut raw).map_err(|e| e.to_string())?;
    if raw.is_empty() {
        return Ok(json!({}));
    }
    pyjson::loads(&raw).map_err(|_| format!("{url}: not JSON"))
}

/// A blocking call from a tokio worker (the api's request handlers) without stalling the others.
pub fn blocking<R>(f: impl FnOnce() -> R) -> R {
    match tokio::runtime::Handle::try_current() {
        Ok(h) if h.runtime_flavor() == tokio::runtime::RuntimeFlavor::MultiThread => tokio::task::block_in_place(f),
        _ => f(),
    }
}

fn agent(timeout: Duration) -> ureq::Agent {
    ureq::AgentBuilder::new().timeout(timeout).build()
}

// --- --role tunnel ---------------------------------------------------------------------------------

/// The tunnel's lookups in the api process: Friends, Accounts and GM Connected over HTTP.
pub struct ApiLink {
    url: String,
    key: String,
    agent: ureq::Agent,
    /// Lower-case username -> XUID, as the api process said: a renamed account's XUID stays
    /// built from its first name, which only the accounts database knows.
    xuids: Mutex<HashMap<String, u64>>,
    gate: ReleaseGate,
}

fn field<'a>(v: &'a Value, k: &str) -> Result<&'a Value, String> {
    v.get(k).ok_or_else(|| format!("no {k:?} in the api's answer"))
}

fn int_of(v: &Value) -> Result<i128, String> {
    py::int(v).ok_or_else(|| format!("not a number: {v}"))
}

impl ApiLink {
    fn ask(&self, op: &str, mut args: serde_json::Map<String, Value>) -> Result<Value, String> {
        args.insert("op".into(), json!(op));
        request(&self.agent, &self.url, &self.key, Some(&Value::Object(args)))
    }

    fn learn(&self, username: &str, xuid: u64) {
        self.xuids.lock().unwrap().insert(py::lower(username), xuid);
    }

    fn xuid(&self, username: &str) -> u64 {
        match self.xuids.lock().unwrap().get(&py::lower(username)) {
            Some(&x) if x != 0 => x,
            _ => xuid_for(username),
        }
    }
}

fn args(v: Value) -> serde_json::Map<String, Value> {
    match v {
        Value::Object(m) => m,
        _ => serde_json::Map::new(),
    }
}

impl Lookups for ApiLink {
    fn ticket_info(&self, ticket: &str, ip: &str) -> Looked<Option<TicketUser>> {
        let out = self.ask("ticket", args(json!({"ticket": ticket, "ip": ip})))?;
        let u = field(&out, "user")?;
        if !py::truthy(u) {
            return Ok(None);
        }
        let name = py::str_of(field(u, "username")?);
        self.learn(&name, int_of(field(u, "xuid")?)? as u64);
        let id = int_of(field(u, "id")?)? as i64;
        let (version, platform) = (field(u, "version")?.clone(), field(u, "platform")?.clone());
        Ok(Some(TicketUser { id, xuid: self.xuid(&name), name, version, platform }))
    }

    fn friends(&self, user_id: i64) -> Looked<Vec<(String, u64)>> {
        let out = self.ask("friends", args(json!({"user_id": user_id})))?;
        let mut names = Vec::new();
        for f in field(&out, "friends")?.as_array().ok_or("friends: not a list")? {
            let name = py::str_of(field(f, "username")?);
            self.learn(&name, int_of(field(f, "xuid")?)? as u64);
            names.push(name);
        }
        Ok(names.into_iter().map(|n| (self.xuid(&n), n)).map(|(xuid, n)| (n, xuid)).collect())
    }

    fn user_for_xuid(&self, xuid: u64) -> Looked<Option<(i64, String)>> {
        let out = self.ask("user_for_xuid", args(json!({"xuid": xuid})))?;
        let u = field(&out, "user")?;
        if !py::truthy(u) {
            return Ok(None);
        }
        Ok(Some((int_of(field(u, "id")?)? as i64, py::str_of(field(u, "username")?))))
    }

    fn are_friends(&self, a: i64, b: i64) -> Looked<bool> {
        Ok(py::truthy(field(&self.ask("are_friends", args(json!({"a": a, "b": b})))?, "friends")?))
    }

    fn league_mates(&self, a: u64, b: u64) -> Looked<bool> {
        Ok(py::truthy(field(&self.ask("league_mates", args(json!({"a": a, "b": b})))?, "mates")?))
    }

    fn note_invite(&self, sender: u64, invitee: u64, text: &str) -> Looked<Vec<String>> {
        let out = self.ask("note_invite", args(json!({"sender": sender, "invitee": invitee, "text": text})))?;
        let leagues = field(&out, "leagues")?.as_array().ok_or("leagues: not a list")?;
        Ok(leagues.iter().map(py::str_of).collect())
    }

    fn current(&self, version: &Value, platform: &Value) -> bool {
        self.gate.current(version, platform)
    }
}

/// `--role tunnel` (TunnelServer): the game tunnel, its voice and the control HTTP. Never returns.
pub fn run_tunnel(host: &str, tunnel_port: u16, control: &str, api_url: &str, key: &str) -> ! {
    let fatal = |what: String, e: std::io::Error| -> ! {
        eprintln!("{what}: {e:?}");
        std::process::exit(1)
    };
    let link = Arc::new(ApiLink {
        url: api_url.trim_end_matches('/').to_string() + "/api/server/tunnel",
        key: key.to_string(),
        agent: agent(LOOKUP_TIMEOUT),
        xuids: Mutex::default(),
        gate: ReleaseGate::pulled(),
    });
    let presence = Arc::new(Presence::default());
    let tunnel = UdpTunnel::bind(host, tunnel_port, presence.clone(), true)
        .unwrap_or_else(|e| fatal(format!("can't bind udp {host}:{tunnel_port}"), e));
    let (control_host, control_port) = control.rsplit_once(':').unwrap_or((control, ""));
    let listener = control_port
        .parse::<u16>()
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidInput, e))
        .and_then(|p| TcpListener::bind((control_host, p)))
        .unwrap_or_else(|e| fatal(format!("can't listen on {control}"), e));
    tunnel.start(link.clone());
    {
        let (link, tunnel) = (link.clone(), tunnel.clone());
        std::thread::Builder::new().name("presence-pull".into()).spawn(move || pull_loop(&link, &presence, &tunnel)).ok();
    }
    {
        let (tunnel, link, key) = (tunnel.clone(), link.clone(), key.to_string());
        std::thread::Builder::new().name("control".into()).spawn(move || serve_control(listener, tunnel, link, key)).ok();
    }
    info!("game tunnel on udp :{}, control on {control}, api {}", tunnel.port, link.url);
    loop {
        std::thread::park();
    }
}

fn pull_loop(link: &ApiLink, presence: &Presence, tunnel: &UdpTunnel) {
    let mut failing = false;
    loop {
        let pulled = link.ask("presence", serde_json::Map::new()).and_then(|out| {
            let (p, r) = (field(&out, "presence")?, field(&out, "releases")?);
            presence.load(p);
            let text = |k: &str| r.get(k).and_then(Value::as_str).unwrap_or("").to_string();
            link.gate.set_pulled(text("windows"), text("linux"));
            // Admins' voice mutes and bans (Moderation in the api process); an older api sends none.
            let muted = out.get("voice_muted").and_then(Value::as_array).map_or_else(Default::default, |ids| {
                ids.iter().filter_map(Value::as_i64).collect()
            });
            tunnel.set_voice_muted(muted);
            Ok(())
        });
        match pulled {
            Ok(()) if failing => {
                info!("tunnel: the api process answers again");
                failing = false;
            }
            Ok(()) => {}
            Err(e) => {
                if !failing {
                    warn!("tunnel: presence pull failed ({e}); retrying every {} s", PULL_EVERY.as_secs_f64());
                }
                failing = true;
            }
        }
        std::thread::sleep(PULL_EVERY);
    }
}

fn serve_control(listener: TcpListener, tunnel: Arc<UdpTunnel>, link: Arc<ApiLink>, key: String) {
    let busy = Arc::new(AtomicUsize::new(0));
    let ctx = Arc::new((tunnel, link, key));
    for conn in listener.incoming() {
        let Ok(conn) = conn else { continue };
        if busy.fetch_add(1, Ordering::SeqCst) >= CONTROL_CONNECTIONS {
            busy.fetch_sub(1, Ordering::SeqCst);
            continue; // dropped: closed unanswered
        }
        let (busy, ctx) = (busy.clone(), ctx.clone());
        let spawned = std::thread::Builder::new().name("control-conn".into()).spawn(move || {
            let _ = control_conn(conn, &ctx.0, &ctx.1, &ctx.2);
            busy.fetch_sub(1, Ordering::SeqCst);
        });
        if spawned.is_err() {
            warn!("tunnel: control: no thread for a connection");
        }
    }
}

fn reason(status: u16) -> &'static str {
    match status {
        200 => "OK",
        400 => "Bad Request",
        403 => "Forbidden",
        404 => "Not Found",
        _ => "Not Implemented",
    }
}

/// One control request (HTTP/1.0, closed after the answer, as Python's BaseHTTPRequestHandler).
fn control_conn(mut conn: TcpStream, tunnel: &UdpTunnel, link: &ApiLink, key: &str) -> std::io::Result<()> {
    // a stalled connection lets go of its thread (as matchserver's Handler)
    conn.set_read_timeout(Some(Duration::from_secs(60)))?;
    conn.set_write_timeout(Some(Duration::from_secs(60)))?;
    let mut head = Vec::new();
    let mut byte = [0u8; 1];
    // The request line and headers, at most 64 KiB (Python's line limit).
    while !head.ends_with(b"\r\n\r\n") && !head.ends_with(b"\n\n") {
        if head.len() >= 65536 || conn.read(&mut byte)? == 0 {
            return Ok(());
        }
        head.push(byte[0]);
    }
    let text = String::from_utf8_lossy(&head);
    let mut lines = text.lines();
    let words: Vec<&str> = lines.next().unwrap_or("").split_whitespace().collect();
    let (status, body) = match words.as_slice() {
        [method, target, _version] => {
            let headers: HashMap<String, String> = lines
                .filter_map(|l| l.split_once(':'))
                .map(|(k, v)| (k.trim().to_ascii_lowercase(), v.trim().to_string()))
                .collect();
            control_answer(&mut conn, method, target, &headers, tunnel, link, key)?
        }
        _ => (400, json!({"error": "bad request"})),
    };
    let raw = pyjson::dumps(&body);
    let mut out = format!(
        "HTTP/1.0 {status} {}\r\nServer: nhl-matchserver/1\r\nContent-Type: application/json\r\nContent-Length: {}\r\n\r\n",
        reason(status),
        raw.len()
    )
    .into_bytes();
    out.extend_from_slice(&raw);
    conn.write_all(&out)?;
    let _ = conn.shutdown(std::net::Shutdown::Write);
    Ok(())
}

fn ct_eq(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len() && a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

fn control_answer(
    conn: &mut TcpStream,
    method: &str,
    target: &str,
    headers: &HashMap<String, String>,
    tunnel: &UdpTunnel,
    link: &ApiLink,
    key: &str,
) -> std::io::Result<(u16, Value)> {
    if method != "GET" && method != "POST" {
        return Ok((501, json!({"error": "unsupported method"})));
    }
    let mut body = Value::Null;
    if method == "POST" {
        let length = headers.get("content-length").map(String::as_str).unwrap_or("");
        let length = if length.is_empty() { Some(0) } else { py::int_str(length) };
        let Some(length) = length.filter(|n| *n >= 0) else { return Ok((400, json!({"error": "bad body"}))) };
        let mut raw = Vec::new();
        conn.take(length.min(65536) as u64).read_to_end(&mut raw)?;
        match pyjson::loads(&raw) {
            Ok(v) => body = v,
            Err(_) => return Ok((400, json!({"error": "bad body"}))),
        }
    }
    if !ct_eq(headers.get("x-server-key").map(String::as_str).unwrap_or("").as_bytes(), key.as_bytes()) {
        return Ok((403, json!({"error": "bad server key"})));
    }
    let (path, query) = target.split_once('?').unwrap_or((target, ""));
    let path = path.split('#').next().unwrap_or("");
    let bad = || Ok((400, json!({"error": "bad request"})));
    match (method, path) {
        ("GET", "/state") => Ok((
            200,
            json!({"users": tunnel.online_users(), "xuids": tunnel.online_xuids(), "count": tunnel.online_count(),
                   "outdated": tunnel.outdated_users()}),
        )),
        ("GET", "/verify") => {
            let q = py::parse_qsl(query);
            let Some(xuid) = py::int_str(q.get("xuid").map(String::as_str).unwrap_or("0")) else { return bad() };
            let ip = q.get("ip").map(String::as_str).unwrap_or("");
            let name = u64::try_from(xuid).ok().and_then(|x| tunnel.verify(x, ip));
            Ok((200, json!({"username": name})))
        }
        ("POST", "/peer-probe") => {
            let (Some(a), Some(b)) = (body.get("a").and_then(py::int), body.get("b").and_then(py::int)) else { return bad() };
            let (Ok(a), Ok(b)) = (u64::try_from(a), u64::try_from(b)) else { return bad() };
            Ok((200, tunnel.peer_probe(a, b)))
        }
        ("POST", "/renamed") => {
            // Python's order: learn the XUID, then rename (a KeyError between still learned it).
            let (Some(name), Some(xuid)) = (body.get("username"), body.get("xuid").and_then(py::int)) else { return bad() };
            let name = py::str_of(name);
            if let Ok(x) = u64::try_from(xuid) {
                link.learn(&name, x);
            }
            let Some(uid) = body.get("user_id").and_then(py::int) else { return bad() };
            tunnel.renamed(i64::try_from(uid).unwrap_or(i64::MIN), &name);
            Ok((200, json!({})))
        }
        _ => Ok((404, json!({"error": "not found"}))),
    }
}

// --- --role api ------------------------------------------------------------------------------------

#[derive(Default)]
struct Merged {
    users: Vec<String>,
    xuids: HashSet<u64>,
    count: u64,
    outdated: Vec<String>,
}

#[derive(Default)]
struct Cache {
    last: HashMap<String, (Value, Instant)>,
    merged: Merged,
    at: Option<Instant>,
}

/// `--role api`: the tunnel processes (--tunnel-url), read with the Tunnel methods, merged. A
/// tunnel that stops answering keeps counting with its last state for TUNNEL_ONLINE_TTL (a
/// restart), then drops out.
pub struct TunnelClient {
    pub urls: Vec<String>,
    key: String,
    accounts: Arc<Accounts>,
    agent: ureq::Agent,
    cache: Mutex<Cache>,
}

/// `urllib.parse.quote` (safe "/").
fn quote(s: &str) -> String {
    let mut out = String::new();
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || b"_.-~/".contains(&b) {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

fn names_of(states: &[&Value], k: &str) -> Vec<String> {
    let set: HashSet<String> = states
        .iter()
        .flat_map(|s| s.get(k).and_then(Value::as_array).into_iter().flatten())
        .filter_map(Value::as_str)
        .map(str::to_string)
        .collect();
    let mut v: Vec<String> = set.into_iter().collect();
    py::sort_lower(&mut v);
    v
}

impl TunnelClient {
    pub fn new(urls: Vec<String>, key: &str, accounts: Arc<Accounts>) -> Self {
        TunnelClient {
            urls: urls.into_iter().map(|u| u.trim_end_matches('/').to_string()).collect(),
            key: key.to_string(),
            accounts,
            agent: agent(CONTROL_TIMEOUT),
            cache: Mutex::default(),
        }
    }

    /// `_state`: one request asks; the others wait for its answer.
    fn with_state<R>(&self, f: impl FnOnce(&Merged) -> R) -> R {
        blocking(|| {
            let mut c = self.cache.lock().unwrap_or_else(|e| e.into_inner());
            let now = Instant::now();
            if c.at.is_some_and(|at| now - at < STATE_TTL) {
                return f(&c.merged);
            }
            for url in &self.urls {
                match request(&self.agent, &format!("{url}/state"), &self.key, None) {
                    Ok(s) => {
                        c.last.insert(url.clone(), (s, now));
                    }
                    Err(e) => warn!("tunnel {url}: no state ({e})"),
                }
            }
            let ttl = Duration::from_secs_f64(TUNNEL_ONLINE_TTL);
            let states: Vec<&Value> = c.last.values().filter(|(_, at)| now - *at <= ttl).map(|(s, _)| s).collect();
            let merged = Merged {
                users: names_of(&states, "users"),
                xuids: states
                    .iter()
                    .flat_map(|s| s.get("xuids").and_then(Value::as_array).into_iter().flatten())
                    .filter_map(Value::as_u64)
                    .collect(),
                count: states.iter().filter_map(|s| s.get("count").and_then(Value::as_u64)).sum(),
                outdated: names_of(&states, "outdated"),
            };
            c.merged = merged;
            // After the asking: a tunnel that timed out is not asked again by every waiter in turn.
            c.at = Some(Instant::now());
            f(&c.merged)
        })
    }
}

impl Tunnel for TunnelClient {
    fn online_users(&self) -> Vec<String> {
        self.with_state(|m| m.users.clone())
    }
    fn online_count(&self) -> usize {
        self.with_state(|m| m.count as usize)
    }
    fn online(&self, xuid: u64) -> bool {
        self.with_state(|m| m.xuids.contains(&xuid))
    }
    fn verify(&self, xuid: u64, ip: &str) -> Option<String> {
        blocking(|| {
            for url in &self.urls {
                let got = request(&self.agent, &format!("{url}/verify?xuid={xuid}&ip={}", quote(ip)), &self.key, None)
                    .and_then(|v| v.get("username").cloned().ok_or_else(|| "no username".to_string()));
                match got {
                    Ok(Value::String(name)) if !name.is_empty() => return Some(name),
                    Ok(_) => {}
                    Err(e) => warn!("tunnel {url}: verify failed ({e})"),
                }
            }
            None
        })
    }
    fn outdated_users(&self) -> Vec<String> {
        self.with_state(|m| m.outdated.clone())
    }
    fn peer_probe(&self, a: u64, b: u64) -> Value {
        // The first tunnel that holds both games answers (they are on one tunnel in practice).
        let agent = agent(PROBE_WAIT + Duration::from_secs(2));
        let body = json!({"a": a, "b": b});
        blocking(|| {
            let mut answer = json!({"ok": false, "why": "no tunnel"});
            for url in &self.urls {
                match request(&agent, &format!("{url}/peer-probe"), &self.key, Some(&body)) {
                    Ok(v) if v.get("ok").and_then(Value::as_bool) == Some(true) => return v,
                    Ok(v) => answer = v,
                    Err(e) => warn!("tunnel {url}: peer probe failed ({e})"),
                }
            }
            answer
        })
    }
    fn renamed(&self, user_id: i64, username: &str) {
        let body = json!({"user_id": user_id, "username": username, "xuid": self.accounts.xuid(username)});
        blocking(|| {
            for url in &self.urls {
                if let Err(e) = request(&self.agent, &format!("{url}/renamed"), &self.key, Some(&body)) {
                    warn!("tunnel {url}: /renamed not told ({e})");
                }
            }
        })
    }
}
