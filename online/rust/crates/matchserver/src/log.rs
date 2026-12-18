//! Python's `logging.basicConfig(format="%(asctime)s %(levelname)s %(message)s")` on stderr.

use std::io::Write;
use std::sync::atomic::{AtomicBool, Ordering};

static VERBOSE: AtomicBool = AtomicBool::new(false);

pub fn set_verbose(on: bool) {
    VERBOSE.store(on, Ordering::Relaxed);
}

pub fn verbose() -> bool {
    VERBOSE.load(Ordering::Relaxed)
}

pub fn emit(level: &str, message: &str) {
    if level == "DEBUG" && !verbose() {
        return;
    }
    let stamp = chrono::Local::now().format("%Y-%m-%d %H:%M:%S,%3f");
    let _ = writeln!(std::io::stderr().lock(), "{stamp} {level} {message}");
}

#[macro_export]
macro_rules! info { ($($a:tt)*) => { $crate::log::emit("INFO", &format!($($a)*)) } }
#[macro_export]
macro_rules! warn { ($($a:tt)*) => { $crate::log::emit("WARNING", &format!($($a)*)) } }
#[macro_export]
macro_rules! error { ($($a:tt)*) => { $crate::log::emit("ERROR", &format!($($a)*)) } }
#[macro_export]
macro_rules! debug { ($($a:tt)*) => { if $crate::log::verbose() { $crate::log::emit("DEBUG", &format!($($a)*)) } } }
