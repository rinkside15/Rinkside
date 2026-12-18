//! Matchmaking (C# GameManager's queue): searches wait in a queue that every 5 s first fills open
//! lobbies of their mode, then pairs searches that agree on the match rules (mode, roster version,
//! club rules, practice club). The first of a pair hosts; the guest joins a second later.

use std::collections::HashMap;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::Duration;

use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::components::game_manager::{refuse_new_game, signed_in};
use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_SYSTEM};
use crate::net::Conn;
use crate::state::games::{self, *};
use crate::state::{ranked, Player, Server};

/// The rules two searches (or a search and an open game) must agree on.
const MATCH_RULES: [&str; 4] = ["OSDK_gameMode", "OSDK_rosterVersion", "ClubRules", "ClubIDPractice"];
/// A Versus search right after a team select split that left this player behind is refused once.
const SEARCH_AFTER_SPLIT: Duration = Duration::from_secs(30);

/// No practice club is "" (a search may also say 0).
pub fn normal(rule: &str, v: &str) -> String {
    if rule == "ClubIDPractice" && v == "0" { String::new() } else { v.to_string() }
}

/// A rule's first desired value; "" when the search does not name it.
pub fn rule(r: &StartMatchmakingRequest, name: &str) -> String {
    let v = r.criteria_data.generic_rule_prefs_list.iter().flatten().find(|p| p.rule_name.as_deref() == Some(name))
        .and_then(|p| p.desired_values.as_ref()?.first().cloned()).unwrap_or_default();
    normal(name, &v)
}

pub fn start_matchmaking(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let r = StartMatchmakingRequest::from_struct(req)?;
    let p = signed_in(srv, conn)?;
    crate::components::game_manager::refuse_observer(&p)?;
    refuse_new_game(srv, &p.name, "startMatchmaking")?;
    let with = companions(&p, r.group_id.id);
    let mut gm = srv.gm.lock().unwrap();
    // Searching again after a failed match: leave that game first.
    if let Some(g) = gm.game_of(&p) {
        remove(srv, &mut gm, g, &p, PlayerRemovedReason::PLAYER_LEFT, false);
    }
    if let Some(left) = gm.split.remove(&conn.id) {
        if rule(&r, "OSDK_gameMode") == "1" && left.elapsed() <= SEARCH_AFTER_SPLIT {
            log_info!("GameManager", "{}: search refused, it followed a team select split by {:.1} s", p.name, left.elapsed().as_secs_f64());
            return Err(Fail::Code(GM_ERR_NO_JOINABLE_GAMES));
        }
    }
    // C# reads the mode's first value unchecked: a search without one is ERR_SYSTEM.
    let mode = r.criteria_data.generic_rule_prefs_list.iter().flatten().find(|x| x.rule_name.as_deref() == Some("OSDK_gameMode"))
        .and_then(|x| x.desired_values.as_ref()?.first().cloned()).ok_or(Fail::Code(ERR_SYSTEM))?;
    let roster = rule(&r, "OSDK_rosterVersion");
    log_info!("GameManager", "{}: searching (mode {mode}, roster {})", p.name, roster.chars().take(6).collect::<String>());
    let club_rules = rule(&r, "ClubRules");
    let detail = (!club_rules.is_empty() && club_rules != "abstain").then(|| {
        let attribs: Vec<String> = r.game_attribs.iter().flatten().map(|(k, v)| format!("{k}={v}")).collect();
        let rules: Vec<String> = r.criteria_data.generic_rule_prefs_list.iter().flatten()
            .map(|x| format!("{}={}", x.rule_name.as_deref().unwrap_or(""), x.desired_values.iter().flatten().cloned().collect::<Vec<_>>().join("/"))).collect();
        (attribs, rules)
    });
    let (group, brings) = (r.group_id.id, with.len());
    let session = gm.enqueue(p.clone(), r, with);
    if brings > 0 || detail.is_some() {
        let (attribs, rules) = detail.unwrap_or_default();
        log_info!("GameManager", "{}: group {group} brings {brings}, attribs {}, rules {}", p.name, attribs.join(","), rules.join(","));
    }
    Ok(StartMatchmakingResponse { session_id: session }.to_struct())
}

/// A search made for a group (an EASHL club's lobby) brings the group's other members along, only
/// when its searcher is one of them: any search naming a group used to pull its members out of
/// their games.
fn companions(p: &Player, group: i64) -> Vec<Arc<Player>> {
    let members = if group <= 0 { Vec::new() } else { crate::components::playgroups::players_of(group as u64) };
    if members.iter().any(|m| m.id() == p.id()) { members.into_iter().filter(|m| m.id() != p.id()).collect() } else { Vec::new() }
}

/// The rest of a group whose searcher found the game follow them in, told so as the group's members
/// (indirect matchmaking), half a second apart.
async fn add_companions(srv: &Arc<Server>, game: u64, leader: &Queued) -> Result<(), String> {
    for m in &leader.companions {
        let there = srv.gm.lock().unwrap().games.get(&game).is_some_and(|g| g.has(m));
        if !m.conn.is_open() || there {
            continue;
        }
        log_info!("GameManager", "match: {} follows {}", m.name, leader.player.name);
        tokio::time::sleep(Duration::from_millis(500)).await;
        games::join(srv, game, m, group_reason(leader), None).await.map_err(|e| format!("error 0x{e:08X}"))?;
    }
    Ok(())
}

fn group_reason(leader: &Queued) -> GameSetupReason {
    GameSetupReason::IndirectMatchmakingSetupContext(Box::new(IndirectMatchmakingSetupContext {
        fit_score: 10, matchmaking_result: MatchmakingResult::SUCCESS_JOINED_EXISTING_GAME, max_possible_fit_score: 10,
        session_id: leader.session, user_group_id: leader.req.group_id, user_session_id: 0, ..Default::default()
    }))
}

fn failed(session: u32) -> NotifyMatchmakingFailed {
    NotifyMatchmakingFailed { matchmaking_result: MatchmakingResult::SESSION_TERMINATED, session_id: session as u64, ..Default::default() }
}

pub fn cancel_matchmaking(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let r = CancelMatchmakingRequest::from_struct(req)?;
    let p = signed_in(srv, conn)?;
    let mut gm = srv.gm.lock().unwrap();
    // No search left to cancel (matched, ended by draining, or refused): an error, as C# answers.
    let Some(q) = gm.queued(&p).map(|q| q.session) else {
        log_info!("GameManager", "{}: cancelMatchmaking {}, no search queued", p.name, r.matchmaking_session_id);
        return Err(Fail::Code(GM_ERR_UNKNOWN_MATCHMAKING_SESSION_ID));
    };
    gm.dequeue(p.id());
    notify(&p, N_MATCHMAKING_FAILED, &failed(q), true);
    Ok(Struct::new())
}

/// Draining: the searches still waiting end as a cancelled search does.
pub fn end_searches(srv: &Server) {
    let mut gm = srv.gm.lock().unwrap();
    for q in std::mem::take(&mut gm.queue) {
        log_info!("GameManager", "{}: search ended (draining)", q.player.name);
        notify(&q.player, N_MATCHMAKING_FAILED, &failed(q.session), true);
    }
}

/// A search taken out of the queue whose game could not be made or joined ends as a cancelled one.
fn search_failed(gm: &Gm, q: &Queued, game: Option<u64>) {
    if game.and_then(|g| gm.games.get(&g)).is_some_and(|g| g.has(&q.player)) {
        return;
    }
    notify(&q.player, N_MATCHMAKING_FAILED, &failed(q.session), true);
}

pub async fn run(srv: Arc<Server>) {
    let mut tick = tokio::time::interval(Duration::from_secs(5));
    tick.tick().await;
    loop {
        tick.tick().await;
        if srv.draining.load(Ordering::SeqCst) {
            continue;
        }
        let mut gm = srv.gm.lock().unwrap();
        if gm.queue.is_empty() {
            continue;
        }
        join_open_games(&srv, &mut gm);
        if gm.queue.len() <= 1 {
            continue;
        }
        // A search whose game went away (crash, closed window) must not be matched.
        let all: Vec<Queued> = std::mem::take(&mut gm.queue).into_iter().filter(|q| q.player.conn.is_open()).collect();
        let mut groups: Vec<(String, Vec<Queued>)> = Vec::new();
        for q in all {
            let key = MATCH_RULES.iter().map(|r| rule(&q.req, r)).collect::<Vec<_>>().join("|");
            match groups.iter_mut().find(|(k, _)| *k == key) {
                Some((_, g)) => g.push(q),
                None => groups.push((key, vec![q])),
            }
        }
        for (_, mut users) in groups {
            while users.len() >= 2 {
                // An EASHL club game is two different clubs (OSDK_clubIdInverse is the club).
                let club = rule(&users[0].req, "OSDK_clubIdInverse");
                let Some(bi) = (1..users.len()).find(|&i| club.is_empty() || rule(&users[i].req, "OSDK_clubIdInverse") != club) else {
                    gm.queue.push(users.remove(0));
                    continue;
                };
                let b = users.remove(bi);
                let a = users.remove(0);
                // An EASHL practice is one club's game: every member who searched goes into it.
                let rest = if !rule(&a.req, "ClubIDPractice").is_empty() { std::mem::take(&mut users) } else { Vec::new() };
                log_info!("GameManager", "match: {} (host) vs {}{}", a.player.name, b.player.name,
                    rest.iter().map(|r| format!(", {}", r.player.name)).collect::<String>());
                tokio::spawn(to_matchmaking_game(srv.clone(), a, b, rest));
            }
            gm.queue.extend(users);
        }
    }
}

/// A search first fills an open lobby of its mode.
fn join_open_games(srv: &Arc<Server>, gm: &mut Gm) {
    let mut reserved: HashMap<u64, usize> = HashMap::new();
    let mut i = 0;
    while i < gm.queue.len() {
        let q = &gm.queue[i];
        let open = q.player.conn.is_open().then(|| gm.games.values().find(|g| open_for(gm, g, q, &reserved)).map(Game::id)).flatten();
        let Some(id) = open else {
            i += 1;
            continue;
        };
        let q = gm.queue.remove(i);
        *reserved.entry(id).or_default() += q.size();
        log_info!("GameManager", "match: {} joins open game {id}", q.player.name);
        tokio::spawn(join_open_game(srv.clone(), id, q));
    }
}

fn open_for(gm: &Gm, g: &Game, q: &Queued, reserved: &HashMap<u64, usize>) -> bool {
    let d = &g.data;
    if d.game_settings.0 & GameSettings::OpenToMatchmaking.0 == 0 || !lobby(d.game_state) {
        return false;
    }
    // A club game is its two clubs' lobbies, never open to a third.
    if rule(&q.req, "OSDK_gameMode") == "5" || g.member_by_id(q.player.id()).is_some() {
        return false;
    }
    // A Versus lobby whose opponent left team select may have nobody at the controller.
    if g.members.iter().any(|m| gm.split.contains_key(&m.player.conn.id)) || d.game_attribs.is_none() {
        return false;
    }
    if MATCH_RULES.iter().any(|r| normal(r, g.attr(r).unwrap_or("")) != rule(&q.req, r)) {
        return false;
    }
    g.members.len() + reserved.get(&g.id()).copied().unwrap_or(0) + q.size() <= g.player_capacity()
}

/// Its rank label, when the game is a ranked one.
async fn display(srv: &Server, game: u64, name: &str) -> Option<ranked::Display> {
    let ranked = srv.gm.lock().unwrap().games.get(&game).is_some_and(Game::is_ranked);
    if ranked { ranked::fetch(&srv.cfg, name).await } else { None }
}

async fn join(srv: &Arc<Server>, game: u64, q: &Queued, reason: GameSetupReason) -> Result<(), String> {
    let d = display(srv, game, &q.player.name).await;
    games::join(srv, game, &q.player, reason, d.as_ref()).await.map_err(|e| format!("error 0x{e:08X}"))
}

async fn join_open_game(srv: Arc<Server>, game: u64, q: Queued) {
    let r = async {
        join(&srv, game, &q, matchmaking_reason(q.session, MatchmakingResult::SUCCESS_JOINED_EXISTING_GAME)).await?;
        add_companions(&srv, game, &q).await
    }.await;
    if let Err(e) = r {
        log_warn!("GameManager", "{} could not join game {game}: {e}", q.player.name);
        search_failed(&srv.gm.lock().unwrap(), &q, Some(game));
    }
}

/// A search asks for its topology: Team Play, Drop-In and club games a dedicated server; every
/// other online game too when VersusOnGameServer is on (game_manager::on_game_server); else the
/// configured one.
fn topology_for(srv: &Server, r: &StartMatchmakingRequest) -> Topology {
    let size = r.criteria_data.game_size_rule_prefs.max_player_capacity;
    if r.network_topology == GameNetworkTopology::CLIENT_SERVER_DEDICATED && size > 2 {
        return Topology::Dedicated;
    }
    if super::game_manager::on_game_server(srv, &rule(r, "OSDK_gameMode")) {
        return Topology::Dedicated;
    }
    Topology::parse(&srv.cfg.zamboni_topology)
}

/// The game a search makes (ServerGame.CreateMatchmadeAsync): its rules' first values as the game's
/// attributes (a rule named twice, unnamed or with no value is left out), sized as it asks.
fn matchmade_request(r: &StartMatchmakingRequest, topology: Topology) -> CreateGameRequest {
    let mut attribs: Vec<(String, String)> = Vec::new();
    for x in r.criteria_data.generic_rule_prefs_list.iter().flatten() {
        if let (Some(n), Some(v)) = (&x.rule_name, x.desired_values.as_ref().and_then(|v| v.first())) {
            if !attribs.iter().any(|(k, _)| k == n) {
                set_attr(&mut attribs, n, v.clone());
            }
        }
    }
    CreateGameRequest {
        entry_criteria_map: r.entry_criteria_map.clone(),
        game_attribs: Some(attribs),
        game_entry_type: r.game_entry_type,
        game_protocol_version_string: r.game_protocol_version_string.clone(),
        game_settings: r.game_settings,
        host_network_address_list: Some(vec![]),
        ignore_entry_criteria_with_invite: r.ignore_entry_criteria_with_invite,
        joining_slot_type: SlotType::SLOT_PUBLIC,
        max_player_capacity: r.max_player_capacity,
        mesh_attribs: Some(vec![]),
        network_topology: if topology == Topology::Dedicated { GameNetworkTopology::CLIENT_SERVER_DEDICATED } else { GameNetworkTopology::CLIENT_SERVER_PEER_HOSTED },
        presence_mode: PresenceMode::PRESENCE_MODE_STANDARD,
        queue_capacity: 0,
        // 2 for Versus, up to 12 for Team Play and Drop-In (more searchers join it as an open game).
        slot_capacities: Some(vec![0, r.criteria_data.game_size_rule_prefs.max_player_capacity.max(2)]),
        voip_network: VoipTopology::VOIP_DISABLED,
        ..Default::default()
    }
}

/// A head-to-head search (not a team mode's dedicated game) that plays on a game server.
fn head_to_head(srv: &Server, r: &StartMatchmakingRequest) -> bool {
    let size = r.criteria_data.game_size_rule_prefs.max_player_capacity;
    !(r.network_topology == GameNetworkTopology::CLIENT_SERVER_DEDICATED && size > 2)
        && super::game_manager::on_game_server(srv, &rule(r, "OSDK_gameMode"))
}

/// `PeerIfFaster`: peer hosted when the two games reach each other directly faster than both reach
/// the server (PeerWhenFaster, PeerMarginMs); else the game server. Takes up to a few seconds.
async fn peer_if_faster(srv: &Server, a: &Queued, b: &Queued, topology: Topology) -> Topology {
    if !srv.cfg.peer_when_faster || srv.cfg.match_server_url.is_empty() {
        return topology;
    }
    let (na, nb) = (&a.player.name, &b.player.name);
    match crate::links::matchserver::peer_probe(&srv.cfg, a.player.user.external_id, b.player.user.external_id).await {
        Err(why) => {
            log_info!("GameManager", "match: {na} vs {nb}: no direct probe ({why}), game server");
            topology
        }
        Ok((direct, sa, sb)) => {
            let m = srv.cfg.peer_margin_ms;
            let peer = direct >= 0 && sa >= 0 && sb >= 0 && direct + m < sa && direct + m < sb;
            log_info!(
                "GameManager",
                "match: {na} vs {nb}: direct {direct} ms, server {sa}/{sb} ms, margin {m} -> {}",
                if peer { "peer hosted" } else { "game server" }
            );
            if peer { Topology::PeerHosted } else { topology }
        }
    }
}

async fn to_matchmaking_game(srv: Arc<Server>, host: Queued, guest: Queued, more: Vec<Queued>) {
    let mut made = None;
    let r: Result<(), String> = async {
        let mut topology = topology_for(&srv, &host.req);
        if topology == Topology::Dedicated && more.is_empty() && head_to_head(&srv, &host.req) {
            topology = peer_if_faster(&srv, &host, &guest, topology).await;
        }
        let id = games::create_linked(&srv, &host.player, matchmade_request(&host.req, topology), topology, true).await.ok_or("no slots")?;
        made = Some(id);
        join(&srv, id, &host, matchmaking_reason(host.session, MatchmakingResult::SUCCESS_CREATED_GAME)).await?;
        tokio::time::sleep(Duration::from_secs(1)).await;
        join(&srv, id, &guest, matchmaking_reason(guest.session, MatchmakingResult::SUCCESS_JOINED_EXISTING_GAME)).await?;
        add_companions(&srv, id, &host).await?;
        add_companions(&srv, id, &guest).await?;
        for joiner in &more {
            let room = srv.gm.lock().unwrap().games.get(&id).is_some_and(Game::has_space);
            if !joiner.player.conn.is_open() || !room {
                continue;
            }
            tokio::time::sleep(Duration::from_millis(500)).await;
            join(&srv, id, joiner, matchmaking_reason(joiner.session, MatchmakingResult::SUCCESS_JOINED_EXISTING_GAME)).await?;
            add_companions(&srv, id, joiner).await?;
        }
        Ok(())
    }.await;
    if let Err(e) = r {
        log_warn!("GameManager", "match: game for {} failed: {e}", host.player.name);
        let gm = srv.gm.lock().unwrap();
        for q in [&host, &guest].into_iter().chain(&more) {
            search_failed(&gm, q, made);
        }
    }
}
