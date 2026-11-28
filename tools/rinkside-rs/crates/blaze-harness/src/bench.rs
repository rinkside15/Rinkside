//! `bench`: N synthetic games (all at once) take the redirector and the game's sign-in, then idle
//! with keepalive pings while the server pushes presence to the fake match server. Per run: start-up
//! time, idle memory, sign-in rate, request latency, and the server's CPU and memory sampled every
//! 100 ms, with the CPU other processes used meanwhile (the machine may be busy: say so).
//! Each client count runs `runs` times on a fresh server; the summary takes the median.

use std::collections::BTreeMap;
use std::fs;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Barrier, Mutex};
use std::time::{Duration, Instant};

use blaze_proto::Struct;
use serde_json::{json, Value as Json};

use crate::blaze::{Blaze, Settings};
use crate::client;
use crate::fakematch::FakeMatch;
use crate::metrics::{self, round1, Sampler};
use crate::pg::Pg;

pub struct Options {
    pub clients: Vec<usize>,
    pub runs: usize,
    pub idle: Duration,
    pub ping: Duration,
    pub settle: Duration,
    /// A PostgreSQL container (pg.rs), emptied before each run and seeded with clubs; after
    /// sign-in each client saves and loads a user setting and lists clubs.
    pub db: bool,
}

/// Clubs in the database for the club list (findClubs) to return.
const SEED_CLUBS: usize = 50;

#[derive(Default)]
struct Tally {
    signin_ms: Vec<f64>,
    ping_ms: Vec<f64>,
    settings_save_ms: Vec<f64>,
    settings_load_ms: Vec<f64>,
    club_list_ms: Vec<f64>,
    signed_in: usize,
    errors: Vec<String>,
    last_signin: Option<Instant>,
}

fn pct(sorted: &[f64], p: f64) -> f64 {
    if sorted.is_empty() {
        return f64::NAN;
    }
    let i = ((p / 100.0) * (sorted.len() - 1) as f64).round() as usize;
    sorted[i.min(sorted.len() - 1)]
}

fn percentiles(v: &mut [f64]) -> Json {
    v.sort_by(|a, b| a.total_cmp(b));
    json!({"p50": round2(pct(v, 50.0)), "p95": round2(pct(v, 95.0)), "p99": round2(pct(v, 99.0)), "max": round2(v.last().copied().unwrap_or(f64::NAN)), "n": v.len()})
}

fn round2(v: f64) -> f64 {
    (v * 100.0).round() / 100.0
}

/// One run: a fresh server, `n` clients.
fn one(exe: &Path, dir: &Path, fake: &FakeMatch, pg: Option<&Pg>, n: usize, o: &Options) -> Result<Json, String> {
    let presence_before = fake.calls("/api/server/presence").len();
    if let Some(pg) = pg {
        pg.reset()?;
    }
    let blaze = Blaze::start(exe, dir, &Settings { redirector: true, match_server: Some(fake.addr), db: pg.map(Pg::conn_string), extra: vec![] })
        .map_err(|e| e.to_string())?;
    if let Some(pg) = pg {
        // The server made its tables; clubs as C# stores them (settings JSON, '{}' = defaults).
        pg.sql(&format!("INSERT INTO clubs (name, settings, created) SELECT 'Bench club ' || i, '{{}}', 1700000000 FROM generate_series(1, {SEED_CLUBS}) i"))?;
    }
    let with_db = pg.is_some();
    #[cfg(windows)]
    let sampler = {
        use std::os::windows::io::AsRawHandle;
        Sampler::start(blaze.child.as_raw_handle() as usize, Duration::from_millis(100))
    };
    let t0 = Instant::now();
    std::thread::sleep(o.settle);
    let idle_end = t0.elapsed();

    let tally = Arc::new(Mutex::new(Tally::default()));
    let stop = Arc::new(AtomicBool::new(false));
    let barrier = Arc::new(Barrier::new(n + 1));
    let red = blaze.redirector.unwrap();
    let mut threads = Vec::new();
    for i in 0..n {
        let (tally, stop, barrier) = (tally.clone(), stop.clone(), barrier.clone());
        let ping = o.ping;
        threads.push(std::thread::Builder::new().stack_size(256 << 10).spawn(move || {
            barrier.wait();
            let name = format!("user_{}", i + 1);
            let core = match client::redirect(red) {
                Ok((r, Some(core))) => {
                    tally.lock().unwrap().signin_ms.push(r.latency.as_secs_f64() * 1000.0);
                    core
                }
                Ok((r, None)) => return tally.lock().unwrap().errors.push(format!("{name}: redirect {}", r.error)),
                Err(e) => return tally.lock().unwrap().errors.push(format!("{name}: redirect: {e}")),
            };
            let mut c = match client::sign_in(core, &name, 0x0009_0000_0000_0000 + i as u64) {
                Ok((c, steps)) => {
                    let mut t = tally.lock().unwrap();
                    t.signin_ms.extend(steps.iter().map(|(_, r)| r.latency.as_secs_f64() * 1000.0));
                    if let Some((step, r)) = steps.iter().find(|(_, r)| r.error != 0) {
                        return t.errors.push(format!("{name}: {step} {}", r.error));
                    }
                    t.signed_in += 1;
                    let done = Instant::now();
                    t.last_signin = Some(t.last_signin.map_or(done, |l| l.max(done)));
                    drop(t);
                    c
                }
                Err(e) => return tally.lock().unwrap().errors.push(format!("{name}: sign-in: {e}")),
            };
            if with_db {
                let steps = [
                    ("UtilComponent.userSettingsSave", Struct::new().with("KEY", "bench_key").with("DATA", format!("value {i}"))),
                    ("UtilComponent.userSettingsLoad", Struct::new().with("KEY", "bench_key")),
                    ("ClubsComponent.findClubs", Struct::new().with("MXRC", 50u32)),
                ];
                for (k, (cmd, body)) in steps.into_iter().enumerate() {
                    match c.call(cmd, &body) {
                        Ok(r) if r.error == 0 => {
                            let ms = r.latency.as_secs_f64() * 1000.0;
                            let mut g = tally.lock().unwrap();
                            let t = &mut *g;
                            [&mut t.settings_save_ms, &mut t.settings_load_ms, &mut t.club_list_ms][k].push(ms);
                        }
                        Ok(r) => return tally.lock().unwrap().errors.push(format!("{name}: {cmd} {}", r.error)),
                        Err(e) => return tally.lock().unwrap().errors.push(format!("{name}: {cmd}: {e}")),
                    }
                }
            }
            // Idle: a keepalive ping every `ping`, offset per client so they do not all fire at once.
            std::thread::sleep(ping.mul_f64((i % 97) as f64 / 97.0));
            while !stop.load(Ordering::Relaxed) {
                match c.call("UtilComponent.ping", &Struct::new()) {
                    Ok(r) => tally.lock().unwrap().ping_ms.push(r.latency.as_secs_f64() * 1000.0),
                    Err(e) => return tally.lock().unwrap().errors.push(format!("{name}: ping: {e}")),
                }
                let until = Instant::now() + ping;
                while !stop.load(Ordering::Relaxed) && Instant::now() < until {
                    std::thread::sleep(Duration::from_millis(50));
                }
            }
        }).map_err(|e| e.to_string())?);
    }
    barrier.wait();
    let burst_start = Instant::now();
    let signin_start = t0.elapsed();
    // Sign-ins finish (or fail) within 120 s; then the idle phase.
    let deadline = burst_start + Duration::from_secs(120);
    loop {
        let t = tally.lock().unwrap();
        if t.signed_in + t.errors.len() >= n || Instant::now() > deadline {
            break;
        }
        drop(t);
        std::thread::sleep(Duration::from_millis(20));
    }
    let signin_end = t0.elapsed();
    std::thread::sleep(o.idle);
    let run_end = t0.elapsed();
    stop.store(true, Ordering::Relaxed);
    for t in threads {
        let _ = t.join();
    }
    #[cfg(windows)]
    let samples = sampler.stop();
    let presence_posts = fake.calls("/api/server/presence").len() - presence_before;
    let startup = blaze.startup;
    drop(blaze);

    let mut t = tally.lock().unwrap();
    let burst = t.last_signin.map(|l| (l - burst_start).as_secs_f64()).unwrap_or(f64::NAN);
    let lines: Vec<String> = samples.iter().map(|s| format!(
        "{{\"t_ms\":{},\"cpu_ms\":{},\"ws\":{},\"private\":{},\"server_pct\":{:.1},\"others_pct\":{:.1}}}",
        s.at.as_millis(), s.cpu.as_millis(), s.working_set, s.private, s.server_pct, s.others_pct)).collect();
    let _ = fs::write(dir.join("samples.jsonl"), lines.join("\n") + "\n");
    let mb = |b: u64| round1(b as f64 / 1048576.0);
    let idle_sample = samples.iter().rev().find(|s| s.at < idle_end).copied().unwrap_or_default();
    Ok(json!({
        "clients": n,
        "startup_s": round2(startup.as_secs_f64()),
        "idle_working_set_mb": mb(idle_sample.working_set),
        "idle_private_mb": mb(idle_sample.private),
        "signed_in": t.signed_in,
        "errors": t.errors.len(),
        "error_examples": t.errors.iter().take(5).cloned().collect::<Vec<_>>(),
        "signin_burst_s": round2(burst),
        "signin_rate_per_s": round1(t.signed_in as f64 / burst),
        "signin_request_ms": percentiles(&mut t.signin_ms),
        "ping_ms": percentiles(&mut t.ping_ms),
        "settings_save_ms": percentiles(&mut t.settings_save_ms),
        "settings_load_ms": percentiles(&mut t.settings_load_ms),
        "club_list_ms": percentiles(&mut t.club_list_ms),
        "phase_idle_before": metrics::window(&samples, Duration::ZERO, idle_end),
        "phase_signin": metrics::window(&samples, signin_start, signin_end.max(signin_start + Duration::from_millis(200))),
        "phase_idle_with_clients": metrics::window(&samples, signin_end, run_end),
        "whole_run": metrics::window(&samples, Duration::ZERO, run_end + Duration::from_secs(1)),
        "presence_posts": presence_posts,
    }))
}

/// Flattens nested numbers ("phase_signin.private_mb_peak": 12.3) for medians.
fn flatten(prefix: &str, v: &Json, out: &mut BTreeMap<String, f64>) {
    match v {
        Json::Number(n) => {
            out.insert(prefix.to_string(), n.as_f64().unwrap_or(f64::NAN));
        }
        Json::Object(m) => {
            for (k, x) in m {
                flatten(&if prefix.is_empty() { k.clone() } else { format!("{prefix}.{k}") }, x, out);
            }
        }
        _ => {}
    }
}

pub fn run(exe: &Path, out: &Path, o: &Options) -> Json {
    let fake = FakeMatch::start().expect("fake match server");
    let pg = if o.db {
        match Pg::start("bench") {
            Ok(p) => Some(p),
            Err(e) => return json!({"failed": e}),
        }
    } else {
        None
    };
    let mut results = serde_json::Map::new();
    let mut raw = Vec::new();
    for &n in &o.clients {
        let mut runs: Vec<BTreeMap<String, f64>> = Vec::new();
        for r in 0..o.runs {
            let dir = out.join(format!("run-{n}-{}", r + 1));
            println!("bench: {n} clients, run {}/{} ...", r + 1, o.runs);
            match one(exe, &dir, &fake, pg.as_ref(), n, o) {
                Ok(j) => {
                    println!("  startup {} s, sign-in {}/s ({} ok, {} errors), sign-in p99 {} ms, ping p99 {} ms, peak private {} MB, others' CPU {} %",
                        j["startup_s"], j["signin_rate_per_s"], j["signed_in"], j["errors"], j["signin_request_ms"]["p99"],
                        j["ping_ms"]["p99"], j["whole_run"]["private_mb_peak"], j["whole_run"]["others_cpu_pct_avg"]);
                    let _ = fs::write(dir.join("result.json"), serde_json::to_string_pretty(&j).unwrap());
                    let mut flat = BTreeMap::new();
                    flatten("", &j, &mut flat);
                    runs.push(flat);
                    raw.push(j);
                }
                Err(e) => {
                    println!("  run failed: {e}");
                    raw.push(json!({"clients": n, "failed": e}));
                }
            }
        }
        let mut median = serde_json::Map::new();
        if let Some(first) = runs.first() {
            for k in first.keys() {
                let mut v: Vec<f64> = runs.iter().filter_map(|r| r.get(k).copied()).filter(|x| x.is_finite()).collect();
                v.sort_by(|a, b| a.total_cmp(b));
                if !v.is_empty() {
                    median.insert(k.clone(), json!(v[v.len() / 2]));
                }
            }
        }
        median.insert("runs_ok".into(), json!(runs.len()));
        results.insert(n.to_string(), Json::Object(median));
    }
    json!({
        "params": {"clients": o.clients, "runs": o.runs, "idle_s": o.idle.as_secs(), "ping_ms": o.ping.as_millis() as u64,
            "settle_s": o.settle.as_secs(), "sample_ms": 100,
            "signin": "redirector getServerInstance, then preAuth, xboxLogin, postAuth, fetchClientConfig, userSettingsLoadAll, localizeStrings, updateNetworkInfo, ping",
            "server_config": if o.db {
                format!("database on ({}, emptied per run, {SEED_CLUBS} clubs seeded; after sign-in each client userSettingsSave, userSettingsLoad, findClubs), peer hosted, fake match server on loopback, no game server provider", crate::pg::IMAGE)
            } else {
                "database off (empty connection string), peer hosted, fake match server on loopback (presence every 5 s), no game server provider".to_string()
            }},
        "median": results,
        "runs": raw,
    })
}
