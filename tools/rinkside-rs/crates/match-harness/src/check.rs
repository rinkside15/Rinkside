//! Conformance checks: what one is, running them side by side, and the reports.

use crate::server::{Impl, Opts, Server};
use crate::util::{Fail, R};
use serde_json::{json, Value};
use std::collections::BTreeMap;
use std::path::Path;
use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// One black-box check. `covers` names the Python tests (unittest ids,
/// "test_matchserver.MatchServerTest.test_accounts") whose behaviour it checks from outside.
pub struct Check {
    pub name: &'static str,
    pub covers: &'static [&'static str],
    pub run: fn(&Ctx) -> R,
}

/// What a check gets: the implementation under test and, for mixed checks, the other one.
pub struct Ctx {
    pub imp: Impl,
    pub other: Option<Impl>,
    pub name: &'static str,
}

impl Ctx {
    pub fn start(&self, o: Opts) -> R<Server> {
        Server::start(&self.imp, o)
    }
    /// A `--role all` server with --test-tuning and the server key.
    pub fn server(&self) -> R<Server> {
        self.start(Opts::new())
    }
    /// The other implementation, or a skip when it isn't available.
    pub fn other(&self) -> R<&Impl> {
        self.other.as_ref().ok_or_else(|| Fail("SKIP: needs both implementations (python, and --exe or a built rinkside-match)".into()))
    }
}

/// Skips the check with a reason: `skip!("why")`.
#[macro_export]
macro_rules! skip {
    ($($what:tt)+) => { return Err($crate::util::Fail(format!("SKIP: {}", format!($($what)+)))) };
}

#[derive(Clone)]
pub struct Outcome {
    pub name: &'static str,
    pub covers: &'static [&'static str],
    pub status: &'static str,
    pub seconds: f64,
    pub message: String,
}

const CHECK_TIMEOUT: Duration = Duration::from_secs(600);

/// Runs the checks `jobs` at a time; a check that panics or passes CHECK_TIMEOUT fails.
pub fn run_all(checks: Vec<Check>, imp: &Impl, other: Option<&Impl>, jobs: usize) -> Vec<Outcome> {
    let total = checks.len();
    let queue = Arc::new(Mutex::new(checks.into_iter().enumerate().collect::<Vec<_>>()));
    let (tx, rx) = mpsc::channel::<(usize, Outcome)>();
    let done = Arc::new(Mutex::new(0usize));
    let mut workers = Vec::new();
    for _ in 0..jobs.max(1) {
        let (queue, tx, imp, other, done) = (queue.clone(), tx.clone(), imp.clone(), other.cloned(), done.clone());
        workers.push(std::thread::spawn(move || loop {
            let Some((i, check)) = queue.lock().unwrap().pop() else { break };
            let (name, covers, run) = (check.name, check.covers, check.run);
            let ctx = Ctx { imp: imp.clone(), other: other.clone(), name };
            let t0 = Instant::now();
            // Each check on its own thread so a stuck one times out instead of holding a worker.
            let (rtx, rrx) = mpsc::channel();
            std::thread::spawn(move || {
                let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| run(&ctx)));
                let _ = rtx.send(r);
            });
            let (status, message) = match rrx.recv_timeout(CHECK_TIMEOUT) {
                Ok(Ok(Ok(()))) => ("pass", String::new()),
                Ok(Ok(Err(Fail(m)))) if m.starts_with("SKIP: ") => ("skip", m[6..].to_string()),
                Ok(Ok(Err(Fail(m)))) => ("fail", m),
                Ok(Err(p)) => ("fail", format!("panicked: {}", p.downcast_ref::<String>().cloned()
                    .or_else(|| p.downcast_ref::<&str>().map(|s| s.to_string())).unwrap_or_default())),
                Err(_) => ("fail", format!("timed out after {CHECK_TIMEOUT:?}")),
            };
            let o = Outcome { name, covers, status, seconds: t0.elapsed().as_secs_f64(), message };
            let n = {
                let mut d = done.lock().unwrap();
                *d += 1;
                *d
            };
            eprintln!("[{n}/{total}] {:4} {:6.1}s {}{}", o.status, o.seconds, o.name,
                      if o.message.is_empty() { String::new() } else { format!("\n        {}", o.message.replace('\n', "\n        ")) });
            let _ = tx.send((i, o));
        }));
    }
    drop(tx);
    let mut out: Vec<(usize, Outcome)> = rx.iter().collect();
    for w in workers {
        let _ = w.join();
    }
    out.sort_by_key(|(i, _)| *i);
    out.into_iter().map(|(_, o)| o).collect()
}

/// The Python suite's test ids (unittest discovery), or empty when Python can't list them.
pub fn python_test_ids(root: &Path) -> Vec<String> {
    let code = "import sys,unittest\nsys.path.insert(0,'tools/matchserver')\n\
                def walk(s):\n    for t in s:\n        yield from walk(t) if isinstance(t, unittest.TestSuite) else [t]\n\
                for t in walk(unittest.defaultTestLoader.discover('tools/matchserver')): print(t.id())";
    std::process::Command::new("python").args(["-B", "-c", code]).current_dir(root).output()
        .map(|o| String::from_utf8_lossy(&o.stdout).lines().map(str::to_string).filter(|l| l.starts_with("test_")).collect())
        .unwrap_or_default()
}

/// Writes conformance.json and report.md into `out`.
pub fn write_reports(out: &Path, imp: &Impl, other: Option<&Impl>, outcomes: &[Outcome],
                     not_black_box: &[(&str, &str)], test_ids: &[String], seconds: f64) -> R {
    let mut by_test: BTreeMap<String, Vec<&str>> = test_ids.iter().map(|t| (t.clone(), Vec::new())).collect();
    for o in outcomes {
        for t in o.covers {
            by_test.entry(t.to_string()).or_default().push(o.name);
        }
    }
    let nbb: BTreeMap<&str, &str> = not_black_box.iter().cloned().collect();
    let count = |s: &str| outcomes.iter().filter(|o| o.status == s).count();
    let uncovered: Vec<&String> = by_test.iter().filter(|(t, c)| c.is_empty() && !nbb.contains_key(t.as_str()))
        .map(|(t, _)| t).collect();
    let coverage: Vec<Value> = by_test.iter().map(|(t, c)| json!({
        "test": t, "checks": c, "not_black_box": nbb.get(t.as_str()) })).collect();
    let doc = json!({
        "impl": imp.name(), "version": imp.version(), "other_impl": other.map(|o| o.name()),
        "commit": crate::machine::git_commit(), "seconds": seconds,
        "passed": count("pass"), "failed": count("fail"), "skipped": count("skip"),
        "checks": outcomes.iter().map(|o| json!({"name": o.name, "status": o.status, "seconds": o.seconds,
            "covers": o.covers, "message": o.message})).collect::<Vec<_>>(),
        "python_tests": test_ids.len(), "coverage": coverage, "uncovered": uncovered,
    });
    std::fs::create_dir_all(out)?;
    std::fs::write(out.join("conformance.json"), serde_json::to_string_pretty(&doc)?)?;

    let mut md = format!("# Match server conformance: {}\n\n{} checks: {} passed, {} failed, {} skipped ({:.0} s). \
                          Commit {}.\n\n", imp.name(), outcomes.len(), count("pass"), count("fail"), count("skip"),
                         seconds, doc["commit"].as_str().unwrap_or("?"));
    if count("fail") > 0 {
        md.push_str("## Failures\n\n");
        for o in outcomes.iter().filter(|o| o.status == "fail") {
            md.push_str(&format!("### {}\n\n```\n{}\n```\n\n", o.name, o.message));
        }
    }
    md.push_str("## Checks\n\n| Check | Result | Seconds | Python tests covered |\n|---|---|---|---|\n");
    for o in outcomes {
        let note = if o.status == "skip" { format!(" ({})", o.message) } else { String::new() };
        md.push_str(&format!("| {} | {}{} | {:.1} | {} |\n", o.name, o.status, note, o.seconds,
                             o.covers.iter().map(|t| t.rsplit('.').next().unwrap_or(t)).collect::<Vec<_>>().join(", ")));
    }
    md.push_str(&format!("\n## Python tests ({})\n\n| Test | Checked by |\n|---|---|\n", test_ids.len()));
    for (t, c) in &by_test {
        let by = if !c.is_empty() { c.join(", ") } else if let Some(w) = nbb.get(t.as_str()) {
            format!("not black-box: {w}")
        } else {
            "**UNCOVERED**".into()
        };
        md.push_str(&format!("| {t} | {by} |\n"));
    }
    std::fs::write(out.join("report.md"), md)?;
    Ok(())
}
