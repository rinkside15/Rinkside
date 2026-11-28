//! GameReportingComponent (28) and GameReportingLegacyComponent (12): a game's report to the
//! database (db/reports.rs), a Versus result to the match server (state/results.rs) and the result
//! notification back. Who may report (GameReportTrust Log/Enforce): the game's own players, from
//! the rosters kept an hour (state/results.rs). Not ported: EASHL club records and the EASHL game
//! note (Clubs.NoteGameReport, NoteEashlGame), HUT season scores, telemetry's report event.

use std::sync::Arc;

use blaze_proto::types::*;
use blaze_proto::{Message, Struct, Value};

use crate::db::fields::info;
use crate::db::reports::REPORT;
use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_AUTHENTICATION_REQUIRED};
use crate::net::Conn;
use crate::state::{results, Server};

const REPORTING: u16 = 28;
const REPORTING_LEGACY: u16 = 12;
const NOTIFY_RESULT: u16 = 114;

/// ReportTrust.IsParticipant: Some(true) the reporter played in the game, Some(false) not, None
/// the server does not know the game.
fn participant(_srv: &Server, game: u64, reporter: i64) -> Option<bool> {
    results::players(game).map(|p| p.contains(&reporter))
}

fn mode_name(game_type: &str) -> &str {
    match game_type {
        "gameType1" => "Versus",
        "gameType2" => "Shootout",
        "gameType3" => "Team Play",
        "gameType6" => "HUT",
        t => t,
    }
}

/// GameReportingComponent.FromParticipant.
fn from_participant(srv: &Server, game: u64, game_type: &str, reporter: i64) -> bool {
    let trust = srv.cfg.game_report_trust.as_str();
    if trust.eq_ignore_ascii_case("Off") {
        return true;
    }
    match participant(srv, game, reporter) {
        Some(true) => true,
        None => {
            log_info!("GameReportingComponent", "game {game}: report for a game the server does not know dropped");
            false
        }
        Some(false) => {
            let enforce = trust.eq_ignore_ascii_case("Enforce");
            log_info!("GameReportingComponent", "game {game} ({}): report from a player not in the game {}", mode_name(game_type),
                if enforce { "dropped" } else { "(Enforce would drop it)" });
            !enforce
        }
    }
}

/// Enforce: only the reporter's own line (every game reports every player's line).
fn own_line_only(r: &mut GameReportingGameReport, reporter: i64) {
    let Some(var) = r.report.as_deref_mut() else { return };
    if info().by_tdf_id(var.tdf_id) != Some(REPORT) {
        return;
    }
    let Value::Struct(report) = &mut var.value else { return };
    for (t, v) in report.fields.iter_mut() {
        if *t == blaze_proto::tag("PLYR") {
            if let Value::Map(m) = v {
                m.items.retain(|(k, _)| k.as_int() == Some(reporter as i128));
            }
        }
    }
}

pub async fn submit_game_report(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let mut req = SubmitGameReportRequest::from_struct(req)?;
    let reporter = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?.user.account_id;
    let game = req.game_report.game_reporting_id;
    let game_type = req.game_report.game_type_name.clone().unwrap_or_default();
    if from_participant(srv, game, &game_type, reporter) {
        if let Some(db) = &srv.db {
            if srv.cfg.game_report_trust.eq_ignore_ascii_case("Enforce") {
                own_line_only(&mut req.game_report, reporter);
            }
            let _one_at_a_time = db.report_lock.lock().await;
            if let Err(e) = db.insert_report(&req.game_report, reporter as u64).await {
                // C# answers ERR_SYSTEM; the report is lost there too. The game gets its result.
                log_warn!("GameReportingComponent", "game {game}: report not stored: {e}");
            }
        }
        let lines = req.game_report.report.as_deref().and_then(|v| match (&v.value, info().by_tdf_id(v.tdf_id)) {
            (Value::Struct(s), Some(REPORT)) => s.map("PLYR"),
            _ => None,
        });
        let finished = req.finished_status == GameReportPlayerFinishedStatus::GAMEREPORT_FINISHED_STATUS_FINISHED;
        results::add(srv, game, &game_type, finished, lines, reporter);
        crate::hut::seasons::note_report(srv, game, &game_type, lines, reporter);
    }
    conn.notify(REPORTING, NOTIFY_RESULT, &GameReportingResultNotification {
        blaze_error: 0, final_result: true, game_history_id: game, game_reporting_id: game, custom_data: None,
    }, true);
    Ok(Struct::new())
}

pub async fn submit_legacy_game_report(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let mut req = GameReportingLegacyGameReport::from_struct(req)?;
    let reporter = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?.user.account_id;
    let game = req.game_reporting_id;
    let trust = srv.cfg.game_report_trust.as_str();
    let enforce = trust.eq_ignore_ascii_case("Enforce");
    let in_game = if trust.eq_ignore_ascii_case("Off") { Some(true) } else { participant(srv, game, reporter) };
    match in_game {
        None => log_info!("GameReportingLegacyComponent", "game {game} (legacy): report for a game the server does not know dropped"),
        Some(false) => log_info!("GameReportingLegacyComponent", "game {game} ({}, legacy): report from a player not in the game {}",
            mode_name(&format!("gameType{}", req.game_type_id)), if enforce { "dropped" } else { "(Enforce would drop it)" }),
        Some(true) => {}
    }
    if enforce {
        if let Some(m) = req.player_report_map.as_mut() {
            m.retain(|(id, _)| *id == reporter);
        }
    }
    if let (Some(db), Some(p)) = (&srv.db, in_game) {
        if p || !enforce {
            let _one_at_a_time = db.report_lock.lock().await;
            if let Err(e) = db.insert_legacy_report(&req, reporter).await {
                log_warn!("GameReportingLegacyComponent", "game {game}: report not stored: {e}");
            }
        }
    }
    conn.notify(REPORTING_LEGACY, NOTIFY_RESULT, &GameReportingLegacyResultNotification {
        blaze_error: 0, final_result: true, game_reporting_id: game,
    }, true);
    Ok(Struct::new())
}
