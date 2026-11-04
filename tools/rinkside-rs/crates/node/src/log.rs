//! JSON-line events on stdout (docs/orchestrator-design.md section 7).

use serde_json::Value;
use std::io::Write;
use std::time::{SystemTime, UNIX_EPOCH};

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
    if cfg!(test) {
        println!("{line}");
    } else {
        // A closed stdout must not take the node down, so no println!.
        let _ = writeln!(std::io::stdout().lock(), "{line}");
    }
}
