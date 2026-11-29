//! MessagingComponent (15): the game's text chat and the club room's control messages (C#
//! `Components/Blaze/MessagingComponent.cs`). A line goes to the sender's game, a lobby room, or
//! the users it names; never stored, its text never logged. Chat is held to one line per 400 ms and 200
//! characters. A playgroup or room hears only from its own members (C# let anyone message any of
//! them). Vote kick lines ('vkck') go to vote_kick.rs, never to anyone; an observer reaches only
//! itself (its echo).

use std::collections::HashMap;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use blaze_proto::tdf::{ObjectId, ObjectType};
use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::log::{log_debug, log_info};
use crate::net::dispatch::Answer;
use crate::net::Conn;
use crate::state::{Player, Server, USER_SESSIONS};

const MESSAGING: u16 = 15;
const NOTIFY_MESSAGE: u16 = 1;
const CHAT: u32 = 0x67636874; // 'gcht'
const CONTROL: u32 = 0x7063746C; // 'pctl'
const VOTE_KICK: u32 = 0x766B636B; // 'vkck'
const TEXT: u32 = 0xFF02;
/// The sender asks for its own copy.
const ECHO: u32 = 2;
const MAX_TEXT: usize = 200;
const MIN_INTERVAL: Duration = Duration::from_millis(400);
const PLAYGROUPS: u16 = 6;
const ROOMS: u16 = 21;

static NEXT_ID: AtomicU32 = AtomicU32::new(0);
/// Account id -> its last chat line (C# keeps them for the process's life; so does this).
// ponytail: one entry per player who ever chatted; prune at sign-out if the map ever matters.
static LAST_SENT: Mutex<Option<HashMap<i64, Instant>>> = Mutex::new(None);

pub fn send_message(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let mut r = ChatClientMessage::from_struct(req)?;
    let id = NEXT_ID.fetch_add(1, Ordering::Relaxed).wrapping_add(1);
    let response = SendMessageResponse { message_id: id, message_ids: Some(vec![id]) }.to_struct();
    let targets = || r.target_ids.iter().flatten().map(u64::to_string).collect::<Vec<_>>().join(",");
    log_debug!("MessagingComponent", "message: type {:08X} flags {:X} to {:X}/{} [{}]", r.r#type, r.flags, r.target_type.component, r.target_type.ty, targets());
    let Some(sender) = srv.player_of(conn) else { return Ok(response) };
    if r.r#type == CONTROL {
        let attrs: Vec<String> = r.attr_map.iter().flatten().map(|(k, v)| format!("{k:X}={v}")).collect();
        log_info!("MessagingComponent", "room control from {} to {:X}/{} [{}]: {}", sender.name, r.target_type.component, r.target_type.ty, targets(), attrs.join(" "));
    }
    let Some(attrs) = r.attr_map.as_mut() else { return Ok(response) };
    // Security fix 11: nothing an observer sends reaches anyone else; it gets its own echo.
    let observer = sender.observer().is_some();
    if observer && r.flags & ECHO == 0 {
        return Ok(response);
    }
    // Vote kick: for the server only, never passed on.
    if r.r#type == VOTE_KICK {
        if !observer {
            let text = attrs.iter().find(|(k, _)| *k == TEXT).map(|(_, v)| v.as_str());
            crate::components::vote_kick::received(srv, &sender, text);
        }
        return Ok(response);
    }
    let me = sender.id();
    let mut to: Vec<Arc<Player>> = if observer { vec![sender.clone()] } else { match r.target_type.component {
        // A playgroup's members (EASHL's club lobby: its chat and the 'pctl' lineup messages the
        // room's arbitrator answers), or a lobby room's: only a group or room the sender is in.
        PLAYGROUPS | ROOMS => r.target_ids.iter().flatten().flat_map(|&id| {
            let members = if r.target_type.component == PLAYGROUPS { crate::components::playgroups::players_of(id) } else { crate::components::rooms::players_of(id) };
            if members.iter().any(|p| p.id() == me) { members } else { Vec::new() }
        }).collect(),
        // Users by their ids: a club's alerts to a player.
        USER_SESSIONS if r.r#type != CHAT => r.target_ids.iter().flatten().filter_map(|&u| srv.player_by_id(u as i64)).collect(),
        _ => {
            let gm = srv.gm.lock().unwrap();
            match gm.game_of(&sender).and_then(|g| gm.games.get(&g)) {
                Some(g) => g.members.iter().map(|m| m.player.clone()).collect(),
                None => return Ok(response),
            }
        }
    } };
    if r.flags & ECHO == 0 {
        to.retain(|p| p.id() != me);
    }
    if r.r#type == CHAT {
        let Some(text) = attrs.iter_mut().find(|(k, _)| *k == TEXT).map(|(_, v)| v).filter(|t| !t.trim().is_empty()) else {
            return Ok(response);
        };
        let now = Instant::now();
        let mut last = LAST_SENT.lock().unwrap();
        let last = last.get_or_insert_with(HashMap::new);
        if last.get(&me).is_some_and(|t| now - *t < MIN_INTERVAL) {
            return Ok(response);
        }
        last.insert(me, now);
        if let Some((cut, _)) = text.char_indices().nth(MAX_TEXT) {
            text.truncate(cut);
        }
    }
    // C# holds the attributes in a SortedDictionary.
    attrs.sort_by_key(|(k, _)| *k);
    let message = ChatServerMessage {
        flags: r.flags,
        message_id: id,
        source: ObjectId { ty: ObjectType { component: USER_SESSIONS, ty: 1 }, id: me },
        source_name: Some(sender.name.clone()),
        timestamp: crate::state::games::now_s() as u32,
        payload: r,
    };
    let mut seen = std::collections::HashSet::new();
    for p in to.into_iter().filter(|p| seen.insert(p.id())) {
        p.conn.notify(MESSAGING, NOTIFY_MESSAGE, &message, false);
    }
    Ok(response)
}

pub fn fetch_messages() -> Answer {
    Ok(FetchMessageResponse::default().to_struct())
}
