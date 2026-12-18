//! The tick log (NHL_DEDICATED_TICKLOG): file name, line shapes in key order, flushed while the
//! match runs (the node ships it as it grows), the end line on disk at exit, retention, sampling.

use crate::harness::{sleep_ms, until, R, T};
use crate::lobby::Lobby;
use crate::relay::Exe;
use serde_json::Value;
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime};

pub fn scratch(t: &T, name: &str) -> PathBuf {
    let d = t.out.join("scratch").join(name);
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}

pub fn files(dir: &Path, game: u64) -> Vec<PathBuf> {
    std::fs::read_dir(dir).map(|d| d.flatten().map(|e| e.path()).filter(|p| {
        p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with(&format!("tick-{game}-")) && n.ends_with(".jsonl"))
    }).collect()).unwrap_or_default()
}

pub fn read_lines(path: &Path) -> Vec<String> {
    std::fs::read_to_string(path).unwrap_or_default().lines().map(|s| s.to_string()).collect()
}

/// The game's one log, once its end line is there (within 5 s).
pub fn read_until_end(dir: &Path, game: u64) -> Result<Vec<Value>, String> {
    let mut out = vec![];
    let ok = until(5000, || {
        let f = files(dir, game);
        if f.len() != 1 {
            return false;
        }
        out = read_lines(&f[0]).iter().filter_map(|l| serde_json::from_str(l).ok()).collect();
        out.last().is_some_and(|l: &Value| l["k"] == "end")
    });
    if ok { Ok(out) } else { Err(format!("no ended tick log for game {game} in {}", dir.display())) }
}

/// The top-level keys of a JSON object line, in the order written.
pub fn keys(line: &str) -> Vec<String> {
    let b = line.as_bytes();
    let (mut depth, mut i, mut out) = (0, 0, vec![]);
    let mut expect_key = false;
    while i < b.len() {
        match b[i] {
            b'{' | b'[' => {
                depth += 1;
                expect_key = depth == 1 && b[i] == b'{';
            }
            b'}' | b']' => depth -= 1,
            b',' if depth == 1 => expect_key = true,
            b'"' => {
                let start = i + 1;
                i += 1;
                while i < b.len() && b[i] != b'"' {
                    if b[i] == b'\\' {
                        i += 1;
                    }
                    i += 1;
                }
                if expect_key && depth == 1 {
                    out.push(line[start..i].to_string());
                    expect_key = false;
                }
            }
            _ => {}
        }
        i += 1;
    }
    out
}

pub fn ticklog(t: &mut T, exe: &Exe) -> R {
    let dir = scratch(t, "ticklog");
    let old = dir.join("tick-1-20000101-000000-1.jsonl");
    let other = dir.join("notes.txt");
    for p in [&old, &other] {
        std::fs::write(p, "").unwrap();
        let f = std::fs::File::options().write(true).open(p).unwrap();
        f.set_modified(SystemTime::now() - Duration::from_secs(15 * 86400)).unwrap();
    }
    let game = 777;
    let env = [("NHL_DEDICATED_TICKLOG", dir.display().to_string())];
    let mut l = Lobby::open(t, exe, 4, 2, game, &env)?;
    let started = SystemTime::now();
    l.games[0].lobby(&[0xAB, 0xCD]);
    l.games[0].lobby(&[0xFB, 0xEF]);
    l.start()?;
    l.play(1500, &[0, 1]);
    let f = files(&dir, game);
    t.check(f.len() == 1, "one tick-<game>-...jsonl per match")?;
    let name = f[0].file_name().unwrap().to_str().unwrap().to_string();
    let stamp = &name[format!("tick-{game}-").len()..name.len() - format!("-{}.jsonl", l.relay.port).len()];
    t.check(stamp.len() == 15 && stamp.as_bytes()[8] == b'-' && name.ends_with(&format!("-{}.jsonl", l.relay.port)), format!("named tick-<game>-<yyyyMMdd-HHmmss>-<port>.jsonl ({name})"))?;
    t.check(!old.exists() && other.exists(), "tick logs past 14 days are deleted, nothing else")?;
    let live = read_lines(&f[0]);
    t.check(live.iter().filter(|l| l.contains(r#""k":"tick""#)).count() > 10, format!("ticks are on disk while the match runs ({} lines)", live.len()))?;
    l.games[1].leave();
    l.play(300, &[0]);
    l.relay.stop();
    let lines = read_lines(&f[0]);
    t.check(lines.last().is_some_and(|l| l.contains(r#""k":"end""#)), "the end line is on disk when the process has exited")?;
    let parsed: Vec<Value> = lines.iter().map(|l| serde_json::from_str(l).unwrap_or(Value::Null)).collect();
    t.check(parsed.iter().all(|v| v.is_object()), "every line is a JSON object")?;
    let shape = |k: &str| lines.iter().find(|l| l.contains(&format!(r#""k":"{k}""#))).map(|l| keys(l).join(","));
    for (k, want) in [
        ("setup", "t,k,game,port,max,tps,unix_ms"),
        ("join", "t,k,slot,shared_address"),
        ("roster", "t,k,v,mask"),
        ("lobby", "t,k,slot,seq,n,p"),
        ("ready", "t,k,slot"),
        ("start", "t,k"),
        ("play", "t,k"),
        ("tick", "t,k,n,cu,rv,e"),
        ("leave", "t,k,slot,why"),
        ("end", "t,k,dropped"),
    ] {
        t.check(shape(k).as_deref() == Some(want), format!("{k} line keys: {want} ({:?})", shape(k)))?;
    }
    let setup = &parsed[0];
    t.check(setup["k"] == "setup" && setup["game"] == game && setup["port"] == l.relay.port && setup["max"] == 4 && setup["tps"] == 30, "the setup line first: game, port, max, tps")?;
    let unix = setup["unix_ms"].as_i64().unwrap_or(0);
    let want = started.duration_since(SystemTime::UNIX_EPOCH).unwrap().as_millis() as i64;
    t.check((unix - want).abs() < 10_000, format!("unix_ms is the wall clock at t = 0 ({} ms off)", unix - want))?;
    let ts: Vec<f64> = parsed.iter().map(|v| v["t"].as_f64().unwrap_or(-1.0)).collect();
    t.check(ts.windows(2).all(|w| w[1] >= w[0] - 0.05) && ts.iter().all(|x| (x * 10.0 - (x * 10.0).round()).abs() < 1e-6), "t never goes back and has one decimal at most")?;
    let tick = parsed.iter().find(|v| v["k"] == "tick" && v["e"].as_array().is_some_and(|e| e.len() == 2)).ok_or("no two-player tick")?;
    let e0 = &tick["e"][0];
    t.check(keys(&e0.to_string()).len() == 4 && e0["s"] == 0 && e0["p"].is_string(), "tick entries: s, k, c, p (base64)")?;
    let e_line = lines.iter().find(|l| l.contains(r#""k":"tick""#) && l.contains(r#""s":1"#)).unwrap();
    let inner = &e_line[e_line.find(r#""e":["#).unwrap() + 5..];
    t.check(keys(&inner[..inner.find('}').unwrap() + 1]).join(",") == "s,k,c,p", "tick entry keys in order s,k,c,p")?;
    let lobby = parsed.iter().find(|v| v["k"] == "lobby").unwrap();
    t.check(lobby["p"] == "q80=" && lobby["n"] == 0 && lobby["slot"] == 0, "lobby: the bytes as base64, forwarding order 0")?;
    t.check(lines.iter().any(|l| l.contains(r#""p":"++8=""#)), "base64 with + is written as is, not escaped")?;
    let leave = parsed.iter().find(|v| v["k"] == "leave").unwrap();
    t.check(leave["slot"] == 1 && leave["why"] == "disconnected", "leave: slot and why")?;
    let ns: Vec<u64> = parsed.iter().filter(|v| v["k"] == "tick").map(|v| v["n"].as_u64().unwrap()).collect();
    t.check(ns.windows(2).all(|w| w[1] > w[0]), "tick n only goes up")?;

    // Sampling: _SAMPLE=0 logs no match.
    let dir0 = scratch(t, "ticklog-sample0");
    let env0 = [("NHL_DEDICATED_TICKLOG", dir0.display().to_string()), ("NHL_DEDICATED_TICKLOG_SAMPLE", "0".into())];
    let mut l0 = Lobby::open(t, exe, 4, 1, 778, &env0)?;
    l0.start()?;
    l0.play(300, &[0]);
    l0.relay.stop();
    sleep_ms(100);
    t.check(files(&dir0, 778).is_empty(), "NHL_DEDICATED_TICKLOG_SAMPLE=0: no log")?;
    Ok(())
}
