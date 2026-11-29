//! Playgroups (6): the party a player gathers before a game; EASHL's club "home group" (the club's
//! dressing room) is one, keyed by the club (C# `Components/Blaze/PlaygroupsComponent.cs`). Nothing
//! is stored: a player who signs off leaves every group, the last one out closes it, and a leader
//! who goes hands it to the longest member. A search by a member brings the others along
//! (matchmaking.rs); chat to a group reaches its members (messaging.rs). Notifications that follow
//! a command go out 50 ms after its answer, in C#'s order.
//!
//! Lock order: this module's lock is a leaf; nothing else is locked while it is held.

use std::collections::BTreeMap;
use std::sync::{Arc, LazyLock, Mutex};
use std::time::Duration;

use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_COMMAND_NOT_FOUND};
use crate::net::Conn;
use crate::state::games::{now_s, set_attr, sorted, uuid};
use crate::state::{Player, Server};

const PLAYGROUPS: u16 = 6;
const N_DESTROY: u16 = 50;
const N_JOIN: u16 = 51;
const N_MEMBER_JOINED: u16 = 52;
const N_MEMBER_REMOVED: u16 = 53;
const N_ATTRIBUTES: u16 = 54;
const N_MEMBER_ATTRIBUTES: u16 = 75;
const N_LEADER: u16 = 79;
const N_PERMISSIONS: u16 = 80;
const N_JOIN_CONTROLS: u16 = 85;
const N_XBOX_SESSION: u16 = 86;

const ERR_NOT_IN_GROUP: u32 = 65542;
const ERR_NOT_AUTHORIZED: u32 = 131078;
const ERR_GROUP_FULL: u32 = 196614;
const ERR_GROUP_NOT_FOUND: u32 = 327686;
const ERR_GROUP_CLOSED: u32 = 393222;

/// Destroy, join game, kick, attributes and join controls.
const LEADER: MemberPermissions = MemberPermissions(1 | 2 | 4 | 8 | 16);
const LATER: Duration = Duration::from_millis(50);

struct Group {
    info: PlaygroupInfo,
    members: Vec<(Arc<Player>, PlaygroupMemberInfo)>,
}

impl Group {
    fn players(&self) -> Vec<Arc<Player>> {
        self.members.iter().map(|(p, _)| p.clone()).collect()
    }

    fn has(&self, id: i64) -> bool {
        self.members.iter().any(|(p, _)| p.user.blaze_id == id)
    }
}

#[derive(Default)]
struct Groups {
    groups: BTreeMap<u32, Group>,
    last_id: u32,
}

static STATE: LazyLock<Mutex<Groups>> = LazyLock::new(Mutex::default);

/// Notifications for after the answer, sent in order 50 ms from now.
type Job = Box<dyn FnOnce() + Send>;

fn to_all<T: Message + Send + 'static>(to: Vec<Arc<Player>>, id: u16, body: T) -> Job {
    Box::new(move || {
        for p in &to {
            p.conn.notify(PLAYGROUPS, id, &body, false);
        }
    })
}

fn later(jobs: Vec<Job>) {
    if jobs.is_empty() {
        return;
    }
    tokio::spawn(async move {
        tokio::time::sleep(LATER).await;
        for j in jobs {
            j();
        }
    });
}

fn code(e: u32) -> Fail {
    Fail::Code(e)
}

fn me(srv: &Server, conn: &Conn) -> Result<Arc<Player>, Fail> {
    srv.player_of(conn).ok_or(code(crate::net::dispatch::ERR_AUTHENTICATION_REQUIRED))
}

fn find(g: &mut Groups, id: u32) -> Result<&mut Group, Fail> {
    g.groups.get_mut(&id).ok_or(code(ERR_GROUP_NOT_FOUND))
}

/// A group the caller is in: group ids count up from 1, so anyone could change any club's room.
fn find_mine<'a>(g: &'a mut Groups, id: u32, me: &Player) -> Result<&'a mut Group, Fail> {
    let group = find(g, id)?;
    if group.has(me.user.blaze_id) { Ok(group) } else { Err(code(ERR_NOT_IN_GROUP)) }
}

/// A room's attributes for the log (lineup, practice type, a member's pro card; no chat).
fn attrs_text(a: &Option<Vec<(String, String)>>) -> String {
    a.iter().flatten().map(|(k, v)| {
        let v = match v.char_indices().nth(60) { Some((cut, _)) => format!("{}...", &v[..cut]), None => v.clone() };
        format!("{k}={v}")
    }).collect::<Vec<_>>().join(",")
}

fn merge(into: &mut Option<Vec<(String, String)>>, from: &Option<Vec<(String, String)>>) {
    let m = into.get_or_insert_with(Vec::new);
    for (k, v) in from.iter().flatten() {
        set_attr(m, k, v.clone());
    }
}

fn address(p: &Player) -> Option<NetworkAddress> {
    p.ext.lock().unwrap().address.clone()
}

/// Adds the player (or finds them already in) and tells everyone: the joiner gets the whole
/// group, the others the new member.
fn join(group: &mut Group, me: &Arc<Player>) -> Result<PlaygroupInfo, Fail> {
    if group.has(me.user.blaze_id) {
        return Ok(group.info.clone());
    }
    if group.info.max_members > 0 && group.members.len() >= group.info.max_members as usize {
        return Err(code(ERR_GROUP_FULL));
    }
    let slot = (0..=255u8).find(|s| group.members.iter().all(|(_, m)| m.slot_id != *s)).ok_or(code(ERR_GROUP_FULL))?;
    let member = PlaygroupMemberInfo {
        join_time: now_s() as u32, member_attributes: Some(vec![]), network_address: address(me),
        permissions: if me.user.blaze_id == group.info.owner_blaze_id { LEADER } else { MemberPermissions::JoinGame },
        slot_id: slot, user: me.user.clone(),
    };
    let others = group.players();
    group.members.push((me.clone(), member.clone()));
    let info = group.info.clone();
    log_info!("PlaygroupsComponent", "playgroup {} \"{}\": {} joined ({})", info.id, info.name.as_deref().unwrap_or(""), me.name, group.members.len());
    later(vec![
        to_all(vec![me.clone()], N_JOIN, NotifyJoinPlaygroup {
            joining_blaze_id: me.user.blaze_id, playgroup_info: info.clone(),
            playgroup_member_infos: Some(group.members.iter().map(|(_, m)| m.clone()).collect()),
        }),
        to_all(others.clone(), N_MEMBER_JOINED, NotifyMemberJoinedPlaygroup { playgroup_id: info.id, playgroup_member_info: member }),
    ]);
    if !others.is_empty() {
        resend_state(info.id, me.clone(), 500);
        resend_state(info.id, me.clone(), 2000);
    }
    Ok(info)
}

/// A joiner's dressing room (EASHL practice and seasons) went on loading until some other member or
/// the room changed an attribute (C#: prod 2026-11-01). The joiner is told the room's attributes
/// and every other member's again, as the updates it waits for.
fn resend_state(id: u32, joiner: Arc<Player>, delay_ms: u64) {
    tokio::spawn(async move {
        tokio::time::sleep(Duration::from_millis(delay_ms)).await;
        let (room, members) = {
            let g = STATE.lock().unwrap();
            let Some(group) = g.groups.get(&id).filter(|x| x.has(joiner.user.blaze_id)) else { return };
            let room = NotifyPlaygroupAttributesSet { playgroup_id: id, playgroup_attributes: Some(group.info.playgroup_attributes.clone().unwrap_or_default()) };
            let members: Vec<NotifyMemberAttributesSet> = group.members.iter().filter(|(p, _)| p.user.blaze_id != joiner.user.blaze_id)
                .map(|(p, m)| NotifyMemberAttributesSet { blaze_id: p.user.blaze_id, playgroup_id: id, member_attributes: Some(m.member_attributes.clone().unwrap_or_default()) })
                .collect();
            (room, members)
        };
        joiner.conn.notify(PLAYGROUPS, N_ATTRIBUTES, &room, false);
        for m in &members {
            joiner.conn.notify(PLAYGROUPS, N_MEMBER_ATTRIBUTES, m, false);
        }
        log_info!("PlaygroupsComponent", "playgroup {id}: room state sent again to {} ({} members)", joiner.name, members.len());
    });
}

/// Takes the player out; a leader who goes hands the group to the longest member, and the last one
/// out closes it (nobody is told then).
fn remove(g: &mut Groups, id: u32, user: i64, reason: PlaygroupMemberRemoveReason) {
    let Some(group) = g.groups.get_mut(&id) else { return };
    let Some(at) = group.members.iter().position(|(p, _)| p.user.blaze_id == user) else { return };
    let (gone, _) = group.members.remove(at);
    log_info!("PlaygroupsComponent", "playgroup {id}: {} left ({})", gone.name, group.members.len());
    if group.members.is_empty() {
        g.groups.remove(&id);
        return;
    }
    let mut to = group.players();
    to.push(gone);
    let mut jobs = vec![to_all(to, N_MEMBER_REMOVED, NotifyMemberRemoveFromPlaygroup { blaze_id: user, playgroup_id: id, reason })];
    if group.info.owner_blaze_id == user {
        let (leader, info) = &mut group.members[0];
        info.permissions = LEADER;
        let (leader_id, slot) = (leader.user.blaze_id, info.slot_id);
        group.info.owner_blaze_id = leader_id;
        group.info.host_slot_id = slot;
        group.info.host_network_address = address(leader);
        jobs.push(to_all(group.players(), N_LEADER, NotifyLeaderChange { new_host_slot_id: slot, new_leader_id: leader_id, playgroup_id: id }));
        jobs.push(to_all(group.players(), N_PERMISSIONS, NotifyMemberPermissionsChange { blaze_id: leader_id, permissions: LEADER, playgroup_id: id }));
    }
    later(jobs);
}

/// Everyone in a group (a club's dressing room): a search's companions, a chat line's audience.
pub fn players_of(id: u64) -> Vec<Arc<Player>> {
    let Ok(id) = u32::try_from(id) else { return Vec::new() };
    STATE.lock().unwrap().groups.get(&id).map(Group::players).unwrap_or_default()
}

/// A player who signs off leaves every group they were in.
pub fn player_left(p: &Arc<Player>) {
    let mut g = STATE.lock().unwrap();
    let ids: Vec<u32> = g.groups.iter().filter(|(_, x)| x.members.iter().any(|(m, _)| Arc::ptr_eq(m, p))).map(|(id, _)| *id).collect();
    for id in ids {
        remove(&mut g, id, p.user.blaze_id, PlaygroupMemberRemoveReason::PLAYGROUP_MEMBER_REMOVE_REASON_DISCONNECTED);
    }
}

pub fn dispatch(srv: &Server, conn: &Conn, command: u16, req: &Struct) -> Answer {
    let me = me(srv, conn)?;
    let mut g = STATE.lock().unwrap();
    let empty = || Ok(Struct::new());
    match command {
        1 => {
            let r = CreatePlaygroupRequest::from_struct(req)?;
            let mut info = r.playgroup_info;
            let key = info.unique_key.clone().unwrap_or_default();
            // A club's home group is one per club: the game asks to join it if it is there.
            if r.join_if_exists && !key.is_empty() {
                if let Some(group) = g.groups.values_mut().find(|x| x.info.unique_key.as_deref() == Some(&key)) {
                    return Ok(JoinPlaygroupResponse { playgroup_info: join(group, &me)? }.to_struct());
                }
            }
            g.last_id += 1;
            info.id = g.last_id;
            info.owner_blaze_id = me.user.blaze_id;
            info.host_slot_id = 0;
            info.host_network_address = address(&me);
            if info.uuid.as_deref().is_none_or(str::is_empty) {
                info.uuid = Some(uuid());
            }
            info.playgroup_attributes = sorted(info.playgroup_attributes).or(Some(vec![]));
            log_info!("PlaygroupsComponent", "playgroup {} \"{}\" ({key}) made by {}", info.id, info.name.as_deref().unwrap_or(""), me.name);
            let id = info.id;
            let group = g.groups.entry(id).or_insert(Group { info, members: Vec::new() });
            Ok(JoinPlaygroupResponse { playgroup_info: join(group, &me)? }.to_struct())
        }
        3 => {
            let r = JoinPlaygroupRequest::from_struct(req)?;
            let key = r.unique_key.unwrap_or_default();
            let id = if g.groups.contains_key(&r.id) { Some(r.id) } else {
                g.groups.values().find(|x| !key.is_empty() && x.info.unique_key.as_deref() == Some(&key)).map(|x| x.info.id)
            };
            let group = find(&mut g, id.unwrap_or(0))?;
            if group.info.playgroup_joinability == PlaygroupJoinability::PLAYGROUP_CLOSED && !group.has(me.user.blaze_id) {
                return Err(code(ERR_GROUP_CLOSED));
            }
            Ok(JoinPlaygroupResponse { playgroup_info: join(group, &me)? }.to_struct())
        }
        4 => {
            let r = LeavePlaygroupRequest::from_struct(req)?;
            remove(&mut g, r.playgroup_id, me.user.blaze_id, PlaygroupMemberRemoveReason::PLAYGROUP_MEMBER_REMOVE_REASON_DEFAULT);
            empty()
        }
        2 => {
            let r = DestroyPlaygroupRequest::from_struct(req)?;
            let Some(group) = g.groups.get(&r.id) else { return empty() };
            if group.info.owner_blaze_id != me.user.blaze_id {
                return Err(code(ERR_NOT_AUTHORIZED));
            }
            let group = g.groups.remove(&r.id).unwrap();
            log_info!("PlaygroupsComponent", "playgroup {}: destroyed by {}", r.id, me.name);
            later(vec![to_all(group.players(), N_DESTROY, NotifyDestroyPlaygroup { id: r.id, reason: PlaygroupDestroyReason::PLAYGROUP_DESTROY_REASON_DEFAULT })]);
            empty()
        }
        5 => {
            let r = SetPlaygroupAttributesRequest::from_struct(req)?;
            let group = find_mine(&mut g, r.playgroup_id, &me)?;
            merge(&mut group.info.playgroup_attributes, &r.playgroup_attributes);
            log_info!("PlaygroupsComponent", "playgroup {}: attributes {}", r.playgroup_id, attrs_text(&r.playgroup_attributes));
            later(vec![to_all(group.players(), N_ATTRIBUTES, NotifyPlaygroupAttributesSet {
                playgroup_id: r.playgroup_id, playgroup_attributes: group.info.playgroup_attributes.clone(),
            })]);
            empty()
        }
        6 => {
            let r = PlaygroupsSetMemberAttributesRequest::from_struct(req)?;
            let group = find_mine(&mut g, r.playgroup_id, &me)?;
            let who = if r.blaze_id != 0 { r.blaze_id } else { me.user.blaze_id };
            // Another member's entry is the leader's to set.
            if who != me.user.blaze_id && group.info.owner_blaze_id != me.user.blaze_id {
                return Err(code(ERR_NOT_AUTHORIZED));
            }
            let (player, member) = group.members.iter_mut().find(|(p, _)| p.user.blaze_id == who).ok_or(code(ERR_NOT_IN_GROUP))?;
            merge(&mut member.member_attributes, &r.member_attributes);
            log_info!("PlaygroupsComponent", "playgroup {}: {} sets {}", r.playgroup_id, player.name, attrs_text(&r.member_attributes));
            let attributes = member.member_attributes.clone();
            later(vec![to_all(group.players(), N_MEMBER_ATTRIBUTES, NotifyMemberAttributesSet {
                blaze_id: who, member_attributes: attributes, playgroup_id: r.playgroup_id,
            })]);
            empty()
        }
        7 => {
            let r = KickPlaygroupMemberRequest::from_struct(req)?;
            if find(&mut g, r.playgroup_id)?.info.owner_blaze_id != me.user.blaze_id {
                return Err(code(ERR_NOT_AUTHORIZED));
            }
            remove(&mut g, r.playgroup_id, r.blaze_id, PlaygroupMemberRemoveReason::PLAYGROUP_MEMBER_REMOVE_REASON_KICKED);
            empty()
        }
        8 => {
            let r = SetJoinControlsRequest::from_struct(req)?;
            let group = find_mine(&mut g, r.playgroup_id, &me)?;
            group.info.playgroup_joinability = r.playgroup_joinability;
            later(vec![to_all(group.players(), N_JOIN_CONTROLS, NotifyJoinControlsChange {
                playgroup_id: r.playgroup_id, playgroup_joinability: r.playgroup_joinability,
            })]);
            empty()
        }
        // The leader's game made the group's Xbox session: the members get it to join.
        9 => {
            let r = UpdatePlaygroupSessionRequest::from_struct(req)?;
            let group = find_mine(&mut g, r.id, &me)?;
            if r.xnet_session.as_ref().is_some_and(|s| !s.is_empty()) {
                group.info.xnet_nonce = r.xnet_nonce;
                group.info.xnet_session = r.xnet_session;
            }
            let i = &group.info;
            later(vec![to_all(group.players(), N_XBOX_SESSION, NotifyXboxSessionInfo {
                id: i.id, uses_presence: i.has_presence, xnet_nonce: i.xnet_nonce.clone(), xnet_session: i.xnet_session.clone(),
            })]);
            empty()
        }
        10 => {
            let r = LookupPlaygroupInfoRequest::from_struct(req)?;
            // The leader's address only to the group's members, who get it on joining anyway.
            let list = r.playgroup_id_list.iter().flatten().filter_map(|id| g.groups.get(id)).map(|x| {
                let mut info = x.info.clone();
                if !x.has(me.user.blaze_id) {
                    info.host_network_address = None;
                }
                info
            }).collect();
            Ok(LookupPlaygroupInfoList { playgroup_info_list: Some(list) }.to_struct())
        }
        11 => {
            let r = ResetPlaygroupSessionRequest::from_struct(req)?;
            let group = find(&mut g, r.id)?;
            // Answered for anyone signed in; only a member changes the group.
            if group.has(me.user.blaze_id) {
                group.info.has_presence = r.uses_presence;
            }
            Ok(ResetPlaygroupSessionResponse { id: r.id, session_changing: false }.to_struct())
        }
        other => {
            log_warn!("PlaygroupsComponent", "command {other}: not answered");
            Err(code(ERR_COMMAND_NOT_FOUND))
        }
    }
}
