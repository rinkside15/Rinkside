//! GM Connected custom rosters: the roster saves the game wrote (Customize > Save > Rosters), and sending one
//! to the server, whose leagues this account creates then start from it (online/matchserver/gmc_custom.py).

use std::path::Path;

use rinkside_core::http::{self, Body, HttpResult};
use serde::Serialize;

/// The server takes up to this (gmc_roster.MAX_ROSTER_FILE); a roster save is about 2.5 MB.
const MAX_FILE: u64 = 8 << 20;
const TITLE: &str = "454109EC";
const SAVEGAMES: &str = "00000001";
/// The game lists a save under Rosters by this name prefix (tools/content/roster_xbox.py ROSTER_PREFIX).
const ROSTER_PREFIX: &str = "ROSTER1";

#[derive(Serialize, Clone, Default, PartialEq, Debug)]
pub struct RosterSave {
    /// The name it was saved with in the game.
    pub name: String,
    pub path: String,
}

/// The roster saves of every profile in the launcher's save folder, newest first.
pub fn roster_saves(save_dir: &Path) -> Vec<RosterSave> {
    let mut found: Vec<(std::time::SystemTime, RosterSave)> = Vec::new();
    let Ok(profiles) = std::fs::read_dir(save_dir) else { return Vec::new() };
    for profile in profiles.flatten() {
        let title = profile.path().join(TITLE);
        let Ok(headers) = std::fs::read_dir(title.join("Headers").join(SAVEGAMES)) else { continue };
        for header in headers.flatten() {
            let Some(name) = std::fs::read(header.path()).ok().and_then(|h| roster_name(&h)) else { continue };
            let Some(file) = header.path().file_stem().map(|s| s.to_owned()) else { continue };
            let save = title.join(SAVEGAMES).join(&file).join(&file);
            if let Ok(modified) = std::fs::metadata(&save).and_then(|m| m.modified()) {
                found.push((modified, RosterSave { name, path: save.to_string_lossy().into_owned() }));
            }
        }
    }
    found.sort_by(|a, b| b.0.cmp(&a.0));
    found.into_iter().map(|(_, s)| s).collect()
}

/// A content header's display name (UTF-16BE at 8, 128 characters) without the roster prefix; None for a
/// save of another kind.
fn roster_name(header: &[u8]) -> Option<String> {
    let raw = header.get(8..8 + 256)?;
    let units: Vec<u16> = raw.chunks(2).map(|c| u16::from_be_bytes([c[0], c[1]])).take_while(|&u| u != 0).collect();
    let name = String::from_utf16(&units).ok()?;
    name.strip_prefix(ROSTER_PREFIX).map(|n| n.trim().to_string())
}

/// Sends a roster file; the reply's "roster" is what the server now keeps.
pub fn upload(server: &str, token: &str, path: &Path, name: &str) -> HttpResult {
    match std::fs::metadata(path) {
        Ok(m) if m.len() > MAX_FILE => return HttpResult::done("that file is too big for a roster save".into()),
        Err(_) => return HttpResult::done("can't read that file".into()),
        _ => {}
    }
    let Ok(bytes) = std::fs::read(path) else { return HttpResult::done("can't read that file".into()) };
    let query = format!("/api/gmc/roster?name={}", http::url_path(name));
    http::request("POST", server, &query, Body::Raw(&bytes, "application/octet-stream"), token)
}

/// What the Rosters card says about the server's answer ({"roster": {...} or null}).
pub fn describe(body: &serde_json::Value) -> (String, String) {
    let Some(r) = body.get("roster").filter(|r| r.is_object()) else {
        return (String::new(), "Leagues you create use the official 2026-27 roster. To start one from your own \
            (a fantasy draft, trades you made), build it in the game, save it (Customize > Save > Rosters) and pick it here."
            .into());
    };
    let name = r.get("name").and_then(|v| v.as_str()).unwrap_or("Custom roster").to_string();
    let count = |k: &str| r.get(k).and_then(|v| v.as_i64()).unwrap_or(0);
    let mut note = format!("Leagues you create start from \"{name}\": {} players on the league's teams", count("players"));
    if count("added") > 0 {
        note += &format!(", {} the official roster doesn't have", count("added"));
    }
    note += ". Leagues already made keep their players.";
    (name, note)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn header(display: &str) -> Vec<u8> {
        let mut h = vec![0u8; 0x148];
        for (i, u) in display.encode_utf16().enumerate() {
            h[8 + 2 * i..10 + 2 * i].copy_from_slice(&u.to_be_bytes());
        }
        h
    }

    #[test]
    fn finds_roster_saves_by_their_game_names() {
        let dir = std::env::temp_dir().join(format!("rinkside-gmc-roster-{}", std::process::id()));
        let title = dir.join("0009000000000001").join(TITLE);
        for (file, display) in [("ROSTER 1", "ROSTER1Fantasy draft"), ("PROFILE 1", "USER PROFILE1")] {
            let folder = title.join(SAVEGAMES).join(file);
            std::fs::create_dir_all(&folder).unwrap();
            std::fs::write(folder.join(file), b"RosterFile").unwrap();
            let headers = title.join("Headers").join(SAVEGAMES);
            std::fs::create_dir_all(&headers).unwrap();
            std::fs::write(headers.join(format!("{file}.header")), header(display)).unwrap();
        }
        let saves = roster_saves(&dir);
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(saves.len(), 1);
        assert_eq!(saves[0].name, "Fantasy draft");
        assert!(saves[0].path.ends_with("ROSTER 1"));
    }

    #[test]
    fn describes_the_servers_answer() {
        let (name, note) = describe(&serde_json::json!({"roster": null}));
        assert_eq!(name, "");
        assert!(note.contains("official"));
        let (name, note) = describe(&serde_json::json!({"roster": {"name": "Draft", "players": 1500, "added": 3}}));
        assert_eq!(name, "Draft");
        assert!(note.contains("1500 players") && note.contains("3 the official"));
    }
}
