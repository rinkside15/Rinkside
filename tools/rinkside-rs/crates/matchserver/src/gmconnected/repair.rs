//! Two repairs of a league's player records: on a template as it loads (`template`), and once on each league
//! (`league`, from `league_route`).
//!
//! - Player id 0: the game takes a line slot that holds 0 as an empty one, even on player 0's own team, so
//!   player 0 (Leo Carlsson in the official template, wherever a custom roster put him) could never be dressed:
//!   Best Lines left him out and every line he was put in came back without him. He gets the next free id.
//! - An unsigned player on a league team: a custom roster can put a player the official league holds as an
//!   unsigned prospect (`contStatus` 1, no contract years) on an NHL or AHL team; the game leaves such a player
//!   off the team (and a team holding one fails the roster check), so he went missing from the league the
//!   commissioner made. He is signed for 3 seasons, as a drafted prospect is.
//! - A signed player paid under the league minimum (`contStatus` 0; 19 in the official template, 6 of them AHL-only
//!   players with no years and salary 0): on an NHL roster, or once the league calls him up, the game refuses
//!   every game of that team ("Your team has problems with its roster", problem 4 of `sub_82B5F0E0`) while
//!   Roster Moves shows nothing wrong. He is paid the minimum; one with no years gets a one-year two-way deal.

use super::json::{eq_i, J, R};
use super::rules::{bio, MIN_CONTRACT_UNITS};
use super::store::Inner;
use crate::info;

const LEAGUE_TEAMS: i64 = 64;
/// the contract years a signed prospect gets (an entry-level contract)
const SIGNED_YEARS: i64 = 3;
/// collections whose records are one player's, by `playerId`
const BY_PLAYER: &[&str] = &["rookies", "freeagent", "rfa", "contractoffers", "playerstats"];

/// Fixes `b`'s (a bio's) contract when it is on a league team: a prospect without one (`contStatus` 1, no years)
/// is signed for `SIGNED_YEARS` at the league minimum at least; a signed player (`contStatus` 0) paid under the league minimum gets the minimum,
/// and one year, two-way, when he has no years. Whether it changed. Other statuses are the game's own (2-4:
/// restricted free agents; 1 with years).
fn sign(b: &mut J) -> bool {
    let team = b.g("teamID").as_id().unwrap_or(-1);
    if !(0..LEAGUE_TEAMS).contains(&team) {
        return false;
    }
    let years = b.g("contCurrLen").as_id().unwrap_or(0);
    if eq_i(b.g("contStatus"), 1) && years < 1 {
        b.set("contStatus", J::Int(0));
        b.set("contCurrLen", J::Int(SIGNED_YEARS));
        b.set("contMultiYear", J::Int(1));
        if b.g("contCurrVal").as_id().unwrap_or(0) < MIN_CONTRACT_UNITS {
            b.set("contCurrVal", J::Int(MIN_CONTRACT_UNITS));
        }
        return true;
    }
    if !eq_i(b.g("contStatus"), 0) || b.g("contCurrVal").as_id().unwrap_or(0) >= MIN_CONTRACT_UNITS {
        return false;
    }
    b.set("contCurrVal", J::Int(MIN_CONTRACT_UNITS));
    if years < 1 {
        b.set("contCurrLen", J::Int(1));
        b.set("contCurr2Way", J::Int(1));
    }
    true
}

/// A team roster with player `old` as `new`: in its player list, and (when he is on it) in its line slots.
fn renumber_roster(roster: &mut J, old: i64, new: i64) -> bool {
    let Some(J::Arr(ids)) = roster.get_mut("playerID") else { return false };
    let mut on = false;
    for id in ids.iter_mut() {
        if eq_i(id, old) {
            *id = J::Int(new);
            on = true;
        }
    }
    if !on {
        return false;
    }
    if let J::Obj(o) = roster {
        for (k, v) in o.iter_mut() {
            // every other field is a slot; on another team a slot holding 0 is an empty one, not him
            if !matches!(&**k, "teamId" | "numPlayers") && !matches!(v, J::Arr(_)) && eq_i(v, old) {
                *v = J::Int(new);
            }
        }
    }
    true
}

fn records_mut<'a>(tpl: &'a mut J, k: &str) -> impl Iterator<Item = &'a mut J> {
    match tpl.get_mut(k) {
        Some(J::Arr(a)) => Some(a.iter_mut()),
        _ => None,
    }
    .into_iter()
    .flatten()
}

/// The template repairs, in place: player 0's new id (None when it has no player 0).
pub fn template(tpl: &mut J) -> R<Option<i64>> {
    let mut top = 0;
    let mut zero = false;
    for p in records_mut(tpl, "players") {
        let id = bio(p)?.g("playerId").as_id().unwrap_or(-1);
        top = top.max(id);
        zero |= id == 0;
        if let Some(b) = p.get_mut("bio") {
            sign(b);
        }
    }
    if !zero {
        return Ok(None);
    }
    let new = top + 1;
    for p in records_mut(tpl, "players") {
        if let Some(b) = p.get_mut("bio").filter(|b| eq_i(b.g("playerId"), 0)) {
            b.set("playerId", J::Int(new));
        }
    }
    for t in records_mut(tpl, "teams") {
        if let Some(r) = t.get_mut("roster") {
            renumber_roster(r, 0, new);
        }
    }
    for coll in BY_PLAYER {
        for d in records_mut(tpl, coll) {
            if eq_i(d.g("playerId"), 0) {
                d.set("playerId", J::Int(new));
            }
        }
    }
    Ok(Some(new))
}

/// The repairs on league `league`, once; skipped while an advance is unfinished (its snapshot would bring
/// the old records back), and done at a later request.
pub fn league(db: &mut Inner, league: i64) -> R<()> {
    const NAME: &str = "players";
    if db.exists("SELECT 1 FROM gmc_fixes WHERE league = ? AND name = ?", rusqlite::params![league, NAME])?
        || db.exists("SELECT 1 FROM gmc_tick_info WHERE league = ?", [league])?
    {
        return Ok(());
    }
    let players = db.docs(league, "players")?;
    let mut top = 0;
    let mut zero = None;
    let mut signed = Vec::new();
    for p in &players {
        let b = bio(p)?;
        let id = b.g("playerId").as_id().unwrap_or(-1);
        top = top.max(id);
        if id == 0 {
            zero = Some(p.clone());
        }
        let mut nb = b.clone();
        if sign(&mut nb) && id != 0 {
            signed.push(p.with("bio", nb));
        }
    }
    let n_signed = signed.len();
    db.put(league, "players", signed)?;
    if let Some(p) = zero {
        let new = top + 1;
        let mut nb = bio(&p)?.clone();
        sign(&mut nb);
        nb.set("playerId", J::Int(new));
        db.delete_keys(league, "players", &["0".to_string()])?;
        db.put(league, "players", vec![p.with("bio", nb)])?;
        let mut teams = Vec::new();
        for t in db.docs(league, "teams")? {
            let mut t = (*t).clone();
            if t.get_mut("roster").is_some_and(|r| renumber_roster(r, 0, new)) {
                teams.push(t);
            }
        }
        db.put(league, "teams", teams)?;
        for coll in BY_PLAYER {
            let moved: Vec<(String, J)> = db
                .doc_map(league, coll)?
                .iter()
                .filter(|(_, d)| eq_i(d.g("playerId"), 0))
                .map(|(k, d)| (k.to_string(), d.with("playerId", J::Int(new))))
                .collect();
            if moved.is_empty() {
                continue;
            }
            let keys: Vec<String> = moved.iter().map(|(k, _)| k.clone()).collect();
            db.delete_keys(league, coll, &keys)?;
            db.put(league, coll, moved.into_iter().map(|(_, d)| d).collect())?;
        }
        info!("gmc: league {league}: player 0 is now player {new}");
    }
    if n_signed > 0 {
        info!("gmc: league {league}: {n_signed} contracts on league teams fixed");
    }
    db.exec("INSERT OR IGNORE INTO gmc_fixes VALUES (?, ?)", rusqlite::params![league, NAME])?;
    Ok(())
}
