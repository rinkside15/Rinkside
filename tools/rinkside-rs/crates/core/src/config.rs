//! The launcher's settings and session, in `<config dir>/launcher.json`. Same
//! file and keys as the C++ launcher (tools/launcher/config.h); keys it doesn't
//! know are kept.

use serde_json::{json, Map, Value};
use std::path::PathBuf;

use crate::paths;

/// The server the launcher and the game connect to (the game also reaches the
/// Blaze server and the tunnel at its host name).
pub const DEFAULT_SERVER: &str = "https://nhllegacy.duckdns.org";
/// The website players visit (stats, leaderboard): it forwards to DEFAULT_SERVER.
pub const WEBSITE: &str = "https://zamboni.gg/rinkside";

#[derive(Clone, Debug)]
pub struct Config {
    /// The RinkSide community server.
    pub server: String,
    /// While on the staging server (devs only): the server to go back to. "" otherwise.
    pub main_server: String,
    /// The session; empty = signed out.
    pub token: String,
    pub username: String,
    /// The name the account signed up with, which the game's XUID is built
    /// from (saves, clubs): it stays when the username changes. "" = the username.
    pub id_name: String,
    /// The folder holding nhllegacy.exe.
    pub install_dir: String,
    pub last_iso: String,
    /// "Play offline (no account)": skip sign-in until asked.
    pub offline: bool,
    /// Keep the server's player photos, team logos and 2026-27 jerseys, pants
    /// and socks (packs::ART_OPTIONS "jerseys2627") installed and up to date.
    /// Only looks: the rosters are the server's either way (everyone online
    /// needs the same ones), so this can be turned off without affecting play.
    pub latest_art: bool,
    /// The game's own 2014-15 rosters and pictures, offline only: online
    /// everyone plays with the server's rosters.
    pub classic_rosters: bool,
    /// Install the server's release on start (off: a local build stays).
    pub auto_update: bool,
    /// Linux: how the game starts. "auto", or the path of a Proton `proton`
    /// script or a `wine` program.
    pub runner: String,
    /// Linux: a folder to look for Protons in besides Steam's: one Proton
    /// (holds a `proton` script) or a folder of them. "" for none.
    pub proton_dir: String,
    /// The launcher's look: "light", "dark" or "system".
    pub theme: String,
    /// Settings this version doesn't know, written back unchanged.
    extra: Map<String, Value>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            server: DEFAULT_SERVER.into(),
            main_server: String::new(),
            token: String::new(),
            username: String::new(),
            id_name: String::new(),
            install_dir: String::new(),
            last_iso: String::new(),
            offline: false,
            latest_art: true,
            classic_rosters: false,
            auto_update: true,
            runner: "auto".into(),
            proton_dir: String::new(),
            theme: "light".into(),
            extra: Map::new(),
        }
    }
}

impl Config {
    pub fn file() -> PathBuf {
        paths::config_dir().join("launcher.json")
    }

    /// Whether a settings file exists yet (first run otherwise).
    pub fn exists() -> bool {
        Self::file().exists()
    }

    pub fn load() -> Self {
        let mut cfg = Self::default();
        let Ok(text) = std::fs::read_to_string(Self::file()) else {
            return cfg;
        };
        // Notepad and Windows PowerShell save UTF-8 with a byte-order mark.
        let text = text.strip_prefix('\u{feff}').unwrap_or(&text);
        let Ok(Value::Object(mut map)) = serde_json::from_str::<Value>(text) else {
            return cfg;
        };
        let mut take_str = |key: &str, into: &mut String| {
            if let Some(Value::String(s)) = map.remove(key) {
                *into = s;
            }
        };
        take_str("server", &mut cfg.server);
        take_str("main_server", &mut cfg.main_server);
        take_str("token", &mut cfg.token);
        take_str("username", &mut cfg.username);
        take_str("id_name", &mut cfg.id_name);
        take_str("install_dir", &mut cfg.install_dir);
        take_str("last_iso", &mut cfg.last_iso);
        take_str("runner", &mut cfg.runner);
        take_str("proton_dir", &mut cfg.proton_dir);
        take_str("theme", &mut cfg.theme);
        let has_latest_art = map.contains_key("latest_art");
        let mut take_bool = |key: &str, into: &mut bool| {
            if let Some(Value::Bool(b)) = map.remove(key) {
                *into = b;
            }
        };
        take_bool("offline", &mut cfg.offline);
        take_bool("auto_update", &mut cfg.auto_update);
        take_bool("classic_rosters", &mut cfg.classic_rosters);
        // A file from before latest_art (0.13.1 and older) gets this season's
        // pictures and jerseys, whatever it said: they're on for everyone.
        if has_latest_art {
            take_bool("latest_art", &mut cfg.latest_art);
        }
        // 0.13.2 had the 2026-27 jerseys as their own option; now part of latest_art.
        map.remove("jerseys_2627");
        // Older switches for the rosters, which are now always the server's.
        map.remove("latest_packs");
        map.remove("auto_rosters");
        if !matches!(cfg.theme.as_str(), "light" | "dark" | "system") {
            cfg.theme = "light".into();
        }
        if cfg.runner.is_empty() {
            cfg.runner = "auto".into();
        }
        cfg.extra = map;
        cfg
    }

    pub fn save(&self) {
        let mut map = self.extra.clone();
        let fields = json!({
            "server": self.server,
            "main_server": self.main_server,
            "token": self.token,
            "username": self.username,
            "id_name": self.id_name,
            "install_dir": self.install_dir,
            "last_iso": self.last_iso,
            "offline": self.offline,
            "latest_art": self.latest_art,
            "classic_rosters": self.classic_rosters,
            "auto_update": self.auto_update,
            "runner": self.runner,
            "proton_dir": self.proton_dir,
            "theme": self.theme,
        });
        if let Value::Object(f) = fields {
            map.extend(f);
        }
        if let Ok(text) = serde_json::to_string_pretty(&Value::Object(map)) {
            let _ = write_private(&Self::file(), text.as_bytes());
        }
    }

    /// To the staging server at `staging` (remembering this one), or back from it
    /// (None), signed out: staging has its own accounts. False when there's nothing to do.
    pub fn switch_server(&mut self, staging: Option<&str>) -> bool {
        match staging {
            Some(url) if self.main_server.is_empty() && !url.is_empty() => {
                self.main_server = std::mem::replace(&mut self.server, url.to_string());
            }
            None if !self.main_server.is_empty() => self.server = std::mem::take(&mut self.main_server),
            _ => return false,
        }
        self.token.clear();
        true
    }

    /// Whether to keep the server's pictures installed.
    pub fn wants_art(&self) -> bool {
        self.latest_art && !self.classic_rosters
    }

    /// The picture options to install (packs::ART_OPTIONS).
    pub fn art_options(&self) -> Vec<&'static str> {
        if self.wants_art() { vec!["jerseys2627"] } else { Vec::new() }
    }

    /// The name the game's XUID is built from: the sign-up name, else the username.
    pub fn id_name(&self) -> &str {
        if self.id_name.is_empty() { &self.username } else { &self.id_name }
    }

    /// The per-account save folder, so every account on this PC keeps its own
    /// progress (created if missing). Named after the sign-up name, so it stays
    /// the same when the username changes.
    pub fn save_dir(&self) -> PathBuf {
        let user = if self.id_name().is_empty() { "local" } else { self.id_name() };
        let dir = paths::config_dir().join("saves").join(user);
        let _ = std::fs::create_dir_all(&dir);
        dir
    }

    /// The installed game program, if there is an install.
    pub fn game_path(&self) -> PathBuf {
        PathBuf::from(&self.install_dir).join(paths::GAME_EXE)
    }

    pub fn installed(&self) -> bool {
        !self.install_dir.is_empty() && self.game_path().is_file()
    }

    /// The server's host name (the match server and the game's Blaze server
    /// run on the same machine).
    pub fn server_host(&self) -> String {
        host_of(&self.server)
    }
}

/// Writes a file only its owner can read: the settings hold the session
/// token. On Windows the per-user AppData folder already keeps it private.
fn write_private(path: &std::path::Path, bytes: &[u8]) -> std::io::Result<()> {
    #[cfg(unix)]
    {
        use std::io::Write;
        use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
        // An older file may have been created readable by others.
        if path.exists() {
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o600))?;
        }
        let mut f = std::fs::OpenOptions::new().write(true).create(true).truncate(true).mode(0o600).open(path)?;
        f.write_all(bytes)
    }
    #[cfg(not(unix))]
    {
        std::fs::write(path, bytes)
    }
}

/// "https://host:port/path" -> "host".
pub fn host_of(url: &str) -> String {
    let rest = url.split_once("://").map(|(_, r)| r).unwrap_or(url);
    let authority = rest.split('/').next().unwrap_or("");
    let authority = authority.rsplit_once('@').map(|(_, h)| h).unwrap_or(authority);
    if let Some(stripped) = authority.strip_prefix('[') {
        return stripped.split(']').next().unwrap_or("").to_string();
    }
    authority.split(':').next().unwrap_or("").to_string()
}

#[cfg(test)]
mod tests {
    use super::{host_of, Config};

    #[test]
    fn staging_switch() {
        let mut cfg = Config { server: "https://main.example".into(), token: "t".into(), ..Config::default() };
        assert!(!cfg.switch_server(None), "not on staging");
        assert!(!cfg.switch_server(Some("")));
        assert!(cfg.switch_server(Some("https://staging.example")));
        // Staging has its own accounts: signed out.
        assert_eq!((cfg.server.as_str(), cfg.main_server.as_str(), cfg.token.as_str()),
                   ("https://staging.example", "https://main.example", ""));
        cfg.token = "s".into();
        assert!(!cfg.switch_server(Some("https://other.example")), "already on staging");
        assert!(cfg.switch_server(None));
        assert_eq!((cfg.server.as_str(), cfg.main_server.as_str(), cfg.token.as_str()), ("https://main.example", "", ""));
    }

    #[test]
    fn host_of_urls() {
        assert_eq!(host_of("https://nhllegacy.duckdns.org"), "nhllegacy.duckdns.org");
        assert_eq!(host_of("http://10.0.0.5:8080/x"), "10.0.0.5");
        assert_eq!(host_of("http://[::1]:80"), "::1");
    }
}
