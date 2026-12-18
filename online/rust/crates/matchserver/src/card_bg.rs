//! Player card backgrounds (matchserver.py CARD_BACKGROUNDS): which one a player equipped
//! (users.card_bg) and what unlocks each: a total of the player's EASHL line (OtpLines) or its player level ("level"), a
//! secret code (CARD_SECRETS, kept as a grant; listed only once unlocked), or an admin's grant (scorer_cards, Accounts::grant_card), which unlocks any whatever its challenge. The game draws them
//! (online/client/ui/nhl_scorer_backgrounds.cpp kBackgrounds: same ids and challenges).

use serde_json::Value;
use std::collections::HashSet;

/// id, the line total that unlocks it ("" everyone's, "granted" by hand), how much.
pub const CARD_BACKGROUNDS: [(&str, &str, i64); 14] = [
    ("classic", "", 0),
    ("frozen_pond", "games", 25),
    ("retro_arcade", "goals", 25),
    ("neon", "assists", 50),
    ("zamboni", "wins", 50),
    ("broadcast", "points", 150),
    ("tournament_champion", "granted", 1),
    // The player level ("level", 1..100: Blaze EashlStats.Level, in the same line) unlocks these.
    ("frutiger_aero", "level", 10),
    ("frutiger_metro", "level", 20),
    ("y2k_chrome", "level", 35),
    ("vaporwave", "level", 50),
    ("northern_lights", "games", 100),
    ("goal_light", "goals", 100),
    // Secret: unlocked by its code (CARD_SECRETS) and listed only once unlocked.
    ("piracy_screen", "secret", 1),
];
pub const CARD_DEFAULT: &str = "classic";

/// Secret codes (POST /api/card-backgrounds/secret) -> the background each unlocks: an easter egg the
/// game sends when it's entered in its menus (online/client/profile/konami.h: the Konami code).
pub const CARD_SECRETS: [(&str, &str); 1] = [("UUDDLRLRBA", "piracy_screen")];

/// The background a secret code unlocks.
pub fn secret(code: &str) -> Option<&'static str> {
    CARD_SECRETS.iter().find(|(c, _)| *c == code).map(|(_, id)| *id)
}

/// (stat, need) of a known background.
pub fn find(id: &str) -> Option<(&'static str, i64)> {
    CARD_BACKGROUNDS.iter().find(|(i, _, _)| *i == id).map(|(_, s, n)| (*s, *n))
}

/// A stored id, or the default for one this server no longer knows.
pub fn known_or_default(id: &str) -> String {
    if find(id).is_some() { id.to_string() } else { CARD_DEFAULT.to_string() }
}

/// A line total (a missing one is 0).
pub fn stat_of(line: Option<&Value>, stat: &str) -> i64 {
    line.and_then(|l| l.get(stat)).and_then(Value::as_i64).unwrap_or(0)
}

/// Whether `id` is unlocked by this EASHL line (None: unknown) and these grants.
pub fn unlocked(id: &str, line: Option<&Value>, grants: &HashSet<String>) -> bool {
    if grants.contains(id) {
        return find(id).is_some();
    }
    match find(id) {
        None => false,
        Some(("", _)) => true,
        Some(("granted" | "secret", _)) => false,
        Some((stat, need)) => line.is_some() && stat_of(line, stat) >= need,
    }
}
