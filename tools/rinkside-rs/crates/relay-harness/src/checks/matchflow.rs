//! Match flow: play start, the sync vote (translates tools/tests/test_sync_departures.cs), the vote
//! kick, and the load and stall deadlines.

use crate::harness::{every, sleep_ms, R, T};
use crate::lobby::Lobby;
use crate::relay::Exe;
use crate::wire::{self, GUARANTEED};
use std::time::{Duration, Instant};

const PLAY: &str = r#"{"ev":"play_started"}"#;

fn records(l: &mut Lobby, from: u32, count: u32, state: impl Fn(usize, u32) -> Option<u32>) {
    for time in from..from + count {
        for i in 0..l.games.len() {
            if l.games[i].disconnected {
                continue;
            }
            match state(i, time) {
                Some(s) => l.games[i].input(GUARANTEED, &wire::record_input(s, time)),
                None => l.games[i].keepalive(time),
            }
        }
        sleep_ms(33);
        l.pump();
    }
}

pub fn sync_vote(t: &mut T, exe: &Exe) -> R {
    let env = [("NHL_DEDICATED_DESYNC_KICK_MS", "1500".to_string())];
    let mut l = Lobby::open(t, exe, 6, 4, 0, &env)?;
    // Records before the match are ignored: no play start yet.
    records(&mut l, 1, 3, |_, time| Some(time));
    t.check(l.relay.expect(Duration::from_millis(300), |e| e == PLAY).is_none(), "a sync record before the match does not start play")?;
    l.start()?;
    records(&mut l, 10, 3, |_, time| Some(wire::sync_state(1, time)));
    t.check(l.relay.expect(Duration::from_secs(3), |e| e == PLAY).is_some(), "the first sync record of the match: play_started")?;
    // Slot 3 drifts: out of step with 3 of 4, dropped after 1.5 s out of step.
    let t0 = Instant::now();
    let mut kicked_at = None;
    for round in 0..120 {
        records(&mut l, 20 + round, 1, |i, time| Some(wire::sync_state(1, time) ^ (i == 3) as u32));
        if l.games[3].disconnected {
            kicked_at = Some(t0.elapsed());
            break;
        }
    }
    let at = kicked_at.ok_or("the drifting player was never dropped")?;
    t.check(at >= Duration::from_millis(1400) && at < Duration::from_millis(4000), format!("the copy out of step is dropped after the 1.5 s set ({} ms)", at.as_millis()))?;
    t.check(l.wait(3000, |l| l.games[..3].iter().all(|g| g.mask == 0b0111)), "the others get a roster without it")?;
    t.check(l.relay.log_has("DESYNC") && l.relay.log_has("out of step"), "DESYNC ... out of step is logged")?;
    t.check(l.relay.out.all().iter().filter(|e| *e == PLAY).count() == 1, "play_started only once")?;

    // Three left: 2 against 1 is a majority; slot 2 back in step before the time is up stays.
    for round in 0..10 {
        records(&mut l, 200 + round, 1, |i, time| Some(wire::sync_state(1, time) ^ (i == 2 && round < 3) as u32));
    }
    t.check(!l.games[2].disconnected, "a copy back in step within the time is kept")?;
    t.check(l.relay.log_has("back in step"), "DESYNC ... back in step is logged")?;
    // No majority (each its own state): nobody is dropped.
    for round in 0..80 {
        records(&mut l, 300 + round, 1, |i, time| Some(wire::sync_state(1, time) + i as u32));
    }
    t.check(l.games[..3].iter().all(|g| !g.disconnected), "no majority: nobody dropped")?;
    t.check(l.relay.log_has("no majority"), "DESYNC no majority is logged")?;

    // Two players: no quorum, a drifting one is never dropped.
    let mut two = Lobby::open(t, exe, 6, 2, 0, &env)?;
    two.start()?;
    for round in 0..80 {
        records(&mut two, 20 + round, 1, |i, time| Some(wire::sync_state(1, time) ^ (i == 1) as u32));
    }
    t.check(!two.games[1].disconnected && two.games[0].mask == 0b11, "two players: no vote, nobody dropped")?;
    Ok(())
}

/// tools/tests/test_sync_departures.cs: three contributors leave while their vote waits; the other
/// three play on past the vote's timeout.
pub fn departures(t: &mut T, exe: &Exe) -> R {
    let mut l = Lobby::open(t, exe, 6, 6, 99125, &[])?;
    l.start()?;
    for i in 0..3 {
        l.games[i].input(GUARANTEED, &wire::record_input(0x1234_5678, 957));
    }
    l.wait(200, |_| false);
    for i in 0..3 {
        l.games[i].leave();
    }
    t.check(l.wait(5000, |l| l.games[3..].iter().all(|g| g.mask == 0x38)), "three contributors left before the pending vote expired")?;
    let before: Vec<usize> = l.games[3..].iter().map(|g| g.rounds().len()).collect();
    let mut time = 10000;
    every(3500, 33, || {
        for g in &mut l.games[3..] {
            g.input(GUARANTEED, &wire::record_input(0x1234_5678, time));
            g.pump();
        }
        time += 33;
    });
    l.pump();
    let gained: Vec<usize> = l.games[3..].iter().zip(&before).map(|(g, b)| g.rounds().len() - b).collect();
    t.check(gained.iter().all(|n| *n >= 60), format!("all remaining games kept receiving rounds past the vote timeout ({gained:?})"))?;
    t.check(l.games[3..].iter().all(|g| g.mask == 0x38 && !g.disconnected), "no remaining player was removed")?;
    t.check(l.relay.child.try_wait().ok().flatten().is_none(), "the relay runs on")?;
    Ok(())
}

pub fn vote_kick(t: &mut T, exe: &Exe) -> R {
    let mut l = Lobby::open(t, exe, 6, 3, 0, &[])?;
    l.start()?;
    l.play(300, &l.all());
    l.relay.cmd(r#"{"cmd":"kick","slot":1}"#);
    t.check(l.relay.expect(Duration::from_secs(3), |e| e == r#"{"ev":"kicked","slot":1}"#).is_some(), "kick answers kicked")?;
    t.check(l.wait(3000, |l| l.games[1].disconnected), "the voted-out player gets a Disconnect")?;
    t.check(l.wait(3000, |l| l.games[0].mask == 0b101 && l.games[2].mask == 0b101), "the others get the roster without it")?;
    t.check(l.relay.expect(Duration::from_secs(3), |e| e == r#"{"ev":"player_leaving","slot":1}"#).is_some(), "player_leaving slot 1, as for a lag kick")?;
    t.check(l.relay.log_has("VOTEKICK"), "VOTEKICK is logged")?;
    let n = l.games[0].rounds().len();
    l.play(500, &[0, 2]);
    t.check(l.games[0].rounds().len() > n + 10 && l.games[0].rounds().last().is_some_and(|r| r.entries.len() == 1), "the match goes on with one other player per round")?;
    Ok(())
}

/// The slow one (~65 s, two relays at once). Relay A: before the match a silent player is
/// dropped after 30 s, one that never loads 60 s after the first ready, then the others start.
/// Relay B: in the match a player silent for 5 s is dropped, one whose game never acknowledges
/// a packet after the start is dropped 60 s after it.
pub fn deadlines(t: &mut T, exe: &Exe) -> R {
    let mut a = Lobby::open(t, exe, 6, 4, 0, &[])?;
    let a_quiet = Instant::now();
    let mut b = Lobby::open(t, exe, 6, 4, 0, &[])?;
    b.games[2].acks = false;
    b.start()?;
    let b_start = Instant::now();
    a.games[0].ready();
    a.games[1].ready();
    let a_ready = Instant::now();
    let (mut a3_gone, mut a2_gone, mut a_started, mut b1_gone, mut b2_gone) = (None, None, None, None, None);
    let start = Instant::now();
    let mut tick = 0u32;
    while start.elapsed() < Duration::from_secs(70) && (a_started.is_none() || b2_gone.is_none()) {
        tick += 1;
        a.pump();
        b.pump();
        if tick % 6 == 0 {
            for i in 0..3 {
                if !a.games[i].disconnected {
                    a.games[i].keepalive(tick);
                }
            }
        }
        for i in [0usize, 2, 3] {
            if !b.games[i].disconnected {
                let (k, p) = wire::synth_input(b.sent[i], i as u8, 1, 0, false);
                b.sent[i] += 1;
                b.games[i].input(k, &p);
            }
        }
        if b_start.elapsed() < Duration::from_secs(10) {
            let (k, p) = wire::synth_input(b.sent[1], 1, 1, 0, false);
            b.sent[1] += 1;
            b.games[1].input(k, &p);
        }
        if a3_gone.is_none() && a.games[0].mask & 0b1000 == 0 {
            a3_gone = Some(a_quiet.elapsed());
        }
        if a2_gone.is_none() && a.games[2].disconnected {
            a2_gone = Some(a_ready.elapsed());
        }
        if a_started.is_none() && a.games[0].started && a.games[1].started {
            a_started = Some(a_ready.elapsed());
        }
        if b1_gone.is_none() && b.games[0].mask & 0b10 == 0 {
            b1_gone = Some(b_start.elapsed());
        }
        if b2_gone.is_none() && b.games[2].disconnected {
            b2_gone = Some(b_start.elapsed());
        }
        sleep_ms(33);
    }
    let s = |d: Option<Duration>| d.map(|d| d.as_secs_f64()).unwrap_or(-1.0);
    t.check((28.0..34.0).contains(&s(a3_gone)), format!("loading: a player silent 30 s is dropped ({:.1} s)", s(a3_gone)))?;
    t.check((59.0..64.0).contains(&s(a2_gone)), format!("loading: a player not ready 60 s after the first ready is kicked ({:.1} s)", s(a2_gone)))?;
    t.check(a_started.is_some() && s(a_started) - s(a2_gone) < 1.0, format!("then the loaded players start at once ({:.1} s)", s(a_started)))?;
    t.check(a.relay.log_has("still loading"), "logged: still loading")?;
    t.check((4.5..8.0).contains(&(s(b1_gone) - 10.0)), format!("in the match: a player silent 5 s is dropped ({:.1} s after its last packet)", s(b1_gone) - 10.0))?;
    t.check((59.0..64.0).contains(&s(b2_gone)), format!("a game that never acknowledged a packet after the start is kicked after 60 s ({:.1} s)", s(b2_gone)))?;
    t.check(b.relay.log_has("still not in the match"), "logged: still not in the match")?;
    t.check(!b.games[0].disconnected && !b.games[3].disconnected && b.games[0].mask == 0b1001, "the healthy players stay")?;
    Ok(())
}
