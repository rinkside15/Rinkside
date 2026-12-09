//! RateLimit: at most `limit` events per key in a sliding `window` (seconds).

use crate::py::now;
use std::collections::{HashMap, VecDeque};
use std::sync::Mutex;

pub struct RateLimit {
    limit: usize,
    window: f64,
    events: Mutex<HashMap<String, VecDeque<f64>>>,
}

impl RateLimit {
    pub fn new(limit: usize, window: f64) -> Self {
        RateLimit { limit, window, events: Mutex::new(HashMap::new()) }
    }

    fn recent<'a>(&self, events: &'a mut HashMap<String, VecDeque<f64>>, key: &str, now: f64) -> &'a mut VecDeque<f64> {
        let q = events.entry(key.to_string()).or_default();
        while q.front().is_some_and(|t| now - t > self.window) {
            q.pop_front();
        }
        q
    }

    /// Seconds until `key` may try again (0: now).
    pub fn wait(&self, key: &str) -> i64 {
        let now = now();
        let mut events = self.events.lock().unwrap();
        if !events.contains_key(key) {
            return 0; // only add() makes an entry: asking with new keys costs nothing
        }
        let q = self.recent(&mut events, key, now);
        if q.len() >= self.limit { (q[0] + self.window - now) as i64 + 1 } else { 0 }
    }

    pub fn add(&self, key: &str) {
        let now = now();
        let mut events = self.events.lock().unwrap();
        self.recent(&mut events, key, now).push_back(now);
        if events.len() > 100000 {
            // forget idle keys
            events.retain(|_, v| v.back().is_some_and(|t| now - t <= self.window));
        }
    }

    pub fn clear(&self, key: &str) {
        self.events.lock().unwrap().remove(key);
    }
}
