//! GM Connected custom rosters (tools/matchserver/gmc_custom.py, gmc_roster.py and /api/gmc/roster):
//! a player uploads a roster save, and the leagues he creates (and his Team Select) start from the
//! official template with that roster's players. The inputs are test_gmc_roster.py's: its 64-team
//! template (`league`) and roster tables (`roster`), written here as a PS3 roster save with the
//! roster tables' descriptions of tools/data/nhlng-roster-meta.xml, and tools/data/player_gear.SYS-DATA,
//! a real roster save. What the overlay made is read from the league database
//! (gmc_custom_rosters.template, gzip JSON), an on-disk format both implementations share.

use super::gmc::{arr, int, Gm, P};
use crate::check::{Check, Ctx};
use crate::util::{repo_root, Fail, R};
use crate::{ensure, eq};
use serde_json::{json, Map, Value};
use std::collections::{BTreeMap, BTreeSet};
use std::io::{Read, Write};

macro_rules! t {
    ($($name:literal),+) => { &[$(concat!("test_gmc_roster.", $name)),+] };
}

pub fn checks() -> Vec<Check> {
    vec![
        Check { name: "gmc.custom_roster_api", run: api,
                covers: t!("RosterApiTest.test_upload_show_and_remove", "ReadRosterTest.test_other_files_are_refused",
                           "ReadRosterTest.test_a_ps3_roster_save_reads") },
        Check { name: "gmc.custom_roster_off_and_limits", run: off_and_limits, covers: &[] },
        Check { name: "gmc.custom_roster_overlay", run: overlay,
                covers: t!("OverlayTest.test_the_official_roster_changes_nothing",
                           "OverlayTest.test_a_fantasy_draft_moves_players_with_their_rights",
                           "OverlayTest.test_made_players_join_with_new_ids",
                           "OverlayTest.test_released_players_become_free_agents_and_others_stay",
                           "OverlayTest.test_an_nhl_team_keeps_23_and_sends_the_rest_down",
                           "OverlayTest.test_a_team_without_two_goalies_is_refused",
                           "OverlayTest.test_short_positions_play_out_of_position",
                           "CustomLeagueTest.test_a_roster_that_cannot_make_a_league_is_not_kept") },
        Check { name: "gmc.custom_roster_leagues", run: leagues,
                covers: t!("CustomLeagueTest.test_the_commissioners_roster_makes_his_leagues") },
        Check { name: "gmc.custom_roster_mixed", run: mixed, covers: &[] },
    ]
}

// --- test_gmc_roster.py's league and roster ---------------------------------------------------

const GOALIE: i64 = 4;
const DEFENCE: i64 = 3;
const LEAGUE_TEAMS: i64 = 64;

/// 23 a team: 3 goalies, 7 defencemen, 13 forwards.
fn shape() -> Vec<i64> {
    let mut s = vec![GOALIE; 3];
    s.extend([DEFENCE; 7]);
    for _ in 0..4 {
        s.extend([0, 1, 2]);
    }
    s.push(0);
    s
}

fn world_id(key: i64, n: i64) -> i64 {
    1000 + key * 40 + n
}

/// Coachella Valley / Henderson (keys 62 / 63) are roster slots 234 / 235.
fn slot_of(key: i64) -> i64 {
    match key {
        62 => 234,
        63 => 235,
        k => k,
    }
}

/// The official template: 64 teams of 23 (world id = league player id), with what Team Select's summaries
/// read (city, abbreviation, art, league, birth year). The schedule is any with 84 games for each of the
/// 32 NHL teams (gmc_template32.check), here 42 at home against the next 42.
fn league() -> Value {
    let (mut teams, mut players) = (Vec::new(), Vec::new());
    for key in 0..LEAGUE_TEAMS {
        let mut ids: Vec<i64> = (0..23).map(|n| world_id(key, n)).collect();
        ids.extend([-1; 17]);
        teams.push(json!({"teamId": key, "fullname": format!("TEAM {key}"), "cityname": format!("CITY {key}"),
                          "artabbr": format!("T{key}"), "artID": key, "league": if key < 32 { 0 } else { 1 },
                          "ahlAffiliate": if key < 32 { 32 + key } else { -1 },
                          "roster": {"numPlayers": 23, "teamId": key, "playerID": ids}}));
        for (n, pos) in shape().into_iter().enumerate() {
            let id = world_id(key, n as i64);
            let bio = json!({"playerId": id, "worldPlayerID": id, "teamID": key, "proTeamID": if key < 32 { key } else { -1 },
                "position": pos, "jersey": n, "contCurrVal": 100, "contStatus": 0, "birthYear": 100, "firstname": "P", "lastname": format!("N{id}"),
                "contCurrLen": 0, "contCurr2Way": 0, "contExVal": 0, "contExLen": 0, "contEx2Way": 0});
            players.push(if pos == GOALIE { json!({"bio": bio, "attributesGoalie": {"g_overall": 60}}) }
                         else { json!({"bio": bio, "attributesSkater": {"p_overall": 60}}) });
        }
    }
    let schedule: Vec<Value> = (0..32).flat_map(|home| (1..=42).map(move |k| json!({"league": 0, "homeTeamId": home,
        "awayTeamId": (home + k) % 32, "month": 9, "day": 0, "round": 0}))).collect();
    let nhl = |extra: fn(i64) -> Value| (0..32).map(extra).collect::<Vec<_>>();
    json!({"teams": teams, "players": players, "schedule": schedule, "nhlTeams": 32,
           "gmdata": nhl(|k| json!({"teamId": k, "salary": 0, "salarySpace": 0})),
           "staff": nhl(|k| json!({"teamId": k})), "strategies": nhl(|k| json!({"teamId": k})), "draftpicks": []})
}

/// league() for the real roster save: its world ids mostly name other players there; team 41's last
/// one becomes world id 1, a skater of the save on no league club, so the club keeps 18 skaters.
fn real_league() -> Value {
    let mut tpl = league();
    for p in tpl["players"].as_array_mut().unwrap() {
        if p["bio"]["worldPlayerID"] == json!(world_id(41, 22)) {
            p["bio"]["worldPlayerID"] = json!(1);
        }
    }
    tpl
}

/// test_gmc_roster.roster: the tables of league() with every player on his team (`changes`: world id ->
/// team key), plus `extra` (world id, key, position, overall) the league has not, and `free` in its free agents.
fn roster(changes: &[(i64, i64)], extra: &[(i64, i64, i64, i64)], free: &[i64]) -> Vec<(&'static str, Vec<Value>)> {
    let mut t: BTreeMap<&'static str, Vec<Value>> = ["exhibitionplayers", "exhibitionplayerbiotable", "exhibitionskaterai",
        "exhibitiongoalieai", "exhibitionskaterequipment", "exhibitiongoalieequipment", "exhibitionrostertable",
        "exhibitionfreeagents"].into_iter().map(|n| (n, Vec::new())).collect();
    let mut entries: Vec<(i64, i64, i64, i64)> = (0..LEAGUE_TEAMS)
        .flat_map(|k| shape().into_iter().enumerate().map(move |(n, pos)| (world_id(k, n as i64), k, pos, 60))).collect();
    entries.extend_from_slice(extra);
    for (w, key, pos, ovr) in entries {
        let slot = slot_of(changes.iter().find(|c| c.0 == w).map_or(key, |c| c.1));
        t.get_mut("exhibitionplayers").unwrap().push(json!({"index": w, "playerid": w, "table": (pos == GOALIE) as i64}));
        t.get_mut("exhibitionplayerbiotable").unwrap().push(json!({"game_id": w, "position": pos, "firstname": "P",
            "lastname": format!("R{w}"), "team": slot, "proteam": if slot < 32 { slot } else { -1 }, "draftteam": -1, "jersey": w % 99}));
        t.get_mut(if pos == GOALIE { "exhibitiongoalieai" } else { "exhibitionskaterai" }).unwrap()
            .push(json!({"game_id": w, "c_overall": ovr}));
        if free.contains(&w) {
            t.get_mut("exhibitionfreeagents").unwrap().push(json!({"playerindex": w}));
        } else {
            let rows = t.get_mut("exhibitionrostertable").unwrap();
            let key = rows.len();
            rows.push(json!({"key": key, "team": slot, "playerindex": w, "rosterstatus": 1}));
        }
    }
    t.into_iter().collect()
}

// --- a roster save from tables -----------------------------------------------------------------

/// The roster tables' descriptions: (table name, shortname, [(field name, shortname, rangelow)]).
fn meta() -> R<Vec<(String, String, Vec<(String, String, i64)>)>> {
    let xml = std::fs::read_to_string(repo_root().join("tools/data/nhlng-roster-meta.xml"))?;
    let attr = |line: &str, name: &str| -> String {
        let pat = format!(" {name}=\"");
        line.find(&pat).map(|at| {
            let rest = &line[at + pat.len()..];
            rest[..rest.find('"').unwrap_or(0)].to_string()
        }).unwrap_or_default()
    };
    let mut out: Vec<(String, String, Vec<(String, String, i64)>)> = Vec::new();
    for line in xml.lines() {
        if line.trim_start().starts_with("<table ") {
            out.push((attr(line, "name"), attr(line, "shortname"), Vec::new()));
        } else if line.trim_start().starts_with("<field ") {
            let low = attr(line, "rangelow").parse().unwrap_or(0);
            out.last_mut().ok_or("field before a table")?.2.push((attr(line, "name"), attr(line, "shortname"), low));
        }
    }
    Ok(out)
}

const STR_BYTES: usize = 32;

/// A table as the game's database keeps it (tools/gmc_template.py Table): every field of its
/// description, a text one (any row gives a string) STR_BYTES bytes, a number 32 bits (value - rangelow).
fn table(fields: &[(String, String, i64)], rows: &[Value]) -> Vec<u8> {
    let texts: BTreeSet<&str> = fields.iter().filter(|f| rows.iter().any(|r| r[&f.0].is_string())).map(|f| f.0.as_str()).collect();
    let width = |f: &(String, String, i64)| if texts.contains(f.0.as_str()) { STR_BYTES } else { 4 };
    let rec_len: usize = fields.iter().map(width).sum();
    let mut out = vec![0u8; 0x28];
    out[8..12].copy_from_slice(&(rec_len as u32).to_be_bytes());
    out[0x14..0x16].copy_from_slice(&(rows.len() as u16).to_be_bytes());
    out[0x16..0x18].copy_from_slice(&(rows.len() as u16).to_be_bytes());
    out[0x1C] = fields.len() as u8;
    let mut bit = 0usize;
    for f in fields {
        let w = width(f);
        let kind: u32 = if w == STR_BYTES { 0 } else { 2 };
        out.extend(kind.to_be_bytes());
        out.extend((bit as u32).to_be_bytes());
        out.extend(f.1.as_bytes());
        out.extend(((w * 8) as u32).to_be_bytes());
        bit += w * 8;
    }
    for r in rows {
        for f in fields {
            if width(f) == STR_BYTES {
                let mut s = r[&f.0].as_str().unwrap_or("").as_bytes().to_vec();
                s.resize(STR_BYTES, 0);
                out.extend(s);
            } else {
                out.extend(((r[&f.0].as_i64().unwrap_or(0) - f.2) as u32).to_be_bytes());
            }
        }
    }
    out
}

fn crc32_bzip2(data: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for &b in data {
        crc ^= (b as u32) << 24;
        for _ in 0..8 {
            crc = if crc & 0x8000_0000 != 0 { (crc << 1) ^ 0x04C1_1DB7 } else { crc << 1 };
        }
    }
    crc ^ 0xFFFF_FFFF
}

/// A PS3 roster save (tools/roster_xbox.py check): the magic, the file CRC at 0x10, the section's length
/// and CRC at 0x24, then the database's length and the zlib-packed database (tools/matchserver/gmc_roster.py).
fn roster_save(tables: &[(&str, Vec<Value>)]) -> R<Vec<u8>> {
    let meta = meta()?;
    let mut blobs: Vec<(String, Vec<u8>)> = Vec::new();
    for (name, rows) in tables {
        let (_, short, fields) = meta.iter().find(|t| t.0 == *name).ok_or_else(|| Fail(format!("no table {name} in the meta")))?;
        blobs.push((short.clone(), table(fields, rows)));
    }
    let mut db = vec![0u8; 0x18];
    db[..2].copy_from_slice(b"DB");
    db[0x10..0x14].copy_from_slice(&(blobs.len() as u32).to_be_bytes());
    let mut off = 0u32;
    for (short, b) in &blobs {
        db.extend(short.as_bytes());
        db.extend(off.to_be_bytes());
        off += b.len() as u32;
    }
    for (_, b) in &blobs {
        db.extend(b);
    }
    let size = db.len() as u32;
    db[8..12].copy_from_slice(&size.to_be_bytes());
    let mut z = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::default());
    z.write_all(&db)?;
    let mut raw = b"PS3RosterFile".to_vec();
    raw.resize(0x2C, 0);
    raw.extend(size.to_be_bytes());
    raw.extend(z.finish()?);
    let section = (raw.len() - 0x2C) as u32;
    raw[0x24..0x28].copy_from_slice(&section.to_be_bytes());
    let crc = crc32_bzip2(&raw[0x2C..]);
    raw[0x28..0x2C].copy_from_slice(&crc.to_be_bytes());
    let mut h = flate2::Crc::new();
    h.update(&raw[0x1C..]);
    raw[0x10..0x14].copy_from_slice(&h.sum().to_be_bytes());
    Ok(raw)
}

fn real_save() -> R<Vec<u8>> {
    Ok(std::fs::read(repo_root().join("tools/data/player_gear.SYS-DATA"))?)
}

// --- helpers -----------------------------------------------------------------------------------

fn gm(c: &Ctx, tpl: &Value) -> R<Gm> {
    let g = Gm::start(c, tpl)?;
    g.gmc32.set(true);
    Ok(g)
}

/// /api/gmc/roster as `p`: (status, answer).
fn call(g: &Gm, p: &P, method: &str, query: &str, body: &[u8]) -> R<(u16, Value)> {
    let auth = format!("Bearer {}", p.token);
    let r = g.s.raw(method, &format!("/api/gmc/roster{query}"), &[("Authorization", &auth)], body)?;
    Ok((r.status, r.json()))
}

fn upload(g: &Gm, p: &P, query: &str, raw: &[u8]) -> R<(u16, Value)> {
    call(g, p, "POST", query, raw)
}

/// The stored custom template of `p` (None without one): parsed, its row's name and summary, its JSON text.
fn stored(g: &Gm, p: &P) -> R<Option<(Value, String, String, String)>> {
    let db = g.db()?;
    let row = db.query_row("SELECT template, name, summary FROM gmc_custom_rosters WHERE persona = ?", [p.x as i64],
                           |r| Ok((r.get::<_, Vec<u8>>(0)?, r.get::<_, String>(1)?, r.get::<_, String>(2)?)));
    let (blob, name, summary) = match row {
        Ok(r) => r,
        Err(rusqlite::Error::QueryReturnedNoRows) => return Ok(None),
        Err(e) => return Err(e.into()),
    };
    let mut text = Vec::new();
    flate2::read::GzDecoder::new(&blob[..]).read_to_end(&mut text)?;
    let text = String::from_utf8(text).map_err(|_| "the template is not UTF-8")?;
    Ok(Some((serde_json::from_str(&text)?, name, summary, text)))
}

fn by_world(tpl: &Value) -> BTreeMap<i64, Value> {
    arr(&tpl["players"]).into_iter().map(|p| (int(&p["bio"]["worldPlayerID"]), p)).collect()
}

fn rostered(tpl: &Value, key: i64) -> BTreeSet<i64> {
    let team = arr(&tpl["teams"]).into_iter().find(|t| int(&t["teamId"]) == key).unwrap_or(Value::Null);
    arr(&team["roster"]["playerID"]).iter().map(int).filter(|i| *i >= 0).collect()
}

fn on_team(tpl: &Value, key: i64) -> usize {
    arr(&tpl["players"]).iter().filter(|p| int(&p["bio"]["teamID"]) == key).count()
}

/// The `roster` answer without its upload time (checked apart).
fn summary(v: &Value) -> Value {
    let mut m: Map<String, Value> = v["roster"].as_object().cloned().unwrap_or_default();
    m.remove("uploaded");
    Value::Object(m)
}

/// A league's player record of world id `w`: its team.
fn team_in(g: &Gm, league: i64, w: i64) -> R<i64> {
    let players = g.docs(league, "players")?;
    players.values().find(|p| int(&p["bio"]["worldPlayerID"]) == w).map(|p| int(&p["bio"]["teamID"]))
        .ok_or_else(|| Fail(format!("league {league}: no player {w}")))
}

// --- the checks --------------------------------------------------------------------------------

fn api(c: &Ctx) -> R {
    let g = gm(c, &league())?;
    let u = g.user("user_1")?;
    eq!(g.s.raw("GET", "/api/gmc/roster", &[], b"")?.status, 401);
    eq!(call(&g, &u, "GET", "", b"")?, (200, json!({"roster": null})));
    // Files that are no roster save: the reason, shown to the player.
    eq!(upload(&g, &u, "?name=junk", b"not a roster")?,
        (400, json!({"error": "not a roster save (no RosterFile / PS3RosterFile magic)"})));
    let mut damaged = b"RosterFile".to_vec();
    damaged.resize(110, 0);
    eq!(upload(&g, &u, "", &damaged)?, (400, json!({"error": "file CRC mismatch: the roster save is damaged"})));
    // A real roster save is read; against this template one club is short (it has 19 players there).
    eq!(upload(&g, &u, "?name=real", &real_save()?)?,
        (400, json!({"error": "Team 41 has 2 goalies and 17 skaters (needs 2 and 18)"})));
    eq!(call(&g, &u, "GET", "", b"")?, (200, json!({"roster": null})), "a refused file is not kept");
    // Over 8 MB: refused before it is read.
    let (st, _) = upload(&g, &u, "", &vec![0u8; (8 << 20) + 1])?;
    eq!(st, 413);

    let save = roster_save(&roster(&[(world_id(0, 3), 1)], &[], &[]))?;
    let before = crate::util::now_unix();
    let (st, v) = upload(&g, &u, "?name=Draft%201", &save)?;
    eq!(st, 200, "{v}");
    eq!(summary(&v), json!({"players": 1472, "added": 0, "released": 0, "name": "Draft 1"}));
    let at = v["roster"]["uploaded"].as_f64().unwrap_or(0.0);
    ensure!(v["roster"]["uploaded"].is_f64() && at >= before - 1.0 && at <= crate::util::now_unix() + 1.0, "{v}");
    eq!(call(&g, &u, "GET", "", b"")?, (200, v.clone()));
    let (_, name, summary_text, _) = stored(&g, &u)?.ok_or("no stored roster")?;
    eq!((name, summary_text), ("Draft 1".to_string(), r#"{"players": 1472, "added": 0, "released": 0}"#.to_string()));
    // A name is trimmed to 64; none (or only spaces) is "Custom roster". A new upload replaces the old one.
    let long = "x".repeat(70);
    eq!(summary(&upload(&g, &u, &format!("?name=%20{long}%20"), &save)?.1)["name"], json!("x".repeat(64)));
    eq!(summary(&upload(&g, &u, "?name=%20%20", &save)?.1)["name"], json!("Custom roster"));
    eq!(summary(&upload(&g, &u, "", &save)?.1)["name"], json!("Custom roster"));
    eq!(call(&g, &u, "DELETE", "", b"")?, (200, json!({})));
    eq!(call(&g, &u, "GET", "", b"")?, (200, json!({"roster": null})));
    eq!(call(&g, &u, "DELETE", "", b"")?, (200, json!({})), "removing none is fine");
    Ok(())
}

fn off_and_limits(c: &Ctx) -> R {
    // Without GM Connected: 404, after the body is read (an oversized one is still 413).
    let s = c.server()?;
    let token = s.register("user_2")?;
    let auth = format!("Bearer {token}");
    for method in ["GET", "POST", "DELETE"] {
        let r = s.raw(method, "/api/gmc/roster", &[("Authorization", &auth)], if method == "POST" { b"x" } else { b"" })?;
        eq!((r.status, r.json()), (404, json!({"error": "GM Connected is off on this server"})), "{method}");
    }
    eq!(s.raw("POST", "/api/gmc/roster", &[("Authorization", &auth)], &vec![0u8; (8 << 20) + 1])?.status, 413);
    drop(s);

    // Ten uploads an hour per account, refused ones too; reading and removing are not counted.
    let g = gm(c, &league())?;
    let (a, b) = (g.user("user_3")?, g.user("user_4")?);
    for n in 0..10 {
        eq!(upload(&g, &a, "", b"junk")?.0, 400, "upload {n}");
    }
    let (st, v) = upload(&g, &a, "", b"junk")?;
    eq!(st, 429);
    ensure!(v["error"].as_str().is_some_and(|e| e.starts_with("too many attempts")), "{v}");
    eq!(call(&g, &a, "GET", "", b"")?.0, 200);
    eq!(call(&g, &a, "DELETE", "", b"")?.0, 200);
    eq!(upload(&g, &b, "", b"junk")?.0, 400, "another account has its own ten");
    Ok(())
}

fn overlay(c: &Ctx) -> R {
    let g = gm(c, &league())?;
    let users: Vec<P> = (0..2).map(|n| g.user(&format!("user_{}", 10 + n))).collect::<R<_>>()?;
    let official = league();
    let mut n = 0;
    // Each account takes ten uploads an hour.
    let mut up = |tables: Vec<(&'static str, Vec<Value>)>| -> R<(u16, Value, Option<Value>)> {
        let p = &users[n / 10];
        n += 1;
        let (st, v) = upload(&g, p, "?name=t", &roster_save(&tables)?)?;
        Ok((st, v, stored(&g, p)?.map(|s| s.0)))
    };

    // The official roster changes nothing.
    let (st, v, out) = up(roster(&[], &[], &[]))?;
    eq!((st, summary(&v)), (200, json!({"players": 1472, "added": 0, "released": 0, "name": "t"})));
    let out = out.ok_or("not stored")?;
    let teams = |t: &Value| by_world(t).into_iter().map(|(w, p)| (w, int(&p["bio"]["teamID"]))).collect::<BTreeMap<_, _>>();
    eq!(teams(&out), teams(&official));

    // A fantasy draft: players move with their rights and keep their league contracts.
    let (a, b) = (world_id(0, 3), world_id(1, 3));
    let (st, _, out) = up(roster(&[(a, 1), (b, 0)], &[], &[]))?;
    eq!(st, 200);
    let out = out.ok_or("not stored")?;
    let p = by_world(&out);
    eq!((int(&p[&a]["bio"]["teamID"]), int(&p[&a]["bio"]["proTeamID"])), (1, 1));
    eq!((int(&p[&b]["bio"]["teamID"]), int(&p[&b]["bio"]["proTeamID"])), (0, 0));
    let pid = int(&p[&a]["bio"]["playerId"]);
    ensure!(rostered(&out, 1).contains(&pid) && !rostered(&out, 0).contains(&pid));
    eq!((p[&a]["bio"]["contCurrVal"].clone(), p[&a]["bio"]["lastname"].clone()), (json!(100), json!(format!("R{a}"))));

    // A player made in the roster joins with a new id.
    let made = 99000;
    let (st, v, out) = up(roster(&[], &[(made, 2, 0, 75)], &[]))?;
    eq!((st, v["roster"]["added"].clone()), (200, json!(1)));
    let out = out.ok_or("not stored")?;
    let p = &by_world(&out)[&made];
    eq!(int(&p["bio"]["teamID"]), 2);
    let ids: BTreeSet<i64> = by_world(&official).values().map(|q| int(&q["bio"]["playerId"])).collect();
    ensure!(!ids.contains(&int(&p["bio"]["playerId"])), "{}", p["bio"]["playerId"]);
    eq!(p["attributesSkater"]["p_overall"], json!(75));

    // Released: a free agent with no deal; on a club outside the league: stays where the league has him.
    let (gone, abroad) = (world_id(4, 5), world_id(5, 5));
    let (st, v, out) = up(roster(&[(abroad, 100)], &[], &[gone]))?;
    eq!((st, v["roster"]["released"].clone()), (200, json!(1)));
    let out = out.ok_or("not stored")?;
    let p = by_world(&out);
    eq!((int(&p[&gone]["bio"]["teamID"]), int(&p[&gone]["bio"]["contCurrVal"])), (-1, 0));
    eq!(int(&p[&abroad]["bio"]["teamID"]), 5);
    ensure!(rostered(&out, 5).contains(&int(&p[&abroad]["bio"]["playerId"])));

    // An NHL team keeps 23 and sends the rest to its farm club.
    let movers: Vec<(i64, i64)> = (10..12).map(|n| (world_id(40, n), 3)).collect();
    let (st, _, out) = up(roster(&movers, &[], &[]))?;
    eq!(st, 200);
    let out = out.ok_or("not stored")?;
    eq!((on_team(&out, 3), on_team(&out, 35)), (23, 25));

    // Short of defencemen: forwards play there (the league still checks out).
    let defence: Vec<(i64, i64)> = (3..7).map(|n| (world_id(9, n), 41)).collect();
    let extra: Vec<(i64, i64, i64, i64)> = (0..4).map(|n| (99100 + n, 9, 0, 50)).collect();
    eq!(up(roster(&defence, &extra, &[]))?.0, 200);

    // A team without two goalies: refused with the reason, and the roster before it is kept.
    let kept = stored(&g, &users[0])?.map(|s| s.0);
    let goalies: Vec<(i64, i64)> = (0..3).map(|n| (world_id(7, n), 8)).collect();
    let (st, v, out) = up(roster(&goalies, &[], &[]))?;
    eq!((st, v), (400, json!({"error": "Team 7 has 0 goalies and 20 skaters (needs 2 and 18)"})));
    eq!(out, kept);
    Ok(())
}

fn leagues(c: &Ctx) -> R {
    let g = gm(c, &league())?;
    let (me, other) = (g.user("user_5")?, g.user("user_6")?);
    let moved = world_id(0, 3);
    eq!(upload(&g, &me, "?name=My%20draft.ros", &roster_save(&roster(&[(moved, 1)], &[], &[]))?)?.0, 200);
    let mine = g.create(&me, "Draft league", 1)?;
    let theirs = g.create(&other, "Plain league", 1)?;
    eq!((team_in(&g, mine, moved)?, team_in(&g, theirs, moved)?), (1, 0));
    // A custom league's rights are its roster's: the official template's one-time repair is marked done.
    let fixed = |l: i64| g.count("SELECT COUNT(*) FROM gmc_fixes WHERE league = ? AND name = 'ahlrights'", l);
    eq!((fixed(mine)?, fixed(theirs)?), (1, 0));
    // Team Select before a league exists shows the player's own roster.
    let world_ids = |p: &P| -> R<BTreeSet<i64>> {
        Ok(arr(&g.as_(p, "protected/competition/0/team/1/players", None)?["players"]).iter()
            .map(|x| int(&x["bio"]["worldPlayerID"])).collect())
    };
    ensure!(world_ids(&me)?.contains(&moved) && !world_ids(&other)?.contains(&moved));
    let meta = |p: &P| g.as_(p, "protected/global/TemplateTeamMetaInfo", None);
    let (m_me, m_other) = (meta(&me)?, meta(&other)?);
    ensure!(m_me != m_other, "Team Select's team summaries are the custom roster's");
    let team_info = |p: &P| g.as_(p, "protected/competition/0/team/info", Some(json!({"listTeamId": [1]})));
    eq!(team_info(&me)?, team_info(&other)?, "team identities stay the official ones");
    // Removed: the next league is official again; the one made before keeps its players.
    eq!(call(&g, &me, "DELETE", "", b"")?.0, 200);
    let again = g.create(&me, "Back to official", 1)?;
    eq!((team_in(&g, again, moved)?, team_in(&g, mine, moved)?), (0, 1));
    eq!(meta(&me)?, m_other);
    // A renamed player: the league service knows him by the name he signed up with (#254), so his roster is
    // kept under that one too.
    let renamed = g.user("user_7")?;
    eq!(g.s.post_t("/api/account/username", json!({"username": "user_8"}), &renamed.token)?.0, 200);
    eq!(upload(&g, &renamed, "", &roster_save(&roster(&[(moved, 1)], &[], &[]))?)?.0, 200);
    let his = g.create(&renamed, "Renamed league", 1)?;
    eq!(team_in(&g, his, moved)?, 1, "a renamed player's league starts from his custom roster");
    Ok(())
}

/// Production swaps one implementation for the other: a custom roster one stored is the other's,
/// and both make the same template (the same JSON) and the same refusals of one file.
fn mixed(c: &Ctx) -> R {
    let other = c.other()?.clone();
    let mut g = gm(c, &real_league())?;
    let (u, v) = (g.user("user_7")?, g.user("user_8")?);
    let save = roster_save(&roster(&[(world_id(0, 3), 1)], &[(99000, 2, 0, 75)], &[world_id(4, 5)]))?;
    let real = real_save()?;
    let mut damaged = real.clone();
    damaged[0x40] ^= 1;
    let mut short = roster(&[], &[], &[]);
    short.retain(|t| t.0 != "exhibitiongoalieai");
    let refusals = |g: &Gm| -> R<Vec<(u16, Value)>> {
        [b"junk".to_vec(), damaged.clone(), roster_save(&short)?].iter().map(|raw| upload(g, &v, "", raw)).collect()
    };
    let mut answers = Vec::new();
    for (who, imp) in [("first", c.imp.clone()), ("second", other.clone())] {
        if who == "second" {
            g.s.restart_as(&imp)?;
        }
        let (st, a) = upload(&g, &u, &format!("?name={who}"), &real)?;
        eq!(st, 200, "{} {a}", imp.name());
        let real_tpl = stored(&g, &u)?.ok_or("not stored")?;
        let (st, b) = upload(&g, &u, &format!("?name={who}"), &save)?;
        eq!(st, 200, "{} {b}", imp.name());
        let tpl = stored(&g, &u)?.ok_or("not stored")?;
        answers.push((summary(&a), summary(&b), real_tpl.3, real_tpl.2, tpl.3, refusals(&g)?));
    }
    let (x, y) = (&answers[0], &answers[1]);
    eq!(x.0["players"], y.0["players"]);
    eq!((&x.0["added"], &x.0["released"]), (&y.0["added"], &y.0["released"]));
    eq!(x.1["players"], y.1["players"]);
    eq!(x.3, y.3, "the real save's summary");
    ensure!(x.2 == y.2, "the real save's template differs between {} and {}", c.imp.name(), other.name());
    ensure!(x.4 == y.4, "the made template differs between {} and {}", c.imp.name(), other.name());
    eq!(x.5, y.5, "refusals");

    // Each reads what the other stored: the roster, and the leagues made from it.
    for imp in [c.imp.clone(), other] {
        let shown = call(&g, &u, "GET", "", b"")?;
        g.s.restart_as(&imp)?;
        eq!(call(&g, &u, "GET", "", b"")?, shown, "{} reads the other's roster", imp.name());
        let league = g.create(&u, &format!("By {}", imp.name()), 1)?;
        eq!(team_in(&g, league, world_id(0, 3))?, 1, "{}", imp.name());
        eq!(team_in(&g, league, 99000)?, 2, "{}", imp.name());
        let (st, w) = upload(&g, &u, &format!("?name={}", imp.name()), &save)?;
        eq!(st, 200, "{w}");
    }
    Ok(())
}
