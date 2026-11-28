//! HUT Online Seasons (C# SportsSeasonsComponent, 2070, and SportsCupsComponent, 2069): ten
//! divisions of ten-game seasons; enough points hold a division, more promote, the most win its
//! title. A club's record is the user setting "HutSeason", as C#'s System.Text.Json writes it.
//! Registered with the database off too, as in C# (every record then new, no standings).

use std::collections::HashMap;
use std::sync::{Arc, Mutex, OnceLock};

use blaze_proto::tdf::Value;
use blaze_proto::types::*;
use blaze_proto::{Message, Struct};
use serde_json::{json, Value as Json};

use super::schema::SEASON_KEY;
use super::Hut;
use crate::args;
use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_SYSTEM};
use crate::net::Conn;
use crate::state::Server;

pub const SEASONS: u16 = 2070;
pub const CUPS: u16 = 2069;
pub const SEASON_ID: i32 = 1;
const GAMES_PER_SEASON: i32 = 10;
const DIVISIONS: i32 = 10;
const POINTS_WIN: i32 = 2;
const POINTS_OTL: i32 = 1;
const POINTS_TIE: i32 = 1;
const POINTS_LOSS: i32 = 0;

/// Division 1 is the top.
fn division(id: i32) -> BlazeDivision {
    BlazeDivision {
        id,
        name: Some(format!("Division {id}")),
        short_name: Some(format!("Div {id}")),
        abbreviation: Some(format!("D{id}")),
        sort_name: Some(format!("{id:02}")),
        group_id: 1,
        cup_id: 0,
        next_id: if id > 1 { id - 1 } else { 0 },
        previous_id: if id < DIVISIONS { id + 1 } else { 0 },
        hold_points: if id == DIVISIONS { 0 } else { 8 },
        promotion_points: if id == 1 { 0 } else { 12 },
        title_points: 16,
        last_title: id == 1,
        reward_hold: 500 + (DIVISIONS - id) * 100,
        reward_promotion: 1000 + (DIVISIONS - id) * 150,
        reward_title: 2000 + (DIVISIONS - id) * 250,
        reward_relegation: 0,
    }
}

/// A club's season (C# `Record`).
#[derive(Clone, Copy)]
pub struct Record {
    season: i32,
    division: i32,
    wins: i32,
    losses: i32,
    otl: i32,
    ties: i32,
    goals_for: i32,
    goals_against: i32,
    prev_season: i32,
    prev_wins: i32,
    prev_losses: i32,
    prev_otl: i32,
    prev_ties: i32,
    prev_points: i32,
    prev_division: i32,
}

impl Default for Record {
    fn default() -> Self {
        Record { season: 1, division: DIVISIONS, wins: 0, losses: 0, otl: 0, ties: 0, goals_for: 0, goals_against: 0, prev_season: 0,
            prev_wins: 0, prev_losses: 0, prev_otl: 0, prev_ties: 0, prev_points: 0, prev_division: 0 }
    }
}

impl Record {
    fn games(&self) -> i32 {
        self.wins + self.losses + self.otl + self.ties
    }

    fn points(&self) -> i32 {
        self.wins * POINTS_WIN + self.otl * POINTS_OTL + self.ties * POINTS_TIE + self.losses * POINTS_LOSS
    }

    /// C#'s JSON: its properties in declaration order, the computed Games and Points too.
    fn to_json(self) -> String {
        json!({"Season": self.season, "Division": self.division, "Wins": self.wins, "Losses": self.losses,
            "OvertimeLosses": self.otl, "Ties": self.ties, "GoalsFor": self.goals_for, "GoalsAgainst": self.goals_against,
            "PrevSeason": self.prev_season, "PrevWins": self.prev_wins, "PrevLosses": self.prev_losses,
            "PrevOvertimeLosses": self.prev_otl, "PrevTies": self.prev_ties, "PrevPoints": self.prev_points,
            "PrevDivision": self.prev_division, "Games": self.games(), "Points": self.points()}).to_string()
    }

    /// A record C# or this server wrote; anything unreadable is a new record (as C#).
    fn from_json(s: &str) -> Option<Record> {
        let Ok(Json::Object(m)) = serde_json::from_str::<Json>(s) else { return None };
        let d = Record::default();
        let i = |k: &str, def: i32| m.get(k).and_then(Json::as_i64).map(|v| v as i32).unwrap_or(def);
        Some(Record {
            season: i("Season", d.season), division: i("Division", d.division), wins: i("Wins", 0), losses: i("Losses", 0),
            otl: i("OvertimeLosses", 0), ties: i("Ties", 0), goals_for: i("GoalsFor", 0), goals_against: i("GoalsAgainst", 0),
            prev_season: i("PrevSeason", 0), prev_wins: i("PrevWins", 0), prev_losses: i("PrevLosses", 0),
            prev_otl: i("PrevOvertimeLosses", 0), prev_ties: i("PrevTies", 0), prev_points: i("PrevPoints", 0),
            prev_division: i("PrevDivision", 0),
        })
    }

    fn info(&self) -> CurrentSeasonInfo {
        CurrentSeasonInfo {
            season: self.season, division: self.division, wins: self.wins, losses: self.losses, overtime_losses: self.otl,
            ties: self.ties, games_played: self.games(), goals_for: self.goals_for, goals_against: self.goals_against,
            season_points: self.points(), ranking_points: self.points(), prev_season: self.prev_season, prev_wins: self.prev_wins,
            prev_losses: self.prev_losses, prev_overtime_losses: self.prev_otl, prev_ties: self.prev_ties, prev_points: self.prev_points,
            prev_playoff_points: 0,
        }
    }
}

async fn load(srv: &Server, user: i64) -> Record {
    let Some(db) = srv.db.as_ref().filter(|_| user != 0) else { return Record::default() };
    match db.user_setting(user, SEASON_KEY).await {
        Ok(s) => Record::from_json(&s).unwrap_or_default(),
        Err(e) => {
            log_warn!("SportsSeasonsComponent", "{user}: season record not read: {e}");
            Record::default()
        }
    }
}

/// A season game's goals, from its HUT game report (which comes before the result), by player.
fn goals() -> &'static Mutex<HashMap<i64, (i32, i32)>> {
    static G: OnceLock<Mutex<HashMap<i64, (i32, i32)>>> = OnceLock::new();
    G.get_or_init(Default::default)
}

/// A HUT season game's report (GameReportingComponent's hook): only a matchmade HUT game, only
/// its players' lines, and (ReportTrust not Off) each player's own goals from their own report.
pub fn note_report(srv: &Server, game: u64, game_type: &str, lines: Option<&[(Value, Value)]>, reporter: i64) {
    if game_type != "gameType6" || srv.cfg.hut_sandbox_credits > 0 {
        return;
    }
    let season_game = srv.gm.lock().unwrap().games.get(&game).is_some_and(|g| g.matchmade && g.is_ultimate_team());
    let (Some(lines), Some(players), true) = (lines, crate::state::results::players(game), season_game) else { return };
    let all: Vec<(i64, i32)> = lines.iter().filter_map(|(k, v)| {
        let id = k.as_int()? as i64;
        let Value::Struct(s) = v else { return None };
        players.contains(&id).then(|| (id, s.int("SCOR").unwrap_or(0) as i32))
    }).collect();
    if all.len() != 2 {
        return;
    }
    let only = (!srv.cfg.game_report_trust.eq_ignore_ascii_case("Off")).then_some(reporter);
    let mut g = goals().lock().unwrap();
    if only.is_none_or(|o| o == all[0].0) {
        g.insert(all[0].0, (all[0].1, all[1].1));
    }
    if only.is_none_or(|o| o == all[1].0) {
        g.insert(all[1].0, (all[1].1, all[0].1));
    }
}

/// A season game's result (MatchResult: won 1 or 3, lost 2 or 5, a draw 4). The tenth game ends the
/// season: enough points hold the division (more go up, the most win its title, too few go down).
pub async fn record_result(srv: &Server, hut: &Hut, user: i64, result: u8) {
    let mut r = load(srv, user).await;
    match result {
        1 | 3 => r.wins += 1,
        2 | 5 => r.losses += 1,
        4 => r.otl += 1,
        _ => return,
    }
    if let Some((f, a)) = goals().lock().unwrap().remove(&user) {
        r.goals_for += f;
        r.goals_against += a;
    }
    let mut reward = 0;
    if r.games() >= GAMES_PER_SEASON {
        let d = division(r.division);
        let points = r.points();
        let mut next = r.division;
        if points >= d.title_points {
            reward = d.reward_title;
        }
        if d.promotion_points > 0 && points >= d.promotion_points {
            next = r.division - 1;
            reward = reward.max(d.reward_promotion);
        } else if points >= d.hold_points {
            reward = reward.max(d.reward_hold);
        } else if r.division < DIVISIONS {
            next = r.division + 1;
        }
        r = Record {
            season: r.season + 1, division: next, prev_season: r.season, prev_division: r.division, prev_points: points,
            prev_wins: r.wins, prev_losses: r.losses, prev_otl: r.otl, prev_ties: r.ties, ..Record::default()
        };
    }
    if let Some(db) = &srv.db {
        if let Err(e) = db.set_user_setting(user, SEASON_KEY, &r.to_json()).await {
            log_warn!("SportsSeasonsComponent", "{user}: season record not saved: {e}");
        }
    }
    if reward > 0 {
        if let Err(e) = hut.deposit(user, reward).await {
            log_warn!("SportsSeasonsComponent", "{user}: season reward not paid: {e:?}");
        }
    }
    log_info!("SportsSeasonsComponent", "HUT season: {user} {}season {} division {} {}-{}-{}",
        if reward > 0 { format!("season over, {reward} coins, ") } else { String::new() }, r.season, r.division, r.wins, r.losses, r.otl);
}

/// EASHL asks for a club by its club id (HUT by the player's Blaze id): the club's record.
async fn club_record(srv: &Server, member: i64) -> Option<Record> {
    if member <= 0 || member > u32::MAX as i64 {
        return None;
    }
    let rows = srv.db.as_ref()?.rows("SELECT wins, losses, otl FROM clubs WHERE club_id = $1::bigint", args![member]).await.ok()?;
    let r = rows.first()?;
    Some(Record { wins: r.get(0), losses: r.get(1), otl: r.get(2), ..Record::default() })
}

/// A HUT club in the standings: its name, this season's record and its all-time one.
pub struct Standing {
    pub user: i64,
    pub name: String,
    season: Record,
    wins: i32,
    losses: i32,
    otl: i32,
}

impl Standing {
    /// The HUT board's ranked stat and columns (StatsComponent): division, points, the season's
    /// record, goals for and against, the all-time record.
    pub fn board(&self) -> (String, Vec<String>) {
        let s = &self.season;
        (s.points().to_string(), vec![s.division.to_string(), s.points().to_string(), format!("{}-{}-{}", s.wins, s.losses, s.otl),
            format!("{}-{}", s.goals_for, s.goals_against), format!("{}-{}-{}", self.wins, self.losses, self.otl)])
    }
}

/// Every HUT club (hut_gamer_info: made at its first visit), best first: the top division, then
/// season points, goal difference, all-time wins (SportsSeasonsComponent.Standings).
pub async fn standings(srv: &Server) -> Vec<Standing> {
    let Some(db) = &srv.db else { return vec![] };
    let seasons: HashMap<i64, Record> = match db.rows("SELECT user_id, config_value FROM user_settings WHERE config_key = $1", &[SEASON_KEY]).await {
        Ok(rows) => rows.iter().filter_map(|r| Some((r.get::<_, i64>(0), Record::from_json(&r.get::<_, String>(1))?))).collect(),
        Err(_) => HashMap::new(),
    };
    // hut_general_info.stats: index 8 wins, 9 losses, 10 OTL (SQL arrays count from 1). HUT's
    // tables are not there when it is off: no clubs.
    let Ok(rows) = db.rows("SELECT g.user_id, COALESCE(NULLIF(g.team_name, ''), g.user_id::text), \
        COALESCE(i.stats[9], 0), COALESCE(i.stats[10], 0), COALESCE(i.stats[11], 0) \
        FROM hut_gamer_info g LEFT JOIN hut_general_info i ON i.user_id = g.user_id", &[]).await else { return vec![] };
    let mut all: Vec<Standing> = rows.iter().map(|r| {
        let user: i64 = r.get(0);
        Standing { user, name: r.get(1), season: seasons.get(&user).copied().unwrap_or_default(), wins: r.get(2), losses: r.get(3), otl: r.get(4) }
    }).collect();
    let gd = |s: &Standing| s.season.goals_for - s.season.goals_against;
    all.sort_by(|a, b| a.season.division.cmp(&b.season.division).then(b.season.points().cmp(&a.season.points()))
        .then(gd(b).cmp(&gd(a))).then(b.wins.cmp(&a.wins)).then(a.user.cmp(&b.user)));
    all
}

pub async fn dispatch(srv: &Arc<Server>, conn: &Conn, command: u16, req: &Struct) -> Answer {
    match command {
        // reportGameResult, registerMember, deregisterMember
        1..=3 => Ok(Struct::new()),
        4 => {
            let groups = vec![DivisionGroup { id: 1, name: Some("Hockey Ultimate Team".into()), ..Default::default() }];
            Ok(SeasonConfig {
                season_id: SEASON_ID, member_type: 0, max_games: GAMES_PER_SEASON, matches_per_game: 1, points_win: POINTS_WIN,
                points_overtime_loss: POINTS_OTL, points_tie: POINTS_TIE, points_loss: POINTS_LOSS,
                divisions: Some((1..=DIVISIONS).map(division).collect()), groups: Some(groups), cups: Some(vec![]), trophies: Some(vec![]),
                ..Default::default()
            }.to_struct())
        }
        // getCurrentSeasonInfo, getOverallSeasonInfo: the same record.
        5 | 6 => {
            let q = SeasonMemberRequest::from_struct(req)?;
            if let Some(c) = club_record(srv, q.member_id).await {
                return Ok(c.info().to_struct());
            }
            let member = if q.member_id != 0 { q.member_id } else { srv.player_of(conn).map(|p| p.id()).unwrap_or(0) };
            Ok(load(srv, member).await.info().to_struct())
        }
        7 => Ok(RecentGames { games: Some(vec![]) }.to_struct()),
        // How many clubs each division holds (the World Table); a club with no season game yet is
        // in the bottom division.
        8 => {
            let mut sizes: Vec<(i32, i32)> = (1..=DIVISIONS).map(|d| (d, 0)).collect();
            for r in standings(srv).await {
                if let Some(s) = sizes.iter_mut().find(|s| s.0 == r.season.division) {
                    s.1 += 1;
                }
            }
            Ok(DivisionSizes { division_sizes: Some(sizes) }.to_struct())
        }
        _ => Err(Fail::Code(ERR_SYSTEM)),
    }
}

/// SportsCups: no cup runs, so a club is in none.
pub fn cups_dispatch(command: u16) -> Answer {
    match command {
        1 => Ok(CupInfo { season_id: SEASON_ID as u32, ..Default::default() }.to_struct()),
        _ => Ok(Struct::new()),
    }
}
