//! Small shared pieces: the check error type and assertion macros, free ports, the repo root.

use std::net::{TcpListener, UdpSocket};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU16, Ordering};
use std::time::{Duration, Instant};

/// Why a check failed (or a helper could not do its job).
#[derive(Debug)]
pub struct Fail(pub String);

pub type R<T = ()> = Result<T, Fail>;

impl From<String> for Fail {
    fn from(s: String) -> Self {
        Fail(s)
    }
}
impl From<&str> for Fail {
    fn from(s: &str) -> Self {
        Fail(s.to_string())
    }
}
impl From<std::io::Error> for Fail {
    fn from(e: std::io::Error) -> Self {
        Fail(format!("io: {e}"))
    }
}
impl From<serde_json::Error> for Fail {
    fn from(e: serde_json::Error) -> Self {
        Fail(format!("json: {e}"))
    }
}
impl From<rusqlite::Error> for Fail {
    fn from(e: rusqlite::Error) -> Self {
        Fail(format!("sqlite: {e}"))
    }
}

/// `eq!(got, want)` or `eq!(got, want, "what")`: fails the check with both values and the line.
#[macro_export]
macro_rules! eq {
    ($got:expr, $want:expr) => { $crate::eq!($got, $want, "") };
    ($got:expr, $want:expr, $($what:tt)+) => {{
        let (g, w) = (&$got, &$want);
        if g != w {
            return Err($crate::util::Fail(format!("{}:{}: {} {}\n  got:  {:?}\n  want: {:?}",
                file!(), line!(), stringify!($got), format!($($what)+), g, w)));
        }
    }};
}

/// `ensure!(cond)` or `ensure!(cond, "format", args)`.
#[macro_export]
macro_rules! ensure {
    ($cond:expr) => { $crate::ensure!($cond, "") };
    ($cond:expr, $($what:tt)+) => {{
        if !$cond {
            return Err($crate::util::Fail(format!("{}:{}: not true: {} {}", file!(), line!(),
                stringify!($cond), format!($($what)+))));
        }
    }};
}

/// Fails with a message: `fail!("format", args)`.
#[macro_export]
macro_rules! fail {
    ($($what:tt)+) => { return Err($crate::util::Fail(format!("{}:{}: {}", file!(), line!(), format!($($what)+)))) };
}

/// The repository root: the folder holding online/matchserver/matchserver.py, found from the
/// current folder or the harness binary upward.
pub fn repo_root() -> PathBuf {
    let starts = [std::env::current_dir().ok(), std::env::current_exe().ok()];
    for start in starts.into_iter().flatten() {
        for dir in start.ancestors() {
            if dir.join("online/matchserver/matchserver.py").is_file() {
                return dir.to_path_buf();
            }
        }
    }
    PathBuf::from(".")
}

/// The Python interpreter on PATH: Linux distributions ship `python3` only.
pub const PYTHON: &str = if cfg!(windows) { "python" } else { "python3" };

static NEXT_PORT: AtomicU16 = AtomicU16::new(0);

/// A port free on 127.0.0.1 for both TCP and UDP. Ports are handed out from a moving counter
/// (not port 0) so checks running side by side never get the same one twice.
pub fn free_port() -> u16 {
    if NEXT_PORT.load(Ordering::SeqCst) == 0 {
        let seed = (std::process::id() as u64 ^ Instant::now().elapsed().as_nanos() as u64) % 15000;
        let _ = NEXT_PORT.compare_exchange(0, 20000 + seed as u16, Ordering::SeqCst, Ordering::SeqCst);
    }
    loop {
        let mut p = NEXT_PORT.fetch_add(1, Ordering::SeqCst);
        if p >= 60000 {
            NEXT_PORT.store(20000, Ordering::SeqCst);
            p = 20000;
        }
        if TcpListener::bind(("127.0.0.1", p)).is_ok() && UdpSocket::bind(("127.0.0.1", p)).is_ok() {
            return p;
        }
    }
}

/// Polls `f` every 20 ms until it is true or `timeout` passes.
pub fn wait_for(timeout: Duration, mut f: impl FnMut() -> bool) -> bool {
    let end = Instant::now() + timeout;
    loop {
        if f() {
            return true;
        }
        if Instant::now() >= end {
            return false;
        }
        std::thread::sleep(Duration::from_millis(20));
    }
}

pub fn sleep_ms(ms: u64) {
    std::thread::sleep(Duration::from_millis(ms));
}

pub fn now_unix() -> f64 {
    std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs_f64()
}

/// The last `n` lines of a text file (a server log), for failure messages.
pub fn tail(path: &Path, n: usize) -> String {
    let text = std::fs::read_to_string(path).unwrap_or_default();
    let lines: Vec<&str> = text.lines().collect();
    lines[lines.len().saturating_sub(n)..].join("\n")
}

/// The game's XUID for a username: FNV-1a over the lowercased name (at most 15 bytes), Live form.
pub fn xuid_for(name: &str) -> u64 {
    let mut h: u32 = 2166136261;
    for &c in name.to_lowercase().as_bytes().iter().take(15) {
        h = (h ^ c as u32).wrapping_mul(16777619);
    }
    0x0009_0000_0000_0000 | h as u64
}
