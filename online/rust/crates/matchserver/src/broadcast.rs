//! Motion leases for virtual spectators. No video, viewer credentials or permanent player key.
use crate::py::{self, now};
use serde_json::{json, Map, Value};
use std::collections::HashMap;
use std::sync::Mutex;

const TTL: f64 = 6.0;
const BACKOFF: f64 = 300.0;

pub struct Report {
    score: f64,
    degraded: bool,
}

impl Report {
    pub fn parse(b: &Map<String, Value>) -> Result<(String, Report), &'static str> {
        let id = b.get("gameId").and_then(Value::as_str).unwrap_or("");
        if !(1..=20).contains(&id.len()) || !id.bytes().all(|c| c.is_ascii_digit()) {
            return Err("invalid game id");
        }
        let num = |key: &str| {
            b.get(key)
                .and_then(Value::as_f64)
                .filter(|v| (0.0..=10000.0).contains(v))
        };
        let fps = num("fps").ok_or("missing fps")?;
        let slow = num("slowestMs").ok_or("missing slowestMs")?;
        let ping = num("pingMs");
        // An unknown ping ranks last. Motion is cheap enough for non-tunnel players.
        let score = fps.min(120.0) - slow * 0.5 - ping.unwrap_or(200.0);
        let degraded = b.get("degraded").and_then(Value::as_bool).unwrap_or(false)
            || fps < 40.0
            || slow > 150.0
            || ping.is_some_and(|ms| ms > 250.0);
        Ok((id.to_string(), Self { score, degraded }))
    }
}

struct Candidate {
    name: String,
    score: f64,
    seen: f64,
    until: f64,
}

#[derive(Default)]
struct Game {
    players: HashMap<i64, Candidate>,
    source: Option<(i64, String)>,
    last_motion: f64,
}

impl Game {
    fn eligible(&self, uid: i64, t: f64) -> bool {
        self.players
            .get(&uid)
            .is_some_and(|p| t - p.seen < TTL && t >= p.until)
    }
}

pub struct Broadcasts {
    enabled: bool,
    games: Mutex<HashMap<String, Game>>,
}

impl Broadcasts {
    pub fn new(enabled: bool) -> Self {
        Self {
            enabled,
            games: Default::default(),
        }
    }

    pub fn enabled(&self) -> bool {
        self.enabled
    }

    pub fn available(&self, id: &str) -> bool {
        let t = now();
        self.games
            .lock()
            .unwrap()
            .get(id)
            .is_some_and(|g| g.players.keys().any(|u| g.eligible(*u, t)))
    }

    pub fn report(
        &self,
        id: &str,
        uid: i64,
        name: &str,
        r: Report,
        watched: bool,
        members: &[String],
    ) -> Value {
        let t = now();
        let mut games = self.games.lock().unwrap();
        games.retain(|_, g| g.players.values().any(|p| t - p.seen < 60.0));
        if !games.contains_key(id) && games.len() >= 64 {
            return json!({});
        }
        let g = games.entry(id.to_string()).or_default();
        g.players
            .retain(|_, p| members.iter().any(|m| m.eq_ignore_ascii_case(&p.name)));
        // Never revive an expired lease when the same player reconnects.
        if g.source.as_ref().is_some_and(|(u, _)| !g.eligible(*u, t)) {
            g.source = None;
        }
        let mut until = g.players.get(&uid).map_or(0.0, |p| p.until);
        if r.degraded && until <= t {
            until = t + if g.source.as_ref().is_some_and(|s| s.0 == uid) {
                BACKOFF
            } else {
                TTL
            };
        }
        g.players.insert(
            uid,
            Candidate {
                name: name.into(),
                score: r.score,
                seen: t,
                until,
            },
        );
        if !watched {
            g.source = None;
            return json!({});
        }
        if let Some((u, _)) = &g.source {
            // A responsive game can still have a broken sampler or blocked uploads.
            if t - g.last_motion >= TTL {
                if let Some(p) = g.players.get_mut(u) {
                    p.until = t + 30.0;
                }
            }
            if !g.eligible(*u, t) {
                g.source = None;
            }
        }
        if g.source.is_none() {
            let best = g
                .players
                .iter()
                .filter(|(u, _)| g.eligible(**u, t))
                .max_by(|a, b| a.1.score.total_cmp(&b.1.score).then(b.0.cmp(a.0)));
            if let Some((&u, _)) = best {
                g.source = Some((u, py::token_hex(16)));
                g.last_motion = t;
            }
        }
        match &g.source {
            Some((u, key)) if *u == uid => json!({"rink":{"key":key}}),
            _ => json!({}),
        }
    }

    pub fn accept<T, E>(
        &self,
        id: &str,
        key: &str,
        members: &[String],
        ingest: impl FnOnce() -> Result<T, E>,
    ) -> Option<Result<T, E>> {
        let t = now();
        let mut games = self.games.lock().unwrap();
        let g = games.get_mut(id)?;
        let (u, expected) = g.source.as_ref()?;
        if !g.eligible(*u, t)
            || !members
                .iter()
                .any(|m| m.eq_ignore_ascii_case(&g.players[u].name))
            || key.len() != expected.len()
            || key
                .bytes()
                .zip(expected.bytes())
                .fold(0u8, |acc, (x, y)| acc | (x ^ y))
                != 0
        {
            return None;
        }
        let result = ingest();
        if result.is_ok() {
            g.last_motion = t;
        }
        Some(result)
    }
}
