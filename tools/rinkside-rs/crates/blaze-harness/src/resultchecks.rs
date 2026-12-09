//! The rest of the result path (documentation/servers/blaze-rust-port.md section 12), database off:
//! the 30 s report grace, reports and forfeits, the result queue folder across a restart (also
//! between two implementations: `queuecompat`), and log pruning. Written against the C# server
//! first. Every scenario is a matched Versus game on its own roster version, in parallel.

use std::fs;
use std::net::{SocketAddr, TcpListener};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use blaze_proto::tdf::Struct;
use serde_json::{json, Value as Json};

use crate::blaze::{Blaze, Settings};
use crate::client::Client;
use crate::conformance::{matched, Report};
use crate::dbchecks::{e, game_report, player_line};
use crate::fakematch::{Call, FakeMatch};
use crate::proto::*;

const S: Duration = Duration::from_secs(1);
const GAME_STATE_POST_GAME: i128 = 4;

/// A matched Versus game in play: (host, guest, game id).
fn playing(core: SocketAddr, tag: &str, xuid: u64) -> Result<(Client, Client, i128), String> {
    let (mut h, g, gid) = matched(core, tag, xuid)?;
    state(&mut h, gid, GAME_STATE_IN_GAME)?;
    Ok((h, g, gid))
}

fn state(host: &mut Client, gid: i128, to: i128) -> Result<(), String> {
    let r = host.call("GameManager.advanceGameState", &Struct::new().with("GID", gid).with("GSTA", to)).map_err(e)?;
    if r.error != 0 {
        return Err(format!("advanceGameState {to}: {}", error_name(r.error)));
    }
    Ok(())
}

/// One game's report: the host's line (3 goals) and the guest's (1), each with `flag` (DISC or
/// QUIT) set when named.
fn report_of(c: &mut Client, gid: i128, host: &Who, guest: &Who, host_flag: Option<&str>, guest_flag: Option<&str>) -> Result<(), String> {
    let flagged = |s: Struct, f: Option<&str>| match f { Some(t) => s.with(t, 1), None => s };
    let lines = vec![
        (host.0 as u64, flagged(player_line(&host.1, 3, true, 20), host_flag)),
        (guest.0 as u64, flagged(player_line(&guest.1, 1, false, 15), guest_flag)),
    ];
    let r = c.call("GameReportingComponent.submitGameReport", &game_report(gid as u128, "gameType1", lines)).map_err(e)?;
    if r.error != 0 {
        return Err(format!("submitGameReport from {}: {}", c.name, error_name(r.error)));
    }
    Ok(())
}

fn results_for(fake: &FakeMatch, host: &str) -> Vec<Call> {
    fake.calls("/api/server/results").into_iter().filter(|c| c.body["host"] == host).collect()
}

fn forfeits_for(fake: &FakeMatch, quitter: &str) -> Vec<Call> {
    fake.calls("/api/server/forfeit").into_iter().filter(|c| c.body["quitter"] == quitter).collect()
}

fn leave(c: &mut Client, gid: i128) -> Result<(), String> {
    let id = c.id;
    c.call("GameManager.removePlayer", &Struct::new().with("GID", gid).with("PID", id).with("REAS", REMOVED_PLAYER_LEFT)).map_err(e)?;
    Ok(())
}

fn short(c: &[Call]) -> String {
    format!("{:?}", c.iter().map(|c| &c.body).collect::<Vec<_>>())
}

/// The grace and the report/forfeit interplay on one server.
pub fn reports(report: &Report, exe: &Path, out: &Path, fake: &FakeMatch) {
    let srv = match Blaze::start(exe, &out.join("blaze-results"), &Settings {
        local_provider: None, redirector: false, match_server: Some(fake.addr), db: None, extra: vec![],
    }) {
        Ok(s) => s,
        Err(err) => {
            report.check("results: server starts", false, err.to_string());
            return;
        }
    };
    let core = srv.core;
    std::thread::scope(|s| {
        s.spawn(|| report.section("grace: the other report never comes", || {
            let (mut h, mut g, gid) = playing(core, "gr_fill", 5000)?;
            let (hw, gw) = (who(&h), who(&g));
            let sent = Instant::now();
            let hc = (h.name.clone(), g.name.clone());
            report_of(&mut h, gid, &hw, &gw, None, None)?;
            state(&mut h, gid, GAME_STATE_POST_GAME)?;
            std::thread::sleep(20 * S);
            let early = results_for(fake, &hc.0);
            let res = fake.wait("/api/server/results", 45 * S, |c| c.body["host"] == hc.0.as_str());
            let at = sent.elapsed().as_secs_f64();
            report.check("grace: one own report, the match over: no result for 20 s, then the result from the opponent's copy",
                early.is_empty() && res.as_ref().is_some_and(|c| c.body["guest"] == hc.1.as_str() && c.body["host_score"] == 3 && c.body["guest_score"] == 1),
                format!("{at:.0} s, early {}, {:?}", short(&early), res.map(|c| c.body)));
            report_of(&mut g, gid, &hw, &gw, None, None)?;
            std::thread::sleep(5 * S);
            let all = results_for(fake, &hc.0);
            report.check("grace: the late own report after it counts nothing more", all.len() == 1, short(&all));
            Ok(())
        }));
        s.spawn(|| report.section("grace: the other report within it", || {
            let (mut h, mut g, gid) = playing(core, "gr_within", 5010)?;
            let (hw, gw) = (who(&h), who(&g));
            let sent = Instant::now();
            report_of(&mut h, gid, &hw, &gw, None, None)?;
            state(&mut h, gid, GAME_STATE_POST_GAME)?;
            std::thread::sleep(3 * S);
            report_of(&mut g, gid, &hw, &gw, None, None)?;
            let res = fake.wait("/api/server/results", 5 * S, |c| c.body["host"] == h.name.as_str());
            let at = sent.elapsed().as_secs_f64();
            report.check("grace: the second own report within it: the result at once", res.as_ref().is_some_and(|c| c.body["host_score"] == 3
                && c.body["guest_score"] == 1) && at < 15.0, format!("{at:.0} s, {:?}", res.map(|c| c.body)));
            std::thread::sleep(Duration::from_secs(40).saturating_sub(sent.elapsed()));
            let all = results_for(fake, &h.name);
            report.check("grace: its end posts no second result", all.len() == 1, short(&all));
            Ok(())
        }));
        s.spawn(|| report.section("grace: an early report", || {
            let (mut h, mut g, gid) = playing(core, "gr_early", 5020)?;
            let (hw, gw) = (who(&h), who(&g));
            report_of(&mut h, gid, &hw, &gw, None, None)?;
            std::thread::sleep(40 * S);
            let early = results_for(fake, &h.name);
            report.check("grace: a report while the other player is still in play decides nothing after 40 s", early.is_empty(), short(&early));
            report_of(&mut g, gid, &hw, &gw, None, None)?;
            let res = fake.wait("/api/server/results", 5 * S, |c| c.body["host"] == h.name.as_str());
            report.check("grace: the other own report then posts the result", res.is_some(), "");
            Ok(())
        }));
        s.spawn(|| report.section("report: a player's own QUIT", || {
            let (h, mut g, gid) = playing(core, "rq_own", 5030)?;
            let (hw, gw) = (who(&h), who(&g));
            let sent = Instant::now();
            report_of(&mut g, gid, &hw, &gw, None, Some("QUIT"))?;
            let f = fake.wait("/api/server/forfeit", 45 * S, |c| c.body["quitter"] == g.name.as_str());
            let at = sent.elapsed().as_secs_f64();
            report.check("report: a player's own line QUIT starts their forfeit (posted after the wait), nobody left",
                f.as_ref().is_some_and(|c| c.body["opponent"] == h.name.as_str() && c.body["no_forfeit"] == false) && at >= 25.0,
                format!("{at:.0} s, {:?}", f.map(|c| c.body)));
            let res = results_for(fake, &h.name);
            report.check("report: a quit leaves no score result", res.is_empty(), short(&res));
            drop(h);
            Ok(())
        }));
        s.spawn(|| report.section("report: during a forfeit", || {
            let (mut h, g, gid) = playing(core, "rq_during", 5040)?;
            let (hw, gw) = (who(&h), who(&g));
            drop(g); // the guest's game disconnects mid-match: its forfeit starts
            std::thread::sleep(2 * S);
            report_of(&mut h, gid, &hw, &gw, None, None)?;
            let f = fake.wait("/api/server/forfeit", 45 * S, |c| c.body["quitter"] == gw.1.as_str());
            report.check("report: a finished game's report during the forfeit's wait: posted as no forfeit",
                f.as_ref().is_some_and(|c| c.body["opponent"] == h.name.as_str() && c.body["no_forfeit"] == true), format!("{:?}", f.map(|c| c.body)));
            let res = results_for(fake, &h.name);
            report.check("report: and one own report during a forfeit posts no result", res.is_empty(), short(&res));
            Ok(())
        }));
        s.spawn(|| report.section("report: both before a leave", || {
            let (mut h, mut g, gid) = playing(core, "rq_both", 5050)?;
            let (hw, gw) = (who(&h), who(&g));
            report_of(&mut h, gid, &hw, &gw, None, None)?;
            report_of(&mut g, gid, &hw, &gw, None, None)?;
            let res = fake.wait("/api/server/results", 5 * S, |c| c.body["host"] == h.name.as_str());
            leave(&mut g, gid)?;
            std::thread::sleep(40 * S);
            let f = forfeits_for(fake, &g.name);
            report.check("report: both reports in, then a leave in play: the result stands, no forfeit posted", res.is_some() && f.is_empty(),
                format!("result {}, forfeits {}", res.is_some(), short(&f)));
            Ok(())
        }));
        s.spawn(|| report.section("report: the opponent says a player quit", || {
            let (mut h, mut g, gid) = playing(core, "rq_foreign", 5060)?;
            let (hw, gw) = (who(&h), who(&g));
            let sent = Instant::now();
            report_of(&mut h, gid, &hw, &gw, None, Some("QUIT"))?;
            state(&mut h, gid, GAME_STATE_POST_GAME)?;
            leave(&mut g, gid)?;
            let f = fake.wait("/api/server/forfeit", 80 * S, |c| c.body["quitter"] == g.name.as_str());
            let at = sent.elapsed().as_secs_f64();
            report.check("report: the opponent's report flags a player QUIT who left without reporting: forfeit after the grace and the wait",
                f.as_ref().is_some_and(|c| c.body["opponent"] == h.name.as_str() && c.body["no_forfeit"] == false) && at >= 55.0,
                format!("{at:.0} s, {:?}", f.map(|c| c.body)));
            let res = results_for(fake, &h.name);
            report.check("report: and no result from its copy", res.is_empty(), short(&res));
            Ok(())
        }));
        s.spawn(|| report.section("report: the host drops, the opponent's report comes after", || {
            // 2026-12-02: a host dropped in the 3rd period; the game ended with him, and his
            // opponent's report flagging him came after it, so it was taken for a finished game
            // and the forfeit was posted as no forfeit (a ranked W lost).
            let (h, mut g, gid) = playing(core, "rq_hostdrop", 5070)?;
            let (hw, gw) = (who(&h), who(&g));
            drop(h); // the host's game disconnects mid-match: its forfeit starts, the game ends
            std::thread::sleep(S / 2);
            report_of(&mut g, gid, &hw, &gw, Some("DISC"), None)?;
            let f = fake.wait("/api/server/forfeit", 45 * S, |c| c.body["quitter"] == hw.1.as_str());
            report.check("report: the host drops, then the opponent's report flags him DISC: the host forfeits",
                f.as_ref().is_some_and(|c| c.body["opponent"] == g.name.as_str() && c.body["no_forfeit"] == false), format!("{:?}", f.map(|c| c.body)));
            let res = results_for(fake, &hw.1);
            report.check("report: and no score result from the opponent's copy", res.is_empty(), short(&res));
            Ok(())
        }));
    });
}

/// A player as another's report names them: account id and name.
type Who = (i64, String);

fn who(c: &Client) -> Who {
    (c.id, c.name.clone())
}

/// An address nothing listens on: posts to it fail at once.
fn dead_address() -> SocketAddr {
    let l = TcpListener::bind("127.0.0.1:0").expect("a free port");
    l.local_addr().unwrap()
}

fn queued_files(dir: &Path) -> Vec<PathBuf> {
    let mut v: Vec<PathBuf> = fs::read_dir(dir).map(|l| l.flatten().map(|e| e.path()).collect()).unwrap_or_default();
    v.sort();
    v
}

fn poll(timeout: Duration, mut f: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + timeout;
    loop {
        if f() {
            return true;
        }
        if Instant::now() >= deadline {
            return false;
        }
        std::thread::sleep(Duration::from_millis(200));
    }
}

/// `a` queues a result it cannot send and stops; `b` started on the same folder sends it. A broken
/// and an incomplete file beside it stop neither.
pub fn queue(report: &Report, label: &str, a: &Path, b: &Path, out: &Path, fake: &FakeMatch) {
    let chk = |name: &str, ok: bool, detail: String| report.check(&format!("{label}{name}"), ok, detail);
    let folder = out.join("result-queue");
    let _ = fs::remove_dir_all(&folder);
    let extra = vec![format!("ResultQueuePath: '{}'", folder.display())];
    report.section(&format!("{label}queue"), || {
        let first = Blaze::start(a, &out.join("blaze-queue-1"), &Settings {
            local_provider: None, redirector: false, match_server: Some(dead_address()), db: None, extra: extra.clone(),
        }).map_err(e)?;
        let (mut h, mut g, gid) = playing(first.core, "queued", 5100)?;
        let (hw, gw) = (who(&h), who(&g));
        let (hn, gn) = (h.name.clone(), g.name.clone());
        report_of(&mut h, gid, &hw, &gw, None, None)?;
        report_of(&mut g, gid, &hw, &gw, None, None)?;
        let mut entry = Json::Null;
        let mut name = String::new();
        poll(15 * S, || {
            for f in queued_files(&folder).iter().filter(|f| f.extension().is_some_and(|x| x == "json")) {
                if let Some(j) = fs::read(f).ok().and_then(|t| serde_json::from_slice::<Json>(&t).ok()) {
                    entry = j;
                    name = f.file_name().unwrap().to_string_lossy().into_owned();
                    return true;
                }
            }
            false
        });
        let key = entry["Key"].as_str().unwrap_or("").to_string();
        let body: Json = entry["Body"].as_str().and_then(|b| serde_json::from_str(b).ok()).unwrap_or(Json::Null);
        chk("a result the match server does not answer is kept in ResultQueuePath (Path, Key, Body)",
            entry["Path"] == "/api/server/results" && !key.is_empty() && body["host"] == hn.as_str() && body["match_id"] == key.as_str()
                && name == format!("api-server-results-{key}.json"),
            format!("{name}: {entry}"));
        drop((h, g));
        drop(first); // stopped with the post still waiting
        fs::write(folder.join("broken.json"), "{\"Path\":\"/api/server/res").map_err(e)?;
        fs::write(folder.join("incomplete.json"), json!({"Path": "/api/server/results", "Key": "harness-incomplete"}).to_string()).map_err(e)?;
        let before = fake.calls("/api/server/results").len();
        let second = Blaze::start(b, &out.join("blaze-queue-2"), &Settings {
            local_provider: None, redirector: false, match_server: Some(fake.addr), db: None, extra: extra.clone(),
        }).map_err(e)?;
        let res = fake.wait("/api/server/results", 20 * S, |c| c.headers.get("idempotency-key").map(String::as_str) == Some(key.as_str()));
        chk("after a restart the queued result is posted (same Idempotency-Key and body)",
            res.as_ref().is_some_and(|c| c.body["host"] == hn.as_str() && c.body["guest"] == gn.as_str() && c.body["host_score"] == 3),
            format!("{:?}", res.map(|c| c.body)));
        let gone = poll(5 * S, || !folder.join(&name).exists());
        chk("the sent post's file is removed", gone, format!("{:?}", queued_files(&folder)));
        let bad = poll(5 * S, || folder.join("incomplete.json.bad").exists());
        chk("a queued file without its body is set aside as .bad", bad, format!("{:?}", queued_files(&folder)));
        let extra_posts: Vec<Call> = fake.calls("/api/server/results").into_iter().skip(before)
            .filter(|c| c.headers.get("idempotency-key").map(String::as_str) != Some(key.as_str())).collect();
        let up = ureq::get(&format!("{}/status", second.api)).timeout(5 * S).call().is_ok();
        chk("a broken or incomplete file is never sent and does not stop the server", extra_posts.is_empty() && up, short(&extra_posts));
        Ok(())
    });
}

/// NLog's maxArchiveFiles 13: before the day's file is opened, 13 files are left, newest by the
/// date in the name; today's counts when it is there already (a restart the same day). Run on a
/// slot of its own (`lp`): C# without a slot counts every `server-*.log`.
pub fn log_pruning(report: &Report, exe: &Path, out: &Path, fake: &FakeMatch) {
    let logs = exe.parent().unwrap_or(Path::new(".")).join("logs");
    let old: Vec<String> = (1..=20).map(|d| format!("server-lp-2000-01-{d:02}.log")).collect();
    // Today's lp files: only this check's servers write them.
    let todays = || fs::read_dir(&logs).map(|l| l.flatten().map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.starts_with("server-lp-") && !n.starts_with("server-lp-2000-")).collect::<Vec<_>>()).unwrap_or_default();
    report.section("log pruning", || {
        fs::create_dir_all(&logs).map_err(e)?;
        for n in todays() {
            fs::remove_file(logs.join(n)).map_err(e)?;
        }
        // First as on a new day (no file for today yet), then a restart the same day.
        for restart in [false, true] {
            let want = &old[if restart { 8 } else { 7 }..];
            for n in &old {
                fs::write(logs.join(n), "old\n").map_err(e)?;
            }
            let srv = Blaze::start(exe, &out.join("blaze-logs"), &Settings {
                local_provider: None, redirector: false, match_server: Some(fake.addr), db: None, extra: vec!["Slot: lp".into()],
            }).map_err(e)?;
            let left = || old.iter().filter(|n| logs.join(n).exists()).cloned().collect::<Vec<_>>();
            poll(10 * S, || left().len() <= want.len());
            let kept = left();
            let now = todays().len() == 1;
            report.check(&format!("logs: {}: the newest {} dated files kept, older ones deleted", if restart { "a restart the same day" } else { "a new day" },
                want.len()), kept == want && now, format!("kept {} of 20 (first {:?}), today's {now}", kept.len(), kept.first()));
            drop(srv);
        }
        for n in &old {
            let _ = fs::remove_file(logs.join(n));
        }
        Ok(())
    });
}

/// conformance's part (database off).
pub fn run(report: &Report, exe: &Path, out: &Path, fake: &FakeMatch) {
    log_pruning(report, exe, out, fake);
    queue(report, "queue: ", exe, exe, out, fake);
    reports(report, exe, out, fake);
}

/// `results`: only these checks.
pub fn only(exe: &Path, out: &Path) -> Json {
    let report = Report::default();
    let started = Instant::now();
    let fake = FakeMatch::start().expect("fake match server");
    run(&report, exe, out, &fake);
    crate::conformance::finish(report, started, json!({}))
}

/// `queuecompat`: a queue folder left by `a` drained by `b`, and the reverse.
pub fn compat(a: &Path, b: &Path, out: &Path) -> Json {
    let report = Report::default();
    let started = Instant::now();
    let fake = FakeMatch::start().expect("fake match server");
    queue(&report, "A->B: ", a, b, &out.join("ab"), &fake);
    queue(&report, "B->A: ", b, a, &out.join("ba"), &fake);
    crate::conformance::finish(report, started, json!({}))
}
