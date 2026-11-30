//! Deleting GM Connected leagues (tools/matchserver/test_gmc_delete.py, docs/online/gm-connected.md 1.4b):
//! the launcher lists the leagues an account is the commissioner of (GET /api/gmc/leagues) and deletes
//! one (DELETE /api/gmc/leagues/<id>); a league nobody advanced for 90 days goes when the server starts
//! (and daily). The league database is read while the server runs and written only while it is stopped.

use super::gmc::{arr, int, Gm, P};
use crate::check::{Check, Ctx};
use crate::util::{now_unix, R};
use crate::{ensure, eq};
use serde_json::{json, Value};

macro_rules! t {
    ($($name:literal),+) => { &[$(concat!("test_gmc_delete.", $name)),+] };
}

pub fn checks() -> Vec<Check> {
    vec![
        Check { name: "gmc.delete_by_commissioner", run: by_commissioner,
                covers: t!("DeleteTest.test_the_commissioner_deletes_every_record_of_his_league_only",
                           "DeleteTest.test_a_deleted_league_frees_its_commissioners_place") },
        Check { name: "gmc.delete_api", run: api,
                covers: t!("DeleteTest.test_a_commissioner_sees_his_leagues_and_when_they_go",
                           "LeaguesApiTest.test_list_and_delete_through_the_launchers_api") },
        Check { name: "gmc.delete_unused", run: unused,
                covers: t!("DeleteTest.test_an_unused_league_goes_after_unused_days",
                           "DeleteTest.test_leagues_from_before_get_the_whole_time_from_now") },
        Check { name: "gmc.delete_mixed", run: mixed, covers: &[] },
    ]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[
    ("test_gmc_delete.DeleteTest.test_the_check_runs_again_while_the_server_runs",
     "the check repeats a day apart (UNUSED_CHECK_SECONDS); gmc.delete_unused checks the one at start"),
];

const DAY: f64 = 86400.0;
const UNUSED_DAYS: f64 = 90.0;
const TABLES: [&str; 9] = ["gmc_leagues", "gmc_members", "gmc_states", "gmc_docs", "gmc_tick_docs", "gmc_tick_states",
                           "gmc_tick_info", "gmc_fixes", "gmc_invites"];

/// /api/gmc/leagues<rest> as `p` (None: no token).
fn call(g: &Gm, p: Option<&P>, method: &str, rest: &str) -> R<(u16, Value)> {
    let auth = p.map(|p| format!("Bearer {}", p.token));
    let h: Vec<(&str, &str)> = auth.iter().map(|a| ("Authorization", a.as_str())).collect();
    let r = g.s.raw(method, &format!("/api/gmc/leagues{rest}"), &h, b"")?;
    Ok((r.status, r.json()))
}

/// Rows of a league in every table that has them.
fn rows(g: &Gm, league: i64) -> R<Vec<(&'static str, i64)>> {
    TABLES.iter().map(|t| {
        let by = if *t == "gmc_leagues" { "id" } else { "league" };
        Ok((*t, g.count(&format!("SELECT COUNT(*) FROM {t} WHERE {by} = ?"), league)?))
    }).collect()
}

fn none(g: &Gm, league: i64) -> R<bool> {
    Ok(rows(g, league)?.iter().all(|r| r.1 == 0))
}

fn exists(g: &Gm, league: i64) -> R<bool> {
    Ok(g.count("SELECT COUNT(*) FROM gmc_leagues WHERE id = ?", league)? == 1)
}

fn advanced(g: &Gm, league: i64) -> R<Option<f64>> {
    Ok(g.db()?.query_row("SELECT advanced FROM gmc_leagues WHERE id = ?", [league], |r| r.get(0))?)
}

fn by_commissioner(c: &Ctx) -> R {
    let mut g = Gm::start(c, &super::gmc::template())?;
    let (boss, gm, stranger) = (g.user("user_1")?, g.user("user_2")?, g.user("user_3")?);
    let (mine, other) = (g.create(&boss, "L", 0)?, g.create(&boss, "Other", 0)?);
    g.lg(&gm, mine, "member/1/join", None)?; // a GM
    g.lg(&boss, mine, "tickprocessing/start", None)?; // an advance that never ended: its snapshot too
    g.s.stop();
    g.db()?.execute("INSERT OR REPLACE INTO gmc_invites VALUES (?, ?, ?, 0)",
                    rusqlite::params![mine, stranger.x as i64, boss.x as i64])?;
    g.s.restart()?;
    g.lg(&boss, mine, "team/info", None)?; // parsed records cached
    for (t, n) in rows(&g, mine)? {
        ensure!(n > 0 || matches!(t, "gmc_fixes"), "league {mine} has no {t} rows");
    }
    let before_other = rows(&g, other)?;

    eq!(call(&g, Some(&gm), "DELETE", &format!("/{mine}"))?, (403, json!({"error": "commissioner only"})), "a GM");
    eq!(call(&g, Some(&stranger), "DELETE", &format!("/{mine}"))?, (403, json!({"error": "commissioner only"})), "a stranger");
    eq!(call(&g, Some(&boss), "DELETE", "/999")?, (404, json!({"error": "no such league"})));
    ensure!(exists(&g, mine)?);

    eq!(call(&g, Some(&boss), "DELETE", &format!("/{mine}"))?, (200, json!({})));
    ensure!(none(&g, mine)?, "league {mine} left rows: {:?}", rows(&g, mine)?);
    eq!(rows(&g, other)?, before_other);
    eq!(g.lg_status(&boss, mine, "info", None)?.0, 404);
    eq!(g.lg_status(&boss, mine, "team/info", None)?.0, 404, "nothing parsed is left");
    eq!(arr(&g.as_(&gm, "global/competition/list?memberOnly=true", None)?["competition"]), Vec::<Value>::new());
    ensure!(g.lg(&boss, other, "team/info", None)? != Value::Null);
    // Ids are never used again.
    let next = g.create(&boss, "Next", 0)?;
    ensure!(next > other, "league {next} after {other}");

    // A deleted league frees its commissioner's place under MAX_LEAGUES_EACH (10).
    let add = |name: &str| g.req("protected/global/competition/add", Some(&json!({"name": name, "teamid": 0})),
                                 &[("X-RinkSide-Ticket", &boss.ticket)]);
    for i in 0..8 {
        eq!(add(&format!("L{i}"))?.0, 200, "league {i}");
    }
    eq!(add("x")?.0, 403);
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{other}"))?.0, 200);
    eq!(add("x")?.0, 200);
    let _ = &mut g;
    Ok(())
}

fn api(c: &Ctx) -> R {
    // Without GM Connected: 404, signed in or not.
    let s = c.server()?;
    let token = s.register("user_9")?;
    for (method, rest) in [("GET", ""), ("DELETE", "/1")] {
        for auth in [None, Some(format!("Bearer {token}"))] {
            let h: Vec<(&str, &str)> = auth.iter().map(|a| ("Authorization", a.as_str())).collect();
            let r = s.raw(method, &format!("/api/gmc/leagues{rest}"), &h, b"")?;
            eq!((r.status, r.json()), (404, json!({"error": "GM Connected is off on this server"})), "{method}");
        }
    }
    drop(s);

    let g = Gm::start(c, &super::gmc::template())?;
    let (boss, gm, stranger) = (g.user("user_1")?, g.user("user_2")?, g.user("user_3")?);
    eq!(call(&g, None, "GET", "")?.0, 401);
    eq!(call(&g, None, "DELETE", "/1")?.0, 401);
    let before = now_unix();
    let mine = g.create(&boss, "Mine", 0)?;
    let not_mine = g.create(&gm, "Not mine", 0)?;
    let second = g.create(&boss, "Second", 0)?;
    g.lg(&gm, mine, "member/1/join", None)?;
    let (st, v) = call(&g, Some(&boss), "GET", "")?;
    eq!(st, 200, "{v}");
    eq!(v["unused_days"], json!(90));
    let listed = arr(&v["leagues"]);
    eq!(listed.iter().map(|l| (int(&l["id"]), l["name"].clone(), int(&l["members"]), l["season"].clone())).collect::<Vec<_>>(),
        vec![(mine, json!("Mine"), 2, json!(0)), (second, json!("Second"), 1, json!(0))]);
    for l in &listed {
        let mut keys: Vec<&String> = l.as_object().map(|o| o.keys().collect()).unwrap_or_default();
        keys.sort();
        eq!(keys, vec!["advanced", "created", "deletes_at", "id", "members", "name", "season"]);
        let (made, adv, at) = (l["created"].as_f64().unwrap_or(0.0), l["advanced"].as_f64().unwrap_or(0.0),
                               l["deletes_at"].as_f64().unwrap_or(0.0));
        ensure!(l["created"].is_f64() && made >= before - 1.0 && made <= now_unix() + 1.0, "{l}");
        eq!(adv, made, "a new league counts from when it was made");
        ensure!((at - adv - UNUSED_DAYS * DAY).abs() < 1e-3, "{l}");
    }
    // A GM sees only the league he runs; an advance moves it on.
    eq!(arr(&call(&g, Some(&gm), "GET", "")?.1["leagues"]).iter().map(|l| l["name"].clone()).collect::<Vec<_>>(),
        vec![json!("Not mine")]);
    eq!(call(&g, Some(&stranger), "GET", "")?, (200, json!({"leagues": [], "unused_days": 90})));
    crate::util::sleep_ms(20);
    g.lg(&boss, mine, "tickprocessing/start", None)?;
    let l = arr(&call(&g, Some(&boss), "GET", "/")?.1["leagues"])[0].clone();
    ensure!(l["advanced"].as_f64().unwrap_or(0.0) > l["created"].as_f64().unwrap_or(0.0), "{l}");
    ensure!((l["deletes_at"].as_f64().unwrap_or(0.0) - l["advanced"].as_f64().unwrap_or(0.0) - UNUSED_DAYS * DAY).abs() < 1e-3);

    // Not a league id: 404 (a path past the id too); a huge one is not 200.
    for rest in ["/abc", "/+1", "/-1", "/1.0", &format!("/{mine}/x"), "/%31"] {
        eq!(call(&g, Some(&boss), "DELETE", rest)?, (404, json!({"error": "no such league"})), "{rest}");
    }
    ensure!(exists(&g, mine)?);
    eq!(call(&g, Some(&boss), "DELETE", "/99999999999999999999")?.0, 500);
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{not_mine}"))?.0, 403);
    eq!(call(&g, Some(&boss), "DELETE", &format!("/00{mine}/"))?, (200, json!({})));
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{mine}"))?, (404, json!({"error": "no such league"})));
    eq!(arr(&call(&g, Some(&boss), "GET", "")?.1["leagues"]).iter().map(|l| int(&l["id"])).collect::<Vec<_>>(), vec![second]);

    // A renamed commissioner: the league service knows him by his sign-up name (Accounts.xuid).
    let renamed = g.user("user_4")?;
    eq!(g.s.post_t("/api/account/username", json!({"username": "user_5"}), &renamed.token)?.0, 200);
    let his = g.create(&renamed, "Renamed", 0)?;
    eq!(arr(&call(&g, Some(&renamed), "GET", "")?.1["leagues"]).iter().map(|l| int(&l["id"])).collect::<Vec<_>>(), vec![his]);
    eq!(call(&g, Some(&renamed), "DELETE", &format!("/{his}"))?, (200, json!({})));
    ensure!(none(&g, his)?);
    Ok(())
}

fn unused(c: &Ctx) -> R {
    let mut g = Gm::start(c, &super::gmc::template())?;
    let u = g.user("user_1")?;
    let names = ["old", "advanced", "new", "never_old", "never_new", "edge_old", "edge_new"];
    let ids: Vec<i64> = names.iter().map(|n| g.create(&u, n, 0)).collect::<R<_>>()?;
    let id = |n: &str| ids[names.iter().position(|x| *x == n).unwrap()];
    g.lg(&u, id("advanced"), "tickprocessing/start", None)?; // its advance counts, not when it was made
    let adv_at = advanced(&g, id("advanced"))?.ok_or("no advance time")?;
    ensure!((adv_at - now_unix()).abs() < 60.0, "advanced {adv_at}");
    g.s.stop();
    let now = now_unix();
    let set = |n: &str, created: f64, advanced: Option<f64>| -> R {
        g.db()?.execute("UPDATE gmc_leagues SET created = ?, advanced = ? WHERE id = ?",
                        rusqlite::params![created, advanced, id(n)])?;
        Ok(())
    };
    set("old", now - 200.0 * DAY, Some(now - 200.0 * DAY))?;
    g.db()?.execute("UPDATE gmc_leagues SET created = ? WHERE id = ?", rusqlite::params![now - 200.0 * DAY, id("advanced")])?;
    set("new", now - 89.0 * DAY, Some(now - 89.0 * DAY))?;
    // No advance time: when it was made counts.
    set("never_old", now - 91.0 * DAY, None)?;
    set("never_new", now - 89.0 * DAY, None)?;
    set("edge_old", now - 300.0 * DAY, Some(now - UNUSED_DAYS * DAY - 30.0))?;
    set("edge_new", now - 300.0 * DAY, Some(now - UNUSED_DAYS * DAY + 300.0))?;
    g.s.restart()?;
    for (n, kept) in [("old", false), ("advanced", true), ("new", true), ("never_old", false), ("never_new", true),
                      ("edge_old", false), ("edge_new", true)] {
        if kept {
            ensure!(exists(&g, id(n))?, "{n} was deleted");
        } else {
            ensure!(none(&g, id(n))?, "{n} left rows: {:?}", rows(&g, id(n))?);
        }
    }
    eq!(g.lg_status(&u, id("old"), "info", None)?.0, 404);
    eq!(g.lg(&u, id("new"), "info", None)?["competition"]["name"], json!("new"));
    // Listed: a league without an advance time is listed from when it was made.
    let l = arr(&call(&g, Some(&u), "GET", "")?.1["leagues"]).into_iter().find(|l| int(&l["id"]) == id("never_new"))
        .ok_or("never_new not listed")?;
    eq!(l["advanced"], l["created"]);

    // A database from before the column: leagues made long ago get the whole time from that start.
    g.s.stop();
    {
        let db = g.db()?;
        db.execute_batch("ALTER TABLE gmc_leagues DROP COLUMN advanced")?;
        db.execute("UPDATE gmc_leagues SET created = ?", [now_unix() - 400.0 * DAY])?;
    }
    let start = now_unix();
    g.s.restart()?;
    let left: Vec<i64> = ["advanced", "new", "never_new", "edge_new"].iter().map(|n| id(n)).collect();
    for &l in &left {
        ensure!(exists(&g, l)?, "league {l} was deleted at the first start with the column");
        let at = advanced(&g, l)?.ok_or("no advance time set")?;
        ensure!(at >= start - 1.0 && at <= now_unix() + 1.0, "league {l} advanced {at}");
    }
    let times: Vec<Option<f64>> = left.iter().map(|&l| advanced(&g, l)).collect::<R<_>>()?;
    ensure!(times.windows(2).all(|w| w[0] == w[1]), "one time for all: {times:?}");
    // ... and go once that has passed.
    g.s.stop();
    g.db()?.execute("UPDATE gmc_leagues SET advanced = advanced - ? WHERE id = ?",
                    rusqlite::params![91.0 * DAY, id("new")])?;
    g.s.restart()?;
    ensure!(none(&g, id("new"))?);
    ensure!(exists(&g, id("advanced"))?);
    Ok(())
}

/// Production swaps one implementation for the other: each reads the advance times and deletions the other
/// stored, lists the same, and deletes what the other made.
fn mixed(c: &Ctx) -> R {
    let other = c.other()?.clone();
    let mut g = Gm::start(c, &super::gmc::template())?;
    let (boss, gm) = (g.user("user_1")?, g.user("user_2")?);
    let mut made = Vec::new();
    for imp in [c.imp.clone(), other.clone()] {
        g.s.restart_as(&imp)?;
        let a = g.create(&boss, &format!("A {}", imp.name()), 0)?;
        let b = g.create(&boss, &format!("B {}", imp.name()), 0)?;
        g.lg(&gm, a, "member/1/join", None)?;
        g.lg(&boss, a, "tickprocessing/start", None)?;
        made.push((a, b));
    }
    let mut lists = Vec::new();
    for imp in [c.imp.clone(), other.clone()] {
        g.s.restart_as(&imp)?;
        lists.push(call(&g, Some(&boss), "GET", "")?);
    }
    eq!(lists[0], lists[1], "both list the same");
    eq!(lists[0].1["leagues"].as_array().map(Vec::len), Some(4));
    // Each deletes a league the other made, and the other's unused check reads its advance time.
    g.s.restart_as(&c.imp)?;
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{}", made[1].0))?, (200, json!({})), "{} deletes", c.imp.name());
    g.s.restart_as(&other)?;
    ensure!(none(&g, made[1].0)?);
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{}", made[0].0))?, (200, json!({})), "{} deletes", other.name());
    eq!(call(&g, Some(&boss), "DELETE", &format!("/{}", made[0].0))?.0, 404);
    g.s.stop();
    g.db()?.execute("UPDATE gmc_leagues SET advanced = ? WHERE id = ?",
                    rusqlite::params![now_unix() - 100.0 * DAY, made[0].1])?;
    g.s.restart_as(&c.imp)?;
    ensure!(none(&g, made[0].1)?, "{} drops the unused league", c.imp.name());
    let left: Vec<i64> = arr(&call(&g, Some(&boss), "GET", "")?.1["leagues"]).iter().map(|l| int(&l["id"])).collect();
    eq!(left, vec![made[1].1]);
    let next = g.create(&boss, "Next", 0)?;
    ensure!(next > made[1].1, "league {next} reuses an id");
    Ok(())
}
