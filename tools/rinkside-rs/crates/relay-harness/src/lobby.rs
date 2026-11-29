//! A managed relay with players: reservations as Blaze makes them (every loopback address shares
//! one, so player i takes slot i when they connect in order), then connect, roster, ready.

use crate::client::Game;
use crate::harness::{until, R, T};
use crate::relay::{Exe, Relay};
use crate::wire;
use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::thread;
use std::time::{Duration, Instant};

pub struct Lobby {
    pub relay: Relay,
    pub games: Vec<Game>,
    pub game: u64,
    pub t0: Instant,
    /// Inputs each game sent so far (synth_input's n).
    pub sent: Vec<u32>,
    pub drift: Vec<bool>,
}

pub fn addr(last: u8) -> IpAddr {
    IpAddr::V4(Ipv4Addr::new(127, 0, 0, last))
}

impl Lobby {
    /// Players from 127.0.0.2, .3, ... (one address each).
    pub fn open(t: &mut T, exe: &Exe, max: u32, players: usize, game: u64, env: &[(&str, String)]) -> Result<Lobby, String> {
        let addrs: Vec<IpAddr> = (0..players).map(|i| addr(2 + i as u8)).collect();
        Lobby::open_at(t, exe, max, &addrs, game, env)
    }

    pub fn open_at(t: &mut T, exe: &Exe, max: u32, addrs: &[IpAddr], game: u64, env: &[(&str, String)]) -> Result<Lobby, String> {
        Lobby::open_hook(t, exe, max, addrs, game, env, |_, _| Ok(()))
    }

    /// `hook` runs once the reservations are in, before any player connects.
    pub fn open_hook(t: &mut T, exe: &Exe, max: u32, addrs: &[IpAddr], game: u64, env: &[(&str, String)],
                     hook: impl FnOnce(&mut T, &mut Relay) -> R) -> Result<Lobby, String> {
        let mut relay = t.keep(Relay::ready(exe, max, game, env));
        let server = SocketAddr::from((Ipv4Addr::LOCALHOST, relay.port));
        for (i, a) in addrs.iter().enumerate() {
            relay.cmd(&format!(r#"{{"cmd":"join","id":{i},"slot":{i},"ip":"{a}"}}"#));
            let want = format!(r#"{{"ev":"join_result","id":{i},"ok":true}}"#);
            if relay.expect(Duration::from_secs(5), |l| l == want).is_none() {
                return Err(format!("no {want}"));
            }
        }
        hook(t, &mut relay)?;
        let mut lobby = Lobby { relay, games: vec![], game, t0: Instant::now(), sent: vec![], drift: vec![] };
        for (i, a) in addrs.iter().enumerate() {
            let mut g = Game::new(*a, server, 1000 + i as u32);
            let mut last = Instant::now() - Duration::from_secs(1);
            let ok = until(5000, || {
                if last.elapsed() > Duration::from_millis(200) {
                    g.connect();
                    last = Instant::now();
                }
                g.pump();
                g.accepted
            });
            if !ok {
                return Err(format!("player {i} not accepted"));
            }
            lobby.games.push(g);
            lobby.sent.push(0);
            lobby.drift.push(false);
        }
        let full = (1u32 << addrs.len()) - 1;
        if !lobby.wait(5000, |l| l.games.iter().all(|g| g.mask == full)) {
            return Err(format!("roster never reached {full:#x}"));
        }
        Ok(lobby)
    }

    pub fn server(&self) -> SocketAddr {
        Lobby::server_of(self.relay.port)
    }

    pub fn server_of(port: u16) -> SocketAddr {
        SocketAddr::from((Ipv4Addr::LOCALHOST, port))
    }

    pub fn ms(&self) -> u32 {
        self.t0.elapsed().as_millis() as u32
    }

    pub fn pump(&mut self) {
        for g in &mut self.games {
            g.pump();
        }
    }

    /// Pumps (and sends keepalives every 200 ms) until `f` holds or `ms` passed.
    pub fn wait(&mut self, ms: u64, mut f: impl FnMut(&Lobby) -> bool) -> bool {
        let mut last = Instant::now();
        until(ms, || {
            self.pump();
            if last.elapsed() > Duration::from_millis(200) {
                last = Instant::now();
                let now = self.ms();
                for g in &mut self.games {
                    if !g.disconnected {
                        g.keepalive(now);
                    }
                }
            }
            f(self)
        })
    }

    pub fn start(&mut self) -> R {
        for g in &mut self.games {
            g.ready();
        }
        if self.wait(5000, |l| l.games.iter().all(|g| g.started)) {
            Ok(())
        } else {
            Err("match never started".into())
        }
    }

    /// Every game in `who` sends one synth input per 33 ms tick for `ms`; others keep alive.
    pub fn play(&mut self, ms: u64, who: &[usize]) {
        let start = Instant::now();
        let mut next = start;
        let mut tick = 0u32;
        while start.elapsed() < Duration::from_millis(ms) {
            self.pump();
            for (i, g) in self.games.iter_mut().enumerate() {
                if g.disconnected {
                    continue;
                }
                if who.contains(&i) {
                    let (k, p) = wire::synth_input(self.sent[i], i as u8, self.game as u32, 0, self.drift[i]);
                    self.sent[i] += 1;
                    g.input(k, &p);
                } else if tick % 6 == 0 {
                    g.keepalive(tick);
                }
            }
            tick += 1;
            next += Duration::from_micros(33_333);
            if let Some(d) = next.checked_duration_since(Instant::now()) {
                thread::sleep(d);
            }
        }
        self.pump();
    }

    pub fn all(&self) -> Vec<usize> {
        (0..self.games.len()).collect()
    }
}
