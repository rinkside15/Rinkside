//! The hub's leader tabs (Point, Goal, Wins, Save Percentage, Goals Against Average Leaders): the game's
//! `GetPlayerStats` (sub_8312D0E0), `stats/player/<skater|goalie>/periodType/<p>/year/<y>/league/<l>`
//! (gmconnected.py `leaders`).

use super::json::{self, Out, J, R};
use super::store::Inner;
use std::collections::HashMap;
use std::sync::Arc;

/// `type` of a stats line.
const GOALIE: i64 = 0;
const SKATER: i64 = 1;

/// Which lines to rank: the request's path.
pub(super) struct Board<'a> {
    pub goalies: bool,
    pub period: &'a str,
    pub year: i64,
    pub league: i64,
}

/// The stat a request ranks by: the one its minimum is on (Wins asks `withWins=true` as well as `minGames`).
pub(super) fn stat(q: &HashMap<String, String>) -> &'static str {
    if q.contains_key("withWins") {
        return "wins";
    }
    [("minGoals", "goals"), ("minAssists", "assists"), ("minPoints", "points")]
        .iter().find(|(k, _)| q.contains_key(*k)).map_or("games", |(_, s)| s)
}

/// The players ranked by `stat`, best first, at most `max`. The game reads exactly `playerId` and `value`
/// (descriptor sub_831C6A98); another key fails the reply. The request's minimum is not applied: it is the last
/// value of the game's previous list, so last season's would empty the new season's tabs.
pub(super) fn leaders(db: &mut Inner, comp: i64, board: &Board, stat: &str, max: Option<usize>) -> R<Out> {
    let kind = if board.goalies { GOALIE } else { SKATER };
    let int = |d: &J, k: &str| d.g(k).int_like().unwrap_or(0);
    // A traded player has a line per team; the one with the most games holds his season totals.
    let mut lines: HashMap<i64, Arc<J>> = HashMap::new();
    for d in db.docs(comp, "playerstats")? {
        if json::eq_s(d.g("periodType"), board.period) && json::eq_i(d.g("type"), kind)
            && json::eq_i(d.g("year"), board.year) && json::eq_i(d.g("league"), board.league)
        {
            let id = int(&d, "playerId");
            if lines.get(&id).is_none_or(|old| int(&d, "games") >= int(old, "games")) {
                lines.insert(id, d);
            }
        }
    }
    let mut ranked: Vec<(i64, i64, i64)> = lines.iter()
        .map(|(id, d)| (-int(d, stat), int(d, "games"), *id)).filter(|r| r.0 < 0).collect();
    ranked.sort_unstable();
    ranked.truncate(max.unwrap_or(usize::MAX));
    if ranked.is_empty() {
        return Ok(J::empty().into());
    }
    let rows = ranked.iter().map(|(value, _, id)| {
        let mut row = J::empty();
        row.set("playerId", J::Int(*id));
        row.set("value", J::Int(-value));
        row
    }).collect();
    Ok(Out::one("stats", J::arr(rows)))
}
