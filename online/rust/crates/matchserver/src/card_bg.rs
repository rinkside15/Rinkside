//! Player card backgrounds (matchserver.py CARD_BACKGROUNDS): which one a player equipped
//! (users.card_bg) and what unlocks each: a total of the player's EASHL line (OtpLines) or its player level ("level"), a
//! secret code (CARD_SECRETS, kept as a grant; listed only once unlocked), a redeem in the launcher ("random":
//! one of those not held yet, drawn for every REDEEM_EVERY EASHL games; Accounts::redeem_card), or an admin's grant (scorer_cards, Accounts::grant_card), which unlocks any whatever its challenge. The game draws them
//! (online/client/ui/nhl_scorer_backgrounds.cpp kBackgrounds: same ids and challenges).

use serde_json::{json, Value};
use std::collections::HashSet;

/// id, the line total that unlocks it ("" everyone's, "granted" by hand), how much.
pub const CARD_BACKGROUNDS: [(&str, &str, i64); 54] = [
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
    // At random: one for every REDEEM_EVERY EASHL games, redeemed in the launcher.
    ("duck_pond", "random", 1),
    ("shark_week", "random", 1),
    ("space_cat", "random", 1),
    ("penguin_slide", "random", 1),
    ("angry_goose", "random", 1),
    ("octo_toss", "random", 1),
    ("capybara_spa", "random", 1),
    ("dino_skate", "random", 1),
    ("jellyfish_drift", "random", 1),
    ("crab_rave", "random", 1),
    ("koi_pond", "random", 1),
    ("trash_panda", "random", 1),
    ("yeti_sighting", "random", 1),
    ("pizza_party", "random", 1),
    ("donut_shop", "random", 1),
    ("ramen_night", "random", 1),
    ("sushi_train", "random", 1),
    ("movie_night", "random", 1),
    ("maple_stack", "random", 1),
    ("beam_me_up", "random", 1),
    ("potion_lab", "random", 1),
    ("ghost_party", "random", 1),
    ("disco_fever", "random", 1),
    ("kaiju_attack", "random", 1),
    ("pixel_quest", "random", 1),
    ("pinball", "random", 1),
    ("claw_machine", "random", 1),
    ("bubble_hockey", "random", 1),
    ("lava_lamp", "random", 1),
    ("mixtape", "random", 1),
    ("flying_toast", "random", 1),
    ("screensaver", "random", 1),
    ("cherry_blossom", "random", 1),
    ("campfire", "random", 1),
    ("thunderstorm", "random", 1),
    ("great_wave", "random", 1),
    ("snow_globe", "random", 1),
    ("hot_air_balloons", "random", 1),
    ("comic_pow", "random", 1),
    ("chalk_talk", "random", 1),
];
/// EASHL games for each random background.
pub const REDEEM_EVERY: i64 = 5;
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

/// Where a player stands with the random backgrounds: `games` EASHL games played (all of them count, past
/// ones too), `used` redeems made, `grants` held.
pub fn redeem_state(games: i64, used: i64, grants: &HashSet<String>) -> Value {
    let games = games.max(0);
    let (earned, left) = (games / REDEEM_EVERY, not_held(grants).len() as i64);
    json!({"games": games, "every": REDEEM_EVERY, "earned": earned, "used": used,
           "available": (earned - used).clamp(0, left), "next_in": REDEEM_EVERY - games % REDEEM_EVERY, "left": left})
}

/// The random backgrounds a player doesn't hold.
pub fn not_held(grants: &HashSet<String>) -> Vec<&'static str> {
    CARD_BACKGROUNDS.iter().filter(|(id, stat, _)| *stat == "random" && !grants.contains(*id)).map(|(id, _, _)| *id).collect()
}

/// Whether `id` is unlocked by this EASHL line (None: unknown) and these grants.
pub fn unlocked(id: &str, line: Option<&Value>, grants: &HashSet<String>) -> bool {
    if grants.contains(id) {
        return find(id).is_some();
    }
    match find(id) {
        None => false,
        Some(("", _)) => true,
        Some(("granted" | "secret" | "random", _)) => false,
        Some((stat, need)) => line.is_some() && stat_of(line, stat) >= need,
    }
}
