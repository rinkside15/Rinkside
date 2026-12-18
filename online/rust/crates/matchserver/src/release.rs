//! ReleaseGate: online play only on the newest release (`<updates>/manifest.json` for Windows,
//! `<updates>/linux/manifest.json` for Linux, cached by mtime); no --updates folder, no check.

use crate::error::{api, Result};
use crate::py;
use serde_json::Value;
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::SystemTime;

/// Launchers from before the check send no version; they are this release or older.
const UNVERSIONED: &[u64] = &[0, 17, 0];

/// "0.17.1" -> [0, 17, 1]; None for anything else ("dev", missing).
pub fn parse_version(v: &Value) -> Option<Vec<u64>> {
    let s = py::strip(v.as_str()?);
    let parts: Vec<&str> = s.split('.').collect();
    if parts.len() > 4 || parts.iter().any(|p| !py::isdigit(p)) {
        return None;
    }
    parts.iter().map(|p| p.parse().ok()).collect()
}

type Latest = (Option<Vec<u64>>, String);

pub struct ReleaseGate {
    folder: Option<PathBuf>,
    cache: Mutex<HashMap<PathBuf, (SystemTime, Latest)>>,
    announced: Mutex<Option<String>>,
    /// --role tunnel (tunnelsplit.py PulledGate): the newest releases as the api process last
    /// said, [windows, linux]; none known yet: no check.
    pulled: Option<Mutex<[String; 2]>>,
}

impl ReleaseGate {
    pub fn new(folder: Option<&str>) -> Self {
        ReleaseGate {
            folder: folder.filter(|f| !f.is_empty()).map(PathBuf::from),
            cache: Mutex::new(HashMap::new()),
            announced: Mutex::new(None),
            pulled: None,
        }
    }

    pub fn pulled() -> Self {
        ReleaseGate { pulled: Some(Mutex::new(Default::default())), ..Self::new(None) }
    }

    pub fn set_pulled(&self, windows: String, linux: String) {
        if let Some(p) = &self.pulled {
            *p.lock().unwrap() = [windows, linux];
        }
    }

    /// The channel's release, as (parsed, text); (None, "") when it can't be read.
    pub fn latest(&self, platform: &str) -> Latest {
        if let Some(p) = &self.pulled {
            let text = p.lock().unwrap()[(platform == "linux") as usize].clone();
            return (parse_version(&Value::String(text.clone())), text);
        }
        let Some(folder) = &self.folder else { return (None, String::new()) };
        let path = if platform == "linux" { folder.join("linux").join("manifest.json") } else { folder.join("manifest.json") };
        let Ok(mtime) = std::fs::metadata(&path).and_then(|m| m.modified()) else { return (None, String::new()) };
        if let Some((at, hit)) = self.cache.lock().unwrap().get(&path) {
            if *at == mtime {
                return hit.clone();
            }
        }
        let Ok(raw) = std::fs::read(&path) else { return (None, String::new()) };
        let raw = raw.strip_prefix(b"\xef\xbb\xbf".as_slice()).unwrap_or(&raw);
        let Ok(Value::Object(manifest)) = crate::pyjson::loads(raw) else { return (None, String::new()) };
        let text = manifest.get("version").map(py::str_of).unwrap_or_default();
        let out = (parse_version(&Value::String(text.clone())), text);
        self.cache.lock().unwrap().insert(path, (mtime, out.clone()));
        out
    }

    /// The release the launcher must update to, or None when it is current.
    pub fn required(&self, version: &Value, platform: &Value) -> Option<String> {
        if self.folder.is_none() && self.pulled.is_none() {
            return None;
        }
        if version.is_null() && platform.is_null() {
            // An old launcher: its platform is unknown, so it may play until both channels
            // have moved past it.
            let newest: Vec<(Vec<u64>, String)> = [self.latest("windows"), self.latest("linux")]
                .into_iter()
                .filter_map(|(v, t)| v.map(|v| (v, t)))
                .collect();
            let min = newest.into_iter().min()?;
            return (min.0.as_slice() > UNVERSIONED).then_some(min.1);
        }
        let (want, text) = self.latest(if platform.as_str() == Some("linux") { "linux" } else { "windows" });
        let want = want?; // no release published on that channel: nothing to hold the launcher to
        match parse_version(version) {
            Some(have) if have >= want => None,
            _ => Some(text),
        }
    }

    pub fn current(&self, version: &Value, platform: &Value) -> bool {
        self.required(version, platform).is_none()
    }

    /// ApiError 426 when the launcher isn't on its channel's newest release.
    pub fn check(&self, version: &Value, platform: &Value) -> Result<()> {
        match self.required(version, platform) {
            Some(required) if !required.is_empty() => {
                api(426, format!("RinkSide {required} is out: update RinkSide to play online"))
            }
            _ => Ok(()),
        }
    }

    /// Once per new Windows release (not the one there when the server started): the chat line.
    pub fn announcement(&self) -> Option<String> {
        let (_, text) = self.latest("windows");
        if text.is_empty() {
            return None;
        }
        let seen = self.announced.lock().unwrap().replace(text.clone());
        match seen {
            Some(seen) if seen != text => {
                Some(format!("RinkSide {text} is out. Close the game and restart RinkSide to update and play online."))
            }
            _ => None,
        }
    }
}
