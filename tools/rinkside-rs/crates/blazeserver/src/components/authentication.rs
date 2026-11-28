//! AuthenticationComponent (1): the Xbox 360 console login (xboxLogin) as the NHL Legacy recomp
//! sends it, plus the account and entitlement calls the game makes around it.

use std::net::IpAddr;
use std::sync::{Arc, Mutex};

use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::components::clubs;
use crate::state::{identity, Player, Server};
use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::net::dispatch::{Answer, Fail, ERR_AUTHENTICATION_REQUIRED};
use crate::net::Conn;

const AUTH_ERR_INVALID_TOKEN: u32 = 0x000D_0001;
const AUTH_ERR_INVALID_PERSONA: u32 = 0x0021_0001;

pub async fn xbox_login(srv: &Arc<Server>, conn: &Arc<Conn>, req: &Struct) -> Answer {
    let req = XboxLoginRequest::from_struct(req)?;
    let id = (req.xuid & 0x7FFF_FFFF_FFFF_FFFF) as i64;
    let mut name = req.gamer_tag.clone().filter(|n| !n.is_empty()).unwrap_or_else(|| format!("Player{}", id & 0xFFFF));
    let cfg = &srv.cfg;
    let reserved = |n: &str| n.starts_with('@');
    // Observers ('@' names minted through the API) come with games (phase 4.3): no ticket can
    // exist, so such a sign-in is refused at once where C# waits up to 10 s for a relay hello.
    if !cfg.observer_key.is_empty() && reserved(&name) && srv.player_by_id(id).is_some() {
        log_warn!("AuthenticationComponent", "observer sign-in refused: its account id is a player's");
        return Err(Fail::Code(AUTH_ERR_INVALID_PERSONA));
    }
    if cfg.require_verified_players && !cfg.match_server_url.is_empty() {
        let ip = match conn.peer.ip() {
            IpAddr::V6(a) => a.to_ipv4_mapped().map(IpAddr::V4).unwrap_or(IpAddr::V6(a)),
            a => a,
        }.to_string();
        match matchserver::verified_name(cfg, req.xuid, &ip).await {
            Some(v) => name = v,
            None => {
                log_warn!("AuthenticationComponent", "{name}: sign-in refused (no verified game for {:016X} from {ip})", req.xuid);
                return Err(Fail::Code(AUTH_ERR_INVALID_TOKEN));
            }
        }
    }
    if cfg.reject_reserved_names && reserved(&name) {
        log_warn!("AuthenticationComponent", "sign-in refused: the name starts with '@', which is kept for observers");
        return Err(Fail::Code(AUTH_ERR_INVALID_PERSONA));
    }

    let user = identity(id, req.xuid, &name);
    let session = SessionInfo {
        blaze_user_id: id,
        is_first_login: false,
        session_key: Some(format!("nhl-legacy-recomp-{id:x}")),
        last_login_date_time: 10,
        email: Some(req.email.unwrap_or_default()),
        persona_details: PersonaDetails {
            display_name: Some(name.clone()),
            last_authenticated: 0,
            persona_id: id,
            platform: ExternalSystemId::XBOX,
            status: PersonaStatus::ACTIVE,
            ext_id: req.xuid,
            external_system_id: ExternalSystemId::XBOX,
        },
        user_id: id,
    };
    let player = Arc::new(Player { conn: conn.clone(), user: user.clone(), name: name.clone(), ext: Mutex::default() });
    srv.add_player(player.clone());
    srv.remember(&user);
    clubs::player_logged_in(srv, &player).await;
    log_info!("AuthenticationComponent", "{name}: logged in from {}", conn.peer);
    Ok(ConsoleLoginResponse {
        can_age_up: false,
        anon: false,
        needs_legal_doc: false,
        session_info: session,
        is_of_legal_contact_age: true,
        is_under_age: false,
    }.to_struct())
}

pub fn get_account(srv: &Server, conn: &Conn) -> Answer {
    // C# dereferences a missing player (ERR_SYSTEM); refused as unauthenticated here.
    let p = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?;
    let s = |v: &str| Some(v.to_string());
    Ok(AccountInfo {
        anonymous_user: false,
        authentication_source: s("303107"),
        country: s("idc"),
        dob: s("dob"),
        date_created: s("67.67.67"),
        email: s("maili"),
        email_status: EmailStatus::VERIFIED,
        global_optin: 1,
        language: s("language"),
        last_auth: s("10"),
        parental_email: s("parentrs"),
        reason_code: StatusReason::NONE,
        status: AccountStatus::ACTIVE,
        third_party_optin: 1,
        tos_version: s("tosverison"),
        underage_user: false,
        user_id: p.id(),
    }.to_struct())
}

pub fn get_tos_info() -> Answer {
    let e = || Some(String::new());
    Ok(GetTosInfoResponse { ea_may_contact: 0, partners_may_contact: 0, privacy_policy_uri: e(), tos_host: e(), tos_uri: e() }.to_struct())
}

pub fn list_user_entitlements2() -> Answer {
    Ok(Entitlements { entitlements: Some(Vec::new()) }.to_struct())
}
