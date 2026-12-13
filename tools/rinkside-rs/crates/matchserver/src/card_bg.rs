//! Player card backgrounds (matchserver.py CARD_BACKGROUNDS): which one a player equipped
//! (users.card_bg), which were granted by hand (users.card_grants, e.g. a tournament win), and
//! what unlocks the others: a total of the player's EASHL line (OtpLines). The game draws them
//! (renderer/core/nhl_scorer_backgrounds.cpp kBackgrounds: same ids and challenges).

use serde_json::Value;
use std::collections::HashSet;

/// id, the line total that unlocks it ("" everyone's, "granted" by hand), how much.
pub const CARD_BACKGROUNDS: [(&str, &str, i64); 7] = [
    ("classic", "", 0),
    ("frozen_pond", "games", 25),
    ("retro_arcade", "goals", 25),
    ("neon", "assists", 50),
    ("zamboni", "wins", 50),
    ("broadcast", "points", 150),
    ("tournament_champion", "granted", 1),
];
pub const CARD_DEFAULT: &str = "classic";

/// (stat, need) of a known background.
pub fn find(id: &str) -> Option<(&'static str, i64)> {
    CARD_BACKGROUNDS.iter().find(|(i, _, _)| *i == id).map(|(_, s, n)| (*s, *n))
}

/// A stored id, or the default for one this server no longer knows.
pub fn known_or_default(id: &str) -> String {
    if find(id).is_some() { id.to_string() } else { CARD_DEFAULT.to_string() }
}

/// The granted ids in a stored comma list (unknown ones dropped).
pub fn grants_of(list: &str) -> HashSet<String> {
    list.split(',').filter(|g| find(g).is_some()).map(str::to_string).collect()
}

/// A line total (a missing one is 0).
pub fn stat_of(line: Option<&Value>, stat: &str) -> i64 {
    line.and_then(|l| l.get(stat)).and_then(Value::as_i64).unwrap_or(0)
}

/// Whether `id` is unlocked by this EASHL line (None: unknown) and these grants.
pub fn unlocked(id: &str, line: Option<&Value>, grants: &HashSet<String>) -> bool {
    match find(id) {
        None => false,
        Some(("", _)) => true,
        Some(("granted", _)) => grants.contains(id),
        Some((stat, need)) => line.is_some() && stat_of(line, stat) >= need,
    }
}
