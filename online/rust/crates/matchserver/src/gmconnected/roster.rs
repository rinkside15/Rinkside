//! gmc_roster.py: a GM Connected league template from a player's own roster save. It is the
//! official template with every league team's players taken from the roster (lines, dressed
//! players and captains when whole, else made from positions and overalls); team identities stay
//! the official ones. The roster database is read with the data tools' port of gmc_template.py
//! (`rinkside_datatools::gmc_template`); the parts of gmc_template32.py it uses are template32.rs.

use super::json::{self, fail, lt, max2, sort_by_key, sub, Fail, J, R};
use super::overall_fit::Fits;
use super::rules::bio;
use super::template32::{bios, check, exhibition, kind, num, overall, player_record, position, roster_from_rows, roster_of, table, team_salary, Bad};
use rinkside_datatools::gmc_template::{self as gt, Rec, Tab};
use rinkside_datatools::roster_xbox;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::{Path, PathBuf};
use unicode_normalization::UnicodeNormalization;

pub const MAX_ROSTER_FILE: usize = 8 * 1024 * 1024;
/// the zlib-packed roster database, after the 0x2C-byte wrapper and its 4-byte size
const DB_OFFSET: usize = 0x30;
/// A roster database unpacks to a few MB; past this it is refused (Python has no limit).
const MAX_DB: usize = 256 << 20;
const LEAGUE_TEAMS: i64 = 64;
const NHL: i64 = 32;
const NHL_ROSTER: usize = 23;
const GAME_SALARY_CAP: i64 = 71_400_000;
const TABLES: &[&str] = &["exhibitionplayers", "exhibitionplayerbiotable", "exhibitionrostertable", "exhibitionskaterai",
    "exhibitiongoalieai", "exhibitionskaterequipment", "exhibitiongoalieequipment", "exhibitionfreeagents"];
/// What a player's roster entry decides about him; the rest of his record is the league's.
const LOOKS: &[&str] = &["firstname", "lastname", "birthplace", "birthCityState", "intlCountry", "birthYear", "birthMonth",
    "birthDay", "playerArtID", "playerHeadID", "playerAudioID", "playerHasPortrait", "handedness", "height", "weight",
    "position", "jersey", "jerseyorg", "skincolor", "eyecolorcode"];
const RATINGS: &[&str] = &["attributesSkater", "attributesGoalie", "equipmentSkater", "equipmentGoalie"];

pub type Tables = BTreeMap<String, Tab>;

/// Why a roster makes no league: `Roster` is gmc_roster.RosterError (its text is shown to the
/// player, 400), `Fail` any other exception (500).
pub enum Refused {
    Roster(String),
    Fail(Fail),
}

impl From<Fail> for Refused {
    fn from(f: Fail) -> Refused {
        Refused::Fail(f)
    }
}

pub struct Summary {
    pub players: usize,
    pub added: usize,
    pub released: usize,
}

/// The roster tables' descriptions (`META`): beside the binary, else the source tree's tools/content/data.
pub fn meta_path() -> PathBuf {
    const NAME: &str = "nhlng-roster-meta.xml";
    let exe_dir = std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_path_buf)).unwrap_or_default();
    let beside = exe_dir.join(NAME);
    if beside.is_file() {
        return beside;
    }
    let repo = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../../tools/content/data").join(NAME);
    if repo.is_file() {
        return repo;
    }
    beside
}

/// `read_roster`: the tables of a roster save (this build's "RosterFile" or the PS3's "PS3RosterFile").
pub fn read_roster(raw: &[u8], meta: &Path) -> Result<Tables, Refused> {
    if raw.len() > MAX_ROSTER_FILE {
        return Err(Refused::Roster("the file is too big for a roster save".into()));
    }
    roster_xbox::check(raw).map_err(|e| Refused::Roster(e.into()))?;
    let xml = std::fs::read(meta).map_err(|e| Fail(format!("{}: {e}", meta.display())))?;
    let unreadable = |e: String| Refused::Roster(format!("the roster save could not be read ({e})"));
    let db = inflate(raw.get(DB_OFFSET..).unwrap_or_default()).map_err(unreadable)?;
    let tables = gt::load_bytes(&db, &String::from_utf8_lossy(&xml), TABLES).map_err(unreadable)?;
    let missing: Vec<&str> = TABLES[..5].iter().copied().filter(|t| !tables.contains_key(*t)).collect();
    if !missing.is_empty() {
        return Err(Refused::Roster(format!("the roster save has no {}", missing.join(", "))));
    }
    Ok(tables)
}

/// `zlib.decompressobj().decompress(data)`: what a stream gives up to its end (or the data's end).
fn inflate(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut z = flate2::Decompress::new(true);
    let mut out = Vec::with_capacity(data.len() * 4);
    loop {
        if out.len() == out.capacity() {
            out.reserve(out.len().max(1 << 16));
        }
        let (read, wrote) = (z.total_in(), z.total_out());
        let st = z.decompress_vec(&data[read as usize..], &mut out, flate2::FlushDecompress::None).map_err(|e| e.to_string())?;
        if out.len() > MAX_DB {
            return Err(format!("over {} MB unpacked", MAX_DB >> 20));
        }
        if st == flate2::Status::StreamEnd || (z.total_in() == read && z.total_out() == wrote) {
            return Ok(out);
        }
    }
}

fn free_agent(p: &mut J) -> R<()> {
    let b = p.get_mut("bio").filter(|b| b.as_obj().is_some()).ok_or_else(|| Fail("TypeError: bio".into()))?;
    for (k, v) in [("teamID", -1), ("proTeamID", -1), ("contStatus", 0), ("contCurrVal", 0), ("contCurrLen", 0),
        ("contCurr2Way", 0), ("contExVal", 0), ("contExLen", 0), ("contEx2Way", 0)] {
        b.set(k, J::Int(v));
    }
    Ok(())
}

fn bio_mut(p: &mut J) -> R<&mut J> {
    p.get_mut("bio").filter(|b| b.as_obj().is_some()).ok_or_else(|| Fail("TypeError: bio is not a dict".into()))
}

/// `keep_best`: `n` of a team's entries: three goalies at most, then the best overalls.
fn keep_best<'a>(players: &[J], entries: &[(usize, Option<Rec<'a>>)], n: usize) -> R<Vec<(usize, Option<Rec<'a>>)>> {
    let best = sort_by_key(entries.to_vec(), |e| Ok(vec![overall(&players[e.0])?]), true)?;
    let (mut goalies, mut skaters) = (Vec::new(), Vec::new());
    for e in best {
        if position(&players[e.0])? == "G" {
            goalies.push(e);
        } else {
            skaters.push(e);
        }
    }
    goalies.truncate(3);
    skaters.truncate(n - goalies.len());
    goalies.extend(skaters);
    Ok(goalies)
}

/// `relabelled`: copies of a team's players with forwards as defencemen (or the reverse) until made-up
/// lines have 6 and 12, the weakest of the position with players to spare first.
fn relabelled(players: &[&J]) -> R<Vec<J>> {
    let mut out: Vec<J> = players.iter().map(|p| (*p).clone()).collect();
    for (want, spare, pos, need) in [("D", "F", 3, 6), ("F", "D", 1, 12)] {
        let mut have = 0;
        let mut extra = Vec::new();
        for (i, p) in out.iter().enumerate() {
            match kind(p)? {
                k if k == want => have += 1,
                k if k == spare => extra.push(i),
                _ => {}
            }
        }
        let extra = sort_by_key(extra, |i| Ok(vec![overall(&out[*i])?]), false)?;
        for i in extra.into_iter().take((need - have).max(0) as usize) {
            bio_mut(&mut out[i])?.set("position", J::Int(pos));
        }
    }
    Ok(out)
}

// --- which league player a roster player is ----------------------------------------------------

/// `plain(text)`: a name as compared, no accents, case or punctuation ("Jämsen" = "Jamsen", "A.J." = "AJ").
/// `str(text or "")`, NFKD, what has no ASCII form dropped (`encode("ascii", "ignore")`), lower case, `[a-z0-9]`.
fn plain(text: Option<&J>) -> String {
    let text = text.filter(|t| t.truthy()).map(json::str_of).unwrap_or_default();
    text.nfkd().filter(char::is_ascii).map(|c| c.to_ascii_lowercase()).filter(char::is_ascii_alphanumeric).collect()
}

type Name = (String, String);

fn name_of(b: &J) -> Name {
    (plain(b.get("firstname")), plain(b.get("lastname")))
}

static NONE: J = J::Null;

/// `born(a) == born(b)`: birth year, month and day (`.get`: missing is None) equal.
fn same_born(a: &J, b: &J) -> bool {
    ["birthYear", "birthMonth", "birthDay"].iter().all(|k| json::eq(a.get(k).unwrap_or(&NONE), b.get(k).unwrap_or(&NONE)))
}

/// `same_man`: bios of one man, his name or his birth date (renamed in Edit Players) agreeing.
fn same_man(a: &J, b: &J) -> bool {
    name_of(a) == name_of(b) || same_born(a, b)
}

/// gmc_roster.Matcher: the league's player each roster player is (`league`), and the roster's ids of a
/// league player (`roster_ids`). Players are indices in the template's player list (append-only), so
/// `taken` is Python's set of `id(p)`. Names and births are read from the players as they are at each
/// call, as Python does (a taken player's bio has the roster's looks).
struct Matcher {
    /// roster id -> bio (`bio_of`)
    bios: HashMap<i128, J>,
    by_world: HashMap<i128, usize>,
    /// the official template's players of a name, in its order
    by_name: HashMap<Name, Vec<usize>>,
    /// a set in Python: only its size and members are used
    roster_by_name: HashMap<Name, Vec<i128>>,
    taken: HashSet<usize>,
}

impl Matcher {
    fn new(players: &[J], bios: HashMap<i128, J>) -> R<Matcher> {
        let (mut by_world, mut by_name) = (HashMap::new(), HashMap::<Name, Vec<usize>>::new());
        for (i, p) in players.iter().enumerate() {
            let b = bio(p)?;
            if let Some(w) = b.at("worldPlayerID")?.as_id() {
                by_world.entry(w as i128).or_insert(i);
            }
            by_name.entry(name_of(b)).or_default().push(i);
        }
        let mut roster_by_name = HashMap::<Name, Vec<i128>>::new();
        for (w, b) in &bios {
            roster_by_name.entry(name_of(b)).or_default().push(*w);
        }
        Ok(Matcher { bios, by_world, by_name, roster_by_name, taken: HashSet::new() })
    }

    fn league(&self, players: &[J], w: i128) -> R<Option<usize>> {
        let b = &self.bios[&w];
        if let Some(&i) = self.by_world.get(&w) {
            if !self.taken.contains(&i) && same_man(bio(&players[i])?, b) {
                return Ok(Some(i));
            }
        }
        let mut same: Vec<usize> = self.by_name.get(&name_of(b)).into_iter().flatten().copied().filter(|q| !self.taken.contains(q)).collect();
        if same.len() > 1 {
            let mut born = Vec::new();
            for q in same {
                if same_born(bio(&players[q])?, b) {
                    born.push(q);
                }
            }
            same = born;
        }
        Ok(if same.len() == 1 { Some(same[0]) } else { None })
    }

    /// Whether a league player of roster player `w`'s name and birth date went to another roster id.
    fn taken_twin(&self, players: &[J], w: i128) -> R<bool> {
        let b = &self.bios[&w];
        for &q in self.by_name.get(&name_of(b)).into_iter().flatten() {
            if self.taken.contains(&q) && same_born(bio(&players[q])?, b) {
                return Ok(true);
            }
        }
        Ok(false)
    }

    /// The roster's ids of league player `p`: his own when it is him, else those of his name (of his
    /// birth date when there are several).
    fn roster_ids(&self, p: &J) -> R<Vec<i128>> {
        let pb = bio(p)?;
        if let Some(w) = pb.at("worldPlayerID")?.as_id().map(i128::from) {
            if self.bios.get(&w).is_some_and(|b| same_man(pb, b)) {
                return Ok(vec![w]);
            }
        }
        let mut ids = self.roster_by_name.get(&name_of(pb)).cloned().unwrap_or_default();
        if ids.len() > 1 {
            ids.retain(|i| same_born(&self.bios[i], pb));
        }
        Ok(ids)
    }
}

// --- the overlay -------------------------------------------------------------------------------

/// Coachella Valley / Henderson (keys 62 / 63) are roster slots 234 / 235.
pub fn slot_of(key: i64) -> i64 {
    match key {
        62 => 234,
        63 => 235,
        k => k,
    }
}

/// `s.strip("™® ")`
fn strip_marks(s: &str) -> &str {
    s.trim_matches(['™', '®', ' '])
}

/// `str.title()`: a cased letter after a cased one lower case, else upper case.
fn title(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut after_cased = false;
    for c in s.chars() {
        if c.is_lowercase() || c.is_uppercase() {
            if after_cased {
                out.extend(c.to_lowercase());
            } else {
                out.extend(c.to_uppercase());
            }
            after_cased = true;
        } else {
            out.push(c);
            after_cased = false;
        }
    }
    out
}

fn take_list(tpl: &mut J, k: &str) -> R<Vec<J>> {
    match tpl.get_mut(k) {
        Some(J::Arr(a)) => Ok(std::mem::take(&mut **a)),
        Some(_) => fail(format!("TypeError: {k} is not a list")),
        None => fail(format!("KeyError: '{k}'")),
    }
}

/// `overlay(tpl, E)`: a copy of the 32-team template `tpl` with every league team's players from the
/// roster tables `e`, and what it did.
pub fn overlay(official: &J, e: &Tables) -> Result<(J, Summary), Refused> {
    let mut tpl = official.clone();
    let x = exhibition(e)?;
    let mut keyed: Vec<(i128, Rec)> = table(e, "exhibitionrostertable")?.recs().map(|r| Ok((num(&r, "key")?, r))).collect::<R<_>>()?;
    keyed.sort_by_key(|k| k.0);
    let mut rows_of: HashMap<i128, Vec<Rec>> = HashMap::new();
    for (_, r) in keyed {
        rows_of.entry(num(&r, "team")?).or_default().push(r);
    }
    let mut teams_list = take_list(&mut tpl, "teams")?;
    let mut players = take_list(&mut tpl, "players")?;
    let mut teams: HashMap<i64, usize> = HashMap::new();
    for (i, t) in teams_list.iter().enumerate() {
        if let Some(id) = t.at("teamId")?.as_id() {
            teams.insert(id, i);
        }
    }
    let fits = Fits::from_players(&players);
    let mut m = Matcher::new(&players, bios(&x)?)?;
    if players.is_empty() {
        return Err(Fail("ValueError: max() arg is an empty sequence".into()).into());
    }
    let ids: Vec<&J> = players.iter().map(|p| bio(p)?.at("playerId")).collect::<R<_>>()?;
    let mut next_id = json::max_of(ids.into_iter(), J::Null)?.int_like().ok_or_else(|| Fail("TypeError: playerId".into()))? + 1;

    let (mut placed, mut added) = (HashSet::new(), 0usize);
    let mut members: HashMap<i64, Vec<(usize, Option<Rec>)>> = HashMap::new();
    for key in 0..LEAGUE_TEAMS {
        for r in rows_of.get(&(slot_of(key) as i128)).map(Vec::as_slice).unwrap_or_default() {
            let Some(w) = x.world(r)? else { continue };
            if placed.contains(&w) || !x.bio.contains_key(&w) {
                continue; // on two teams' rosters: the first (NHL clubs come first)
            }
            let found = m.league(&players, w)?;
            if found.is_none() && m.taken_twin(&players, w)? {
                placed.insert(w);
                continue; // the same man under a second id: the first row's is him
            }
            if let Some(i) = found {
                bio(&players[i])?.at("playerId")?;
            }
            let Some(rec) = player_record(&x, r, if found.is_some() { 0 } else { next_id as i128 })? else { continue };
            let official = found.map(|i| players[i].clone());
            let i = match found {
                None => {
                    players.push(rec);
                    added += 1;
                    next_id += 1;
                    players.len() - 1
                }
                Some(i) => {
                    let p = &mut players[i];
                    let looks: Vec<(&str, J)> = LOOKS.iter().map(|k| Ok((*k, rec.at("bio")?.at(k)?.clone()))).collect::<R<_>>()?;
                    let pb = bio_mut(p)?;
                    for (k, v) in looks {
                        pb.set(k, v);
                    }
                    for k in RATINGS {
                        p.remove(k);
                    }
                    for k in RATINGS {
                        if let Some(v) = rec.get(k) {
                            p.set(k, v.clone());
                        }
                    }
                    i
                }
            };
            fits.fix_stale(&mut players[i], official.as_ref());
            let b = x.bio[&w];
            let pro = if key < NHL {
                key
            } else {
                let pro = num(&b, "proteam")?;
                if (0..NHL as i128).contains(&pro) { pro as i64 } else { -1 }
            };
            let pb = bio_mut(&mut players[i])?;
            pb.set("teamID", J::Int(key));
            pb.set("proTeamID", J::Int(pro));
            let cont = max2(pb.at("contStatus")?, &J::Int(0))?.clone();
            pb.set("contStatus", cont);
            placed.insert(w);
            m.taken.insert(i);
            members.entry(key).or_default().push((i, Some(*r)));
        }
    }

    // A league team's player the roster put on no league team: a free agent when the roster released
    // him (its free agents) or has him no more; else (a junior or European club, no roster row) he
    // stays where the official league has him.
    let mut free = HashSet::new();
    if let Some(t) = e.get("exhibitionfreeagents") {
        for f in t.recs() {
            if let Some(p) = x.players.get(&num(&f, "playerindex")?) {
                free.insert(num(p, "playerid")?);
            }
        }
    }
    let mut released = 0usize;
    for i in 0..players.len() {
        let key = bio(&players[i])?.at("teamID")?.clone();
        if !lt(&key, &J::Int(0))? && lt(&key, &J::Int(LEAGUE_TEAMS))? && !m.taken.contains(&i) {
            let ids = m.roster_ids(&players[i])?;
            if ids.is_empty() || ids.iter().any(|w| free.contains(w)) {
                free_agent(&mut players[i])?;
                released += 1;
            } else if let Some(k) = key.as_id() {
                members.entry(k).or_default().push((i, None));
            }
        }
    }

    // `teams[key]`, a dict
    let team_of = |teams_list: &[J], key: i64| -> R<usize> {
        let i = *teams.get(&key).ok_or_else(|| Fail(format!("KeyError: {key}")))?;
        teams_list[i].as_obj().ok_or_else(|| Fail("AttributeError: a team is not a dict".into()))?;
        Ok(i)
    };
    for key in 0..NHL {
        // 23 on an NHL roster: the rest to the farm club, the weakest first
        let mine = members.get(&key).cloned().unwrap_or_default();
        if mine.len() <= NHL_ROSTER {
            continue;
        }
        let keep = keep_best(&players, &mine, NHL_ROSTER)?;
        let kept: HashSet<usize> = keep.iter().map(|e| e.0).collect();
        let farm = teams_list[team_of(&teams_list, key)?].gd("ahlAffiliate", &J::Int(-1)).clone();
        for (i, r) in mine {
            if kept.contains(&i) {
                continue;
            }
            if !lt(&farm, &J::Int(0))? && lt(&farm, &J::Int(LEAGUE_TEAMS))? {
                bio_mut(&mut players[i])?.set("teamID", farm.clone());
                if let Some(f) = farm.as_id() {
                    members.entry(f).or_default().push((i, r));
                }
            } else {
                free_agent(&mut players[i])?;
            }
        }
        members.insert(key, keep);
    }

    let mut problems = Vec::new();
    for key in 0..LEAGUE_TEAMS {
        let mut mine = members.remove(&key).unwrap_or_default();
        if mine.len() > gt::ROSTER_SIZE {
            let keep = keep_best(&players, &mine, gt::ROSTER_SIZE)?;
            let kept: HashSet<usize> = keep.iter().map(|e| e.0).collect();
            for (i, _) in &mine {
                if !kept.contains(i) {
                    free_agent(&mut players[*i])?;
                    released += 1;
                }
            }
            mine = keep;
        }
        let mut goalies = 0;
        for (i, _) in &mine {
            goalies += (position(&players[*i])? == "G") as usize;
        }
        let skaters = mine.len() - goalies;
        let t = team_of(&teams_list, key)?;
        if goalies < 2 || skaters < 18 {
            let name = match teams_list[t].get("fullname") {
                None => key.to_string(),
                Some(J::Str(s)) => (**s).clone(),
                Some(_) => return Err(Fail("AttributeError: strip".into()).into()),
            };
            problems.push(format!("{} has {goalies} goalies and {skaters} skaters (needs 2 and 18)", title(strip_marks(&name))));
            continue;
        }
        let rows: Vec<Rec> = mine.iter().filter_map(|e| e.1).collect();
        let roster = {
            let refs: Vec<&J> = mine.iter().map(|e| &players[e.0]).collect();
            match roster_from_rows(key, &rows, &refs, &x) {
                Ok(r) => r,
                // made-up lines (the roster's were not whole) need 6 defencemen and 12 forwards
                Err(Bad::Index) => {
                    let copies = relabelled(&refs)?;
                    roster_of(key, &copies.iter().collect::<Vec<_>>(), None, None).map_err(Fail::from)?
                }
                Err(Bad::Fail(f)) => return Err(f.into()),
            }
        };
        match &mut teams_list[t] {
            J::Obj(o) => o.set("roster", roster),
            _ => return Err(Fail("TypeError: a team is not a dict".into()).into()),
        }
    }
    if !problems.is_empty() {
        return Err(Refused::Roster(problems.join("; ")));
    }
    let placed_n = placed.len();
    tpl.set("teams", J::arr(teams_list));
    tpl.set("players", J::arr(players));

    let mut gmdata = take_list(&mut tpl, "gmdata")?;
    for g in gmdata.iter_mut() {
        let salary = team_salary(&tpl, g.at("teamId")?)?;
        let space = sub(&J::Int(GAME_SALARY_CAP), &salary)?;
        match g {
            J::Obj(o) => {
                o.set("salary", salary);
                o.set("salarySpace", space);
            }
            _ => return Err(Fail("TypeError: gmdata is not a dict".into()).into()),
        }
    }
    tpl.set("gmdata", J::arr(gmdata));
    let problems = check(&tpl)?;
    if !problems.is_empty() {
        let first: Vec<&str> = problems.iter().take(3).map(String::as_str).collect();
        return Err(Refused::Roster(format!("the league could not be made: {}", first.join("; "))));
    }
    Ok((tpl, Summary { players: placed_n, added, released }))
}

#[cfg(test)]
#[path = "roster_tests.rs"]
mod tests;
