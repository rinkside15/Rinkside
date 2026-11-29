//! UserSessions (30722): the game's network info after sign-in, and user lookups (signed-in
//! players only; another player's address is left out).

use std::net::IpAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};

use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::state::{identity, Player, Server, NOTIFY_EXTENDED_DATA_UPDATE, USER_SESSIONS};
use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_AUTHENTICATION_REQUIRED, ERR_SYSTEM};
use crate::net::Conn;

const USER_ERR_USER_NOT_FOUND: u32 = 0x0001_7802;
/// Ids per lookupUsers (GM Connected's leagues are far smaller).
const MAX_LOOKUP: usize = 256;
const MISS_TTL: Duration = Duration::from_secs(60);
const MAX_MISSES: usize = 100_000;

fn private(ip: std::net::Ipv4Addr) -> bool {
    let b = ip.octets();
    b[0] == 10 || b[0] == 127 || (b[0] == 172 && (16..32).contains(&b[1])) || (b[0] == 192 && b[1] == 168)
        || (b[0] == 169 && b[1] == 254) || (b[0] == 100 && (64..128).contains(&b[1]))
}

pub fn update_network_info(srv: &Server, conn: &Conn, req: &Struct) -> Answer {
    let mut req = NetworkInfo::from_struct(req)?;
    let Some(p) = srv.player_of(conn) else { return Ok(Struct::new()) };
    // The XNADDR holds the LAN address twice (ina at 0, inaOnline at 4): peers elsewhere need the
    // public one only the server sees, so inaOnline becomes this connection's address.
    if let Some(NetworkAddress::XboxClientAddress(x)) = req.address.as_mut() {
        let remote = match conn.peer.ip() {
            IpAddr::V4(a) => Some(a),
            IpAddr::V6(a) => a.to_ipv4_mapped(),
        };
        if let (Some(xn), Some(ip)) = (x.xn_addr.as_mut(), remote) {
            if xn.len() >= 8 && !private(ip) {
                xn[4..8].copy_from_slice(&ip.octets());
            }
        }
    }
    // C# reads the latency map unchecked: none is ERR_SYSTEM. The first lowest wins.
    let latencies = req.ping_site_latency_by_alias_map.ok_or(Fail::Code(ERR_SYSTEM))?;
    let best = latencies.iter().fold(None::<&(String, i32)>, |m, x| match m {
        Some(m) if m.1 <= x.1 => Some(m),
        _ => Some(x),
    }).map(|x| x.0.clone());
    let data = {
        let mut ext = p.ext.lock().unwrap();
        ext.address = req.address;
        ext.qos_data = req.qos_data;
        ext.best_ping_site_alias = best;
        ext.clone()
    };
    conn.notify(USER_SESSIONS, NOTIFY_EXTENDED_DATA_UPDATE, &UserSessionExtendedDataUpdate { extended_data: data, user_id: p.user.blaze_id }, true);
    Ok(Struct::new())
}

fn online(p: &Player, asker: &Player) -> UserData {
    let mut ext = p.ext.lock().unwrap().clone();
    if !std::ptr::eq(p, asker) {
        ext.address = None;
    }
    UserData { extended_data: ext, status_flags: UserDataFlags::Online, user_info: p.user.clone() }
}

/// An id: a signed-in player, else someone seen this run, else the match server's account.
async fn by_id(srv: &Arc<Server>, id: i64, asker: &Player) -> Option<UserData> {
    if let Some(p) = srv.player_by_id(id) {
        return Some(online(&p, asker));
    }
    if id == 0 {
        return None;
    }
    let known = srv.known.lock().unwrap().get(&id).cloned();
    if let Some(u) = known {
        return Some(UserData { user_info: u, ..Default::default() });
    }
    if srv.misses.lock().unwrap().get(&id).is_some_and(|t| t.elapsed() < MISS_TTL) {
        return None;
    }
    // known_users: not cached, a sign-in on the other slot may rename them.
    if let Some(db) = &srv.db {
        match db.known_user(id).await {
            Ok(Some((xuid, name))) => return Some(UserData { user_info: identity(id, xuid, &name), ..Default::default() }),
            Ok(None) => {}
            Err(e) => log_warn!("KnownUsers", "known_users: couldn't look up {id:016X}: {e}"),
        }
    }
    match matchserver::account_name(&srv.cfg, id as u64).await.filter(|n| !n.is_empty()) {
        Some(name) => {
            let u = identity(id, id as u64, &name);
            srv.remember(&u);
            Some(UserData { user_info: u, ..Default::default() })
        }
        None => {
            let mut m = srv.misses.lock().unwrap();
            if m.len() >= MAX_MISSES {
                m.clear();
            }
            m.insert(id, Instant::now());
            log_info!("KnownUsers", "known_users: no account for {id:016X}");
            None
        }
    }
}

fn signed_in(srv: &Server, conn: &Conn) -> Result<Arc<Player>, Fail> {
    srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))
}

pub async fn lookup_user(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let req = UserIdentification::from_struct(req)?;
    let me = signed_in(srv, conn)?;
    let found = match req.name.as_deref().filter(|n| !n.is_empty()) {
        Some(n) => srv.player_by_name(n).map(|p| online(&p, &me)),
        None if req.blaze_id != 0 => by_id(srv, req.blaze_id, &me).await,
        None => None,
    };
    Ok(found.ok_or(Fail::Code(USER_ERR_USER_NOT_FOUND))?.to_struct())
}

pub async fn lookup_users(srv: &Arc<Server>, conn: &Conn, req: &Struct) -> Answer {
    let req = LookupUsersRequest::from_struct(req)?;
    let me = signed_in(srv, conn)?;
    let mut list = Vec::new();
    for u in req.user_identification_list.unwrap_or_default().into_iter().take(MAX_LOOKUP) {
        let found = match req.lookup_type {
            LookupType::PERSONA_NAME => u.name.as_deref().and_then(|n| srv.player_by_name(n)).map(|p| online(&p, &me)),
            LookupType::BLAZE_ID => by_id(srv, u.blaze_id, &me).await,
            LookupType::EXTERNAL_ID => by_id(srv, (u.external_id & 0x7FFF_FFFF_FFFF_FFFF) as i64, &me).await,
            _ => None,
        };
        list.extend(found);
    }
    Ok(UserDataResponse { user_data_list: Some(list) }.to_struct())
}
