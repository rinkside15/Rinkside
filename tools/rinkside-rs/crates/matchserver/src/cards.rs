//! PlayerCards (profile share pictures, matchserver.py). Ported: `summary` (a profile link's
//! preview text) and `site`. Seam: drawing the 1200x630 PNG (Python draws it with Pillow) is not
//! ported, so `enabled` is false: `/og/player/<name>.png` answers 404 and `/player/<name>` has no
//! og:image tags -- Python's answers when Pillow isn't installed.
//!
//! Port contract: `png(name) -> Result<Vec<u8>>` (404 "not found" for no such player), cards
//! cached (CARD_CACHE 512) under `version(profile)` = first 12 hex of sha256 of the sorted-keys
//! JSON of username, rating, rank, placement, role, avatar, games, wins, losses, draws,
//! goals_for, goals_against, joined; that version goes in the og:image URL as `?v=`.

use crate::py;
use crate::records::UNRANKED;
use serde_json::{Map, Value};

pub const CARD_RANKS: &[(&str, u32)] = &[
    ("Rookie", 0xA6B8CC),
    ("Prospect", 0x66D6AD),
    ("Starter", 0x66B8FF),
    ("All-Star", 0xC294F5),
    ("Hall of Fame", 0xF0BF59),
];

pub struct PlayerCards {
    pub site: String,
}

impl PlayerCards {
    pub fn new(site: Option<&str>) -> Self {
        PlayerCards { site: site.unwrap_or("").trim_end_matches('/').to_string() }
    }

    pub fn enabled(&self) -> bool {
        false
    }

    /// (title, description) for a profile link's preview text.
    pub fn summary(p: &Map<String, Value>) -> (String, String) {
        let n = |k: &str| p.get(k).and_then(Value::as_i64).unwrap_or(0);
        let (wins, losses, draws, games) = (n("wins"), n("losses"), n("draws"), n("games"));
        let record = format!("{wins}-{losses}{}", if draws != 0 { format!("-{draws}") } else { String::new() });
        let games_text = format!("{games} {}", if games == 1 { "game" } else { "games" });
        let rank = p.get("rank").and_then(Value::as_str).unwrap_or("");
        let standing = if rank == UNRANKED {
            let pl = &p["placement"];
            format!("In placement, {} of {} ranked games played.", pl["played"], pl["required"])
        } else {
            format!("{rank}, {} rating.", p["rating"])
        };
        let played = if games != 0 {
            format!(" {record} over {games_text}, {}% won.", py::round(100.0 * wins as f64 / games as f64))
        } else {
            String::new()
        };
        let name = p.get("username").map(py::str_of).unwrap_or_default();
        (format!("{name} on RinkSide"), format!("{standing}{played} NHL Legacy online, on your PC."))
    }
}
