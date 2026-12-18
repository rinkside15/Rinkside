//! GM Connected trades, waivers and injuries as the players see them (player reports 2026-12-11/12): an offer only
//! in its recipient's mailbox, an accepted trade the commissioner can turn down before the advance carries it out,
//! a waiver only in the commissioner's mailbox, and injured players who come back on their injury's end date.

use super::gmc::{arr, int, template, Gm, P};
use crate::check::{Check, Ctx};
use crate::util::R;
use crate::{ensure, eq};
use serde_json::{json, Value};

macro_rules! t {
    ($($name:literal),+) => { &[$(concat!("test_gmconnected.GmConnectedTest.", $name)),+] };
}

pub fn checks() -> Vec<Check> {
    vec![
        Check { name: "gmc.trade_offer_recipients", run: offer_recipients, covers: t!("test_trade_offer_is_only_its_recipients") },
        Check { name: "gmc.trade_commish_reject", run: commish_reject, covers: &[] },
        Check { name: "gmc.trade_accept_copy", run: accept_copy, covers: &[] },
        Check { name: "gmc.trade_big_offer", run: big_offer, covers: &[] },
        Check { name: "gmc.waiver_recipients", run: waiver_recipients, covers: &[] },
        Check { name: "gmc.game_mail_recipients", run: game_mail_recipients, covers: &[] },
        Check { name: "gmc.injuries_heal", run: injuries_heal, covers: &[] },
        Check { name: "gmc.stale_injuries_heal_on_open", run: stale_injuries, covers: &[] },
    ]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[];

struct League {
    g: Gm,
    l: i64,
    u7: P,
    u8: P,
    u9: P,
    m9: i64,
}

/// Commissioner 7 runs team 0, GM 9 team 1, GM 8 team 2.
fn league(c: &Ctx) -> R<League> {
    let g = Gm::start(c, &template())?;
    let u7 = g.user("user_7")?;
    let l = g.create(&u7, "L", 0)?;
    let (u8, u9) = (g.user("user_8")?, g.user("user_9")?);
    let m9 = int(&g.join(&u7, &u9, l, 1)?["id"]);
    g.join(&u7, &u8, l, 2)?;
    Ok(League { g, l, u7, u8, u9, m9 })
}

fn offer(to: i64, items: Value) -> Value {
    json!({"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_TRADE", "senderId": -1,
           "recipientType": "", "recipientId": to, "status": "", "metaData": items.to_string()})
}

impl League {
    fn listed(&self, p: &P, kind: &str) -> R<Vec<i64>> {
        let v = self.g.lg(p, self.l, &format!("mailboxitem/list?mailBoxItemType={kind}"), None)?;
        Ok(arr(&v["mailBoxItem"]).iter().map(|m| int(&m["mailBoxItemId"])).collect())
    }
    fn unread(&self, p: &P) -> R<i64> {
        Ok(int(&self.g.lg(p, self.l, "mailboxitem/list?status=unread&count=true", None)?["number"]))
    }
    fn status(&self, p: &P, rest: &str) -> R<u16> {
        Ok(self.g.lg_status(p, self.l, rest, None)?.0)
    }
}

/// An offer is listed only to the GM it went to; only he accepts it; a third GM can't delete it. Accepted, its
/// two GMs and the commissioner see it. An offer naming no member goes to the other team's GM in its metaData.
fn offer_recipients(c: &Ctx) -> R {
    let s = league(c)?;
    let (u7, u8, u9) = (&s.u7, &s.u8, &s.u9);
    let items = json!([{"teamid": 0, "playerid": 0, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]);
    let tid = int(&s.g.lg(u7, s.l, "trades/add", Some(offer(s.m9, items)))?["mailBoxItemId"]);
    eq!((s.unread(u9)?, s.unread(u7)?, s.unread(u8)?), (1, 0, 0), "the hub's mail count");
    eq!((s.listed(u9, "trade_request")?, s.listed(u7, "trade_request")?, s.listed(u8, "trade_request")?),
        (vec![tid], vec![], vec![]));
    eq!(s.status(u7, &format!("trades/{tid}/accept"))?, 403, "the sender accepts it for the other GM");
    eq!(s.status(u8, &format!("trades/{tid}/accept"))?, 403, "a third GM accepts it");
    eq!(s.status(u8, &format!("mailboxitem/{tid}/delete"))?, 403, "a third GM deletes it");
    eq!(s.listed(u9, "trade_request")?, vec![tid]);
    eq!(s.status(u9, &format!("trades/{tid}/accept"))?, 200);
    eq!((s.listed(u9, "trade_gm_accept")?, s.listed(u7, "trade_gm_accept")?, s.listed(u8, "trade_gm_accept")?),
        (vec![tid], vec![tid], vec![]));
    s.g.lg(u7, s.l, "mailboxitem/processtick?endoftick=true", Some(json!({"listString": ["trade_gm_accept"]})))?;
    eq!((s.listed(u7, "trade_accept")?, s.listed(u8, "trade_accept")?), (vec![tid], vec![]), "processed");
    // 9 offers 8 a trade naming no member (team 1 <-> 2): it goes to 8
    let items = json!([{"teamid": 1, "playerid": 10, "itemType": 1}, {"teamid": 2, "playerid": 20, "itemType": 1}]);
    let tid = int(&s.g.lg(u9, s.l, "trades/add", Some(offer(-1, items)))?["mailBoxItemId"]);
    eq!((s.listed(u8, "trade_request")?, s.listed(u9, "trade_request")?, s.listed(u7, "trade_request")?),
        (vec![tid], vec![], vec![]));
    eq!(s.status(u9, &format!("mailboxitem/{tid}/delete"))?, 200, "the sender withdraws his offer");
    eq!(s.listed(u8, "trade_request")?, Vec::<i64>::new());
    Ok(())
}

/// Accepted by the GM it went to, the trade is a new (unread) notice in the commissioner's mailbox. A GM deleting
/// that notice leaves the trade; the commissioner deleting it turns the trade down: the advance doesn't carry it
/// out, and its two GMs get the game's commissioner-reject mail.
fn commish_reject(c: &Ctx) -> R {
    let s = league(c)?;
    let (u7, u8, u9) = (&s.u7, &s.u8, &s.u9);
    // 8 offers 9 a trade (team 2 <-> 1); 9 reads it (the game marks it read), then accepts it
    let items = json!([{"teamid": 2, "playerid": 20, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]);
    let tid = int(&s.g.lg(u8, s.l, "trades/add", Some(offer(s.m9, items)))?["mailBoxItemId"]);
    let mut read = arr(&s.g.lg(u9, s.l, "mailboxitem/list?mailBoxItemType=trade_request", None)?["mailBoxItem"])[0].clone();
    read["status"] = json!("read");
    s.g.lg(u9, s.l, "mailboxitem/update", Some(json!({"mailBoxItem": [read]})))?;
    eq!(s.unread(u7)?, 0, "the commissioner has no mail before the accept");
    eq!(s.status(u9, &format!("trades/{tid}/accept"))?, 200);
    eq!(s.unread(u7)?, 1, "the accepted trade is a new notice for the commissioner");
    eq!(s.listed(u7, "trade_gm_accept")?, vec![tid]);
    eq!(s.status(u9, &format!("mailboxitem/{tid}/delete"))?, 200);
    eq!(s.listed(u7, "trade_gm_accept")?, vec![tid], "a GM's delete leaves the trade");
    eq!(s.status(u7, &format!("mailboxitem/{tid}/delete"))?, 200);
    eq!(s.listed(u7, "trade_gm_accept")?, Vec::<i64>::new(), "turned down");
    s.g.lg(u7, s.l, "mailboxitem/processtick?endoftick=true", Some(json!({"listString": ["trade_gm_accept"]})))?;
    eq!(s.listed(u7, "trade_accept")?, Vec::<i64>::new(), "the advance doesn't carry it out");
    eq!((s.listed(u8, "trade_commish_reject")?, s.listed(u9, "trade_commish_reject")?, s.listed(u7, "trade_commish_reject")?),
        (vec![tid], vec![tid], vec![]), "its two GMs are told");
    // approve still lets one through
    let items = json!([{"teamid": 2, "playerid": 21, "itemType": 1}, {"teamid": 1, "playerid": 11, "itemType": 1}]);
    let tid = int(&s.g.lg(u8, s.l, "trades/add", Some(offer(s.m9, items)))?["mailBoxItemId"]);
    eq!(s.status(u9, &format!("trades/{tid}/accept"))?, 200);
    eq!(s.status(u7, &format!("trades/{tid}/approve"))?, 200);
    s.g.lg(u7, s.l, "mailboxitem/processtick?endoftick=true", Some(json!({"listString": ["trade_gm_accept"]})))?;
    eq!(s.listed(u7, "trade_accept")?, vec![tid]);
    Ok(())
}

/// The accepting GM's game also posts its own `trade_gm_accept` for the trade (mailboxitem/add: sender his member
/// id, recipient -1, the same metaData). Kept, the commissioner had two notices for one trade, and the advance
/// carried out both: the second failed (its players had moved) and the sender got a trade_league_reject for a trade
/// that went through (rig 2026-12-12; 41 such mails on prod). The offer names its sender by his member id, as the
/// game's own mail does, so the mailbox shows his gamertag (a persona showed "Unknown User").
fn accept_copy(c: &Ctx) -> R {
    let s = league(c)?;
    let (u7, u8, u9) = (&s.u7, &s.u8, &s.u9);
    let items = json!([{"teamid": 2, "playerid": 20, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]);
    let tid = int(&s.g.lg(u8, s.l, "trades/add", Some(offer(s.m9, items.clone())))?["mailBoxItemId"]);
    let sent = arr(&s.g.lg(u9, s.l, "mailboxitem/list?mailBoxItemType=trade_request", None)?["mailBoxItem"])[0].clone();
    let m8 = int(&arr(&s.g.lg(u8, s.l, "member/info", None)?["member"]).iter()
        .find(|m| int(&m["teamid"]) == 2).ok_or("no member for team 2")?["id"]);
    eq!(int(&sent["senderId"]), m8, "the sender's member id (the mailbox showed a persona as Unknown User)");
    eq!(s.status(u9, &format!("trades/{tid}/accept"))?, 200);
    let copy = json!({"mailBoxItemType": "trade_gm_accept", "locString": "trade_gm_accept", "senderType": "", "senderId": s.m9,
                      "recipientType": "", "recipientId": -1, "status": "unread", "tickStart": 0, "lifeSpan": 1,
                      "metaData": items.to_string()});
    s.g.lg(u9, s.l, "mailboxitem/add", Some(json!({"mailBoxItem": [copy]})))?;
    eq!(s.unread(u7)?, 1, "one notice for the commissioner");
    eq!(s.listed(u7, "trade_gm_accept")?, vec![tid]);
    s.g.lg(u7, s.l, "mailboxitem/processtick?endoftick=true", Some(json!({"listString": ["trade_gm_accept"]})))?;
    eq!(s.listed(u7, "trade_accept")?, vec![tid], "the advance carries the trade out once");
    // a copy of no trade the service holds (a CPU trade, an old one) is kept
    let other = json!([{"teamid": 2, "playerid": 21, "itemType": 1}, {"teamid": 1, "playerid": 11, "itemType": 1}]);
    let lone = json!({"mailBoxItemType": "trade_gm_accept", "locString": "trade_gm_accept", "senderType": "", "senderId": s.m9,
                      "recipientType": "", "recipientId": -1, "status": "unread", "metaData": other.to_string()});
    s.g.lg(u9, s.l, "mailboxitem/add", Some(json!({"mailBoxItem": [lone]})))?;
    eq!(s.listed(u7, "trade_gm_accept")?.len(), 1, "kept");
    Ok(())
}

/// The game reads a trades/add answer into a buffer of about 1 KB: a trade of 6 or more pieces (a mail item of
/// over 1100 bytes) read as a failure, so the game posted it three times and said "This trade has failed" and
/// "(error: connection)" (player reports 2026-12-15..17; every 6+ piece trade on prod came three times). The answer
/// stays under 1000 bytes, and a repeat of the same offer is the offer already held, not a new one.
fn big_offer(c: &Ctx) -> R {
    let s = league(c)?;
    let item = |team: i64, player: i64| json!({"teamid": team, "playerid": player, "draftRound": 0, "draftYear": -1,
        "draftTeam": -1, "itemType": 1, "cpuTrade": 0, "retainedSal": 0});
    let items = json!([item(2, 20), item(2, 21), item(2, 22), item(2, 23), item(1, 10), item(1, 11), item(1, 12)]);
    let reply = s.g.lg(&s.u8, s.l, "trades/add", Some(offer(s.m9, items.clone())))?;
    let size = reply.to_string().len();
    ensure!(size <= 1000, "the answer is {size} bytes: the game reads at most about 1 KB");
    let tid = int(&reply["mailBoxItemId"]);
    for _ in 0..2 {
        let again = s.g.lg(&s.u8, s.l, "trades/add", Some(offer(s.m9, items.clone())))?;
        eq!(int(&again["mailBoxItemId"]), tid, "the game's retry is the offer already held");
    }
    eq!(s.listed(&s.u9, "trade_request")?, vec![tid]);
    let held = arr(&s.g.lg(&s.u9, s.l, "mailboxitem/list?mailBoxItemType=trade_request", None)?["mailBoxItem"])[0].clone();
    eq!(held["metaData"].as_str().unwrap_or(""), items.to_string(), "the mailbox has every piece");
    Ok(())
}

/// A waiver the game posts for the commissioner is not in the other GMs' mailboxes.
fn waiver_recipients(c: &Ctx) -> R {
    let s = league(c)?;
    let cid = int(&s.g.lg(&s.u7, s.l, "member/info", None)?["member"][0]["id"]);
    let body = json!({"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_WAIVER", "senderType": "",
                      "senderId": -1, "recipientType": "", "recipientId": cid, "status": "",
                      "metaData": json!([{"teamid": 1, "playerid": 10}]).to_string()});
    let wid = int(&s.g.lg(&s.u9, s.l, "waiver/add?endoftick=true", Some(body))?["mailBoxItemId"]);
    eq!((s.listed(&s.u7, "waiver_request")?, s.listed(&s.u8, "waiver_request")?, s.listed(&s.u9, "waiver_request")?),
        (vec![wid], vec![], vec![]));
    eq!((s.unread(&s.u8)?, s.unread(&s.u9)?), (0, 0));
    Ok(())
}

/// The mail an advance posts (mailboxitem/add, as the commissioner's game): a free agent's answer goes to the GM of
/// the team that made the offer (the game names member 1, the commissioner, whoever made it; a CPU team's to the
/// commissioner); a trade the league turned down to the member it names (a persona); one the other GM declined
/// (recipient -1) to the other team's GM. Prod 2026-12-12: 41
/// trade_league_reject and 9 fa_offer mails, each in every member's mailbox.
fn game_mail_recipients(c: &Ctx) -> R {
    let s = league(c)?;
    let (u7, u8, u9) = (&s.u7, &s.u8, &s.u9);
    let fa = |kind: &str, team: i64| json!({"mailBoxItemType": kind, "senderType": "gm", "senderId": 1, "recipientType": "gm",
        "recipientId": 1, "locString": "TXT_FA_OFFER_ACCEPTED", "status": "unread",
        "metaData": json!([{"offerteamid": team, "playerid": 100}]).to_string()});
    let reject = json!({"mailBoxItemType": "trade_league_reject", "senderType": "", "senderId": -1, "recipientType": "",
        "recipientId": u8.x, "locString": "trade_league_reject", "status": "unread",
        "metaData": json!([{"teamid": 2, "playerid": 20, "itemType": 1}, {"teamid": 3, "playerid": 30, "itemType": 1}]).to_string()});
    s.g.lg(u7, s.l, "mailboxitem/add", Some(json!({"mailBoxItem": [fa("fa_offer_accept", 1), fa("fa_offer_reject", 3), reject]})))?;
    let kinds = |p: &P| -> R<Vec<String>> {
        let mut v: Vec<String> = arr(&s.g.lg(p, s.l, "mailboxitem/list?status=unread", None)?["mailBoxItem"]).iter()
            .map(|m| m["mailBoxItemType"].as_str().unwrap_or("").to_string()).collect();
        v.sort();
        Ok(v)
    };
    eq!(kinds(u9)?, vec!["fa_offer_accept".to_string()], "team 1's GM gets his free agent's answer");
    eq!(kinds(u8)?, vec!["trade_league_reject".to_string()], "the GM named gets the league's reject");
    eq!(kinds(u7)?, vec!["fa_offer_reject".to_string()], "CPU team 3's answer is the commissioner's");
    // 9 declines 8's offer: the game names no one (-1), it is 8's (the other team in it), not 9's
    let declined = json!({"mailBoxItemType": "trade_gm_reject", "locString": "trade_gm_reject", "senderType": "", "senderId": s.m9,
        "recipientType": "member", "recipientId": -1, "status": "unread",
        "metaData": json!([{"teamid": 2, "playerid": 20, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]).to_string()});
    s.g.lg(u9, s.l, "mailboxitem/add", Some(json!({"mailBoxItem": [declined]})))?;
    eq!(kinds(u8)?, vec!["trade_gm_reject".to_string(), "trade_league_reject".to_string()], "the offer's sender is told");
    eq!(kinds(u9)?, vec!["fa_offer_accept".to_string()], "not the GM who declined it");
    Ok(())
}

/// An injury the game stops counting down still ends on its end date: the advance that reaches it heals the
/// player; one still running gets the days left to it, never more than the game's own count. (Prod 2026-12-08: in
/// league 70, 41 of 49 injured players were past their end date and still out.)
fn injuries_heal(c: &Ctx) -> R {
    let g = Gm::start(c, &template())?;
    let u = g.user("user_7")?;
    let l = g.create(&u, "L", 0)?;
    let hurt = |pid: i64, date: i64, days: i64, left: i64| {
        json!({"bio": {"playerId": pid, "imsInjuryStatus": 7, "injurySeverity": 2, "injuryDate": date,
                       "injuryOrigDays": days, "imsInjuryStatusEndDate": date + days, "injuryDaysLeft": left,
                       "isInjuryPlayable": 0, "injuryDailyMinutes": 12, "injurylongterm": 0}})
    };
    g.lg(&u, l, "update", Some(json!({"tickStartDay": 8, "tickStartMonth": 8, "tickStartYear": 2015, "tickEndDay": 21,
                                       "tickEndMonth": 8, "tickEndYear": 2015})))?; // 42254
    // 10: 8 days from 42254 (ends 42262); 20: 46 days (ends 42300); 0: 46 days, but the game already counts 5 left
    g.lg(&u, l, "player/update/skaters", Some(json!({"players": [hurt(10, 42254, 8, 8), hurt(20, 42254, 46, 46),
                                                                 hurt(0, 42254, 46, 5)]})))?;
    let injured = |g: &Gm| -> R<Vec<(i64, i64)>> {
        let mut v: Vec<(i64, i64)> = arr(&g.lg(&u, l, "player/injured/list", None)?["players"]).iter()
            .map(|p| (int(&p["playerId"]), int(&p["injuryDaysLeft"]))).collect();
        v.sort();
        Ok(v)
    };
    eq!(injured(&g)?, vec![(0, 5), (10, 8), (20, 46)]);
    g.lg(&u, l, "tickprocessing/start", None)?;
    g.lg(&u, l, "update", Some(json!({"tickStartDay": 22, "tickStartMonth": 8, "tickStartYear": 2015, "tickEndDay": 5,
                                       "tickEndMonth": 9, "tickEndYear": 2015})))?;
    g.lg(&u, l, "states/update", Some(json!({"states": [{"type": 0, "tier": 0, "value": 42268}]})))?;
    // the game's own end-of-tick request for its injuries (unanswered on prod: 87 times in December)
    g.lg(&u, l, "injury/update?endoftick=true", None)?;
    eq!(injured(&g)?, vec![(0, 5), (20, 32)], "10 is back; 20 has 42300 - 42268 days left; 0 keeps the game's count");
    g.lg(&u, l, "tickprocessing/end", None)?;
    eq!(injured(&g)?, vec![(0, 5), (20, 32)], "the end changes nothing more");
    let bio = g.lg(&u, l, "player/10/info", None)?["bio"].clone();
    for k in ["imsInjuryStatus", "injurySeverity", "injuryDate", "injuryOrigDays", "imsInjuryStatusEndDate",
              "injuryDaysLeft", "isInjuryPlayable", "injuryDailyMinutes"] {
        eq!(int(&bio[k]), 0, "{k} as a healthy player's");
    }
    ensure!(int(&g.lg(&u, l, "player/20/info", None)?["bio"]["imsInjuryStatus"]) == 7, "20 is still hurt");
    Ok(())
}

/// A league that has not advanced since injuries heal by date (server of 2026-12-12) still has players out past their
/// end date; it heals them when it is next opened, once. (Prod 2026-12-13: 12 leagues, 33 of 40 injured in one.)
fn stale_injuries(c: &Ctx) -> R {
    let mut g = Gm::start(c, &template())?;
    let u = g.user("user_7")?;
    let l = g.create(&u, "L", 0)?;
    g.lg(&u, l, "states/update", Some(json!({"states": [{"type": 0, "tier": 0, "value": 42268}]})))?;
    let hurt = |pid: i64, end: i64, left: i64| json!({"bio": {"playerId": pid, "imsInjuryStatus": 7, "injurySeverity": 2,
        "injuryDate": 42254, "injuryOrigDays": end - 42254, "imsInjuryStatusEndDate": end, "injuryDaysLeft": left}});
    g.lg(&u, l, "player/update/skaters", Some(json!({"players": [hurt(10, 42262, 8), hurt(20, 42300, 46)]})))?;
    let injured = |g: &Gm| -> R<Vec<(i64, i64)>> {
        let mut v: Vec<(i64, i64)> = arr(&g.lg(&u, l, "player/injured/list", None)?["players"]).iter()
            .map(|p| (int(&p["playerId"]), int(&p["injuryDaysLeft"]))).collect();
        v.sort();
        Ok(v)
    };
    eq!(injured(&g)?, vec![(10, 8), (20, 46)]);
    g.s.stop();
    g.db()?.execute("DELETE FROM gmc_fixes WHERE league = ? AND name = 'injuries'", [l])?;
    g.s.restart()?;
    eq!(injured(&g)?, vec![(20, 32)], "10's injury ended 6 days ago; 20 has 42300 - 42268 days left");
    Ok(())
}
