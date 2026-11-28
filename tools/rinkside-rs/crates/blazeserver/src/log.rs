//! The log as the C# server's NLog writes it: `[longdate][logger][LEVEL]: message` to stdout and to
//! `logs/server-[<slot>-|redirector-]<date>.log` beside the binary, today's and the 13 before it kept.

use std::io::Write;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::Mutex;

#[derive(Clone, Copy, PartialEq, PartialOrd)]
pub enum Level {
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
}

static MIN: AtomicU8 = AtomicU8::new(2);

struct Sink {
    dir: Option<PathBuf>,
    prefix: String,
    file: Option<(String, std::fs::File)>,
}

static SINK: Mutex<Sink> = Mutex::new(Sink { dir: None, prefix: String::new(), file: None });

/// `level`: NLog's names (Trace .. Fatal, Off). `prefix`: "" , "a-" or "redirector-".
pub fn setup(level: &str, prefix: &str) {
    let n = match level.to_ascii_lowercase().as_str() {
        "trace" => 0,
        "debug" => 1,
        "info" => 2,
        "warn" => 3,
        "error" | "fatal" => 4,
        "off" => 6,
        _ => 1,
    };
    MIN.store(n, Ordering::Relaxed);
    let mut s = SINK.lock().unwrap();
    s.dir = std::env::current_exe().ok().and_then(|e| e.parent().map(|p| p.join("logs")));
    s.prefix = prefix.to_string();
}

pub fn enabled(level: Level) -> bool {
    level as u8 >= MIN.load(Ordering::Relaxed)
}

pub fn write(level: Level, logger: &str, msg: &str) {
    if !enabled(level) {
        return;
    }
    let now = chrono::Local::now();
    let name = match level {
        Level::Debug => "DEBUG",
        Level::Info => "INFO",
        Level::Warn => "WARN",
        Level::Error => "ERROR",
    };
    // NLog's longdate: four decimals of seconds.
    let line = format!("[{}.{:04}][{logger}][{name}]: {msg}\n", now.format("%Y-%m-%d %H:%M:%S"), now.timestamp_subsec_micros() / 100);
    let mut s = SINK.lock().unwrap();
    let _ = std::io::stdout().write_all(line.as_bytes());
    let Some(dir) = s.dir.clone() else { return };
    let file = format!("server-{}{}.log", s.prefix, now.format("%Y-%m-%d"));
    if s.file.as_ref().is_none_or(|(n, _)| *n != file) {
        let _ = std::fs::create_dir_all(&dir);
        s.file = std::fs::OpenOptions::new().create(true).append(true).open(dir.join(&file)).ok().map(|f| (file, f));
        prune(&dir, &s.prefix);
    }
    if let Some((_, f)) = s.file.as_mut() {
        let _ = f.write_all(line.as_bytes());
    }
}

/// Files kept: today's and the 13 before it (NLog's maxArchiveFiles 13), by the date in the name,
/// so a copied file's times don't matter.
const KEPT: usize = 14;

/// Each time a file is opened (start, a new day), as NLog. Only this server's own files
/// (`server-<prefix>YYYY-MM-DD.log`): NLog's `server-*.log` also counts and deletes the slots' and
/// the redirector's files when it runs without a slot.
fn prune(dir: &std::path::Path, prefix: &str) {
    let head = format!("server-{prefix}");
    let dated = |n: &str| n.strip_prefix(head.as_str()).and_then(|r| r.strip_suffix(".log"))
        .is_some_and(|d| chrono::NaiveDate::parse_from_str(d, "%Y-%m-%d").is_ok() && d.len() == 10);
    let Ok(list) = std::fs::read_dir(dir) else { return };
    let mut names: Vec<String> = list.flatten().filter_map(|e| e.file_name().into_string().ok()).filter(|n| dated(n)).collect();
    names.sort();
    for n in names.iter().rev().skip(KEPT) {
        let _ = std::fs::remove_file(dir.join(n));
    }
}

macro_rules! log_info { ($l:expr, $($t:tt)*) => { $crate::log::write($crate::log::Level::Info, $l, &format!($($t)*)) } }
macro_rules! log_warn { ($l:expr, $($t:tt)*) => { $crate::log::write($crate::log::Level::Warn, $l, &format!($($t)*)) } }
macro_rules! log_debug { ($l:expr, $($t:tt)*) => { if $crate::log::enabled($crate::log::Level::Debug) { $crate::log::write($crate::log::Level::Debug, $l, &format!($($t)*)) } } }
macro_rules! log_error { ($l:expr, $($t:tt)*) => { $crate::log::write($crate::log::Level::Error, $l, &format!($($t)*)) } }
pub(crate) use {log_debug, log_error, log_info, log_warn};
