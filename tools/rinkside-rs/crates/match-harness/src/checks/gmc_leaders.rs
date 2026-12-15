//! GM Connected hub leader tabs. The game reads stats/player/<skater|goalie>/... as a ranked list of exactly
//! `{playerId, value}`; any other key fails the whole reply ("server not available (error: reply)").

use super::gmc::{template, Gm};
use crate::check::{Check, Ctx};
use crate::util::R;
use crate::eq;
use serde_json::{json, Value};

pub fn checks() -> Vec<Check> {
    vec![Check { name: "gmc.league_leaders", run: league_leaders, covers: &[] }]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[];

fn league_leaders(c: &Ctx) -> R {
    let g = Gm::start(c, &template())?;
    let u = g.user("user_7")?;
    let l = g.create(&u, "L", 0)?;
    let ask = |rest: &str| g.lg(&u, l, &format!("stats/player/{rest}"), None);
    let ranked = |rows: &[(i64, i64)]| -> Value {
        json!({"stats": rows.iter().map(|(p, v)| json!({"playerId": p, "value": v})).collect::<Vec<_>>()})
    };
    let season = "periodType/season/year/0/league/0";
    eq!(ask(&format!("skater/{season}?minPoints=0&maxRanked=15"))?, json!({}), "no games played yet");

    let skater = |id: i64, team: i64, year: i64, games: i64, goals: i64, assists: i64| json!({"playerId": id, "team": team,
        "year": year, "league": 0, "type": 1, "games": games, "goals": goals, "assists": assists, "points": goals + assists});
    let goalie = |id: i64, games: i64, wins: i64| json!({"playerId": id, "team": 0, "year": 0, "league": 0, "type": 0,
        "games": games, "wins": wins, "goals": 0, "assists": 0, "points": 0});
    g.lg(&u, l, "periodType/season/game/0/boxscore/update", Some(json!({
        "homeplayerstats": [skater(1, 0, 0, 5, 4, 1), skater(2, 0, 0, 5, 1, 8), skater(3, 0, 0, 5, 0, 0),
                            skater(4, 0, 0, 3, 2, 3), skater(5, 0, 1, 9, 50, 50), skater(6, 0, 0, 2, 9, 0)],
        "awayplayerstats": [skater(6, 1, 0, 6, 3, 3)],
        "homegoaliestats": [goalie(20, 4, 3), goalie(21, 6, 2), goalie(22, 1, 0)]})))?;
    g.lg(&u, l, "periodType/playoff/game/1/boxscore/update", Some(json!({"homeplayerstats": [skater(3, 0, 0, 1, 2, 0)]})))?;

    // Best first; equal values put the player with fewer games first. Player 6 was traded: his new team's line,
    // the one with the most games, holds his season. Nobody leads with 0, and season 2's line stays out.
    eq!(ask(&format!("skater/{season}?minPoints=0&maxRanked=15"))?, ranked(&[(2, 9), (6, 6), (4, 5), (1, 5)]));
    eq!(ask(&format!("skater/{season}?minGoals=0&maxRanked=2"))?, ranked(&[(1, 4), (6, 3)]));
    eq!(ask(&format!("skater/{season}?minAssists=0"))?, ranked(&[(2, 8), (4, 3), (6, 3), (1, 1)]));
    eq!(ask(&format!("goalie/{season}?withWins=true&minGames=0&maxRanked=15"))?, ranked(&[(20, 3), (21, 2)]));
    eq!(ask(&format!("goalie/{season}?minGames=0"))?, ranked(&[(21, 6), (20, 4), (22, 1)]));
    eq!(ask("skater/periodType/playoff/year/0/league/0?minGoals=0&maxRanked=15")?, ranked(&[(3, 2)]));
    eq!(ask("skater/periodType/season/year/1/league/0?minPoints=0")?, ranked(&[(5, 100)]));
    eq!(ask("skater/periodType/season/year/0/league/1?minPoints=0")?, json!({}), "the AHL has its own list");
    // The minimum is the last value of the game's previous list, kept in a league state: a full season's would
    // empty the next season's tabs.
    eq!(ask(&format!("skater/{season}?minPoints=40&maxRanked=1"))?, ranked(&[(2, 9)]));
    Ok(())
}
