//! GlobalChat: the menus' chat room, the last HISTORY lines in memory only, never logged (the
//! handler posts each line to the Discord webhook when one is set: events.rs). Also the post-game
//! rooms (matchserver.py GameChat), one per Blaze game: the game leaves its Blaze game the moment
//! it reports the result, so from the final whistle until a player leaves the post-game screens
//! the game's chat goes through here (GET/POST /api/chat with "game": the game's id). Only players
//! the Blaze server listed in that game (its presence pushes, games[].players) may read or post,
//! while the game is listed and for GAME_KEEP seconds after; nothing is written to disk, logged
//! or sent to the webhook.

use crate::error::{api, Result};
use crate::py::{self, now};
use crate::ratelimit::RateLimit;
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet, VecDeque};
use std::sync::Mutex;

const HISTORY: usize = 100;
const MAX_TEXT: usize = 96;
const GAME_HISTORY: usize = 50;
const GAME_KEEP: f64 = 15.0 * 60.0;
const MAX_ROOMS: usize = 2000;

struct Room {
    players: HashSet<String>,
    lines: VecDeque<Value>,
    next: i64,
    seen: f64,
}

struct Lines {
    lines: VecDeque<Value>,
    next: i64,
}

pub struct GlobalChat {
    lines: Mutex<Lines>,
    limit: RateLimit,
    rooms: Mutex<HashMap<String, Room>>,
}

impl Default for GlobalChat {
    fn default() -> Self {
        // A line a second on average, short bursts allowed.
        GlobalChat { lines: Mutex::new(Lines { lines: VecDeque::new(), next: 1 }), limit: RateLimit::new(5, 5.0), rooms: Mutex::new(HashMap::new()) }
    }
}

impl GlobalChat {
    fn push(&self, from: &str, text: &str) -> i64 {
        let mut l = self.lines.lock().unwrap();
        let id = l.next;
        l.next += 1;
        if l.lines.len() == HISTORY {
            l.lines.pop_front();
        }
        l.lines.push_back(json!({"id": id, "from": from, "text": text, "at": now() as i64}));
        id
    }

    /// A player's line as it is kept (control characters out, MAX_TEXT): 400 when empty, 429 past
    /// the rate limit (shared by the global and post-game rooms).
    pub fn accept(&self, name: &str, text: &Value) -> Result<String> {
        let raw = if py::truthy(text) { py::str_of(text) } else { String::new() };
        let kept: String = raw.chars().filter(|c| *c >= ' ').collect();
        let text = py::cut(py::strip(&kept), MAX_TEXT).to_string();
        if text.is_empty() {
            return api(400, "empty message");
        }
        if self.limit.wait(name) > 0 {
            return api(429, "slow down");
        }
        self.limit.add(name);
        Ok(text)
    }

    pub fn post(&self, name: &str, text: &Value) -> Result<i64> {
        let text = self.accept(name, text)?;
        Ok(self.push(name, &text))
    }

    /// A presence push's games: [{"id", "players": [names]}]. Players add up over a game's life.
    pub fn note_games(&self, games: &Value) {
        let now = now();
        let mut rooms = self.rooms.lock().unwrap();
        for g in games.as_array().into_iter().flatten() {
            let Some(players) = g.get("players").and_then(Value::as_array) else { continue };
            let id = g.get("id").map(|v| if py::truthy(v) { py::str_of(v) } else { String::new() }).unwrap_or_default();
            let id = py::cut(&id, 24).to_string();
            if id.is_empty() {
                continue;
            }
            let room = rooms.entry(id).or_insert_with(|| Room { players: HashSet::new(), lines: VecDeque::new(), next: 1, seen: now });
            room.players.extend(players.iter().filter_map(Value::as_str).filter(|n| !n.is_empty()).map(py::lower));
            room.seen = now;
        }
        rooms.retain(|_, r| now - r.seen <= GAME_KEEP);
        while rooms.len() > MAX_ROOMS {
            let Some(oldest) = rooms.iter().min_by(|a, b| a.1.seen.total_cmp(&b.1.seen)).map(|(k, _)| k.clone()) else { break };
            rooms.remove(&oldest);
        }
    }

    fn room<'a>(rooms: &'a mut HashMap<String, Room>, game: &str, name: &str) -> Result<&'a mut Room> {
        match rooms.get_mut(py::cut(game, 24)) {
            Some(r) if now() - r.seen <= GAME_KEEP => {
                if r.players.contains(&py::lower(name)) { Ok(r) } else { api(403, "not a player of this game") }
            }
            _ => api(404, "no such game"),
        }
    }

    /// A line in a game's post-game room; `text` already cleaned by `accept`.
    pub fn game_post(&self, game: &str, name: &str, text: &str) -> Result<i64> {
        let mut rooms = self.rooms.lock().unwrap();
        let room = Self::room(&mut rooms, game, name)?;
        let id = room.next;
        room.next += 1;
        if room.lines.len() == GAME_HISTORY {
            room.lines.pop_front();
        }
        room.lines.push_back(json!({"id": id, "from": name, "text": text, "at": now() as i64}));
        Ok(id)
    }

    /// A game room's lines newer than id `last` (the newest 50) and the newest id.
    pub fn game_after(&self, game: &str, name: &str, last: i128) -> Result<Value> {
        let mut rooms = self.rooms.lock().unwrap();
        let room = Self::room(&mut rooms, game, name)?;
        let newer: Vec<&Value> = room.lines.iter().filter(|x| x["id"].as_i64().is_some_and(|id| id as i128 > last)).collect();
        let start = newer.len().saturating_sub(50);
        Ok(json!({"messages": newer[start..], "last": room.next - 1}))
    }

    /// A line from the server itself (a new release), shown like any other.
    pub fn announce(&self, text: &str) {
        self.push("RinkSide", text);
    }

    /// Lines newer than id `last` (the newest 50 of them) and the newest id.
    pub fn after(&self, last: i128) -> Value {
        let l = self.lines.lock().unwrap();
        let newer: Vec<&Value> = l.lines.iter().filter(|x| x["id"].as_i64().is_some_and(|id| id as i128 > last)).collect();
        let start = newer.len().saturating_sub(50);
        json!({"messages": newer[start..], "last": l.next - 1})
    }
}
