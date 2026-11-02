//! The server's player record (/api/players/<name>) as the Profile page shows it.

use serde_json::Value;

use crate::view::{Profile, RecentGame};

/// Ranks by rating (the match server's thresholds).
pub fn rank_index(rating: i32) -> i32 {
    match rating {
        r if r >= 1500 => 4,
        r if r >= 1300 => 3,
        r if r >= 1100 => 2,
        r if r >= 900 => 1,
        _ => 0,
    }
}

pub fn rank_name(rating: i32) -> &'static str {
    ["Rookie", "Prospect", "Starter", "All-Star", "Hall of Fame"][rank_index(rating) as usize]
}

fn int(v: &Value, key: &str, fallback: i64) -> i64 {
    v.get(key).and_then(Value::as_i64).or_else(|| v.get(key).and_then(Value::as_f64).map(|f| f as i64)).unwrap_or(fallback)
}

fn text(v: &Value, key: &str) -> String {
    v.get(key).and_then(Value::as_str).unwrap_or("").to_string()
}

fn score(v: &Value, key: &str) -> String {
    v.get(key).and_then(Value::as_i64).map(|n| n.to_string()).unwrap_or_else(|| "-".into())
}

pub fn profile(stats: &Value, me: &str) -> Profile {
    let elo = int(stats, "rating", 1000) as i32;
    let rank = match text(stats, "rank") {
        r if r.is_empty() => rank_name(elo).to_string(),
        r => r,
    };
    // Placement games first (the match server's PLACEMENT_GAMES): no rank yet.
    let placed = rank != "Unranked";
    let placement = match stats.get("placement") {
        Some(p) if p.is_object() => format!("{}/{}", int(p, "played", 0), int(p, "required", 5)),
        _ => "in progress".into(),
    };
    let username = match text(stats, "username") {
        u if u.is_empty() => me.to_string(),
        u => u,
    };
    Profile {
        loaded: true,
        username: username.into(),
        joined: text(stats, "joined").into(),
        elo,
        rank: rank.into(),
        rank_index: rank_index(elo),
        placed,
        placement: placement.into(),
        wins: int(stats, "wins", 0) as i32,
        losses: int(stats, "losses", 0) as i32,
        draws: int(stats, "draws", 0) as i32,
        games: int(stats, "games", 0) as i32,
        goals_for: int(stats, "goals_for", 0) as i32,
        goals_against: int(stats, "goals_against", 0) as i32,
        avatar: text(stats, "avatar").into(),
    }
}

pub fn recent_games(stats: &Value, me: &str) -> Vec<RecentGame> {
    let Some(recent) = stats.get("recent").and_then(Value::as_array) else { return Vec::new() };
    recent
        .iter()
        .filter(|m| m.is_object())
        .map(|m| {
            let host = text(m, "host") == me;
            let (mine_key, theirs_key) = if host { ("host_score", "guest_score") } else { ("guest_score", "host_score") };
            let status = text(m, "status");
            let mine = int(m, mine_key, -1);
            let theirs = int(m, theirs_key, -1);
            let complete = status == "confirmed" && mine >= 0 && theirs >= 0;
            let result = if !complete {
                0
            } else if mine > theirs {
                1
            } else if mine < theirs {
                2
            } else {
                3
            };
            let (change_key, after_key) = if host { ("host_elo_change", "host_elo_after") } else { ("guest_elo_change", "guest_elo_after") };
            let change = m.get(change_key).and_then(Value::as_f64);
            let after = m.get(after_key).and_then(Value::as_f64);
            let (elo_text, elo_tone) = if text(m, "mode") != "ranked_versus" {
                ("Unranked".to_string(), 0)
            } else if status != "confirmed" {
                ("Pending".to_string(), 0)
            } else if let (Some(change), Some(after)) = (change, after) {
                let tone = if change > 0.0 { 1 } else if change < 0.0 { 2 } else { 0 };
                (format!("{after:.0}  {change:+.0}"), tone)
            } else {
                ("-".to_string(), 0)
            };
            RecentGame {
                opponent: text(m, if host { "guest" } else { "host" }).into(),
                opponent_elo: int(m, if host { "guest_rating" } else { "host_rating" }, 1000) as i32,
                score: format!("{}  -  {}", score(m, mine_key), score(m, theirs_key)).into(),
                result,
                elo_text: elo_text.into(),
                elo_tone,
            }
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn ranks() {
        assert_eq!(rank_name(899), "Rookie");
        assert_eq!(rank_name(900), "Prospect");
        assert_eq!(rank_name(1500), "Hall of Fame");
    }

    #[test]
    fn a_ranked_win_as_guest() {
        let stats = json!({"recent": [{
            "host": "bob", "guest": "me", "host_score": 1, "guest_score": 3, "status": "confirmed",
            "mode": "ranked_versus", "guest_elo_change": 12.4, "guest_elo_after": 1112.0, "host_rating": 1200
        }]});
        let g = &recent_games(&stats, "me")[0];
        assert_eq!(g.opponent, "bob");
        assert_eq!(g.opponent_elo, 1200);
        assert_eq!(g.score, "3  -  1");
        assert_eq!(g.result, 1);
        assert_eq!(g.elo_text, "1112  +12");
        assert_eq!(g.elo_tone, 1);
    }

    #[test]
    fn placement_profile() {
        let p = profile(&json!({"rating": 1000, "rank": "Unranked", "placement": {"played": 2, "required": 5}}), "me");
        assert!(!p.placed);
        assert_eq!(p.placement, "2/5");
        assert_eq!(p.username, "me");
    }
}
