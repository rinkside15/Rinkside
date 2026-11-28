//! LagSim (NHL_DEDICATED_LAG): a profile's delay, jitter, loss and start, measured from outside.
//! Every ConnectionRequest from a connected player is answered with an accept, so a request /
//! accept pair is a round trip that crosses the profile once each way.

use crate::client::Game;
use crate::harness::{sleep_ms, until, R, T};
use crate::lobby::addr;
use crate::relay::{Exe, Relay};
use crate::wire;
use std::net::{Ipv4Addr, SocketAddr};
use std::time::{Duration, Instant};

/// ms from a ConnectionRequest to its accept (None: no accept within 1.5 s).
fn rtt(g: &mut Game) -> Option<f64> {
    g.pump();
    let n = g.signals.len();
    let t0 = Instant::now();
    g.connect();
    until(1500, || {
        g.pump();
        g.signals[n..].iter().any(|(_, h)| h.seq == wire::ACCEPT)
    });
    let (at, _) = g.signals[n..].iter().find(|(_, h)| h.seq == wire::ACCEPT)?;
    Some(at.duration_since(t0).as_secs_f64() * 1000.0)
}

pub fn lagsim(t: &mut T, exe: &Exe) -> R {
    // .2: 60 ms +0..20 ms each way. .3: 30% of what the relay sends is lost. .4: from 1.5 s after
    // its first packet 100 ms each way. .5: no profile.
    let spec = "127.0.0.2,delay=60,jitter=20,seed=1;127.0.0.3,dir=down,loss=0.3,seed=7;127.0.0.4,start=1.5,delay=100,seed=3";
    let mut r = t.keep(Relay::ready(exe, 6, 0, &[("NHL_DEDICATED_LAG", spec.to_string())]));
    let server = SocketAddr::from((Ipv4Addr::LOCALHOST, r.port));
    let mut games = vec![];
    for i in 0..4u8 {
        r.cmd(&format!(r#"{{"cmd":"join","id":{i},"slot":{i},"ip":"{}"}}"#, addr(2 + i)));
        let want = format!(r#"{{"ev":"join_result","id":{i},"ok":true}}"#);
        t.check(r.expect(Duration::from_secs(5), |l| l == want).is_some(), format!("reservation {i}"))?;
        games.push(Game::new(addr(2 + i), server, 100 + i as u32));
    }
    // .4 is the profile with a start time: its clock starts at its first packet, so connect it
    // first and take its early round trip before anything else.
    let mut d = rtt(&mut games[2]);
    t.check(d.is_some(), "the delayed player's ConnectionRequest is accepted (delay is not loss)")?;
    for _ in 0..3 {
        d = rtt(&mut games[2]);
    }
    let early = d.ok_or("no early round trip")?;
    t.check(early < 90.0, format!("before its start time a profile adds nothing ({early:.0} ms round trip)"))?;
    t.check(rtt(&mut games[3]).is_some_and(|d| d < 90.0), "a player no profile matches is not delayed")?;
    t.check(until(2000, || { games[0].connect(); games[0].pump(); games[0].accepted }), "the jittered player is accepted")?;
    t.check(until(5000, || { games[1].connect(); games[1].pump(); games[1].accepted }), "the lossy player is accepted (30% loss: retried)")?;

    // The retries above left delayed accepts in flight; let them land before measuring.
    sleep_ms(600);
    games[0].pump();
    games[1].pump();

    // Delay: 60..80 ms each way, plus up to one 33 ms tick for the relay to read the request.
    let mut v: Vec<f64> = (0..8).filter_map(|_| { sleep_ms(100); rtt(&mut games[0]) }).collect();
    t.check(v.len() == 8, format!("jittered player: every request answered ({} of 8)", v.len()))?;
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    let (lo, med, hi) = (v[0], v[4], v[7]);
    t.check(lo >= 115.0 && hi <= 260.0 && (125.0..=200.0).contains(&med), format!("delay 60 + jitter 0..20 each way: round trip {lo:.0} / {med:.0} / {hi:.0} ms (min / median / max), want 120..193 plus a tick"))?;

    // Loss: 200 requests; the relay's replies are lost with chance 0.3 (the first accept above
    // already drew once). Binomial sd is about 6.5, the tolerance 4.5 sd.
    let g = &mut games[1];
    g.pump();
    let n = g.signals.len();
    for _ in 0..200 {
        g.connect();
        sleep_ms(10);
        g.pump();
    }
    sleep_ms(300);
    g.pump();
    let got = g.signals[n..].iter().filter(|(_, h)| h.seq == wire::ACCEPT).count();
    t.check((111..=169).contains(&got), format!("loss 0.3 down: {got} of 200 accepts came back, want about 140"))?;
    t.check(r.log_has("LAGSIM on"), "the relay logs LAGSIM on")?;

    // The start time: the delay and loss runs above took longer than 1.5 s since .4's first packet.
    let late = rtt(&mut games[2]).ok_or("no late round trip")?;
    t.check((190.0..=330.0).contains(&late), format!("after its start time: 100 ms each way ({late:.0} ms round trip)"))?;
    r.stop();
    Ok(())
}
