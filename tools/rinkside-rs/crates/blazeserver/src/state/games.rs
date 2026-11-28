//! Games (C# `ServerGame`, and `ServerManager`'s games and matchmaking queue): who is in which game,
//! the replicated game data and roster, and the notifications a join, a leave and a game's end
//! send, in C#'s order. One lock (`Server::gm`) holds every game, search and game list; nothing
//! under it waits (notifications only queue frames).
//!
//! A player is in one game at a time: joining one leaves any other (C# let a join lag a leave and
//! a disconnect left only one game).
//!
//! No game server link yet (ZProtocol, node link: next round): a game asking for a relay or a
//! dedicated server gets what C# gives it when the provider does not answer, a peer-hosted game.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::sync::Arc;
use std::time::Instant;

use blaze_proto::tdf::{ObjectId, ObjectType};
use blaze_proto::types::*;

use crate::log::log_info;
use crate::state::{Player, Server, NOTIFY_EXTENDED_DATA_UPDATE, USER_SESSIONS};

pub const GAME_MANAGER: u16 = 4;
pub const N_MATCHMAKING_FAILED: u16 = 10;
pub const N_GAME_REMOVED: u16 = 16;
pub const N_GAME_SETUP: u16 = 20;
pub const N_PLAYER_JOINING: u16 = 21;
pub const N_PLAYER_JOIN_COMPLETED: u16 = 30;
pub const N_PLAYER_REMOVED: u16 = 40;
pub const N_PLAYER_ATTRIB_CHANGE: u16 = 90;
pub const N_GAME_STATE_CHANGE: u16 = 100;
pub const N_GAME_SETTINGS_CHANGE: u16 = 110;
pub const N_GAME_SESSION_UPDATED: u16 = 115;
pub const N_GAME_PLAYER_STATE_CHANGE: u16 = 116;
pub const N_GAME_LIST_UPDATE: u16 = 201;
pub const N_ADMIN_LIST_CHANGE: u16 = 202;

pub const GM_ERR_INVALID_GAME_ID: u32 = 131076;
pub const GM_ERR_GAME_FULL: u32 = 262148;
pub const GM_ERR_PROTOCOL_MISMATCH: u32 = 655364;
pub const GM_ERR_GAME_IN_PROGRESS: u32 = 720900;
pub const GM_ERR_PERMISSION_DENIED: u32 = 1966084;
pub const GM_ERR_UNKNOWN_MATCHMAKING_SESSION_ID: u32 = 13172740;
pub const GM_ERR_NO_JOINABLE_GAMES: u32 = 13303812;

/// A peer-hosted Versus game's IN_GAME to its puck drop: loading and the intro (C#, measured).
const PEER_LOAD_AND_INTRO_SECONDS: f64 = 45.0;
/// EASHL 3 on 3: eight players at most whatever the slots (GameManager.ThreeOnThreePlayers).
const THREE_ON_THREE_PLAYERS: usize = 8;
const ACCOUNT_LOCALE: u32 = 1701729619;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Topology {
    PeerHosted,
    Relayed,
    Dedicated,
}

impl Topology {
    /// `ZamboniTopology` as the config names it (Enum.TryParse: anything else is PeerHosted).
    pub fn parse(s: &str) -> Topology {
        match s {
            "Relayed" => Topology::Relayed,
            "Dedicated" => Topology::Dedicated,
            _ => Topology::PeerHosted,
        }
    }

    fn blaze(self) -> GameNetworkTopology {
        match self {
            Topology::Dedicated => GameNetworkTopology::CLIENT_SERVER_DEDICATED,
            _ => GameNetworkTopology::CLIENT_SERVER_PEER_HOSTED,
        }
    }

    fn name(self) -> &'static str {
        match self {
            Topology::PeerHosted => "PeerHosted",
            Topology::Relayed => "Relayed",
            Topology::Dedicated => "Dedicated",
        }
    }
}

pub struct Member {
    pub player: Arc<Player>,
    pub entry: ReplicatedGamePlayer,
}

pub struct Game {
    pub data: ReplicatedGameData,
    /// The players with their roster entries, in join order.
    pub members: Vec<Member>,
    pub topology: Topology,
    /// Made by matchmaking (only such Versus games are ranked).
    pub matchmade: bool,
    /// The settings as the lobby had them (the host closes every game to go to lineups).
    pub lobby_settings: GameSettings,
    pub in_game_since: Option<Instant>,
    pub last_played: Option<f64>,
    topology_reported: bool,
}

impl Game {
    pub fn id(&self) -> u64 {
        self.data.game_id
    }

    pub fn attr(&self, k: &str) -> Option<&str> {
        attr(&self.data.game_attribs, k)
    }

    pub fn has(&self, p: &Player) -> bool {
        self.members.iter().any(|m| std::ptr::eq(&*m.player, p))
    }

    pub fn member_by_id(&self, account: i64) -> Option<&Member> {
        self.members.iter().find(|m| m.player.id() == account)
    }

    fn slots(&self) -> usize {
        self.data.slot_capacities.as_deref().unwrap_or_default().iter().map(|&c| c as usize).sum()
    }

    /// Places for players (the slots; at most 8 in EASHL 3 on 3).
    pub fn player_capacity(&self) -> usize {
        if is_three_on_three(&self.data.game_attribs) { self.slots().min(THREE_ON_THREE_PLAYERS) } else { self.slots() }
    }

    pub fn has_space(&self) -> bool {
        self.player_capacity() > self.members.len()
    }

    pub fn roster(&self) -> Vec<ReplicatedGamePlayer> {
        self.members.iter().map(|m| m.entry.clone()).collect()
    }

    /// Real seconds of play so far: from IN_GAME less loading and the intro on a peer-hosted game.
    pub fn played_seconds(&self, srv: &Server) -> Option<f64> {
        let since = self.in_game_since?;
        if self.topology == Topology::Dedicated && (srv.cfg.start_local_game_server_provider || srv.cfg.provider_link == "NodeLink") {
            // Timed from the puck drop the game server reports (next round, with the link).
            return Some(0.0);
        }
        Some((since.elapsed().as_secs_f64() - PEER_LOAD_AND_INTRO_SECONDS).max(0.0))
    }

    /// Only matchmade Online Versus with the Ranked flag is rated (ResultForwarder.IsRanked).
    pub fn is_ranked(&self) -> bool {
        self.matchmade && self.data.game_settings.0 & GameSettings::Ranked.0 != 0 && self.attr("OSDK_gameMode") == Some("1")
    }

    pub fn is_eashl(&self) -> bool {
        self.attr("ClubRules").is_some_and(|r| !r.is_empty() && r != "abstain")
    }

    pub fn is_ultimate_team(&self) -> bool {
        self.attr("OSDK_gameMode") == Some("6")
    }
}

pub struct Queued {
    pub player: Arc<Player>,
    pub session: u32,
    pub req: StartMatchmakingRequest,
    /// A group's other members who follow the searcher in (playgroups: none until they are ported).
    pub companions: Vec<Arc<Player>>,
}

impl Queued {
    pub fn size(&self) -> usize {
        1 + self.companions.len()
    }
}

pub struct GameList {
    pub id: u32,
    pub player: Arc<Player>,
    pub req: GetGameListRequest,
    pub sent: HashSet<u64>,
}

#[derive(Default)]
pub struct Gm {
    pub games: BTreeMap<u64, Game>,
    last_game_id: u64,
    /// Connection id -> the game its player is in.
    member_of: HashMap<u64, u64>,
    /// Searches, oldest first; one per player.
    pub queue: Vec<Queued>,
    last_session: u32,
    pub lists: BTreeMap<u32, GameList>,
    pub last_list: u32,
    /// Connection id -> when a matchmade Versus game split in team select with this player left
    /// behind (ServerGame.NoteTeamSelectSplit). Cleared by its next search.
    pub split: HashMap<u64, Instant>,
}

impl Gm {
    pub fn game_of(&self, p: &Player) -> Option<u64> {
        self.member_of.get(&p.conn.id).copied().filter(|id| self.games.get(id).is_some_and(|g| g.has(p)))
    }

    pub fn queued(&self, p: &Player) -> Option<&Queued> {
        self.queue.iter().find(|q| std::ptr::eq(&*q.player, p))
    }

    /// A new search replaces the player's old one.
    pub fn enqueue(&mut self, player: Arc<Player>, req: StartMatchmakingRequest, companions: Vec<Arc<Player>>) -> u32 {
        self.last_session = self.last_session.wrapping_add(1);
        let id = player.id();
        self.queue.retain(|q| q.player.id() != id);
        self.queue.push(Queued { player, session: self.last_session, req, companions });
        self.last_session
    }

    pub fn dequeue(&mut self, account: i64) -> Option<Queued> {
        let i = self.queue.iter().position(|q| q.player.id() == account)?;
        Some(self.queue.remove(i))
    }
}

// ---- attribute maps (C# SortedDictionary<string, string>: kept sorted by key) ----

pub fn attr<'a>(m: &'a Option<Vec<(String, String)>>, k: &str) -> Option<&'a str> {
    m.as_ref()?.iter().find(|(x, _)| x == k).map(|(_, v)| v.as_str())
}

pub fn set_attr(m: &mut Vec<(String, String)>, k: &str, v: String) {
    match m.binary_search_by(|(x, _)| x.as_str().cmp(k)) {
        Ok(i) => m[i].1 = v,
        Err(i) => m.insert(i, (k.to_string(), v)),
    }
}

/// A map off the wire as a SortedDictionary holds it: sorted, a repeated key's last value.
pub fn sorted(m: Option<Vec<(String, String)>>) -> Option<Vec<(String, String)>> {
    m.map(|v| {
        let b: BTreeMap<String, String> = v.into_iter().collect();
        b.into_iter().collect()
    })
}

pub fn is_three_on_three(a: &Option<Vec<(String, String)>>) -> bool {
    attr(a, "OSDK_gameMode") == Some("3") && attr(a, "ClubRules") == Some("1") && attr(a, "Skaters") == Some("3")
}

/// Rules a search sent "abstain" for get the values a Versus search sends; NHL_TEST_PERIOD_LENGTH
/// (rigs) sets every game's period length.
fn with_rule_values(a: Option<Vec<(String, String)>>) -> Option<Vec<(String, String)>> {
    let mut a = sorted(a)?;
    for (rule, value) in [("PeriodLength", "5"), ("Rules", "1"), ("Injuries", "1"), ("Fighting", "1"), ("Penalties", "1")] {
        if a.iter().any(|(k, v)| k == rule && v == "abstain") {
            set_attr(&mut a, rule, value.to_string());
        }
    }
    let test = std::env::var("NHL_TEST_PERIOD_LENGTH").ok().and_then(|m| m.parse::<i32>().ok()).filter(|&m| m > 0);
    if let (Some(minutes), true) = (test, a.iter().any(|(k, _)| k == "PeriodLength")) {
        set_attr(&mut a, "PeriodLength", minutes.to_string());
    }
    Some(a)
}

/// FNV-1 as EA's Blaze hashes protocol versions (with the 32-bit offset basis, as C# has it).
fn protocol_hash(v: &str) -> u64 {
    v.bytes().fold(2166136261u64, |h, c| h.wrapping_mul(16777619) ^ c as u64)
}

fn uuid() -> String {
    let mut b = [0u8; 16];
    let _ = getrandom::fill(&mut b);
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    let h: String = b.iter().map(|x| format!("{x:02x}")).collect();
    format!("{}-{}-{}-{}-{}", &h[0..8], &h[8..12], &h[12..16], &h[16..20], &h[20..32])
}

pub fn now_s() -> i64 {
    std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
}

pub fn removed_reason_name(r: PlayerRemovedReason) -> String {
    let names = ["PLAYER_JOIN_TIMEOUT", "PLAYER_CONN_LOST", "BLAZESERVER_CONN_LOST", "MIGRATION_FAILED", "GAME_DESTROYED",
        "GAME_ENDED", "PLAYER_LEFT", "GROUP_LEFT", "PLAYER_KICKED", "PLAYER_KICKED_WITH_BAN", "PLAYER_JOIN_FROM_QUEUE_FAILED",
        "PLAYER_RESERVATION_TIMEOUT", "HOST_EJECTED"];
    names.get(r.0 as usize).map(|s| s.to_string()).unwrap_or_else(|| r.0.to_string())
}

pub fn state_name(s: GameState) -> String {
    match s.0 {
        0 => "NEW_STATE", 1 => "INITIALIZING", 2 => "VIRTUAL", 4 => "POST_GAME", 5 => "MIGRATING", 6 => "DESTRUCTING",
        7 => "RESETABLE", 8 => "REPLAY_SETUP", 130 => "PRE_GAME", 131 => "IN_GAME",
        n => return n.to_string(),
    }.to_string()
}

pub fn lobby(s: GameState) -> bool {
    s == GameState::INITIALIZING || s == GameState::PRE_GAME
}

pub fn notify<T: blaze_proto::Message>(p: &Player, id: u16, body: &T, wait_until_free: bool) {
    p.conn.notify(GAME_MANAGER, id, body, wait_until_free);
}

// ---- setup reasons (ServerGame.*Reason) ----

pub fn created_reason() -> GameSetupReason {
    GameSetupReason::DatalessSetupContext(Box::new(DatalessSetupContext { setup_context: DatalessContext::CREATE_GAME_SETUP_CONTEXT }))
}

pub fn joined_reason() -> GameSetupReason {
    GameSetupReason::DatalessSetupContext(Box::new(DatalessSetupContext { setup_context: DatalessContext::JOIN_GAME_SETUP_CONTEXT }))
}

pub fn reset_server_reason() -> GameSetupReason {
    GameSetupReason::ResetDedicatedServerSetupContext(Box::default())
}

pub fn matchmaking_reason(session: u32, result: MatchmakingResult) -> GameSetupReason {
    GameSetupReason::MatchmakingSetupContext(Box::new(MatchmakingSetupContext {
        fit_score: 10, matchmaking_result: result, max_possible_fit_score: 10, session_id: session, user_session_id: 0,
    }))
}

// ---- making, joining, leaving and ending games ----

/// A new game in its lobby (the ServerGame constructor, then CreateAsync): its creator is admin
/// and platform host. No game server link: a relayed or dedicated game falls back to peer hosted
/// as C# does when the provider gives no instance (its data still says what was asked for).
/// Game ids: the database's shared sequence (C# `Database.GetNextGameId`), else this process counts.
/// Some(0): count here. None: the database failed (C# answers ERR_SYSTEM).
pub async fn new_game_id(srv: &Server) -> Option<u64> {
    let Some(db) = &srv.db else { return Some(0) };
    match db.next_game_id().await {
        Ok(id) => Some(id),
        Err(e) => {
            crate::log::log_warn!("Database", "no game id from the sequence: {e}");
            None
        }
    }
}

pub fn create(gm: &mut Gm, host: &Arc<Player>, req: CreateGameRequest, asked: Topology, matchmade: bool, id: u64) -> Option<u64> {
    let caps = req.slot_capacities.clone().unwrap_or_default();
    if caps.len() < 2 {
        return None; // C# indexes the first two slot capacities: ERR_SYSTEM
    }
    let id = if id != 0 {
        id
    } else {
        gm.last_game_id += 1;
        gm.last_game_id
    };
    let ext = host.ext.lock().unwrap().clone();
    let peer = asked == Topology::PeerHosted;
    let version = req.game_protocol_version_string.clone().unwrap_or_default();
    let data = ReplicatedGameData {
        admin_player_list: Some(vec![host.id()]),
        entry_criteria_map: req.entry_criteria_map,
        game_attribs: with_rule_values(req.game_attribs),
        game_id: id,
        game_name: Some(format!("game{id}")),
        game_protocol_version_hash: protocol_hash(&version),
        game_protocol_version_string: req.game_protocol_version_string,
        game_reporting_id: id,
        game_settings: req.game_settings,
        game_state: GameState::INITIALIZING,
        game_type_name: req.game_type_name,
        // Peer hosted: clients connect to the host's own address.
        host_network_address_list: Some(match (&ext.address, peer) {
            (Some(a), true) => vec![a.clone()],
            _ => vec![],
        }),
        ignore_entry_criteria_with_invite: req.ignore_entry_criteria_with_invite,
        max_player_capacity: caps[0].wrapping_add(caps[1]),
        mesh_attribs: req.mesh_attribs,
        network_qos_data: ext.qos_data,
        network_topology: asked.blaze(),
        ping_site_alias: ext.best_ping_site_alias,
        // The host joins first and sits in slot 0; clients pick the host by this slot.
        platform_host_info: HostInfo { player_id: host.user.blaze_id, slot_id: 0 },
        presence_mode: req.presence_mode,
        queue_capacity: 3,
        server_not_resetable: req.server_not_resetable,
        shared_seed: id as u32,
        slot_capacities: req.slot_capacities,
        team_ids: req.team_ids,
        topology_host_info: HostInfo { player_id: host.id(), slot_id: if peer { 0 } else { 1 } },
        topology_host_session_id: host.id() as u64,
        uuid: Some(uuid()),
        voip_network: VoipTopology::VOIP_DISABLED,
        xnet_nonce: Some(vec![]),
        xnet_session: Some(vec![]),
        ..Default::default()
    };
    if !peer {
        log_info!("ServerGame", "game {id}: {} asked, no game server link: peer hosted", asked.name());
    }
    gm.games.insert(id, Game {
        lobby_settings: data.game_settings,
        data,
        members: Vec::new(),
        topology: Topology::PeerHosted,
        matchmade,
        in_game_since: None,
        last_played: None,
        topology_reported: false,
    });
    Some(id)
}

/// ServerGame.AddGameParticipant: the player into the roster in the first free slot, told why
/// (NotifyGameSetup), the others told it is joining. Err: the Blaze error (no game, no slot).
pub fn add(srv: &Arc<Server>, gm: &mut Gm, game_id: u64, p: &Arc<Player>, reason: GameSetupReason,
    display: Option<&super::ranked::Display>) -> Result<(), u32> {
    // One game per player.
    if let Some(other) = gm.game_of(p).filter(|&g| g != game_id) {
        remove(srv, gm, other, p, PlayerRemovedReason::PLAYER_LEFT, false);
    }
    let game = gm.games.get_mut(&game_id).ok_or(GM_ERR_INVALID_GAME_ID)?;
    if !game.topology_reported {
        game.topology_reported = true;
        srv.telemetry.event(game_id, "topology", None, None, Some(serde_json::json!({
            "mode": game.attr("OSDK_gameMode"), "topology": game.topology.name(), "ranked": game.is_ranked(),
            "eashl": game.is_eashl(), "capacity": game.data.max_player_capacity, "matchmade": game.matchmade,
            "protocol": game.data.game_protocol_version_string,
        })));
    }
    if game.has(p) {
        // Already in it: told again, nothing changes.
        let setup = NotifyGameSetup { game_data: game.data.clone(), game_roster: Some(game.roster()), game_setup_reason: Some(reason), ..Default::default() };
        notify(p, N_GAME_SETUP, &setup, true);
        return Ok(());
    }
    let used: HashSet<u8> = game.members.iter().map(|m| m.entry.slot_id).collect();
    let Some(slot) = (0..game.slots()).map(|s| s as u8).find(|s| !used.contains(s)) else {
        // RollBackFailedJoins: nothing of the join stays; a game left empty ends.
        if game.members.is_empty() {
            end(srv, gm, game_id);
        }
        return Err(GM_ERR_GAME_FULL);
    };
    let mut entry = replicated_player(p, slot, game_id, game.topology == Topology::Dedicated);
    if let Some(d) = display {
        d.apply(entry.player_attribs.get_or_insert_with(Vec::new));
    }
    game.members.push(Member { player: p.clone(), entry: entry.clone() });
    super::results::note_participant(game_id, p.id());
    gm.member_of.insert(p.conn.id, game_id);
    set_user_game(gm, p, game_id, true);

    let game = &gm.games[&game_id];
    let roster = game.roster();
    let setup = NotifyGameSetup { game_data: game.data.clone(), game_roster: Some(roster.clone()), game_setup_reason: Some(reason), ..Default::default() };
    notify(p, N_GAME_SETUP, &setup, true);
    srv.telemetry.event(game_id, "join", Some(slot), None, Some(serde_json::json!({"state": state_name(game.data.game_state), "players": game.members.len()})));
    srv.telemetry.event(game_id, "roster_order", Some(slot), None, Some(serde_json::json!({"slots": roster.iter().map(|r| r.slot_id).collect::<Vec<_>>()})));
    let joining = NotifyPlayerJoining { game_id, joining_player: entry };
    for m in game.members.iter().filter(|m| m.player.id() != p.id()) {
        notify(&m.player, N_PLAYER_JOINING, &joining, true);
    }
    srv.lobby_changed();
    Ok(())
}

fn replicated_player(p: &Player, slot: u8, game_id: u64, hide_address: bool) -> ReplicatedGamePlayer {
    ReplicatedGamePlayer {
        account_locale: ACCOUNT_LOCALE,
        custom_data: p.user.external_blob.clone(),
        external_id: p.user.external_id,
        game_id,
        joined_game_timestamp: now_s() as u32 as i64,
        player_attribs: Some(vec![]),
        player_id: p.user.blaze_id,
        player_name: p.user.name.clone(),
        player_session_id: p.user.blaze_id as u32 as u64,
        player_state: PlayerState::ACTIVE_CONNECTING,
        slot_id: slot,
        slot_type: SlotType::SLOT_PRIVATE,
        team_index: slot as u16,
        network_address: if hide_address { None } else { p.ext.lock().unwrap().address.clone() },
        ..Default::default()
    }
}

/// ServerGame.RemoveGameParticipant. `kicked`: another player's removePlayer took the leaver out
/// (no forfeit for it).
pub fn remove(srv: &Arc<Server>, gm: &mut Gm, game_id: u64, leaver: &Arc<Player>, reason: PlayerRemovedReason, kicked: bool) {
    let Some(game) = gm.games.get_mut(&game_id) else { return };
    let slot = game.member_by_id(leaver.id()).map(|m| m.entry.slot_id);
    srv.telemetry.event(game_id, "leave", slot, Some(removed_reason_name(reason)), None);
    let member = game.has(leaver);
    note_team_select_split(&mut gm.split, game, leaver, reason);
    let game = gm.games.get_mut(&game_id).unwrap();
    let was_in_match = game.in_game_since.is_some() && member;
    if let (Some(played), true, true) = (game.played_seconds(srv), game.members.len() == 2, member) {
        let opponent = game.members.iter().find(|m| m.player.id() != leaver.id()).map(|m| m.player.clone()).unwrap();
        log_info!("ServerGame", "game {game_id}: {} {} {} after {played:.1} s of play{}", leaver.name,
            if kicked { "removed by" } else { "left" }, opponent.name, if kicked { ", no forfeit" } else { "" });
        if !kicked {
            super::forfeit::forfeit(srv, game, &leaver.name, opponent, played);
        }
        game.in_game_since = None;
    }
    let removed = NotifyPlayerRemoved { game_id, player_id: leaver.user.blaze_id, player_removed_reason: reason, player_removed_title_context: 0 };
    for m in &game.members {
        notify(&m.player, N_PLAYER_REMOVED, &removed, false);
    }
    game.members.retain(|m| !Arc::ptr_eq(&m.player, leaver));
    if gm.member_of.get(&leaver.conn.id) == Some(&game_id) {
        gm.member_of.remove(&leaver.conn.id);
    }
    set_user_game(gm, leaver, game_id, false);

    let game = gm.games.get_mut(&game_id).unwrap();
    if game.topology == Topology::Dedicated {
        // A dedicated game goes on until its last player leaves; a Versus match that lost a player
        // during play is over.
        if game.members.is_empty() || (was_in_match && game.data.max_player_capacity <= 2) {
            end(srv, gm, game_id);
        } else {
            hand_over_admin(game, leaver);
        }
    } else if game.members.is_empty() || leaver.user.blaze_id == game.data.platform_host_info.player_id {
        end(srv, gm, game_id);
    }
    srv.lobby_changed();
}

/// A matchmade Versus game that splits in team select: the player left behind is marked, and its
/// quick search right after is refused (GameManager.RefuseSearchAfterSplit).
fn note_team_select_split(split: &mut HashMap<u64, Instant>, game: &Game, leaver: &Arc<Player>, reason: PlayerRemovedReason) {
    let d = &game.data;
    if !game.matchmade || d.max_player_capacity > 2 || game.attr("OSDK_gameMode") != Some("1") || !lobby(d.game_state)
        || game.members.len() != 2 || !game.has(leaver) {
        return;
    }
    let other = game.members.iter().find(|m| m.player.id() != leaver.id()).map(|m| m.player.clone()).unwrap();
    let dropped = matches!(reason, PlayerRemovedReason::PLAYER_CONN_LOST | PlayerRemovedReason::PLAYER_KICKED
        | PlayerRemovedReason::PLAYER_KICKED_WITH_BAN | PlayerRemovedReason::HOST_EJECTED);
    let left = if dropped { leaver.clone() } else { other };
    split.insert(left.conn.id, Instant::now());
    log_info!("ServerGame", "game {}: Versus split in team select ({} {}), {} is not searched for again", d.game_id, leaver.name,
        removed_reason_name(reason), left.name);
}

/// A leaving admin's rights pass to the player in the lowest slot when no other player has them.
fn hand_over_admin(game: &mut Game, leaver: &Player) {
    let ids = [leaver.user.blaze_id, leaver.id()];
    let Some(admins) = game.data.admin_player_list.as_mut() else { return };
    let before = admins.len();
    admins.retain(|a| !ids.contains(a));
    if admins.len() == before {
        return;
    }
    let is_admin = |p: &Player| admins.contains(&p.user.blaze_id) || admins.contains(&p.id());
    let next = if game.members.iter().any(|m| is_admin(&m.player)) {
        None
    } else {
        game.members.iter().min_by_key(|m| m.entry.slot_id).map(|m| m.player.clone())
    };
    if let Some(n) = &next {
        admins.push(n.user.blaze_id);
        log_info!("ServerGame", "game {}: {} left, {} is admin now", game.data.game_id, leaver.name, n.name);
    }
    let change = NotifyAdminListChange {
        game_id: game.data.game_id as u32,
        admin_player_id: next.as_ref().map_or(leaver.user.blaze_id, |n| n.user.blaze_id),
        operation: if next.is_some() { UpdateAdminListOperation::GM_ADMIN_MIGRATED } else { UpdateAdminListOperation::GM_ADMIN_REMOVED },
        updater_player_id: leaver.user.blaze_id,
    };
    for m in &game.members {
        notify(&m.player, N_ADMIN_LIST_CHANGE, &change, false);
    }
}

/// ServerGame.RemoveGame: every member told the game ends and that they are out of it.
pub fn end(srv: &Arc<Server>, gm: &mut Gm, game_id: u64) {
    let Some(game) = gm.games.remove(&game_id) else { return };
    srv.telemetry.event(game_id, "end", None, None, None);
    let gone = NotifyGameRemoved { game_id, destruction_reason: GameDestructionReason::SYS_GAME_ENDING };
    for m in &game.members {
        notify(&m.player, N_GAME_REMOVED, &gone, false);
    }
    for m in &game.members {
        notify(&m.player, N_PLAYER_REMOVED, &NotifyPlayerRemoved {
            game_id, player_id: m.player.user.blaze_id, player_removed_reason: PlayerRemovedReason::GAME_DESTROYED, player_removed_title_context: 0,
        }, false);
    }
    for m in &game.members {
        if gm.member_of.get(&m.player.conn.id) == Some(&game_id) {
            gm.member_of.remove(&m.player.conn.id);
        }
        set_user_game(gm, &m.player, game_id, false);
    }
    srv.lobby_changed();
}

/// The games a player is in, in their session data (ServerManager.SetUserGame): sent to the
/// player, the game's members and the player's lobby room. Others get it without the player's
/// address (C# sent it to them all; the review's room address broadcast).
pub fn set_user_game(gm: &Gm, p: &Arc<Player>, game_id: u64, joined: bool) {
    let data = {
        let mut ext = p.ext.lock().unwrap();
        let mut list = ext.blaze_object_id_list.take().unwrap_or_default();
        list.retain(|o| !(o.ty.component == GAME_MANAGER && o.ty.ty == 1 && o.id as u64 == game_id));
        if joined {
            list.push(ObjectId { ty: ObjectType { component: GAME_MANAGER, ty: 1 }, id: game_id as i64 });
        }
        ext.blaze_object_id_list = Some(list);
        ext.clone()
    };
    let mut update = UserSessionExtendedDataUpdate { extended_data: data, user_id: p.user.blaze_id };
    p.conn.notify(USER_SESSIONS, NOTIFY_EXTENDED_DATA_UPDATE, &update, false);
    update.extended_data.address = None;
    // Its lobby room shows who is in which game from this (and offers Join Session).
    let mut audience = crate::components::rooms::room_mates(p);
    if let Some(g) = gm.games.get(&game_id) {
        audience.extend(g.members.iter().map(|m| m.player.clone()));
    }
    let mut seen = HashSet::from([p.id()]);
    for to in audience.into_iter().filter(|x| seen.insert(x.id())) {
        to.conn.notify(USER_SESSIONS, NOTIFY_EXTENDED_DATA_UPDATE, &update, false);
    }
}

/// A session that ends (disconnect, a new sign-in): out of the queue, its game and its lists.
pub fn forget(srv: &Arc<Server>, p: &Arc<Player>, reason: PlayerRemovedReason) {
    let mut gm = srv.gm.lock().unwrap();
    gm.queue.retain(|q| !Arc::ptr_eq(&q.player, p));
    if let Some(g) = gm.game_of(p) {
        remove(srv, &mut gm, g, p, reason, false);
    }
    gm.lists.retain(|_, l| !Arc::ptr_eq(&l.player, p));
    gm.split.remove(&p.conn.id);
}
