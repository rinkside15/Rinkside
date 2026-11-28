//! Check bookkeeping: each check gets a `T`, records what passed, fails on the first miss, and
//! keeps the logs of every relay it started for the run's output folder.

use crate::relay::{Pipe, Relay};
use std::path::PathBuf;
use std::thread;
use std::time::{Duration, Instant};

pub type R = Result<(), String>;

pub struct T {
    pub name: String,
    pub out: PathBuf,
    pub passed: Vec<String>,
    pipes: Vec<(String, Pipe, Pipe)>,
}

impl T {
    pub fn new(name: &str, out: PathBuf) -> T {
        T { name: name.into(), out, passed: vec![], pipes: vec![] }
    }

    pub fn check(&mut self, ok: bool, what: impl Into<String>) -> R {
        let what = what.into();
        if ok {
            println!("  ok   {what}");
            self.passed.push(what);
            Ok(())
        } else {
            println!("  FAIL {what}");
            Err(what)
        }
    }

    /// Keeps a relay's stdout and stderr for the report, whatever happens to the check.
    pub fn keep(&mut self, r: Relay) -> Relay {
        self.pipes.push((format!("{}-{}", self.pipes.len(), r.port), r.out.clone(), r.err.clone()));
        r
    }

    pub fn save_logs(&self) {
        let dir = self.out.join("logs");
        let _ = std::fs::create_dir_all(&dir);
        for (tag, out, err) in &self.pipes {
            let mut text = String::new();
            for l in out.all() {
                text.push_str("OUT ");
                text.push_str(&l);
                text.push('\n');
            }
            for l in err.all() {
                text.push_str(&l);
                text.push('\n');
            }
            let _ = std::fs::write(dir.join(format!("{}-{tag}.log", self.name)), text);
        }
    }
}

/// Polls `f` every 5 ms until it is true or `ms` passed; true if it held.
pub fn until(ms: u64, mut f: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + Duration::from_millis(ms);
    loop {
        if f() {
            return true;
        }
        if Instant::now() > deadline {
            return false;
        }
        thread::sleep(Duration::from_millis(5));
    }
}

/// Runs `f` every `period_ms` for `ms`.
pub fn every(ms: u64, period_ms: u64, mut f: impl FnMut()) {
    let start = Instant::now();
    let mut next = start;
    while start.elapsed() < Duration::from_millis(ms) {
        f();
        next += Duration::from_millis(period_ms);
        if let Some(d) = next.checked_duration_since(Instant::now()) {
            thread::sleep(d);
        }
    }
}

pub fn sleep_ms(ms: u64) {
    thread::sleep(Duration::from_millis(ms));
}
