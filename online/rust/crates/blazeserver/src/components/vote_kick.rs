//! Vote kick (C# `Components/Blaze/VoteKick.cs`), Online Team Play only: OSDK_gameMode 3 on a
//! dedicated relay, never EASHL club games (5) or Versus. The game's players talk to it over chat
//! (MessagingComponent): type 'vkck', the line in attribute 0xFF02 (online/client/match/vote_kick.cpp on the game side).
//!   game -> server: "side\t<0|1>" (its own side, at each match setup), "start\t<gamertag>", "yes", "no"
//!   server -> game: "vote\t<target>\t<starter>\t<yes>\t<needed>\t<seconds left>\t<your vote: 0 none, 1 yes, 2 no, 3 the target>"
//!                   "passed\t<target>", "failed\t<target>\t<why>", "refused\t<why>"
//! A vote stays inside one team: a player can only start one against a player on their own side
//! (each copy reports its side), the target's other teammates are the voters, the starter votes
//! yes, and only the voters and the target see it; the target goes only when every voter still
//! in the game said yes (one no, the target leaving or 30 s ends it). The relay
//! then drops the target as its lag kick does (its PlayerLeaving takes them out of the Blaze game);
//! a target the relay does not have is removed here after 3 s.

use std::collections::{HashMap, HashSet};
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use blaze_proto::tdf::{ObjectId, ObjectType};
use blaze_proto::types::*;

use crate::links::gameserver;
use crate::log::{log_info, log_warn};
use crate::state::games::{self, now_s, Gm, Topology};
use crate::state::{Player, Server, USER_SESSIONS};

pub const VOTE_TYPE: u32 = 0x766B636B; // 'vkck'
const TEXT: u32 = 0xFF02;
const VOTE_TIME: Duration = Duration::from_secs(30);
const STARTER_COOLDOWN: Duration = Duration::from_secs(60);
/// The relay drops the target at once; this is how long Blaze waits for its PlayerLeaving.
const RELAY_GRACE: Duration = Duration::from_secs(3);
/// Voters besides the target: a team needs 3 players, so one player can't remove their only teammate.
const MIN_VOTERS: usize = 2;

struct Vote {
    serial: u64,
    target: i64,
    target_name: String,
    starter_name: String,
    voters: HashSet<i64>,   // the target's teammates
    audience: HashSet<i64>, // the voters and the target (who see the vote)
    ballots: HashMap<i64, bool>,
    ends: Instant,
}

/// Under the games lock (Gm).
#[derive(Default)]
pub struct Votes {
    by_game: HashMap<u64, Vote>,
    refused_until: HashMap<i64, Instant>,
    /// Each player's side (0 or 1) in the game they reported it in.
    sides: HashMap<i64, (u64, i32)>,
    serial: u64,
}

static NEXT_ID: AtomicU32 = AtomicU32::new(0x4000_0000);

fn send(to: &Player, text: &str) {
    let message = ChatServerMessage {
        message_id: NEXT_ID.fetch_add(1, Ordering::Relaxed) + 1,
        payload: ChatClientMessage {
            r#type: VOTE_TYPE,
            attr_map: Some(vec![(TEXT, text.to_string())]),
            target_ids: Some(vec![]),
            ..Default::default()
        },
        source: ObjectId { ty: ObjectType { component: USER_SESSIONS, ty: 1 }, id: 0 },
        source_name: Some("RinkSide".into()),
        timestamp: now_s() as u32,
        ..Default::default()
    };
    to.conn.notify(15, 1, &message, false);
}

fn players(gm: &Gm, game: u64) -> Vec<Arc<Player>> {
    gm.games.get(&game).map(|g| g.members.iter().map(|m| m.player.clone()).collect()).unwrap_or_default()
}

/// The players who see a vote: its voters and its target, those still in the game.
fn audience(gm: &Gm, game: u64, audience: &HashSet<i64>) -> Vec<Arc<Player>> {
    players(gm, game).into_iter().filter(|p| audience.contains(&p.id())).collect()
}

/// -1: unknown (not reported in this game yet: the match has not been set up).
fn side_of(votes: &Votes, game: u64, account: i64) -> i32 {
    votes.sides.get(&account).filter(|(g, _)| *g == game).map_or(-1, |(_, s)| *s)
}

/// The players of the game on the same side as `target`, the target left out.
fn teammates(votes: &Votes, g: &games::Game, game: u64, target: i64) -> HashSet<i64> {
    let side = side_of(votes, game, target);
    g.members.iter().map(|m| m.player.id())
        .filter(|&id| id != target && side >= 0 && side_of(votes, game, id) == side).collect()
}

fn online_team_play(g: &games::Game) -> bool {
    g.topology == Topology::Dedicated && g.attr("OSDK_gameMode") == Some("3")
}

/// A 'vkck' line from a player (never an observer: MessagingComponent stops those).
pub fn received(srv: &Arc<Server>, sender: &Arc<Player>, text: Option<&str>) {
    let Some(text) = text.filter(|t| !t.trim().is_empty()) else { return };
    let mut gm = srv.gm.lock().unwrap();
    let Some(game) = gm.game_of(sender) else { return };
    let parts: Vec<&str> = text.split('\t').collect();
    match parts[0] {
        "side" if parts.len() >= 2 => {
            if let Ok(side @ (0 | 1)) = parts[1].trim().parse::<i32>() {
                gm.votes.sides.insert(sender.id(), (game, side));
                log_info!("VoteKick", "game {game}: {} is on side {side}", sender.name);
            }
        }
        "start" if parts.len() >= 2 => start(srv, &mut gm, game, sender, parts[1].trim()),
        "yes" | "no" => ballot(srv, &mut gm, game, sender, parts[0] == "yes"),
        _ => {}
    }
}

fn start(srv: &Arc<Server>, gm: &mut Gm, game: u64, starter: &Arc<Player>, target_name: &str) {
    let g = &gm.games[&game];
    let target = g.members.iter().find(|m| m.player.name.eq_ignore_ascii_case(target_name)).map(|m| m.player.clone());
    let now = Instant::now();
    let refusal = if !online_team_play(g) {
        Some("Vote kick is only in Online Team Play.".to_string())
    } else if gm.votes.by_game.contains_key(&game) {
        Some("A vote is already going on.".into())
    } else if target.is_none() {
        Some(format!("No player called {target_name} in this game."))
    } else if target.as_ref().is_some_and(|t| t.id() == starter.id()) {
        Some("You can't vote yourself out.".into())
    } else if side_of(&gm.votes, game, starter.id()) < 0 {
        Some("Vote kick opens once the match has started.".into())
    } else if target.as_ref().is_some_and(|t| side_of(&gm.votes, game, t.id()) != side_of(&gm.votes, game, starter.id())) {
        Some("You can only vote out a player on your team.".into())
    } else if target.as_ref().is_some_and(|t| teammates(&gm.votes, g, game, t.id()).len() < MIN_VOTERS) {
        Some("Vote kick needs at least 3 players on your team.".into())
    } else {
        gm.votes.refused_until.get(&starter.id()).filter(|u| now < **u)
            .map(|u| format!("You can start another vote in {} s.", (*u - now).as_secs_f64().ceil() as u64))
    };
    if let Some(why) = refusal {
        log_info!("VoteKick", "game {game}: vote kick from {} against '{target_name}' refused: {why}", starter.name);
        return send(starter, &format!("refused\t{why}"));
    }
    let target = target.unwrap();
    let voters = teammates(&gm.votes, g, game, target.id());
    let audience: HashSet<i64> = voters.iter().copied().chain([target.id()]).collect();
    gm.votes.serial += 1;
    let serial = gm.votes.serial;
    let mut vote = Vote {
        serial, target: target.id(), target_name: target.name.clone(), starter_name: starter.name.clone(), voters, audience,
        ballots: HashMap::new(), ends: now + VOTE_TIME,
    };
    vote.ballots.insert(starter.id(), true);
    log_info!("VoteKick", "game {game}: {} started a vote to kick {} ({} voters)", starter.name, target.name, vote.voters.len());
    gm.votes.by_game.insert(game, vote);
    gm.votes.refused_until.insert(starter.id(), now + STARTER_COOLDOWN);
    let srv2 = srv.clone();
    srv.link.spawn(async move {
        tokio::time::sleep(VOTE_TIME).await;
        let mut gm = srv2.gm.lock().unwrap();
        if gm.votes.by_game.get(&game).is_some_and(|v| v.serial == serial) {
            end(&mut gm, game, "time ran out");
        }
    });
    decide(srv, gm, game);
}

fn ballot(srv: &Arc<Server>, gm: &mut Gm, game: u64, voter: &Player, yes: bool) {
    let Some(v) = gm.votes.by_game.get_mut(&game) else { return };
    let id = voter.id();
    if !v.voters.contains(&id) || v.ballots.contains_key(&id) {
        return;
    }
    v.ballots.insert(id, yes);
    log_info!("VoteKick", "game {game}: {} voted {} on kicking {}", voter.name, if yes { "yes" } else { "no" }, v.target_name);
    decide(srv, gm, game);
}

/// A player left the game: no longer a voter, or the target gone.
pub fn left(srv: &Arc<Server>, gm: &mut Gm, game: u64, account: i64) {
    let Some(v) = gm.votes.by_game.get_mut(&game) else { return };
    if account == v.target {
        end(gm, game, "left");
    } else if v.voters.remove(&account) {
        decide(srv, gm, game);
    }
}

fn end(gm: &mut Gm, game: u64, why: &str) {
    let Some(v) = gm.votes.by_game.remove(&game) else { return };
    log_info!("VoteKick", "game {game}: vote to kick {} failed: {why}", v.target_name);
    for p in audience(gm, game, &v.audience) {
        send(&p, &format!("failed\t{}\t{why}", v.target_name));
    }
}

fn decide(srv: &Arc<Server>, gm: &mut Gm, game: u64) {
    let Some(g) = gm.games.get(&game) else { return };
    let members: HashSet<i64> = g.members.iter().map(|m| m.player.id()).collect();
    let Some(v) = gm.votes.by_game.get_mut(&game) else { return };
    v.voters.retain(|id| members.contains(id));
    let yes = v.ballots.iter().filter(|(id, b)| **b && v.voters.contains(id)).count();
    let any_no = v.ballots.iter().any(|(id, b)| !*b && v.voters.contains(id));
    let needed = v.voters.len();
    if any_no {
        return end(gm, game, "someone voted no");
    }
    if needed < MIN_VOTERS {
        return end(gm, game, "not enough players left");
    }
    if yes >= needed {
        let v = gm.votes.by_game.remove(&game).unwrap();
        return kick(srv, gm, game, v);
    }
    let seconds = v.ends.saturating_duration_since(Instant::now()).as_secs_f64().ceil() as u64;
    let shown = v.audience.clone();
    for p in audience(gm, game, &shown) {
        let v = &gm.votes.by_game[&game];
        // The target sees the vote too (3: theirs, no ballot); the other team doesn't.
        let mine = if p.id() == v.target { 3 } else { v.ballots.get(&p.id()).map_or(0, |b| if *b { 1 } else { 2 }) };
        send(&p, &format!("vote\t{}\t{}\t{yes}\t{needed}\t{seconds}\t{mine}", v.target_name, v.starter_name));
    }
}

fn kick(srv: &Arc<Server>, gm: &mut Gm, game: u64, v: Vote) {
    log_warn!("VoteKick", "game {game}: the players voted {} out", v.target_name);
    for p in players(gm, game) {
        send(&p, &format!("passed\t{}", v.target_name));
    }
    let g = &gm.games[&game];
    let slot = g.member_by_id(v.target).map(|m| m.entry.slot_id);
    let relay = slot.is_some_and(|s| gameserver::kick(srv, g.uuid(), s));
    // The relay's PlayerLeaving removes them; if it doesn't (not on the relay yet, or gone), here.
    let srv2 = srv.clone();
    srv.link.spawn(async move {
        if relay {
            tokio::time::sleep(RELAY_GRACE).await;
        }
        let mut gm = srv2.gm.lock().unwrap();
        let Some(target) = gm.games.get(&game).and_then(|g| g.member_by_id(v.target)).map(|m| m.player.clone()) else { return };
        log_info!("VoteKick", "game {game}: removing {} from the Blaze game (vote kick)", v.target_name);
        games::remove(&srv2, &mut gm, game, &target, PlayerRemovedReason::PLAYER_KICKED, false);
    });
}
