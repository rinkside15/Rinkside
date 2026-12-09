//! `bench --impl python|rust`: the server under test at production settings (no test knobs) on
//! a seeded database, sampled every 100 ms. Startup, idle memory, then each workload 3 times
//! (median reported): throughput, latency, server CPU per 1000 requests, peak memory, and the
//! CPU the harness and the rest of the machine used meanwhile (a busy machine shows).

#[path = "bench/load.rs"]
mod load;
#[path = "bench/report.rs"]
mod report;
#[path = "bench/seed.rs"]
mod seed;

use crate::sampler::{self, Sampler};
use crate::server::{Impl, Opts, Server, KEY};
use crate::udp::Game;
use crate::util::{free_port, now_unix, xuid_for, Fail, R};
use load::{Flow, Load, Req};
use report::{med, median, report};
use serde_json::{json, Map, Value};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::{Duration, Instant};

const HTTP_THREADS: usize = 16;
const RINK_KEY: &str = "YOUR_RINK_KEY_HERE";

struct Cfg {
    runs: usize,
    dur: Duration,
    out: PathBuf,
}

pub fn run(imp: &Impl, out: &Path, quick: bool, only: &[String]) -> R {
    // Production's nhl-match unit runs with MALLOC_ARENA_MAX=2 (tools/deploy/setup.sh); glibc's
    // default (8 arenas a core) keeps far more freed memory. A value in the harness's own
    // environment is inherited instead (MALLOC_ARENA_MAX=96 is the default on 12 cores).
    let mut imp = imp.clone();
    let mut arenas = std::env::var("MALLOC_ARENA_MAX").ok();
    if arenas.is_none() && cfg!(target_os = "linux") {
        imp.env.push(("MALLOC_ARENA_MAX".into(), "2".into()));
        arenas = Some("2".into());
    }
    let imp = &imp;
    let cfg =Cfg { runs: if quick { 1 } else { 3 }, dur: Duration::from_secs(if quick { 2 } else { 10 }), out: out.to_path_buf() };
    std::fs::create_dir_all(out)?;
    let seed = seed::seeded_db()?;
    eprintln!("bench: {} at production settings, {} run(s) a workload, {:?} each", imp.name(), cfg.runs, cfg.dur);

    let startup: Vec<f64> = (0..cfg.runs).map(|i| startup_s(imp, &seed, &cfg, i)).collect::<R<_>>()?;
    let idle = idle_memory(imp, &seed, &cfg)?;
    let mut workloads = Vec::new();
    // --only: workloads whose name contains one of the texts (startup and idle always run).
    for w in WORKLOADS.iter().filter(|w| only.is_empty() || only.iter().any(|o| w.0.contains(o.as_str()))) {
        let mut runs = Vec::new();
        let mut failed = None;
        for r in 0..cfg.runs {
            eprintln!("bench: {} run {}/{}", w.0, r + 1, cfg.runs);
            // A workload the server can't serve (a feature not ported yet) is reported as not run;
            // the other workloads still get measured.
            match fresh(imp, &seed, &cfg, &format!("{}-{r}", w.0)).and_then(|s| (w.1)(&s, &cfg, r)) {
                Ok(v) => runs.push(v),
                Err(e) => {
                    eprintln!("bench: {} not run: {}", w.0, e.0);
                    failed = Some(e.0);
                    break;
                }
            }
        }
        workloads.push(match failed {
            Some(why) => json!({"name": w.0, "valid": false, "errors_total": 0, "not_run": why}),
            None => median(w.0, runs),
        });
    }
    let doc = json!({
        "impl": imp.name(), "version": imp.version(), "provisional": true, "when": now_unix(),
        "machine": crate::machine::info(),
        "settings": {"production": true, "runs": cfg.runs, "seconds_per_run": cfg.dur.as_secs_f64(), "http_threads": HTTP_THREADS,
                     "connection": "one per request (Connection: close)", "sample_every_ms": 100, "malloc_arena_max": arenas,
                     "seed": {"accounts": seed::ACCOUNTS, "matches": seed::MATCHES, "clubs": seed::CLUBS, "club_games": seed::CLUB_GAMES}},
        "results": {"startup_s": med(&startup), "startup_runs_s": startup, "idle": idle, "workloads": workloads},
    });
    std::fs::write(out.join("bench.json"), serde_json::to_string_pretty(&doc)?)?;
    std::fs::write(out.join("report.md"), report(&doc))?;
    eprintln!("bench: done; {}", out.join("report.md").display());
    print!("{}", report(&doc));
    Ok(())
}

/// A production server on a fresh copy of the seeded database.
fn fresh(imp: &Impl, seed: &Path, cfg: &Cfg, tag: &str) -> R<Server> {
    let dir = cfg.out.join("servers").join(tag);
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir)?;
    std::fs::copy(seed, dir.join("t.db"))?;
    let rink = dir.join("rink.key");
    std::fs::write(&rink, RINK_KEY)?;
    let s = Server::start(imp, Opts::production().in_dir(&dir).arg("--rink-key-file").arg(rink.to_string_lossy()))?;
    settle(&s)?;
    Ok(s)
}

/// Waits until the server has gone quiet after starting (its start-up work, such as the
/// username check over every account, would otherwise land in the first workload): under
/// 5 % of a core over half a second, 30 s at most.
fn settle(s: &Server) -> R {
    let pid = s.pid().ok_or("no pid")?;
    let end = Instant::now() + Duration::from_secs(30);
    let mut last = sampler::snap(pid).map(|x| x.cpu_s).unwrap_or(0.0);
    while Instant::now() < end {
        std::thread::sleep(Duration::from_millis(500));
        let now = sampler::snap(pid).map(|x| x.cpu_s).unwrap_or(0.0);
        if now - last < 0.025 {
            return Ok(());
        }
        last = now;
    }
    eprintln!("bench: the server never went quiet after starting; measuring anyway");
    Ok(())
}

/// Seconds from spawn to the first HTTP 200 (polled every 2 ms), on a seeded database.
fn startup_s(imp: &Impl, seed: &Path, cfg: &Cfg, i: usize) -> R<f64> {
    let dir = cfg.out.join("servers").join(format!("startup-{i}"));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir)?;
    let db = dir.join("t.db");
    std::fs::copy(seed, &db)?;
    let (http, udp) = (free_port(), free_port());
    let args: Vec<String> = ["--db", &db.to_string_lossy(), "--host", "127.0.0.1", "--http-port", &http.to_string(),
                             "--tunnel-port", &udp.to_string(), "--server-key", KEY].iter().map(|s| s.to_string()).collect();
    let log = std::fs::File::create(dir.join("server.log"))?;
    let mut cmd = imp.command(&args);
    cmd.stdin(std::process::Stdio::null()).stdout(log.try_clone()?).stderr(log);
    let t0 = Instant::now();
    let mut child = crate::proc::spawn(&mut cmd)?;
    let up = loop {
        if crate::http::request_timeout(http, "GET", "/api/modes", &[], b"", Duration::from_millis(200)).is_ok_and(|r| r.status == 200) {
            break Some(t0.elapsed().as_secs_f64());
        }
        if t0.elapsed() > Duration::from_secs(30) || matches!(child.try_wait(), Ok(Some(_))) {
            break None;
        }
        std::thread::sleep(Duration::from_millis(2));
    };
    let _ = child.kill();
    let _ = child.wait();
    up.ok_or_else(|| Fail("startup: the server never answered".into()))
}

fn idle_memory(imp: &Impl, seed: &Path, cfg: &Cfg) -> R<Value> {
    let s = fresh(imp, seed, cfg, "idle")?;
    let sm = Sampler::start(s.pid().ok_or("no pid")?);
    std::thread::sleep(Duration::from_secs(10));
    let n = sm.now();
    Ok(json!({"after_s": 10, "working_set_mb": mb(n.ws), "private_mb": mb(n.private), "cpu_s_since_start": n.cpu_s}))
}

fn mb(b: u64) -> f64 {
    (b as f64 / 1048576.0 * 10.0).round() / 10.0
}

// --- measuring one run -----------------------------------------------------------------------

/// The server, harness and machine CPU around `f`, the server's peak memory during it.
fn measured<T>(s: &Server, f: impl FnOnce() -> R<T>) -> R<(T, Map<String, Value>)> {
    let sm = Sampler::start(s.pid().ok_or("no pid")?);
    sm.reset_peaks();
    let (s0, h0, m0) = (sm.now(), sampler::self_cpu(), sampler::machine());
    let t = f()?;
    let (s1, h1, m1) = (sm.now(), sampler::self_cpu(), sampler::machine());
    let (pw, pp) = sm.peaks();
    let (server, harness) = (s1.cpu_s - s0.cpu_s, h1 - h0);
    let (busy, cap) = (m1.0 - m0.0, m1.1 - m0.1);
    let other = (busy - server - harness).max(0.0);
    let mut m = Map::new();
    m.insert("server_cpu_s".into(), json!(server));
    m.insert("harness_cpu_s".into(), json!(harness));
    m.insert("other_cpu_pct".into(), json!(if cap > 0.0 { other / cap * 100.0 } else { 0.0 }));
    m.insert("peak_working_set_mb".into(), json!(mb(pw)));
    m.insert("peak_private_mb".into(), json!(mb(pp)));
    m.insert("end_working_set_mb".into(), json!(mb(s1.ws)));
    Ok((t, m))
}

fn pct(sorted: &[u32], p: f64) -> f64 {
    if sorted.is_empty() {
        return 0.0;
    }
    sorted[((sorted.len() - 1) as f64 * p).round() as usize] as f64 / 1000.0
}

fn latency(m: &mut Map<String, Value>, mut lat: Vec<u32>) {
    lat.sort_unstable();
    m.insert("p50_ms".into(), json!(pct(&lat, 0.50)));
    m.insert("p95_ms".into(), json!(pct(&lat, 0.95)));
    m.insert("p99_ms".into(), json!(pct(&lat, 0.99)));
}

fn http_run(s: &Server, threads: usize, dur: Duration, limit: Option<u64>, make: &(dyn Fn(u64) -> Req + Sync)) -> R<Value> {
    // A second of warm-up (caches, the players list) before the measured part.
    if limit.is_none() {
        load::http_load(s.http_port, threads, Duration::from_secs(1), None, make);
    }
    let (l, mut m): (Load, _) = measured(s, || Ok(load::http_load(s.http_port, threads, dur, limit, make)))?;
    let n = l.ok + l.errors;
    m.insert("requests".into(), json!(n));
    m.insert("errors".into(), json!(l.errors));
    m.insert("error_kinds".into(), json!(l.error_kinds));
    // Answered requests only: a refused connection costs the server nothing.
    m.insert("rps".into(), json!(l.ok as f64 / l.wall_s));
    let cpu = m["server_cpu_s"].as_f64().unwrap_or(0.0);
    m.insert("cpu_s_per_1000".into(), json!(if l.ok > 0 { cpu / l.ok as f64 * 1000.0 } else { 0.0 }));
    if l.errors > 0 {
        eprintln!("bench: {} of {n} requests failed, e.g. {:?}", l.errors, l.error_kinds.first());
    }
    latency(&mut m, l.lat_us);
    Ok(Value::Object(m))
}

fn flow_value(f: Flow, mut m: Map<String, Value>, expected: u64) -> Value {
    m.insert("sent".into(), json!(f.sent));
    m.insert("received".into(), json!(f.received));
    m.insert("expected".into(), json!(expected));
    m.insert("drop_pct".into(), json!(if expected > 0 { (expected.saturating_sub(f.received)) as f64 / expected as f64 * 100.0 } else { 0.0 }));
    m.insert("pps".into(), json!(f.received as f64 / f.wall_s));
    let cpu = m["server_cpu_s"].as_f64().unwrap_or(0.0);
    m.insert("cpu_s_per_1000".into(), json!(if f.received > 0 { cpu / f.received as f64 * 1000.0 } else { 0.0 }));
    latency(&mut m, f.lat_us);
    Value::Object(m)
}

// --- the workloads ---------------------------------------------------------------------------

type Workload = fn(&Server, &Cfg, usize) -> R<Value>;

const WORKLOADS: &[(&str, Workload)] = &[
    ("public_reads", public_reads),
    ("signed_in", signed_in),
    ("server_posts", server_posts),
    ("register_login", register_login),
    ("tunnel_data", tunnel_data),
    ("voice_fanout", voice_fanout),
    ("rink_streams_200", rink_streams),
    ("spectate_polls_400", spectate_polls),
];

fn get(path: String, headers: Vec<(&'static str, String)>) -> Req {
    Req { method: "GET", path, headers, body: Vec::new() }
}

fn post(path: &str, headers: Vec<(&'static str, String)>, body: Vec<u8>) -> Req {
    Req { method: "POST", path: path.into(), headers, body }
}

fn bearer(i: usize) -> (&'static str, String) {
    ("Authorization", format!("Bearer {}", seed::token(i)))
}

fn public_reads(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    http_run(s, HTTP_THREADS, cfg.dur, None, &|i| {
        let path = match i % 7 {
            0 => "/api/lobbies".into(),
            1 => "/api/online".into(),
            2 => "/api/players".into(),
            3 => "/api/leaderboard".into(),
            4 => "/api/summary".into(),
            5 => format!("/api/players/{}", seed::name(1 + (i as usize * 7919) % 3000)),
            _ => "/".into(),
        };
        get(path, Vec::new())
    })
}

fn signed_in(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    // Accounts rotate so none passes chat's 5 lines per 5 s.
    http_run(s, HTTP_THREADS, cfg.dur, None, &|i| {
        let who = 1 + (i as usize) % seed::ACCOUNTS;
        match i % 4 {
            0 => get("/api/me".into(), vec![bearer(who)]),
            1 => get("/api/friends".into(), vec![bearer(who)]),
            2 => get("/api/chat?after=0".into(), vec![bearer(who)]),
            _ => post("/api/chat", vec![bearer(who), ("Content-Type", "application/json".into())],
                      json!({"text": format!("good game {i}")}).to_string().into_bytes()),
        }
    })
}

/// A Blaze report as large as the server takes: /api/server/presence reads its body with the
/// 4096-byte JSON limit (a bigger report gets 413), so 60 players, 4 rooms, 12 games.
fn presence_body(n: u64) -> Vec<u8> {
    let mut players = Map::new();
    for p in 1..=60 {
        let st = match p % 4 { 0 => "In menus", 1 => "Queue: Ranked", 2 => "Lobby: Versus", _ => "Playing Versus" };
        players.insert(seed::name(p), json!(st));
    }
    let rooms: Vec<Value> = (0..4).map(|r| json!({"name": format!("Room {r}"), "kind": "versus", "locked": false,
        "capacity": 24, "host": seed::name(r * 5 + 1), "members": (1..=5).map(|k| seed::name(r * 5 + k)).collect::<Vec<_>>()})).collect();
    let games: Vec<Value> = (0..12).map(|g| json!({"id": format!("{}", 1000 + g), "mode": "Versus", "playing": g % 3 != 0,
        "minutes": g % 20, "capacity": 2, "players": [seed::name(g * 2 + 1), seed::name(g * 2 + 2)], "clubs": null})).collect();
    let body = json!({"players": players, "rooms": rooms, "games": games, "draining": false, "slot": "", "n": n}).to_string();
    assert!(body.len() <= 4096, "presence body {} bytes", body.len());
    body.into_bytes()
}

fn telemetry_body(i: u64) -> Vec<u8> {
    let ts = (now_unix() * 1000.0) as u64;
    (0..20).map(|k| json!({"v": 1, "src": "relay", "game": 1000 + (i % 60), "ts": ts, "kind": "player", "slot": k % 2,
        "interval_s": 10, "rtt_ms": 40 + k, "jitter_ms": 4, "resend_requests": 0}).to_string())
        .collect::<Vec<_>>().join("\n").into_bytes()
}

fn server_posts(s: &Server, cfg: &Cfg, run: usize) -> R<Value> {
    let presence = presence_body(0);
    let key = || ("X-Server-Key", KEY.to_string());
    http_run(s, HTTP_THREADS, cfg.dur, None, &|i| {
        let json_type = ("Content-Type", "application/json".to_string());
        match i % 3 {
            0 => post("/api/server/presence", vec![key(), json_type], presence.clone()),
            1 => {
                let h = 1 + (i as usize * 31) % 3000;
                let g = 1 + (h + 17) % 3000;
                post("/api/server/results", vec![key(), json_type], json!({"match_id": format!("bench-{run}-{i}"),
                    "mode": "ranked_versus", "host": seed::name(h), "guest": seed::name(g),
                    "host_score": (i % 5) as i64, "guest_score": (i % 3) as i64}).to_string().into_bytes())
            }
            // TELEMETRY_POSTS_PER_MIN is per sender address: spread over documentation addresses.
            _ => post("/api/server/telemetry", vec![key(), ("Content-Type", "application/x-ndjson".into()),
                      ("X-Forwarded-For", format!("192.0.2.{}", 1 + i % 250))], telemetry_body(i)),
        }
    })
}

fn register_login(s: &Server, _: &Cfg, run: usize) -> R<Value> {
    // scrypt (n = 2^14) dominates both: a small count, 4 at a time.
    let mut m = Map::new();
    let reg = http_run(s, 4, Duration::from_secs(120), Some(30), &|i| {
        let nets = ["192.0.2", "198.51.100", "203.0.113"];
        post("/api/register", vec![("Content-Type", "application/json".into()),
             ("X-Forwarded-For", format!("{}.{}", nets[(i / 250) as usize % 3], 1 + i % 250))],
             json!({"username": format!("new{run}_{i:04}"), "password": crate::server::PW}).to_string().into_bytes())
    })?;
    let login = http_run(s, 4, Duration::from_secs(120), Some(60), &|i| {
        post("/api/login", vec![("Content-Type", "application/json".into())],
             json!({"username": seed::name(1 + i as usize), "password": crate::server::PW}).to_string().into_bytes())
    })?;
    // The row's headline numbers are the login's; the register's sit beside them.
    for (k, v) in login.as_object().unwrap() {
        m.insert(k.clone(), v.clone());
    }
    m.insert("register".into(), reg);
    Ok(Value::Object(m))
}

/// A verified game for seeded account `i` (its ticket proves the XUID).
fn verified_game(s: &Server, i: usize) -> R<Game> {
    let ticket = s.ticket(&seed::token(i), json!({}))?;
    Game::join(s.tunnel_port, xuid_for(&seed::name(i)), &ticket)
}

const PAIRS: usize = 8;
const PAIR_PPS: u64 = 1500;

fn tunnel_data(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    let pairs: Vec<(Game, Game)> = (0..PAIRS).map(|p| Ok((verified_game(s, 100 + 2 * p)?, verified_game(s, 101 + 2 * p)?)))
        .collect::<R<_>>()?;
    let (f, m) = measured(s, || Ok(load::tunnel_data(&pairs, PAIR_PPS, cfg.dur)))?;
    let expected = f.sent;
    let mut v = flow_value(f, m, expected);
    v["offered_pps"] = json!(PAIRS as u64 * PAIR_PPS);
    v["pairs"] = json!(PAIRS);
    Ok(v)
}

const VOICE_PLAYERS: usize = 8;
const VOICE_PPS: u64 = 50; // under the tunnel's 60 a second per sender

fn voice_fanout(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    let ids: Vec<usize> = (0..VOICE_PLAYERS).map(|k| 300 + k).collect();
    let names: Vec<String> = ids.iter().map(|&i| seed::name(i)).collect();
    let report = json!({"players": names.iter().map(|n| (n.clone(), json!("Playing Versus"))).collect::<Map<_, _>>(),
        "games": [{"id": "77", "mode": "Versus", "playing": true, "minutes": 3, "capacity": VOICE_PLAYERS, "players": names, "clubs": null}]});
    let games: Vec<Game> = ids.iter().map(|&i| verified_game(s, i)).collect::<R<_>>()?;
    let join = |g: &Game| {
        let mut b = 77u64.to_le_bytes().to_vec();
        b.extend_from_slice(&[0, 255]);
        g.send(12, &b)
    };
    let keep = || {
        let _ = s.key_post("/api/server/presence", report.clone());
        for g in &games {
            let _ = join(g);
        }
    };
    s.key_post("/api/server/presence", report.clone())?;
    for g in &games {
        join(g)?;
        let d = g.expect(13)?;
        if d[16] != 0 {
            return Err(Fail(format!("voice join refused: status {}", d[16])));
        }
    }
    // Everyone joined now: the later joins' rosters were sent to the earlier ones' sockets.
    std::thread::sleep(Duration::from_millis(200));
    for g in &games {
        g.drain();
    }
    let (f, m) = measured(s, || Ok(load::voice(&games, 77, VOICE_PPS, cfg.dur, &keep)))?;
    let expected = f.sent * (VOICE_PLAYERS as u64 - 1);
    let mut v = flow_value(f, m, expected);
    v["players"] = json!(VOICE_PLAYERS);
    Ok(v)
}

fn rink_batch() -> Vec<u8> {
    json!({"t": 5, "hz": 10, "samples": [{"puck": [1.0, 0.1, -2.0], "players": [[0, 3, 4.5, -1.25], [1, 19, -10, 6]],
        "score": [1, 2], "period": 2, "clock": 754}]}).to_string().into_bytes()
}

fn hold_memory(s: &Server, cfg: &Cfg, n: usize, open: &dyn Fn() -> (Vec<std::net::TcpStream>, usize),
               during: &(dyn Fn() + Sync)) -> R<Value> {
    let base = Sampler::start(s.pid().ok_or("no pid")?).now();
    let ((streams, ok), mut m) = measured(s, || {
        let t0 = Instant::now();
        let got = open();
        let opened_in = t0.elapsed();
        let start = Instant::now();
        while start.elapsed() < cfg.dur.min(Duration::from_secs(10)) {
            during();
            std::thread::sleep(Duration::from_secs(1));
        }
        let _ = opened_in;
        Ok(got)
    })?;
    let held = Sampler::start(s.pid().ok_or("no pid")?).now();
    drop(streams);
    m.insert("connections".into(), json!(n));
    m.insert("answered_ok".into(), json!(ok));
    m.insert("base_working_set_mb".into(), json!(mb(base.ws)));
    m.insert("held_working_set_mb".into(), json!(mb(held.ws)));
    m.insert("held_private_mb".into(), json!(mb(held.private)));
    m.insert("kb_per_connection".into(), json!((held.ws as f64 - base.ws as f64) / 1024.0 / n as f64));
    Ok(Value::Object(m))
}

fn rink_streams(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    let batch = rink_batch();
    let post_batch = || {
        let _ = s.raw("POST", "/api/rink/501", &[("X-Rink-Key", RINK_KEY), ("Content-Type", "application/json")], &batch);
    };
    post_batch();
    // Viewers spread over addresses: a server takes at most RINK_STREAMS_EACH (8) per address.
    let mut v = hold_memory(s, cfg, 200, &|| load::hold(s.http_port, 200, "/api/rink/501/stream",
        &|i| vec![("X-Forwarded-For", format!("192.0.2.{}", 1 + i / 8))], true), &post_batch)?;
    let ok = v["answered_ok"].as_u64().unwrap_or(0);
    if ok != 200 {
        eprintln!("bench: only {ok} of 200 rink streams opened");
    }
    v["errors"] = json!(200 - ok.min(200));
    Ok(v)
}

fn spectate_polls(s: &Server, cfg: &Cfg, _: usize) -> R<Value> {
    // 400 accounts' games each hold a Watch long-poll (SPECTATE_MAX_HELD); each answers 204 once
    // its 25 s pass. Held means: unanswered while memory was read, then 204 at least 20 s in.
    let opened = Instant::now();
    let kept = Mutex::new(Vec::new());
    let mut v = hold_memory(s, cfg, 400, &|| {
        let (streams, _) = load::hold(s.http_port, 400, "/api/spectate/pending?wait=25", &|i| vec![bearer(1001 + i)], false);
        kept.lock().unwrap().extend(streams.iter().filter_map(|t| t.try_clone().ok()));
        let n = streams.len();
        (streams, n)
    }, &|| {})?;
    let mut held = 0;
    for mut t in kept.into_inner().unwrap() {
        let _ = t.set_read_timeout(Some(Duration::from_secs(40)));
        if matches!(crate::http::read_response(&mut t), Ok(r) if r.status == 204) && opened.elapsed() >= Duration::from_secs(20) {
            held += 1;
        }
    }
    v["held_full_wait"] = json!(held);
    v["errors"] = json!(400 - held.min(400));
    Ok(v)
}
