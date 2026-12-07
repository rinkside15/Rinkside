//! Telemetry lines (documentation/servers/matchserver.md, telemetry.py) posted to a fake match
//! server. A relay process only posts with the test-only NHL_DEDICATED_TELEMETRY_URL (managed
//! mode); translates RelayEndToEnd and UploaderHttp of tools/tests/test_relay_telemetry.cs.

use crate::checks::ticklog::keys;
use crate::client::Game;
use crate::harness::{sleep_ms, until, R, T};
use crate::http::{Request, Server};
use crate::lobby::{addr, Lobby};
use crate::relay::Exe;
use crate::wire::{self, Entry};
use serde_json::Value;
use std::sync::Arc;

const PLAYER_FIELDS: &[&str] = &["interval_s", "rtt_ms", "jitter_ms", "uplink_gap_max_ms", "resend_requests", "retransmits", "arrival_offset_ms_p50",
    "arrival_offset_ms_p95", "backlog_max", "folds", "empty_ticks", "catchup_ticks_caused", "silences", "endpoint_changes", "slot"];
const TICK_FIELDS: &str = "interval_s,ticks,interval_ms_p50,interval_ms_p99,interval_ms_max,back_to_back";

fn lines(reqs: &[Request]) -> Vec<String> {
    reqs.iter().flat_map(|r| String::from_utf8_lossy(&r.body).lines().map(|s| s.to_string()).collect::<Vec<_>>()).collect()
}

pub fn telemetry(t: &mut T, exe: &Exe) -> R {
    let server = Server::start(Arc::new(|_| (200, r#"{"accepted": 1, "rejected": 0}"#.to_string())));
    let game = 4242;
    let env = [("NHL_DEDICATED_TELEMETRY_URL", server.url()), ("NHL_DEDICATED_TELEMETRY_KEY", "KEY_X".to_string())];
    let mut l = Lobby::open(t, exe, 4, 2, game, &env)?;
    l.games[0].lobby(&[0xAB, 0xCD]);
    l.start()?;
    for _ in 0..30 {
        for g in &mut l.games {
            let mut e = Entry::input(wire::GUARANTEED, &[1, 2, 3]);
            e.sync = Some(wire::sync_block(1, 1, 0, 0));
            g.send(e);
        }
        sleep_ms(33);
        l.pump();
    }
    l.play(1000, &[0, 1]);
    // A stray port on player 1's address (its NAT moved it): counted, never named.
    let mut stray = Game::new(addr(3), l.server(), 9);
    stray.input(wire::GUARANTEED, &[1, 2, 3]);
    l.play(300, &[0, 1]);
    l.games[1].leave();
    l.play(300, &[0]);
    l.relay.stop();
    t.check(until(3000, || !server.requests().is_empty()), "the relay posts its telemetry")?;
    let reqs = server.requests();
    let r = &reqs[0];
    t.check(r.method == "POST" && r.path == "/api/server/telemetry", format!("POST /api/server/telemetry ({} {})", r.method, r.path))?;
    t.check(r.header("X-Server-Key") == Some("KEY_X"), "with X-Server-Key")?;
    t.check(r.header("Content-Type").is_some_and(|c| c.starts_with("application/x-ndjson")), "as application/x-ndjson")?;
    t.check(r.header("Transfer-Encoding").is_none() && r.header("Content-Length").is_some(), "with a Content-Length, not chunked (Python's http.server)")?;
    let all = lines(&reqs);
    let _ = std::fs::write(t.out.join("telemetry-lines.jsonl"), all.join("
"));
    t.check(!all.iter().any(|l| l.contains("127.0.0")), "no address in telemetry")?;
    let parsed: Vec<Value> = all.iter().map(|l| serde_json::from_str(l).unwrap_or(Value::Null)).collect();
    t.check(parsed.iter().all(|v| v["v"] == 1 && v["src"] == "relay" && v["game"] == game && v["ts"].is_u64()), "every line: v 1, src relay, its game, ts")?;
    t.check(all.iter().all(|l| keys(l)[..5].join(",") == "v,src,game,ts,kind"), "common fields first, in order")?;
    t.check(!all.iter().any(|l| l.contains(":null")), "fields not measured are left out, never null")?;
    let ev = |name: &str| parsed.iter().filter(|v| v["kind"] == "event" && v["event"] == name).cloned().collect::<Vec<_>>();
    let joins = ev("join");
    t.check(joins.len() == 2 && joins.iter().all(|j| j["detail"]["shared_address"] == 0), "join events for both slots, detail.shared_address")?;
    t.check(ev("ready").len() == 2 && ev("ready")[0]["detail"]["ms_since_join"].is_number(), "ready events with ms_since_join")?;
    let starts = ev("start");
    t.check(starts.iter().any(|s| s["reason"] == "loaded") && starts.iter().any(|s| s["reason"] == "play" && s["detail"]["ms_since_loaded"].is_number()), "start events: loaded, then play")?;
    t.check(ev("leave").iter().any(|v| v["slot"] == 1 && v["reason"] == "disconnected"), "leave event: slot 1, disconnected")?;
    t.check(ev("end").len() == 1, "one end event")?;
    let ticks: Vec<&String> = all.iter().filter(|l| l.contains(r#""kind":"ticks""#)).collect();
    t.check(!ticks.is_empty() && ticks.iter().all(|l| keys(l)[5..].join(",") == TICK_FIELDS), format!("ticks lines: {TICK_FIELDS}"))?;
    let players: Vec<&Value> = parsed.iter().filter(|v| v["kind"] == "player").collect();
    t.check(players.iter().any(|p| p["slot"] == 0) && players.iter().any(|p| p["slot"] == 1), "player lines for both slots (slot 1's when it left)")?;
    t.check(players.iter().all(|p| p.as_object().unwrap().keys().all(|k| ["v", "src", "game", "ts", "kind"].contains(&k.as_str()) || PLAYER_FIELDS.contains(&k.as_str()))), "player lines hold only the contract's fields")?;
    t.check(players.iter().any(|p| p["rtt_ms"].is_number()), "rtt_ms measured from sync echoes")?;
    t.check(players.iter().any(|p| p["endpoint_changes"].as_u64().unwrap_or(0) >= 1), "a stray endpoint on a player's address counts as endpoint_changes")?;
    Ok(())
}
