//! The command lines and the managed interface (contract B), translated from
//! tools/tests/test_managed_relay_smoke.ps1, plus the standalone positional CLI (Program.cs).

use crate::client::Game;
use crate::harness::{until, R, T};
use crate::lobby::addr;
use crate::relay::{free_port, Exe, Relay};
use std::net::{Ipv4Addr, SocketAddr, UdpSocket};
use std::time::{Duration, Instant};

const S10: Duration = Duration::from_secs(10);

pub fn managed(t: &mut T, exe: &Exe) -> R {
    let mut r = t.keep(Relay::spawn(exe, &["--managed".into(), "--port".into(), "17600".into()], &[], 17600));
    t.check(r.wait_exit(S10) == Some(2), "missing --max-players exits 2")?;
    t.check(r.out.next(Duration::from_secs(1)).is_none(), "bad arguments write nothing to stdout")?;

    for (args, what) in [
        (vec!["--port", "0", "--max-players", "2"], "port 0"),
        (vec!["--port", "17600", "--max-players", "13"], "13 players"),
        (vec!["--port", "17600", "--max-players", "2", "--game-id", "0"], "game id 0"),
        (vec!["--port", "17600", "--max-players", "2", "--bogus", "1"], "an unknown flag"),
        (vec!["--port", "17600", "--max-players"], "a flag without a value"),
        (vec!["--port", "x", "--max-players", "2"], "a value that is no number"),
    ] {
        let mut a = vec!["--managed".to_string()];
        a.extend(args.iter().map(|s| s.to_string()));
        let mut r = t.keep(Relay::spawn(exe, &a, &[], 17600));
        t.check(r.wait_exit(S10) == Some(2), format!("{what} exits 2"))?;
    }

    let port = free_port();
    let mut r = t.keep(Relay::managed(exe, port, 12, 0, &[], &[]));
    t.check(r.out.next(S10).as_deref() == Some(&format!(r#"{{"ev":"ready","port":{port}}}"#)), "ready is the first line")?;
    r.cmd(r#"{"cmd":"join","id":7,"slot":3,"ip":"127.0.0.1"}"#);
    t.check(r.out.next(S10).as_deref() == Some(r#"{"ev":"join_result","id":7,"ok":true}"#), "join answers join_result")?;
    for (line, what) in [
        ("garbage", "a line that is no JSON"),
        (r#"{"cmd":"join","id":7}"#, "join without slot and ip"),
        (r#"{"cmd":"revoke"}"#, "revoke without name"),
        (r#"{"cmd":"kick","slot":300}"#, "kick with a slot over 255"),
        (r#"{"cmd":"fly"}"#, "an unknown cmd"),
        ("[1,2]", "an array"),
    ] {
        r.cmd(line);
        let got = r.out.next(S10).unwrap_or_default();
        t.check(got.starts_with(r#"{"ev":"error","msg":""#), format!("{what} answers error: {got}"))?;
    }
    r.cmd(r#"{"cmd":"revoke","name":"@Observer1"}"#);
    t.check(r.out.next(S10).as_deref() == Some(r#"{"ev":"revoked","name":"@Observer1"}"#), "revoke answers revoked")?;
    r.cmd(r#"{"cmd":"kick","slot":3}"#);
    t.check(r.out.next(S10).as_deref() == Some(r#"{"ev":"kicked","slot":3}"#), "kick of an empty slot still answers kicked")?;
    r.cmd(r#"{"cmd":"stop"}"#);
    let clock = Instant::now();
    t.check(r.out.next(S10).as_deref() == Some(r#"{"ev":"stopped"}"#), "stop answers stopped")?;
    t.check(r.wait_exit(Duration::from_secs(5)) == Some(0), "stop exits 0")?;
    let ms = clock.elapsed().as_millis();
    t.check(ms < 2000, format!("stop exits within 2 s ({ms} ms)"))?;
    t.check(r.out.next(Duration::from_millis(500)).is_none(), "nothing after stopped")?;

    let port = free_port();
    let mut r = t.keep(Relay::managed(exe, port, 2, 0, &[], &["--tps", "60", "--log-level", "0"]));
    t.check(r.out.next(S10).as_deref() == Some(&format!(r#"{{"ev":"ready","port":{port}}}"#)), "ready with all flags")?;
    r.close_stdin();
    t.check(r.out.next(S10).as_deref() == Some(r#"{"ev":"stopped"}"#), "stdin EOF answers stopped")?;
    t.check(r.wait_exit(Duration::from_secs(5)) == Some(0), "stdin EOF exits 0")?;

    let port = free_port();
    let holder = UdpSocket::bind((Ipv4Addr::LOCALHOST, port)).unwrap();
    let mut r = t.keep(Relay::managed(exe, port, 12, 0, &[], &[]));
    t.check(r.wait_exit(S10) == Some(3), "a taken UDP port exits 3")?;
    t.check(r.out.next(Duration::from_millis(500)).is_none(), "no ready when the bind fails")?;
    drop(holder);

    // Self-stop: the last player leaving stops the relay; the process exits 0 by itself.
    let port = free_port();
    let mut r = t.keep(Relay::managed(exe, port, 2, 0, &[], &[]));
    r.out.next(S10);
    r.cmd(r#"{"cmd":"join","id":1,"slot":0,"ip":"127.0.0.2"}"#);
    r.out.next(S10);
    let mut g = Game::new(addr(2), SocketAddr::from((Ipv4Addr::LOCALHOST, port)), 5);
    g.connect();
    t.check(until(5000, || { g.pump(); g.accepted }), "a reserved player is accepted")?;
    t.check(g.accepted_value == Some(5), "ConnectionAccept carries the player's identifier")?;
    g.leave();
    t.check(r.expect(S10, |l| l == r#"{"ev":"player_leaving","slot":0}"#).is_some(), "its leave answers player_leaving")?;
    t.check(r.expect(S10, |l| l == r#"{"ev":"stopped"}"#).is_some(), "the last player gone: stopped")?;
    t.check(r.wait_exit(S10) == Some(0), "a self-stop exits 0")?;
    Ok(())
}

/// Program.cs: `tps maxClients port logLevel standalone`; a bad value prints ERROR and exits 0.
pub fn standalone(t: &mut T, exe: &Exe) -> R {
    for (args, what) in [(vec!["abc"], "tick rate"), (vec!["30", "0"], "max players"), (vec!["30", "4", "70000"], "port"), (vec!["30", "4", "6767", "9"], "LogLevel"), (vec!["30", "4", "6767", "2", "maybe"], "standalone")] {
        let a: Vec<String> = args.iter().map(|s| s.to_string()).collect();
        let mut r = t.keep(Relay::spawn(exe, &a, &[], 0));
        let code = r.wait_exit(S10);
        let first = r.out.all().first().cloned().unwrap_or_default();
        t.check(code == Some(0) && first.starts_with("ERROR:"), format!("a bad {what} prints ERROR and exits 0 ({code:?}: {first})"))?;
    }
    // Standalone admits anyone up to maxClients; it ends when its last player leaves.
    let port = free_port();
    let dir = t.out.join("standalone-cwd");
    let _ = std::fs::create_dir_all(&dir);
    let cmd_args = vec!["30".to_string(), "2".into(), port.to_string(), "2".into(), "true".into()];
    let mut r = t.keep(Relay::spawn_dir(exe, &cmd_args, &[], Some(&dir), port));
    let server = SocketAddr::from((Ipv4Addr::LOCALHOST, port));
    let mut games: Vec<Game> = (0..3).map(|i| Game::new(addr(2 + i), server, 50 + i as u32)).collect();
    let ok = until(10000, || {
        games[0].connect();
        games[0].pump();
        games[0].accepted
    });
    t.check(ok, "standalone: anyone's ConnectionRequest is accepted")?;
    games[1].connect();
    t.check(until(3000, || { games[1].pump(); games[1].accepted }), "standalone: a second one too")?;
    for _ in 0..5 {
        games[2].connect();
        crate::harness::sleep_ms(100);
    }
    games[2].pump();
    t.check(!games[2].accepted, "standalone: none past maxClients")?;
    t.check(until(3000, || { games[0].pump(); games[0].mask == 0b11 }), "standalone: roster 0b11")?;
    games[0].leave();
    games[1].leave();
    t.check(r.wait_exit(S10).is_some(), "standalone: the process ends when its last player left")?;
    // NLog resolves the relative path against the exe's folder, not the working directory.
    let has = |d: &std::path::Path| std::fs::read_dir(d.join("logs")).map(|d| d.flatten().any(|e| e.file_name().to_string_lossy().starts_with("server-"))).unwrap_or(false);
    let exe_dir = exe.path.parent().unwrap().to_path_buf();
    t.check(has(&dir) || has(&exe_dir), "standalone: logs/server-<date>.log is written (beside the exe or in the working folder)")?;
    Ok(())
}

