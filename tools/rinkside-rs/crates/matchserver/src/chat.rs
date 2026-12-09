//! GlobalChat: the menus' chat room, the last HISTORY lines in memory only, never logged (the
//! handler posts each line to the Discord webhook when one is set: events.rs).

use crate::error::{api, Result};
use crate::py::{self, now};
use crate::ratelimit::RateLimit;
use serde_json::{json, Value};
use std::collections::VecDeque;
use std::sync::Mutex;

const HISTORY: usize = 100;
const MAX_TEXT: usize = 96;

struct Lines {
    lines: VecDeque<Value>,
    next: i64,
}

pub struct GlobalChat {
    lines: Mutex<Lines>,
    limit: RateLimit,
}

impl Default for GlobalChat {
    fn default() -> Self {
        // A line a second on average, short bursts allowed.
        GlobalChat { lines: Mutex::new(Lines { lines: VecDeque::new(), next: 1 }), limit: RateLimit::new(5, 5.0) }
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

    pub fn post(&self, name: &str, text: &Value) -> Result<i64> {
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
        Ok(self.push(name, &text))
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
