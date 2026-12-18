//! gmconnected.py's module-level tables and functions: what a record is keyed by, how a roster
//! and a player are served, the draft class, free agent records, Team Select's summaries.

use super::json::{add, addi, cmp, eq, eq_i, f64_of, fail, hk, lt, max2, mul_i, sort_by_key, str_of, sub, Obj, J, R, HK};
use crate::jobj;
use std::cmp::Ordering;
use std::collections::{HashMap, HashSet};

/// A new league's states (type, tier) -> value (gmconnected.py DEFAULT_STATES, in its order).
pub const DEFAULT_STATES: &[((i64, i64), i64)] = &[
    ((0, 0), 42256), ((0, 1), 42256), ((1, 0), 6), ((1, 1), 0),
    ((2, 0), 1), ((2, 1), 2), ((3, 0), 1), ((3, 1), 2097152), ((4, 0), 0), ((4, 1), 51), ((5, 0), 50462976),
    ((5, 1), 50462976), ((6, 0), 117835012), ((6, 1), 117835012), ((7, 0), 185207048), ((7, 1), 185207048),
    ((8, 0), 252579084), ((8, 1), 252579084), ((9, 0), 84148480), ((9, 1), 84148480), ((10, 0), 218892552),
    ((10, 1), 218892552), ((11, 0), 201851904), ((11, 1), 201851904), ((12, 0), 2048), ((12, 1), 2048), ((13, 0), 2015),
    ((14, 0), 0), ((14, 1), 0), ((15, 0), 575000), ((15, 1), 575000), ((16, 0), 14280000), ((16, 1), 14280000),
    ((17, 0), 925000), ((17, 1), 925000), ((18, 0), 52800000), ((18, 1), 52800000), ((19, 0), 71400000),
    ((19, 1), 71400000), ((20, 0), 30), ((20, 1), 30), ((21, 0), 0), ((21, 1), 30), ((23, 0), 78), ((23, 1), 72),
    ((24, 0), 78), ((24, 1), 72), ((25, 0), 0), ((25, 1), 0), ((26, 0), 3), ((26, 1), 3), ((27, 0), 8), ((27, 1), 9),
    ((28, 0), 0), ((28, 1), 0), ((29, 0), 0), ((29, 1), 0), ((30, 0), 0), ((30, 1), 0), ((31, 0), 3), ((31, 1), 3), ((32, 0), 3),
    ((32, 1), 3), ((33, 0), 3), ((33, 1), 3), ((34, 0), 3), ((34, 1), 3), ((35, 0), 3), ((35, 1), 3), ((36, 0), 3), ((36, 1), 3),
    ((37, 0), 16), ((37, 1), 16), ((38, 0), 0), ((38, 1), 1), ((39, 0), 998), ((39, 1), 998), ((40, 0), 0), ((40, 1), 0),
    ((41, 0), 1), ((41, 1), 0), ((42, 0), 0), ((42, 1), 0), ((43, 0), 1), ((43, 1), 1), ((44, 0), 1), ((44, 1), 0), ((45, 0), 1),
    ((45, 1), 1), ((48, 0), 2), ((48, 1), 2), ((49, 0), 2), ((49, 1), 2), ((50, 0), 0), ((50, 1), 0), ((51, 0), 1), ((51, 1), 1),
    ((53, 0), 630751232), ((54, 0), 2), ((54, 1), 0), ((55, 0), 60), ((56, 0), 61), ((57, 0), 62), ((58, 0), 63), ((64, 0), 0),
    ((64, 1), 0), ((67, 0), 0), ((67, 1), 0), ((68, 0), 1), ((68, 1), 1), ((69, 0), 1), ((69, 1), 1), ((70, 0), 1), ((70, 1), 1),
    ((71, 0), 0), ((71, 1), 0), ((72, 0), 0), ((72, 1), 0), ((73, 0), 0), ((73, 1), 0), ((74, 0), 0), ((74, 1), 0), ((75, 0), 1),
    ((75, 1), 1), ((76, 0), 1), ((76, 1), 1), ((77, 0), 1), ((77, 1), 1), ((78, 0), 1), ((78, 1), 1), ((79, 0), 1), ((79, 1), 1),
    ((80, 0), 1), ((80, 1), 1), ((81, 0), 4), ((81, 1), 4), ((82, 0), 0), ((82, 1), 0), ((83, 0), 0), ((83, 1), 1), ((84, 0), 0),
    ((84, 1), 0), ((85, 0), 2), ((85, 1), 2), ((86, 0), 1), ((86, 1), 1), ((87, 0), 1), ((87, 1), 1), ((88, 0), 0), ((88, 1), 0),
    ((90, 0), 0), ((90, 1), 0), ((91, 0), 1), ((91, 1), 1), ((92, 0), 0), ((92, 1), 0), ((93, 0), 1), ((93, 1), 1), ((94, 0), 1),
    ((94, 1), 1), ((95, 0), 1), ((95, 1), 1), ((96, 0), 1), ((96, 1), 1), ((97, 0), 1), ((97, 1), 1), ((98, 0), 1), ((98, 1), 1),
    ((99, 0), 1000000), ((99, 1), 1000000), ((100, 0), 0), ((100, 1), 0), ((101, 0), 2147483647), ((101, 1), 2147483647),
    ((102, 0), 0), ((102, 1), 0), ((103, 0), 1055424512), ((103, 1), 1055424512), ((104, 0), 0), ((104, 1), 0),
    ((105, 0), 0), ((105, 1), 0),
];
/// A 32-team template's states over DEFAULT_STATES (STATES_32)
pub const STATES_32: &[((i64, i64), i64)] = &[((20, 0), 32), ((20, 1), 32), ((21, 1), 32), ((4, 1), 53), ((55, 0), 64),
    ((56, 0), 65), ((57, 0), 66), ((58, 0), 67), ((23, 0), 84), ((24, 0), 84)];

/// endpoint name -> (root key, identity fields; None: a log)
pub fn collection(name: &str) -> Option<(&'static str, Option<&'static [&'static str]>)> {
    Some(match name {
        "gmdata" => ("gmdata", Some(&["teamId"])),
        "scoutstaff" => ("staff", Some(&["teamId"])),
        "scoutmisc" => ("scoutmisc", Some(&["leagueScoutMiscDataId"])),
        "rookies" => ("rookies", Some(&["playerId"])),
        "leaguetasks" => ("tasks", Some(&["id"])),
        "scoutvisit" => ("scoutvisit", Some(&["consolekey"])),
        "draftpick" => ("draftPick", Some(&["consoleKey"])),
        "freeagent" => ("freeagent", Some(&["playerId"])),
        "freeagentmisc" => ("freeagentmisc", Some(&["index"])),
        "cbainfo" | "cbainfos" => ("cbainfo", Some(&["leaguePlayerBuyoutId"])),
        "contractoffers" => ("contractoffers", Some(&["playerId", "teamId"])),
        "leaguetransaction" => ("leaguetransaction", None),
        "playerstreak" => ("playerstreak", Some(&["consoleKey"])),
        "retirement" | "retirements" => ("retirement", Some(&["playerArtId", "firstName", "lastName"])),
        "rfa" | "rfas" => ("rfa", Some(&["playerId"])),
        "tradeblock" => ("tradeblock", Some(&["consoleKey"])),
        "draftlist" => ("draftList", Some(&["teamId", "consoleKey"])),
        "playerworth" => ("playerworth", Some(&["consoleKey"])),
        "gmlogic" => ("gmlogic", Some(&["leagueGMLogicIndex"])),
        "newsitem" => ("newsItems", None),
        "leaguetweet" => ("tweets", None),
        "mailboxitem" => ("mailBoxItem", None),
        _ => return None,
    })
}

const ROOTS: &[&str] = &["gmdata", "staff", "scoutmisc", "rookies", "tasks", "scoutvisit", "draftPick", "freeagent",
    "freeagentmisc", "cbainfo", "contractoffers", "leaguetransaction", "playerstreak", "retirement", "rfa", "tradeblock",
    "draftList", "playerworth", "gmlogic", "newsItems", "tweets", "mailBoxItem"];

/// ROOT_IDS: Some(ids) for a root key (ids None: a log), None for any other collection
pub fn root_ids(root: &str) -> Option<Option<&'static [&'static str]>> {
    if !ROOTS.contains(&root) {
        return None;
    }
    let name = match root {
        "staff" => "scoutstaff",
        "tasks" => "leaguetasks",
        "newsItems" => "newsitem",
        "tweets" => "leaguetweet",
        r => r,
    };
    collection(&name.to_ascii_lowercase()).map(|(_, ids)| ids)
}

pub fn is_log(root: &str) -> bool {
    matches!(root_ids(root), Some(None))
}

pub const PLAYER_WORTH: [i64; 48] = [999, 881, 850, 830, 810, 777, 0, 999, 895, 850, 811, 800, 780, 756, 739, 729, 0, 999, 879,
    847, 805, 780, 750, 0, 925, 865, 840, 820, 793, 0, 917, 872, 830, 805, 790, 768, 747, 734, 0, 898, 863, 826, 792, 765, 0,
    91, 87, 85];
pub const COMPACT: &[&str] = &["scoutvisit", "freeagent"];

pub fn award_coll(kind: &str) -> &'static str {
    if kind == "player" { "playerAwards" } else { "teamAwards" }
}

pub fn template_collection(name: &str) -> &str {
    if name == "draftpicks" { "draftPick" } else { name }
}

/// `doc_key`: a record's identity in its collection (an update replaces it).
pub fn doc_key(coll: &str, doc: &J, fallback: i64) -> R<String> {
    if doc.as_obj().is_none() {
        return fail("TypeError: a record is not a dict");
    }
    let s = |k: &str| str_of(doc.g(k));
    Ok(match coll {
        "arenas" => str_of(doc.at("arenaid")?),
        "teamstats" => format!("{}|{}|{}|{}", s("team_id"), s("year"), s("league"), s("periodType")),
        "playerstats" => format!("{}|{}|{}|{}|{}|{}", s("playerId"), s("team"), s("year"), s("league"), s("type"), s("periodType")),
        "gamestats" => s("gameId"),
        "players" => match doc.get("bio") {
            None => fallback.to_string(),
            Some(b) => match b.dget("playerId")? {
                J::Null if !b.has("playerId") => fallback.to_string(),
                v => str_of(v),
            },
        },
        "teams" | "strategies" | "teamsettings" => str_of(doc.at("teamId")?),
        "draftOrder" => str_of(doc.at("year")?),
        "playerAwards" | "teamAwards" => format!("{}|{}|{}", s("awardId"), s("year"), s("league")),
        _ => {
            let ids = root_ids(coll);
            if let Some(Some(ids)) = ids {
                if ids.iter().all(|k| doc.has(k)) {
                    return Ok(ids.iter().map(|k| s(k)).collect::<Vec<_>>().join("|"));
                }
            }
            if let Some(None) = ids {
                return Ok(format!("#{fallback}"));
            }
            for k in ["teamId", "playerId", "playerID", "id", "gameId", "consoleKey", "key", "index"] {
                if let Some(v) = doc.get(k) {
                    return Ok(format!("{k}={}", str_of(v)));
                }
            }
            fallback.to_string()
        }
    })
}

// --- rosters -------------------------------------------------------------------------------------

const ROSTER_FIELDS: &[&str] = &["numPlayers", "teamId"];
const DRESSED: usize = 20;
const D_SLOTS: &[&str] = &["l1ld", "l1rd", "l2ld", "l2rd", "l3ld", "l3rd"];
const F_SLOTS: &[&str] = &["l1c", "l1lw", "l1rw", "l2c", "l2lw", "l2rw", "l3c", "l3lw", "l3rw", "l4c", "l4lw", "l4rw"];
const G_SLOTS: &[&str] = &["g1", "g2"];

fn regular(pos: char) -> &'static [&'static str] {
    match pos {
        'D' => D_SLOTS,
        'F' => F_SLOTS,
        _ => G_SLOTS,
    }
}

fn slot_position(slot: &str) -> char {
    if slot == "g1" || slot == "g2" {
        'G'
    } else if slot.ends_with("ld") || slot.ends_with("rd") {
        'D'
    } else {
        'F'
    }
}

fn slot_unit(slot: &str) -> &str {
    for suffix in ["ld", "rd", "lw", "rw", "c"] {
        if slot.ends_with(suffix) && slot != suffix {
            return &slot[..slot.len() - suffix.len()];
        }
    }
    match slot.char_indices().nth(1) {
        Some((i, _)) => &slot[..i],
        None => slot,
    }
}

/// bio position -> line slot group
fn position_group(pos: Option<i64>) -> Option<char> {
    match pos? {
        0..=2 => Some('F'),
        3 => Some('D'),
        4 => Some('G'),
        _ => None,
    }
}

/// `served_roster`: a roster as the game reads it (see gmconnected.py for why each step).
pub fn served_roster(roster: &J, injured: &HashSet<i64>, positions: &HashMap<i64, Option<i64>>) -> R<J> {
    let Some(obj) = roster.as_obj() else { return Ok(roster.clone()) };
    if obj.is_empty() || !roster.has("playerID") {
        return Ok(roster.clone());
    }
    let mut r = roster.clone();
    let slot = |r: &J, s: &str| r.get(s).and_then(J::as_id);
    let Some(all) = roster.g("playerID").as_arr() else { return fail("TypeError: playerID is not a list") };
    let mut ids: Vec<i64> = Vec::new();
    for p in all.iter() {
        if !lt(p, &J::Int(0))? {
            ids.push(p.as_id().ok_or_else(|| super::json::Fail("a player id is not an int".into()))?);
        }
    }
    let usable: HashSet<i64> = ids.iter().copied().filter(|p| *p != 0 && !injured.contains(p)).collect();
    let mut status: Vec<J> = match roster.get("rosterStatus") {
        Some(s) if s.truthy() => match s.as_arr() {
            Some(a) => a.clone(),
            None => return fail("TypeError: rosterStatus is not a list"),
        },
        _ => Vec::new(),
    };
    while status.len() < ids.len() {
        status.push(J::Int(1));
    }
    let is1 = |v: &J| eq_i(v, 1);
    let index = |q: i64| ids.iter().position(|x| *x == q).unwrap_or(0);
    let regular_slots: Vec<&str> = D_SLOTS.iter().chain(F_SLOTS).chain(G_SLOTS).copied().collect();
    let mut seen: HashSet<i64> = HashSet::new();
    for &s in &regular_slots {
        let p = slot(&r, s);
        if let Some(p) = p.filter(|p| usable.contains(p) && !seen.contains(p)) {
            seen.insert(p);
            continue;
        }
        let goalie_slot = slot_position(s) == 'G';
        let here = slot(&r, s);
        let goalies: HashSet<Option<i64>> = G_SLOTS.iter().map(|g| slot(&r, g)).filter(|g| *g != here).collect();
        let others: HashSet<Option<i64>> = regular_slots.iter().filter(|x| **x != s).map(|x| slot(&r, x)).collect();
        let want = slot_position(s);
        let mut free: Vec<i64> = ids
            .iter()
            .copied()
            .filter(|q| usable.contains(q) && !seen.contains(q) && !others.contains(&Some(*q)) && (goalie_slot || !goalies.contains(&Some(*q))))
            .collect();
        free.sort_by_key(|q| {
            let group = positions.get(q).copied().flatten().and_then(|p| position_group(Some(p))).unwrap_or(want);
            (group != want, !is1(&status[index(*q)]))
        });
        if let Some(&f) = free.first() {
            r.set(s, J::Int(f));
            seen.insert(f);
        }
    }
    let regular_set: HashSet<i64> = regular_slots.iter().filter_map(|s| slot(&r, s)).filter(|p| usable.contains(p)).collect();
    let count = status[..ids.len()].iter().filter(|s| is1(s)).count();
    let unfit_dressed = ids.iter().enumerate().any(|(i, p)| is1(&status[i]) && !usable.contains(p));
    if regular_set.len() == DRESSED && (count != DRESSED || unfit_dressed) {
        for (i, p) in ids.iter().enumerate() {
            status[i] = J::Int(regular_set.contains(p) as i64);
        }
    }
    let dressed: HashSet<i64> = ids.iter().enumerate().filter(|(i, p)| is1(&status[*i]) && usable.contains(p)).map(|(_, p)| *p).collect();
    let mut slots: Vec<String> = r
        .as_obj()
        .map(|o| o.iter().filter(|(k, v)| v.int_like().is_some() && !ROSTER_FIELDS.contains(&&***k)).map(|(k, _)| k.to_string()).collect())
        .unwrap_or_default();
    for x in ["x1", "x2"] {
        if !r.has(x) {
            slots.push(x.to_string());
        }
    }
    let todo: Vec<String> = slots.iter().filter(|s| !slot(&r, s).is_some_and(|p| dressed.contains(&p))).cloned().collect();
    let mut dressed_sorted: Vec<i64> = dressed.iter().copied().collect();
    dressed_sorted.sort();
    for s in &todo {
        let unit = slot_unit(s);
        let used: HashSet<Option<i64>> = slots.iter().filter(|x| *x != s && slot_unit(x) == unit).map(|x| slot(&r, x)).collect();
        let position = slot_position(s);
        let goalies: HashSet<Option<i64>> = G_SLOTS.iter().map(|g| slot(&r, g)).collect();
        let others: Vec<Option<i64>> =
            dressed_sorted.iter().filter(|p| goalies.contains(&Some(**p)) == (position == 'G')).map(|p| Some(*p)).collect();
        let mut order: Vec<Option<i64>> = regular(position).iter().map(|x| slot(&r, x)).collect();
        if position != 'G' {
            order.extend(regular(if position == 'F' { 'D' } else { 'F' }).iter().map(|x| slot(&r, x)));
        }
        let pick = order.iter().chain(others.iter()).flatten().find(|p| dressed.contains(p) && !used.contains(&Some(**p)));
        if let Some(&p) = pick {
            r.set(s, J::Int(p));
        }
    }
    r.set("rosterStatus", J::arr(status));
    Ok(r)
}

/// `served_player`: Some(the record as the game reads it), None when it is served as stored.
pub fn served_player(p: &J) -> R<Option<J>> {
    let mut out: Option<J> = None;
    for (sec, delta, base) in [("attributesSkater", "delta_p_", "p_"), ("attributesGoalie", "delta_g_", "g_")] {
        let cur = out.as_ref().unwrap_or(p);
        let Some(a) = cur.get(sec) else { continue };
        if !a.truthy() {
            continue;
        }
        let Some(ao) = a.as_obj() else { return fail("AttributeError: attributes are not a dict") };
        let mut b: Option<J> = None;
        if !ao.iter().any(|(k, v)| k.starts_with(delta) && v.truthy()) {
            let mut nb = a.clone();
            for (k, _) in ao.iter().filter(|(k, _)| k.starts_with(delta)) {
                let v = a.get(&format!("{base}{}", &k[delta.len()..])).cloned().unwrap_or(J::Int(0));
                nb.set(k, v);
            }
            b = Some(nb);
        }
        if let Some(t) = a.get("traits").and_then(J::int_like) {
            let flags = J::arr((0..32).map(|n| J::Int((t >> n) & 1)).collect());
            b = Some(b.unwrap_or_else(|| a.clone()).with("traits", flags));
        }
        if let Some(b) = b {
            out = Some(cur.with(sec, b));
        }
    }
    Ok(out)
}

pub fn game_slot(g: &J) -> R<Vec<HK>> {
    ["year", "month", "day", "homeTeamId", "awayTeamId", "league", "round"].iter().map(|k| hk(g.g(k))).collect()
}

/// `own`: a record as this league's
pub fn own(doc: &J, league: i64) -> Option<J> {
    for k in ["competitionId", "competitionid"] {
        if let Some(v) = doc.get(k) {
            if !eq_i(v, league) {
                return Some(doc.with(k, J::Int(league)));
            }
        }
    }
    None
}

fn filter_keys(k: &str) -> Option<&'static [&'static str]> {
    Some(match k {
        "owner" => &["owner"],
        "origteam" => &["origteamid"],
        "year" => &["year"],
        "round" => &["round"],
        "player" => &["playerindex", "playerid"],
        "team" => &["teamid", "team"],
        "teamid" => &["teamid"],
        "playerid" => &["playerid"],
        "status" => &["status"],
        "league" => &["league"],
        "mailboxitemtype" => &["mailboxitemtype"],
        _ => return None,
    })
}

pub fn is_filter(k: &str) -> bool {
    filter_keys(&crate::py::lower(k)).is_some()
}

/// `matches`: a list's query filters against a record (any key case)
pub fn matches(doc: &J, q: &HashMap<String, String>) -> bool {
    let Some(o) = doc.as_obj() else { return true };
    let mut low: HashMap<String, &J> = HashMap::with_capacity(o.len());
    for (k, v) in o.iter() {
        low.insert(crate::py::lower(k), v);
    }
    for (k, v) in q {
        let Some(keys) = filter_keys(&crate::py::lower(k)) else { continue };
        if let Some(have) = keys.iter().find_map(|x| low.get(*x)) {
            if str_of(have) != *v {
                return false;
            }
        }
    }
    true
}

const WRITE_WORDS: &[&str] = &["add", "addupdate", "addorupdate", "update", "delete", "deleteall", "deleteolddata", "drop",
    "approve", "accept", "join", "processtick", "promoterookies", "resetalltargets", "increasevisitnum", "gen", "tickprocessing"];

/// `writes`: whether a league request changes the league
pub fn writes(rest: &str, b: &J) -> bool {
    rest.split('/').any(|s| WRITE_WORDS.contains(&crate::py::lower(s).as_str())) || b.truthy() && is_team_roster(rest)
}

/// `team/\d+/roster` in full
pub fn is_team_roster(rest: &str) -> bool {
    rest.strip_prefix("team/").and_then(|r| r.strip_suffix("/roster")).is_some_and(all_digits)
}

/// `\d+`: a request path is latin-1, so its digits are ASCII
pub fn all_digits(s: &str) -> bool {
    !s.is_empty() && s.bytes().all(|c| c.is_ascii_digit())
}
// --- dates and years ---------------------------------------------------------------------------

/// `day_number(game_date(y, m, d))`: days since 1900-01-01 of a date whose month and day count from 0
pub fn game_day(y: &J, m: &J, d: &J) -> R<i64> {
    let (Some(y), Some(m), Some(d)) = (y.int_like(), m.int_like(), d.int_like()) else {
        return fail("TypeError: a date part is not an int");
    };
    let date = (|| chrono::NaiveDate::from_ymd_opt(i32::try_from(y).ok()?, u32::try_from(m + 1).ok()?, u32::try_from(d + 1).ok()?))()
        .filter(|_| (1..=9999).contains(&y))
        .ok_or_else(|| super::json::Fail("ValueError: no such date".into()))?;
    let base = chrono::NaiveDate::from_ymd_opt(1900, 1, 1).unwrap();
    Ok((date - base).num_days())
}

pub const GAME_YEAR_BASE: i64 = 1900;
const BIO_YEARS: &[&str] = &["birthYear", "ufaYear", "draftYear", "wiYearFirstSigned", "wiYearProDebut", "wiYearWaiverEligible"];

pub fn record_year(v: &J) -> J {
    match v.int_like() {
        Some(i) if i >= GAME_YEAR_BASE => J::Int(i - GAME_YEAR_BASE),
        _ => v.clone(),
    }
}

/// `player_years`: True when a year changed
pub fn player_years(p: &mut J) -> bool {
    let mut changed = false;
    if let J::Obj(o) = p {
        if let Some(J::Obj(bio)) = o.get_mut("bio") {
            for (k, v) in bio.iter_mut() {
                if BIO_YEARS.contains(&&**k) {
                    if let Some(i) = v.int_like().filter(|i| *i >= GAME_YEAR_BASE) {
                        *v = J::Int(i - GAME_YEAR_BASE);
                        changed = true;
                    }
                }
            }
        }
    }
    changed
}

pub fn pick_years(d: &mut J) -> bool {
    if let J::Obj(o) = d {
        if let Some(v) = o.get_mut("year") {
            if let Some(i) = v.int_like().filter(|i| *i >= GAME_YEAR_BASE) {
                *v = J::Int(i - GAME_YEAR_BASE);
                return true;
            }
        }
    }
    false
}

// --- players -------------------------------------------------------------------------------------

pub const UNSIGNED: i64 = -1;
const RATING_BASE: i64 = 36;
const MONEY_UNIT: i64 = 5000;
const SALARY_CAP: i64 = 71_400_000;
pub const GOALIE: i64 = 4;
const DEFENSE: i64 = 3;
const RIGHT_WING: i64 = 2;
pub const MIN_CONTRACT_UNITS: i64 = 575_000 / 5000;
pub const SEASON_YEAR: i64 = 2015;
const NHL_TEAM_COUNT: i64 = 30;
pub const DRAFT_CLASS_BYTES: usize = 7900;
const DRAFT_CLASS_YEARS: i64 = 3;

pub fn bio(p: &J) -> R<&J> {
    p.at("bio")
}

/// `overall`
pub fn overall(p: &J) -> R<J> {
    let a = [p.g("attributesSkater"), p.g("attributesGoalie")].into_iter().find(|a| a.truthy());
    let Some(a) = a else { return Ok(J::Int(RATING_BASE)) };
    let v = match a.dget("p_overall")? {
        J::Null if !a.has("p_overall") => a.gd("g_overall", &J::Int(0)).clone(),
        v => v.clone(),
    };
    addi(&v, RATING_BASE)
}

/// `sorted(players, key=overall, reverse=True)`
pub fn by_overall<T: AsRef<J>>(players: Vec<T>) -> R<Vec<T>> {
    sort_by_key(players, |p| Ok(vec![overall(p.as_ref())?]), true)
}

pub fn signable(b: &J) -> bool {
    if !eq_i(b.g("contStatus"), UNSIGNED) {
        return true;
    }
    lt(b.gd("proTeamID", &J::Int(-1)), &J::Int(0)).unwrap_or(false) && !b.g("isDraftable").truthy()
}

fn neg1() -> J {
    J::Int(-1)
}

/// `not_draftable(b, year)`
pub fn not_draftable(b: &J, year: &J) -> R<bool> {
    if !b.g("isDraftable").truthy() {
        return Ok(false);
    }
    let m1 = neg1();
    Ok(!lt(b.gd("proTeamID", &m1), &J::Int(0))?
        || !lt(b.gd("draftTeam", &m1), &J::Int(0))?
        || lt(b.gd("draftYear", &m1), &sub(year, &J::Int(DRAFT_CLASS_YEARS))?)?)
}

/// `draft_class(players, year)`: the eligible prospects that fit the game's reply, best first
pub fn draft_class<T: AsRef<J> + Clone>(players: &[T], year: &J) -> R<Vec<T>> {
    let m1 = neg1();
    let lo = sub(year, &J::Int(DRAFT_CLASS_YEARS))?;
    let mut eligible = Vec::new();
    for p in players {
        let b = bio(p.as_ref())?;
        if !b.g("isDraftable").truthy() || !lt(b.gd("proTeamID", &m1), &J::Int(0))? || !lt(b.gd("draftTeam", &m1), &J::Int(0))? {
            continue;
        }
        let dy = b.gd("draftYear", &m1);
        if cmp(&lo, dy)? != Ordering::Greater && cmp(dy, year)? != Ordering::Greater {
            eligible.push(p.clone());
        }
    }
    let mut out = Vec::new();
    let mut size = r#"{"players":[]}"#.len();
    for p in by_overall(eligible)? {
        size += str_of(bio(p.as_ref())?.at("playerId")?).chars().count() + 1;
        if size > DRAFT_CLASS_BYTES {
            break;
        }
        out.push(p);
    }
    Ok(out)
}

/// `contract_remaining(players, years)`
pub fn contract_remaining<T: AsRef<J>>(players: &[T], years: &J) -> R<Vec<J>> {
    let mut out = Vec::new();
    for p in players {
        let b = bio(p.as_ref())?;
        if lt(b.gd("teamID", &neg1()), &J::Int(0))? || eq_i(b.gd("contStatus", &J::Int(0)), UNSIGNED) || !eq(b.gd("contCurrLen", &J::Int(0)), years) {
            continue;
        }
        out.push(jobj! {"playerId" => b.at("playerId")?.clone(), "contStatus" => b.gd("contStatus", &J::Int(0)).clone(),
            "ufaYear" => record_year(b.gd("ufaYear", &neg1())), "teamID" => b.at("teamID")?.clone(),
            "position" => b.gd("position", &J::Int(0)).clone()});
    }
    sort_by_key(out, |r| Ok(vec![r.g("playerId").clone()]), false)
}

const SENT_FIELDS: [&str; 6] = ["creationYear", "creationMonth", "creationDay", "creationHour", "creationMinute", "creationSecond"];
const SENT_RANGES: [(i64, i64); 6] = [(2000, 9999), (0, 11), (0, 30), (0, 23), (0, 59), (0, 59)];

/// `sent_now()`: now (UTC; month and day from 0)
pub fn sent_now() -> Obj {
    use chrono::{Datelike, Timelike};
    let n = chrono::Utc::now();
    let vals = [n.year() as i64, n.month0() as i64, n.day0() as i64, n.hour() as i64, n.minute() as i64, n.second() as i64];
    SENT_FIELDS.iter().zip(vals).map(|(k, v)| (super::json::Key::from(*k), J::Int(v))).collect()
}

/// The UTC time (seconds) of a mail item's `sent_now` fields, None when they don't name one.
pub fn sent_at(item: &J) -> Option<i64> {
    let mut v = [0i64; 6];
    for (i, k) in SENT_FIELDS.iter().enumerate() {
        v[i] = item.g(k).as_id()?;
    }
    let day = chrono::NaiveDate::from_ymd_opt(v[0] as i32, u32::try_from(v[1] + 1).ok()?, u32::try_from(v[2] + 1).ok()?)?;
    Some(day.and_hms_opt(u32::try_from(v[3]).ok()?, u32::try_from(v[4]).ok()?, u32::try_from(v[5]).ok()?)?.and_utc().timestamp())
}

pub fn sent_time_ok(item: &J) -> bool {
    SENT_FIELDS.iter().zip(SENT_RANGES).all(|(k, (lo, hi))| match item.g(k) {
        J::Int(v) => (lo..=hi).contains(v),
        J::Bool(b) => (lo..=hi).contains(&(*b as i64)),
        _ => false,
    })
}

fn pos_type(p: &J) -> i64 {
    match p.as_id() {
        Some(0) => 0,
        Some(1) | Some(2) => 1,
        Some(3) => 2,
        Some(4) => 3,
        _ => 0,
    }
}

/// `free_agent_kind(b)`: posType, rightSideFlag, restrictedStatus
pub fn free_agent_kind(b: &J) -> Obj {
    let status = b.gd("contStatus", &J::Int(UNSIGNED)).clone();
    let restricted = if [2, 3, 4].iter().any(|s| eq_i(&status, *s)) { status } else { J::Int(UNSIGNED) };
    let pos = b.g("position");
    Obj::from(vec![
        ("posType".into(), J::Int(pos_type(pos))),
        ("rightSideFlag".into(), J::Int(eq_i(pos, RIGHT_WING) as i64)),
        ("restrictedStatus".into(), restricted),
    ])
}

/// `free_agent_record(p, league, rank)`
pub fn free_agent_record(p: &J, league: i64, rank: usize) -> R<J> {
    let b = bio(p)?;
    let asking = max2(b.gd("contCurrVal", &J::Int(0)), &J::Int(MIN_CONTRACT_UNITS))?.clone();
    let age = sub(&J::Int(SEASON_YEAR - GAME_YEAR_BASE), &record_year(b.gd("birthYear", &J::Int(SEASON_YEAR - GAME_YEAR_BASE - 25))))?;
    let ov = overall(p)?;
    let mut rec = jobj! {"playerId" => b.at("playerId")?.clone(), "competitionId" => league, "salary" => asking.clone(),
        "adjTradEval" => 0, "tradeQualityTier" => 0, "tradeAgeTier" => 0, "age" => age, "overallRtg" => ov.clone(),
        "potentialRtg" => ov, "fromZone" => 0, "expectedCash" => asking, "expectedYears" => 1, "entryLevelOnly" => 0,
        "twoWayInterest" => 0, "originalTeamId" => -1, "signedTeamId" => -1, "availableStatus" => 1,
        "seasonCompletionMod" => 0, "qualifyDate" => 0, "responseReviewDate" => 0, "signedDate" => 0,
        "hasNonQualifyingOffer" => 0, "playerRole" => 0, "sortPosition" => rank};
    for (k, v) in free_agent_kind(b) {
        rec.set(&k, v);
    }
    for n in 0..8 {
        rec.set(&format!("importanceFactors{n}"), J::Int(0));
    }
    for n in 0..NHL_TEAM_COUNT {
        rec.set(&format!("playerInterestRank{n}"), J::Int(n));
    }
    for n in 0..NHL_TEAM_COUNT {
        rec.set(&format!("playerInterestInTeam{n}"), J::Int(50));
    }
    Ok(rec)
}

const INJURY_FIELDS: &[&str] = &["imsInjuryStatus", "injurySeverity", "imsInjuryStatusEndDate", "injuryDate", "injuryOrigDays",
    "injurylongterm", "injuryDaysLeft", "injuryDailyMinutes", "injuryEyeLeftEndDate", "injuryEyeRightEndDate",
    "injuryScarEndDate", "injuryScarType"];

pub fn injury_record(b: &J) -> R<J> {
    let zero = J::Int(0);
    let mut rec = jobj! {"playerId" => b.at("playerId")?.clone(), "teamId" => b.gd("teamID", &neg1()).clone(),
        "injuryPlayable" => b.gd("isInjuryPlayable", &zero).clone()};
    for k in INJURY_FIELDS {
        rec.set(k, b.gd(k, &zero).clone());
    }
    Ok(rec)
}

/// `roster_junior_team(b)`: a CHL player's junior club as the roster's club
pub fn roster_junior_team(b: &J) -> R<J> {
    let jt = b.gd("juniorTeam", &neg1()).clone();
    let chl = [9, 10, 11].iter().any(|l| eq_i(b.g("juniorLeague"), *l));
    let in_keys = jt.as_id().is_some_and(|i| (64..124).contains(&i));
    if chl && in_keys { addi(&jt, 90) } else { Ok(jt) }
}

// --- Team Select ---------------------------------------------------------------------------------

/// `round(x)`
fn py_round(x: f64) -> i64 {
    crate::py::round(x)
}

fn mean_overall(ps: &[&J], best: Option<usize>) -> R<f64> {
    let mut vals: Vec<J> = ps.iter().map(|p| overall(p)).collect::<R<_>>()?;
    vals = sort_by_key(vals, |v| Ok(vec![v.clone()]), true)?;
    vals.truncate(best.unwrap_or(usize::MAX));
    if vals.is_empty() {
        return Ok(0.0);
    }
    let mut sum = J::Int(0);
    for v in &vals {
        sum = add(&sum, v)?;
    }
    Ok(f64_of(&sum)? / vals.len() as f64)
}

fn average(ps: &[&J], best: Option<usize>) -> R<i64> {
    if ps.is_empty() {
        return Ok(0);
    }
    Ok(py_round(mean_overall(ps, best)?))
}

fn half_stars(mean: f64) -> i64 {
    py_round((mean - 65.0) / 2.0).clamp(0, 10)
}

/// `round(x, 1)`
fn round1(x: f64) -> f64 {
    // the exact decimal value of x, ties to even, as Python's correctly rounded round()
    let s = format!("{x:.1}");
    s.parse().unwrap_or(x)
}

/// `team_summary`: TemplateTeamMetaInfo's record of a team
pub fn team_summary(t: &J, players: &[&J], affiliate: Option<&J>, affiliate_players: &[&J]) -> R<J> {
    let pos = |p: &J| -> R<J> { Ok(bio(p)?.at("position")?.clone()) };
    let zero = J::Int(0);
    let mut signed = Vec::new();
    let (mut forwards, mut defense, mut goalies) = (Vec::new(), Vec::new(), Vec::new());
    for &p in players {
        if lt(&zero, bio(p)?.gd("contCurrVal", &zero))? {
            signed.push(p);
        }
    }
    for &p in players {
        if lt(&pos(p)?, &J::Int(DEFENSE))? {
            forwards.push(p);
        }
    }
    for &p in players {
        if eq_i(&pos(p)?, DEFENSE) {
            defense.push(p);
        }
    }
    for &p in players {
        if eq_i(&pos(p)?, GOALIE) {
            goalies.push(p);
        }
    }
    let top = by_overall(players.to_vec())?;
    let mut names: Vec<String> = Vec::new();
    for p in top.iter().take(3) {
        let b = bio(p)?;
        let first = match b.at("firstname")? {
            J::Str(s) => s.chars().next().map(String::from).unwrap_or_default(),
            _ => return fail("TypeError: firstname"),
        };
        names.push(format!("{first}. {}", str_of(b.at("lastname")?)));
    }
    names.resize(3, String::new());
    let mut payroll_units = J::Int(0);
    for p in &signed {
        payroll_units = add(&payroll_units, bio(p)?.gd("contCurrVal", &zero))?;
    }
    let payroll = mul_i(&payroll_units, MONEY_UNIT)?;
    let space = max2(&J::Int(0), &sub(&J::Int(SALARY_CAP), &payroll)?)?.clone();
    let mut ages = Vec::new();
    for p in players {
        ages.push(sub(&J::Int(SEASON_YEAR - GAME_YEAR_BASE), &record_year(bio(p)?.at("birthYear")?))?);
    }
    let average_age = if ages.is_empty() {
        J::Float(0.0)
    } else {
        let mut s = J::Int(0);
        for a in &ages {
            s = add(&s, a)?;
        }
        J::Float(round1(f64_of(&s)? / ages.len() as f64))
    };
    fn best<'a>(v: &[&'a J], n: usize) -> R<Vec<&'a J>> {
        let mut s = by_overall(v.to_vec())?;
        s.truncate(n);
        Ok(s)
    }
    let mut lineup = best(&forwards, 12)?;
    lineup.extend(best(&defense, 6)?);
    lineup.extend(best(&goalies, 1)?);
    let af = |k: &str| -> R<J> { Ok(match affiliate { Some(a) => a.at(k)?.clone(), None => J::Null }) };
    Ok(jobj! {
        "teamfullname" => t.at("fullname")?.clone(), "teamshortname" => t.at("cityname")?.clone(),
        "teamabbreviatedname" => t.at("artabbr")?.clone(), "teamname1" => t.at("cityname")?.clone(),
        "teamname2" => t.at("fullname")?.clone(), "teamfirstcolour" => "", "teamsecondcolour" => "",
        "topnameone" => names[0].clone(), "topnametwo" => names[1].clone(), "topnamethree" => names[2].clone(),
        "affiliatename" => if affiliate.is_some() { af("fullname")? } else { J::s("") },
        "leagueId" => t.at("league")?.clone(), "teamId" => t.at("teamId")?.clone(), "assetId" => t.at("artID")?.clone(),
        "ratingOverall" => average(&lineup, None)?,
        "ratingOffense" => half_stars(mean_overall(&forwards, Some(12))?),
        "ratingDefense" => half_stars(mean_overall(&defense, Some(6))?),
        "ratingGoalTending" => half_stars(mean_overall(&goalies, Some(1))?),
        "playersUnderContract" => signed.len(), "salarySpace" => space, "capValue" => payroll,
        "numForwards" => forwards.len(), "numDefense" => defense.len(), "numGoalies" => goalies.len(),
        "affiliateAssetId" => if affiliate.is_some() { af("artID")? } else { J::Int(-1) },
        "affiliateRating" => if affiliate.is_some() { average(affiliate_players, Some(19))? } else { 0 },
        "averageAge" => average_age,
    })
}

// --- bodies ----------------------------------------------------------------------------------------

/// `inflate(data, limit)`: zlib, else raw deflate; Ok(None) past `limit` bytes; Err for data
/// neither can read (zlib.error).
pub fn inflate(data: &[u8], limit: usize) -> Result<Option<Vec<u8>>, String> {
    match inflate_as(data, limit, true) {
        Ok(v) => Ok(v),
        Err(_) => inflate_as(data, limit, false),
    }
}

fn inflate_as(data: &[u8], limit: usize, zlib: bool) -> Result<Option<Vec<u8>>, String> {
    use flate2::{Decompress, FlushDecompress, Status};
    let mut d = Decompress::new(zlib);
    let mut out: Vec<u8> = Vec::new();
    loop {
        // never room for more than limit + 1 bytes: a bomb stops there
        out.reserve_exact((limit + 1 - out.len()).min(1 << 20).max(1));
        let (seen, made) = (d.total_in(), d.total_out());
        let input = &data[(d.total_in() as usize).min(data.len())..];
        let status = d.decompress_vec(input, &mut out, FlushDecompress::None).map_err(|e| e.to_string())?;
        if out.len() > limit {
            return Ok(None);
        }
        if matches!(status, Status::StreamEnd) || (d.total_in() == seen && d.total_out() == made) {
            return Ok(Some(out));
        }
    }
}
/// `own` applied, then COMPACT's zero fields left out
pub fn compact(doc: &J) -> J {
    match doc.as_obj() {
        Some(o) => J::obj(o.iter().filter(|(_, v)| !eq_i(v, 0)).map(|(k, v)| (k.clone(), v.clone())).collect::<Obj>()),
        None => doc.clone(),
    }
}

/// `{k: v for k, v in d.items() if k != skip}`
pub fn without(doc: &J, skip: &str) -> J {
    match doc.as_obj() {
        Some(o) => J::obj(o.iter().filter(|(k, _)| &***k != skip).map(|(k, v)| (k.clone(), v.clone())).collect::<Obj>()),
        None => doc.clone(),
    }
}

pub fn hks<'a>(vals: impl Iterator<Item = &'a J>) -> R<HashSet<HK>> {
    vals.map(hk).collect()
}

impl AsRef<J> for J {
    fn as_ref(&self) -> &J {
        self
    }
}
