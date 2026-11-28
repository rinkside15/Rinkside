//! The EASHL side of a game report (C# `Clubs.NoteEashlGame`, `Clubs.NoteGameReport`,
//! `ResultForwarder.ClubGame`, `ReportTrust.ClubClaim`): an EASHL game (its ClubRules set) is noted
//! in eashl_games, so its OTP reports count in the EASHL stats; a played club game goes on both
//! clubs' records, and a club game's report (its TAMR an OSDKClubReport) is posted to the match
//! server's `/api/server/club-game` through `result_queue::post`, as results are (queued on disk like them).
//!
//! Only the game's own players count, and only for the clubs they are in: a report's club ids and
//! player ids are its sender's word. With GameReportTrust Log or Enforce a result counts once a
//! player of each club reported the same one.

use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use blaze_proto::types::{GameReportingGameReport, OsdkClubClubReport, OsdkClubReport, PlayerReport, TdfTaggedReport};
use blaze_proto::Message;
use serde_json::json;

use crate::db::fields::info;
use crate::db::reports::REPORT;
use crate::db::Db;
use crate::log::{log_info, log_warn};
use crate::state::result_queue;
use crate::state::{results, Server};

const KEEP: Duration = Duration::from_secs(3600);
const CLUB_REPORT: &str = "Zamboni3.OsdkClubReport";

/// Club games already on the records (C# `Clubs.Recorded`): the first agreeing report decides.
fn recorded() -> &'static Mutex<HashSet<u64>> {
    static R: OnceLock<Mutex<HashSet<u64>>> = OnceLock::new();
    R.get_or_init(Default::default)
}

/// Each club's claims of a game's result (C# `ReportTrust.Clubs`), kept an hour.
fn claims() -> &'static Mutex<HashMap<u64, (Instant, HashMap<u32, HashSet<String>>)>> {
    static C: OnceLock<Mutex<HashMap<u64, (Instant, HashMap<u32, HashSet<String>>)>>> = OnceLock::new();
    C.get_or_init(Default::default)
}

#[derive(PartialEq)]
enum Agreement {
    Waiting,
    Agreed,
    Disagreed,
}

/// ReportTrust.ClubClaim: agreed once another club reported the same claim.
fn club_claim(game: u64, club: u32, claim: &str) -> Agreement {
    let mut all = claims().lock().unwrap();
    all.retain(|_, (seen, _)| seen.elapsed() < KEEP);
    let (_, by_club) = all.entry(game).or_insert_with(|| (Instant::now(), HashMap::new()));
    by_club.entry(club).or_default().insert(claim.to_string());
    let others: Vec<&HashSet<String>> = by_club.iter().filter(|(c, _)| **c != club).map(|(_, s)| s).collect();
    if others.iter().any(|s| s.contains(claim)) {
        Agreement::Agreed
    } else if others.is_empty() {
        Agreement::Waiting
    } else {
        Agreement::Disagreed
    }
}

/// From GameReportingComponent.SubmitGameReport, for a participant's report, before it is stored.
pub async fn note_report(srv: &Arc<Server>, game: u64, r: &GameReportingGameReport, reporter: i64) {
    let Some(db) = &srv.db else { return };
    let (eashl, played, match_id) = {
        let gm = srv.gm.lock().unwrap();
        match gm.games.get(&game) {
            Some(g) => (g.is_eashl(), g.in_game_since.is_some() || g.last_played.is_some(), g.data.uuid.clone().unwrap_or_default()),
            None => return,
        }
    };
    if !eashl {
        return;
    }
    if let Err(e) = db.exec("INSERT INTO eashl_games (game_id, created) VALUES ($1::numeric, $2::bigint) ON CONFLICT DO NOTHING",
        &[&game.to_string(), &crate::db::now().to_string()]).await {
        log_warn!("Clubs", "game {game}: EASHL game not noted: {}", crate::db::describe(&e));
    }
    // A club result needs a game that was played: a lobby never started records nothing.
    let report = r.report.as_deref().filter(|v| info().by_tdf_id(v.tdf_id) == Some(REPORT))
        .and_then(|v| v.value.as_struct()).and_then(|s| TdfTaggedReport::from_struct(s).ok());
    if let (true, Some(report)) = (played, report) {
        if let Err(e) = game_report(srv, db, game, &match_id, &report, reporter).await {
            log_warn!("Clubs", "club game {game}: not recorded: {}", crate::db::describe(&e));
        }
    }
}

/// Clubs.NoteGameReport: the two sides are the teams, each the club most of its players belong
/// to; a game between two different clubs goes on both records.
async fn game_report(srv: &Arc<Server>, db: &Db, game: u64, match_id: &str, report: &TdfTaggedReport, reporter: i64) -> Result<(), crate::db::Error> {
    if srv.link.failed(match_id) {
        return Ok(()); // a failed game server voids the game
    }
    let Some(roster) = results::players(game).filter(|r| r.contains(&reporter)) else { return Ok(()) };
    let roster: Vec<i64> = roster.into_iter().collect();
    let club_report = report.tamr.as_deref().filter(|v| info().by_tdf_id(v.tdf_id) == Some(CLUB_REPORT))
        .and_then(|v| v.value.as_struct()).and_then(|s| OsdkClubReport::from_struct(s).ok())
        .and_then(|c| c.club_reports).filter(|c| c.len() == 2);
    if let Some(club_report) = club_report {
        return club_game(srv, db, game, match_id, report, &club_report, &roster, reporter).await;
    }
    let Some(lines) = report.player_reports.as_ref().filter(|l| l.len() >= 2) else { return Ok(()) };
    // Teams in the order their first player comes (C# GroupBy over the id-sorted lines).
    let mut teams: Vec<(i32, Vec<(i64, &PlayerReport)>)> = Vec::new();
    for (id, line) in lines.iter().filter(|(id, _)| roster.contains(&(*id as i64))) {
        match teams.iter_mut().find(|(t, _)| *t == line.team) {
            Some((_, players)) => players.push((*id as i64, line)),
            None => teams.push((line.team, vec![(*id as i64, line)])),
        }
    }
    let mut sides = Vec::new();
    for (_, team) in &teams {
        let ids: Vec<i64> = team.iter().map(|(id, _)| *id).collect();
        let mut counts: Vec<(u32, usize)> = Vec::new();
        for m in db.members_of(&ids).await? {
            match counts.iter_mut().find(|(c, _)| *c == m.club_id) {
                Some((_, n)) => *n += 1,
                None => counts.push((m.club_id, 1)),
            }
        }
        // The first of the largest, as a stable OrderByDescending then First.
        let club = counts.iter().fold(None, |best: Option<(u32, usize)>, &(c, n)| match best {
            Some((_, bn)) if bn >= n => best,
            _ => Some((c, n)),
        }).map_or(0, |(c, _)| c);
        sides.push((club, team[0].1, team.iter().map(|(_, l)| l.scor).max().unwrap_or(0)));
    }
    if sides.len() != 2 || sides[0].0 == 0 || sides[1].0 == 0 || sides[0].0 == sides[1].0 {
        return Ok(());
    }
    // Without the club report there is no score to go by: record only a stated result.
    if sides.iter().all(|(_, l, score)| l.wins == 0 && l.loss == 0 && l.otl == 0 && *score == 0) {
        return Ok(());
    }
    let mut ordered: Vec<&(u32, &PlayerReport, i32)> = sides.iter().collect();
    ordered.sort_by_key(|s| s.0);
    let claim = ordered.iter().map(|(c, l, s)| format!("{c}:{s}:{}{}{}", l.wins, l.loss, l.otl)).collect::<Vec<_>>().join("|");
    if !clubs_agree(srv, db, game, reporter, sides[0].0, sides[1].0, &claim).await? || !first_record(game) {
        return Ok(());
    }
    for i in 0..2 {
        let ((club, line, score), oppo) = (&sides[i], &sides[1 - i]);
        let result = if line.wins > 0 { "W" } else if line.otl > 0 { "OTL" } else if line.loss > 0 { "L" } else if score > &oppo.2 { "W" } else { "L" };
        let name = club_name(db, oppo.0).await?;
        db.record_club_game(*club, result, oppo.0, &name).await?;
    }
    Ok(())
}

/// A club game: the report says each club's result itself; the player lines carry no score.
#[allow(clippy::too_many_arguments)]
async fn club_game(srv: &Arc<Server>, db: &Db, game: u64, match_id: &str, report: &TdfTaggedReport, club_report: &[(u64, OsdkClubClubReport)],
                   roster: &[i64], reporter: i64) -> Result<(), crate::db::Error> {
    let clubs: Vec<(u32, &OsdkClubClubReport)> = club_report.iter()
        .map(|(k, c)| ((if c.club_id != 0 { c.club_id } else { *k as i64 }) as u32, c)).collect();
    let playing: HashSet<u32> = db.members_of(roster).await?.into_iter().map(|m| m.club_id).collect();
    if clubs[0].0 == clubs[1].0 || !clubs.iter().all(|(c, _)| playing.contains(c)) {
        log_info!("Clubs", "club game {game}: the report names a club none of the game's players is in; ignored");
        return Ok(());
    }
    // The game states no result itself (its flags stay 0): the score decides, and a game that
    // went to overtime (or a shootout) is an overtime loss for the loser.
    let overtime = report.game_info_report.ovrt != 0 || report.game_info_report.shoo != 0;
    let mut ordered = clubs.clone();
    ordered.sort_by_key(|(c, _)| *c);
    let claim = ordered.iter().map(|(c, l)| format!("{c}:{}", l.score)).collect::<Vec<_>>().join("|") + if overtime { "|OT" } else { "" };
    if !clubs_agree(srv, db, game, reporter, clubs[0].0, clubs[1].0, &claim).await? || !first_record(game) {
        return Ok(());
    }
    log_info!("Clubs", "club game {game}: {}", clubs.iter().map(|(c, l)|
        format!("club {c} {} (W{} L{} OTL{})", l.score, l.wins, l.losses, l.overtime_losses)).collect::<Vec<_>>().join(" vs "));
    let mut named = Vec::new();
    for (c, l) in &clubs {
        named.push((*c, club_name(db, *c).await?, l.score as i32, l.home != 0));
    }
    let home = named.iter().find(|n| n.3).unwrap_or(&named[0]).clone();
    let away = named.iter().find(|n| n.0 != home.0).cloned().expect("two different clubs");
    post_club_game(srv, match_id, &home, &away, overtime);
    for i in 0..2 {
        let ((club, line), oppo) = (&clubs[i], &clubs[1 - i]);
        let result = if line.wins > 0 { "W" } else if line.overtime_losses > 0 { "OTL" } else if line.losses > 0 { "L" }
            else if line.score > oppo.1.score { "W" } else if overtime { "OTL" } else { "L" };
        db.record_club_game(*club, result, oppo.0, &named[1 - i].1).await?;
    }
    Ok(())
}

/// Not recorded before (C# `Recorded.TryAdd`), forgetting all past 1000 games.
fn first_record(game: u64) -> bool {
    let mut r = recorded().lock().unwrap();
    if r.len() > 1000 {
        r.clear();
    }
    r.insert(game)
}

async fn club_name(db: &Db, club: u32) -> Result<String, crate::db::Error> {
    let r = db.rows("SELECT name FROM clubs WHERE club_id = $1::bigint", &[&club.to_string()]).await?;
    Ok(r.first().map(|r| r.get(0)).unwrap_or_default())
}

/// Clubs.ClubsAgree: once a player of each club reported the same result (Log too: one player's
/// report must not decide a club game); always with GameReportTrust Off.
#[allow(clippy::too_many_arguments)]
async fn clubs_agree(srv: &Server, db: &Db, game: u64, reporter: i64, a: u32, b: u32, claim: &str) -> Result<bool, crate::db::Error> {
    if srv.cfg.game_report_trust.eq_ignore_ascii_case("Off") {
        return Ok(true);
    }
    let club = db.members_of(&[reporter]).await?.into_iter().map(|m| m.club_id).find(|c| *c == a || *c == b).unwrap_or(0);
    let agreement = if club == 0 { Agreement::Waiting } else { club_claim(game, club, claim) };
    if club == 0 {
        log_info!("Clubs", "game {game} (EASHL club game): report from a player of neither club does not count");
    } else if agreement == Agreement::Disagreed {
        log_info!("Clubs", "game {game} (EASHL club game): the clubs' reports disagree; waiting for reports that agree");
    }
    Ok(agreement == Agreement::Agreed)
}

/// ResultForwarder.ClubGame: for the website's club standings and recent club games, keyed by the
/// match UUID (the match server counts a retried post once).
fn post_club_game(srv: &Arc<Server>, match_id: &str, home: &(u32, String, i32, bool), away: &(u32, String, i32, bool), overtime: bool) {
    if srv.cfg.match_server_url.is_empty() || srv.cfg.match_server_key.is_empty() {
        return;
    }
    let body = json!({
        "game_id": match_id,
        "home": {"id": home.0, "name": home.1, "score": home.2},
        "away": {"id": away.0, "name": away.1, "score": away.2},
        "overtime": overtime,
    });
    let (srv, key) = (srv.clone(), match_id.to_string());
    tokio::spawn(async move { result_queue::post(&srv, "/api/server/club-game", &key, body.to_string()).await });
}
