//! JSON-line events on stdout (documentation/servers/orchestrator-design.md section 7).

use serde_json::Value;
use std::io::Write;
use std::sync::OnceLock;
use std::time::{SystemTime, UNIX_EPOCH};

/// Where lines go instead of stdout (Blaze running the provider in its process: its own log).
static SINK: OnceLock<fn(&str, &str)> = OnceLock::new();

/// `f(level, line)` takes every line from now on.
pub fn set_sink(f: fn(&str, &str)) {
    let _ = SINK.set(f);
}

/// `{"ts_ms":..,"level":..,"event":..,<fields>}`. `fields` must be a JSON object.
pub fn emit(level: &str, event: &str, fields: Value) {
    let ts = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_millis());
    let mut line = format!(r#"{{"ts_ms":{ts},"level":"{level}","event":"{event}""#);
    if let Value::Object(m) = fields {
        for (k, v) in m {
            line.push(',');
            line.push_str(&Value::String(k).to_string());
            line.push(':');
            line.push_str(&v.to_string());
        }
    }
    line.push('}');
    if let Some(f) = SINK.get() {
        f(level, &line);
    } else if cfg!(test) {
        println!("{line}");
    } else {
        // A closed stdout must not take the node down, so no println!.
        let _ = writeln!(std::io::stdout().lock(), "{line}");
    }
}
