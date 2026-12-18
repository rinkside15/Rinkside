//! The game's own settings file, `<install>/nhl_enhancements.ini` (key=value
//! lines, shared/renderer/core/nhl_settings.h), which the in-game F1 menu also writes.
//! The launcher sets the graphics keys there; the game reads them at startup.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

#[derive(Clone, Debug, Default)]
pub struct GameSettings {
    path: PathBuf,
    kv: BTreeMap<String, String>,
}

impl GameSettings {
    pub fn load(install_dir: &Path) -> Self {
        let path = install_dir.join("nhl_enhancements.ini");
        let mut kv = BTreeMap::new();
        if let Ok(text) = std::fs::read_to_string(&path) {
            for line in text.lines() {
                if let Some((k, v)) = line.split_once('=') {
                    kv.insert(k.to_string(), v.trim_end_matches('\r').to_string());
                }
            }
        }
        Self { path, kv }
    }

    pub fn int(&self, key: &str, fallback: i32) -> i32 {
        self.kv.get(key).and_then(|v| v.trim().parse().ok()).unwrap_or(fallback)
    }

    pub fn bool(&self, key: &str, fallback: bool) -> bool {
        self.kv.get(key).map(|v| v == "1" || v == "true").unwrap_or(fallback)
    }

    pub fn str(&self, key: &str, fallback: &str) -> String {
        self.kv.get(key).cloned().unwrap_or_else(|| fallback.to_string())
    }

    pub fn set_int(&mut self, key: &str, v: i32) {
        self.kv.insert(key.into(), v.to_string());
    }

    pub fn set_bool(&mut self, key: &str, v: bool) {
        self.kv.insert(key.into(), if v { "1" } else { "0" }.into());
    }

    pub fn set_str(&mut self, key: &str, v: &str) {
        self.kv.insert(key.into(), v.into());
    }

    /// Rewrites the whole file, keeping the keys the launcher doesn't know.
    pub fn save(&self) -> bool {
        let mut text = String::new();
        for (k, v) in &self.kv {
            text.push_str(k);
            text.push('=');
            text.push_str(v);
            text.push('\n');
        }
        std::fs::write(&self.path, text).is_ok()
    }
}
