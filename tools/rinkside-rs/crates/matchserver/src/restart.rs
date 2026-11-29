//! RestartWarning: a server restart announced ahead, kept as a Unix time in `<db>.restart` so a
//! command run beside the running server sets it; a match server starting clears it.

use crate::error::{api, Result};
use crate::py::{self, now};
use serde_json::Value;
use std::path::PathBuf;
use std::sync::Mutex;

/// Past the time, "restarting now" for this long (the deploy may run late), then nothing.
const SHOWN_AFTER: f64 = 15.0 * 60.0;
const MAX_MINUTES: f64 = 24.0 * 60.0;

pub struct RestartWarning {
    path: Option<PathBuf>,
    announced: Mutex<Option<f64>>,
}

impl RestartWarning {
    pub fn new(path: Option<PathBuf>) -> Self {
        RestartWarning { path, announced: Mutex::new(None) }
    }

    pub fn clear(&self) {
        if let Some(p) = &self.path {
            let _ = std::fs::remove_file(p);
        }
    }

    /// Restart in `minutes` (0 cancels); the time, or None when cancelled.
    pub fn set(&self, minutes: &Value) -> Result<Option<f64>> {
        let minutes = match minutes {
            Value::Number(n) => n.as_f64(),
            Value::Bool(b) => Some(*b as i64 as f64),
            Value::String(s) => parse_float(s),
            _ => None,
        };
        let Some(minutes) = minutes else { return api(400, "minutes must be a number") };
        if minutes.is_nan() || !(0.0..=MAX_MINUTES).contains(&minutes) {
            return api(400, format!("minutes must be 0 to {}", MAX_MINUTES as i64));
        }
        let Some(path) = &self.path else { return api(404, "no restart file on this server") };
        if minutes == 0.0 {
            self.clear();
            return Ok(None);
        }
        let at = now() + minutes * 60.0;
        let mut tmp = path.clone().into_os_string();
        tmp.push(".tmp");
        std::fs::write(&tmp, format!("{at:.0}\n"))?;
        std::fs::rename(&tmp, path)?;
        Ok(Some(at))
    }

    /// When the announced restart is (still shown), else None.
    pub fn at(&self) -> Option<f64> {
        let text = std::fs::read_to_string(self.path.as_ref()?).ok()?;
        let at = parse_float(&text)?;
        (now() <= at + SHOWN_AFTER).then_some(at)
    }

    /// The countdown's sentence, "" with no restart announced.
    pub fn text(&self) -> String {
        let Some(at) = self.at() else { return String::new() };
        let left = at - now();
        if left <= 0.0 {
            return "The servers are restarting now. Online play is back in a few minutes.".into();
        }
        let minutes = py::round(left / 60.0).max(1);
        format!("The servers restart in {minutes} minute{}.", if minutes == 1 { "" } else { "s" })
    }

    /// Once per newly announced restart: the chat line.
    pub fn announcement(&self) -> Option<String> {
        let at = self.at();
        let new = {
            let mut announced = self.announced.lock().unwrap();
            let new = at.is_some_and(|a| Some(a) != *announced && a > now());
            *announced = at;
            new
        };
        if !new {
            return None;
        }
        let text = self.text();
        Some(format!("{}. Finish your games before then.", &text[..text.len().saturating_sub(1)]))
    }

    /// (title, text) of the games' corner notice.
    pub fn notice(&self, required: Option<&str>, update: bool) -> (String, String) {
        let restart = self.text();
        if required.is_some_and(|r| !r.is_empty()) || update {
            let mut text = required.filter(|r| !r.is_empty()).map(|r| format!("RinkSide {r} is ready. ")).unwrap_or_default();
            text.push_str("Finish your match, then restart RinkSide.");
            if !restart.is_empty() {
                text.push(' ');
                text.push_str(&restart);
            }
            return ("Update ready".into(), text);
        }
        if !restart.is_empty() {
            let tail = if restart.contains("restart in") { " Finish your games before then." } else { "" };
            return ("Server restart".into(), format!("{restart}{tail}"));
        }
        (String::new(), String::new())
    }
}

/// `float(s)`: surrounding whitespace, inf/nan words, underscores between digits.
pub fn parse_float(s: &str) -> Option<f64> {
    let t = py::strip(s);
    if t.contains('_') {
        let b = t.as_bytes();
        let ok = b.windows(3).all(|w| w[1] != b'_' || (w[0].is_ascii_digit() && w[2].is_ascii_digit()));
        if !ok || b.first() == Some(&b'_') || b.last() == Some(&b'_') {
            return None;
        }
    }
    let t = t.replace('_', "");
    match t.to_ascii_lowercase().trim_start_matches(['+', '-']) {
        "inf" | "infinity" | "nan" => {}
        x if x.starts_with("in") || x.starts_with("na") => return None,
        _ => {}
    }
    t.parse().ok()
}
