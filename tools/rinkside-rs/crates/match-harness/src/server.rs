//! Starting the server under test as a child process with CLI flags only, on free 127.0.0.1
//! ports and a folder of its own, and talking to it over HTTP. Nothing here looks inside it.

use crate::http::{self, Resp};
use crate::util::{free_port, repo_root, tail, wait_for, Fail, R};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::OnceLock;
use std::time::{Duration, Instant};

/// The server key every check's servers share (an obvious placeholder).
pub const KEY: &str = "YOUR_SERVER_KEY_HERE";
pub const PW: &str = "correct horse";
const READY_TIMEOUT: Duration = Duration::from_secs(30);

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Python,
    Rust,
}

/// One implementation of the match server: how to run it.
#[derive(Clone, Debug)]
pub struct Impl {
    pub kind: Kind,
    /// The program and the arguments before the server's own flags.
    pub program: PathBuf,
    pub prefix: Vec<String>,
    /// Extra environment (a Windows venv's site-packages, see python()).
    pub env: Vec<(String, String)>,
}

impl Impl {
    pub fn name(&self) -> &'static str {
        match self.kind {
            Kind::Python => "python",
            Kind::Rust => "rust",
        }
    }

    pub fn command(&self, args: &[String]) -> Command {
        let mut c = Command::new(&self.program);
        c.args(&self.prefix).args(args).current_dir(repo_root());
        for (k, v) in &self.env {
            c.env(k, v);
        }
        c
    }

    /// The Python server: the real interpreter (sys.executable, or the base interpreter of a
    /// Windows venv, whose python.exe is a launcher stub), running tools/matchserver/matchserver.py.
    pub fn python() -> R<Impl> {
        let probe = Command::new("python")
            .args(["-c", "import sys,site;print(sys.executable);print(getattr(sys,'_base_executable',sys.executable));\
                         print(int(sys.prefix!=sys.base_prefix));print(';'.join(site.getsitepackages()))"])
            .output().map_err(|e| Fail(format!("python not found: {e}")))?;
        let out = String::from_utf8_lossy(&probe.stdout).to_string();
        let lines: Vec<&str> = out.lines().collect();
        if lines.len() < 3 {
            return Err(Fail(format!("python probe failed: {out}")));
        }
        let (mut program, mut env) = (PathBuf::from(lines[0].trim()), Vec::new());
        if cfg!(windows) && lines[2].trim() == "1" {
            program = PathBuf::from(lines[1].trim());
            env.push(("PYTHONPATH".into(), lines.get(3).unwrap_or(&"").trim().to_string()));
        }
        let script = repo_root().join("tools/matchserver/matchserver.py");
        Ok(Impl { kind: Kind::Python, program, prefix: vec!["-B".into(), script.to_string_lossy().into()], env })
    }

    pub fn rust(exe: Option<PathBuf>) -> R<Impl> {
        let exe = exe.unwrap_or_else(|| {
            repo_root().join("tools/rinkside-rs/target/release")
                .join(if cfg!(windows) { "rinkside-match.exe" } else { "rinkside-match" })
        });
        if !exe.is_file() {
            return Err(Fail(format!("no Rust server at {} (build it, or pass --exe)", exe.display())));
        }
        Ok(Impl { kind: Kind::Rust, program: exe, prefix: Vec::new(), env: Vec::new() })
    }

    pub fn by_name(name: &str, exe: Option<PathBuf>) -> R<Impl> {
        match name {
            "python" => Impl::python(),
            "rust" => Impl::rust(exe),
            _ => Err(Fail(format!("--impl python or rust, not {name}"))),
        }
    }

    /// The interpreter version or the binary name, for reports.
    pub fn version(&self) -> String {
        match self.kind {
            Kind::Python => Command::new(&self.program).arg("--version").output()
                .map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default(),
            Kind::Rust => "rinkside-match".into(),
        }
    }
}

/// How to start a server. `Opts::new()` is a `--role all` server with `--test-tuning` and the
/// server key; add flags with `.arg(..)`.
#[derive(Clone, Debug)]
pub struct Opts {
    pub role: &'static str,
    pub tuning: bool,
    pub key: bool,
    pub args: Vec<String>,
    /// Start in this folder (it holds t.db) instead of a new one: another server's data.
    pub dir: Option<PathBuf>,
}

impl Opts {
    pub fn new() -> Opts {
        Opts { role: "all", tuning: true, key: true, args: Vec::new(), dir: None }
    }
    /// Production settings: no test knobs (real scrypt cost and cache floors).
    pub fn production() -> Opts {
        Opts { tuning: false, ..Opts::new() }
    }
    pub fn arg(mut self, a: impl Into<String>) -> Opts {
        self.args.push(a.into());
        self
    }
    pub fn args<I: IntoIterator<Item = S>, S: Into<String>>(mut self, a: I) -> Opts {
        self.args.extend(a.into_iter().map(Into::into));
        self
    }
    pub fn role(mut self, role: &'static str) -> Opts {
        self.role = role;
        self
    }
    pub fn no_key(mut self) -> Opts {
        self.key = false;
        self
    }
    pub fn in_dir(mut self, dir: &Path) -> Opts {
        self.dir = Some(dir.to_path_buf());
        self
    }
}

impl Default for Opts {
    fn default() -> Self {
        Opts::new()
    }
}

static SERVER_N: AtomicU32 = AtomicU32::new(0);
static OUT: OnceLock<PathBuf> = OnceLock::new();

/// Where servers' folders go (out/match-harness/<run>/servers); set once by main.
pub fn set_out(dir: PathBuf) {
    let _ = OUT.set(dir);
}

fn servers_dir() -> PathBuf {
    OUT.get().cloned().unwrap_or_else(|| std::env::temp_dir().join("match-harness")).join("servers")
}

/// A running server (or one stopped by `stop`, ready for `restart`). Killed when dropped.
pub struct Server {
    pub imp: Impl,
    pub opts: Opts,
    pub dir: PathBuf,
    pub db: PathBuf,
    pub http_port: u16,
    pub tunnel_port: u16,
    pub control_port: u16,
    pub log: PathBuf,
    child: Option<Child>,
    ip_n: AtomicU32,
    /// How long the last start took until the server answered.
    pub started_in: Duration,
}

impl Server {
    pub fn start(imp: &Impl, opts: Opts) -> R<Server> {
        let dir = match &opts.dir {
            Some(d) => d.clone(),
            None => {
                let n = SERVER_N.fetch_add(1, Ordering::SeqCst);
                let d = servers_dir().join(format!("{}-{}-{n}", imp.name(), std::process::id()));
                let _ = std::fs::remove_dir_all(&d);
                d
            }
        };
        std::fs::create_dir_all(&dir)?;
        let mut s = Server {
            imp: imp.clone(), db: dir.join("t.db"), log: dir.join("server.log"), dir, opts,
            http_port: free_port(), tunnel_port: free_port(), control_port: free_port(), child: None,
            ip_n: AtomicU32::new(0), started_in: Duration::ZERO,
        };
        s.launch()?;
        Ok(s)
    }

    /// The flags this server runs with.
    pub fn flags(&self) -> Vec<String> {
        let o = &self.opts;
        let mut a: Vec<String> = vec!["--db".into(), self.db.to_string_lossy().into(), "--host".into(), "127.0.0.1".into(),
                                      "--http-port".into(), self.http_port.to_string(),
                                      "--tunnel-port".into(), self.tunnel_port.to_string(), "--role".into(), o.role.into()];
        if o.role == "tunnel" {
            a.extend(["--control".into(), format!("127.0.0.1:{}", self.control_port)]);
        }
        if o.key {
            a.extend(["--server-key".into(), KEY.into()]);
        }
        if o.tuning {
            a.push("--test-tuning".into());
        }
        a.extend(o.args.iter().cloned());
        a
    }

    fn launch(&mut self) -> R {
        let log = std::fs::OpenOptions::new().create(true).append(true).open(&self.log)?;
        let mut cmd = self.imp.command(&self.flags());
        cmd.stdin(Stdio::null()).stdout(log.try_clone()?).stderr(log);
        let t0 = Instant::now();
        let child = crate::proc::spawn(&mut cmd)?;
        self.child = Some(child);
        let ready = wait_for(READY_TIMEOUT, || {
            if let Some(c) = self.child.as_mut() {
                if let Ok(Some(_)) = c.try_wait() {
                    return true;
                }
            }
            self.answers()
        });
        if let Some(Ok(Some(code))) = self.child.as_mut().map(|c| c.try_wait()) {
            return Err(Fail(format!("{} server exited ({code}) at start:\n{}", self.imp.name(), tail(&self.log, 20))));
        }
        if !ready {
            self.stop();
            return Err(Fail(format!("{} server did not answer in {:?}:\n{}", self.imp.name(), READY_TIMEOUT,
                                    tail(&self.log, 20))));
        }
        self.started_in = t0.elapsed();
        Ok(())
    }

    /// The server answers: HTTP 200 from /api/modes, or for a tunnel any answer on its control port.
    fn answers(&self) -> bool {
        let short = Duration::from_millis(500);
        if self.opts.role == "tunnel" {
            http::request_timeout(self.control_port, "GET", "/state", &[], b"", short).is_ok()
        } else {
            http::request_timeout(self.http_port, "GET", "/api/modes", &[], b"", short).is_ok_and(|r| r.status == 200)
        }
    }

    /// Kills the process (on Windows TerminateProcess, elsewhere SIGKILL) and waits for it.
    pub fn stop(&mut self) {
        if let Some(mut c) = self.child.take() {
            let _ = c.kill();
            let _ = c.wait();
        }
    }

    /// Starts the stopped server again: same folder, database and ports.
    pub fn restart(&mut self) -> R {
        self.stop();
        self.launch()
    }

    /// Starts again as another implementation (same folder and ports).
    pub fn restart_as(&mut self, imp: &Impl) -> R {
        self.stop();
        self.imp = imp.clone();
        self.launch()
    }

    pub fn running(&mut self) -> bool {
        self.child.as_mut().is_some_and(|c| matches!(c.try_wait(), Ok(None)))
    }

    pub fn pid(&self) -> Option<u32> {
        self.child.as_ref().map(|c| c.id())
    }

    pub fn base(&self) -> String {
        format!("http://127.0.0.1:{}", self.http_port)
    }

    /// The server's log so far (its last lines), for failure messages.
    pub fn log_tail(&self, n: usize) -> String {
        tail(&self.log, n)
    }

    // --- HTTP ------------------------------------------------------------------------------

    /// Any request: raw body, given headers.
    pub fn raw(&self, method: &str, path: &str, headers: &[(&str, &str)], body: &[u8]) -> R<Resp> {
        http::request(self.http_port, method, path, headers, body)
    }

    /// A JSON request as the tests make them: (status, JSON answer; Null when empty).
    pub fn call(&self, method: &str, path: &str, body: Option<&Value>, token: Option<&str>,
                headers: &[(&str, &str)]) -> R<(u16, Value)> {
        let auth = token.map(|t| format!("Bearer {t}"));
        let mut h: Vec<(&str, &str)> = vec![("Content-Type", "application/json")];
        if let Some(a) = &auth {
            h.push(("Authorization", a));
        }
        h.extend_from_slice(headers);
        let raw = body.map(|b| b.to_string().into_bytes()).unwrap_or_default();
        let r = self.raw(method, path, &h, &raw)?;
        Ok((r.status, r.json()))
    }

    pub fn get(&self, path: &str) -> R<(u16, Value)> {
        self.call("GET", path, None, None, &[])
    }
    pub fn get_t(&self, path: &str, token: &str) -> R<(u16, Value)> {
        self.call("GET", path, None, Some(token), &[])
    }
    pub fn post(&self, path: &str, body: Value) -> R<(u16, Value)> {
        self.call("POST", path, Some(&body), None, &[])
    }
    pub fn post_t(&self, path: &str, body: Value, token: &str) -> R<(u16, Value)> {
        self.call("POST", path, Some(&body), Some(token), &[])
    }
    /// A server-key request (X-Server-Key).
    pub fn key_get(&self, path: &str) -> R<(u16, Value)> {
        self.call("GET", path, None, None, &[("X-Server-Key", KEY)])
    }
    pub fn key_post(&self, path: &str, body: Value) -> R<(u16, Value)> {
        self.call("POST", path, Some(&body), None, &[("X-Server-Key", KEY)])
    }

    /// A new documentation address (RFC 5737) per call, sent as X-Forwarded-For, which the
    /// server trusts from loopback: sign-ups are limited per address.
    pub fn next_ip(&self) -> String {
        let n = self.ip_n.fetch_add(1, Ordering::SeqCst);
        let nets = ["192.0.2", "198.51.100", "203.0.113"];
        format!("{}.{}", nets[(n / 250) as usize % 3], n % 250 + 1)
    }

    /// Signs a player up (password `PW`) from a fresh address: their token.
    pub fn register(&self, name: &str) -> R<String> {
        self.register_pw(name, PW)
    }

    pub fn register_pw(&self, name: &str, pw: &str) -> R<String> {
        let ip = self.next_ip();
        let (st, b) = self.call("POST", "/api/register", Some(&json!({"username": name, "password": pw})), None,
                                &[("X-Forwarded-For", &ip)])?;
        if st != 200 {
            return Err(Fail(format!("register {name}: {st} {b}")));
        }
        Ok(b["token"].as_str().unwrap_or_default().to_string())
    }

    pub fn login(&self, name: &str, pw: &str) -> R<String> {
        let (st, b) = self.post("/api/login", json!({"username": name, "password": pw}))?;
        if st != 200 {
            return Err(Fail(format!("login {name}: {st} {b}")));
        }
        Ok(b["token"].as_str().unwrap_or_default().to_string())
    }

    /// A game ticket for a signed-in player (`body` as the launcher sends it, {} for an old one).
    pub fn ticket(&self, token: &str, body: Value) -> R<String> {
        let (st, b) = self.post_t("/api/game-ticket", body, token)?;
        if st != 200 {
            return Err(Fail(format!("game ticket: {st} {b}")));
        }
        Ok(b["ticket"].as_str().unwrap_or_default().to_string())
    }

    // --- one-shot admin commands -------------------------------------------------------------

    /// Runs this implementation once with `--db <its db>` plus `args` (and `--test-tuning` when
    /// the server has it, as hashes depend on it): (exit code, stdout + stderr).
    pub fn oneshot(&self, args: &[&str]) -> R<(i32, String)> {
        let mut a: Vec<String> = vec!["--db".into(), self.db.to_string_lossy().into()];
        if self.opts.tuning {
            a.push("--test-tuning".into());
        }
        a.extend(args.iter().map(|s| s.to_string()));
        run_once(&self.imp, &a)
    }
}

impl Drop for Server {
    fn drop(&mut self) {
        self.stop();
    }
}

/// Runs an implementation with these flags to completion (60 s at most).
pub fn run_once(imp: &Impl, args: &[String]) -> R<(i32, String)> {
    let mut cmd = imp.command(args);
    cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    let mut child = crate::proc::spawn(&mut cmd)?;
    let end = Instant::now() + Duration::from_secs(60);
    loop {
        if let Some(status) = child.try_wait()? {
            let out = child.wait_with_output()?;
            let text = String::from_utf8_lossy(&out.stdout).to_string() + &String::from_utf8_lossy(&out.stderr);
            return Ok((status.code().unwrap_or(-1), text));
        }
        if Instant::now() > end {
            let _ = child.kill();
            let _ = child.wait();
            return Err(Fail(format!("{} {:?} did not finish in 60 s", imp.name(), args)));
        }
        std::thread::sleep(Duration::from_millis(20));
    }
}
