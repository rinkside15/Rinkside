//! UtilComponent (9): pre-auth, post-auth, ping, client config, strings, user settings (in
//! user_settings; with the database off none are stored), profanity filter.

use std::collections::BTreeMap;

use blaze_proto::types::*;
use blaze_proto::{Message, Struct};

use crate::log::log_warn;
use crate::state::Server;
use crate::net::dispatch::{Answer, Fail, ERR_AUTHENTICATION_REQUIRED, ERR_SYSTEM};
use crate::net::Conn;

pub const SERVER_NAME: &str = "Zamboni3 rolling";

fn pairs(m: BTreeMap<String, String>) -> Option<Vec<(String, String)>> {
    Some(m.into_iter().collect())
}

fn s(v: &str) -> Option<String> {
    Some(v.to_string())
}

pub fn pre_auth(srv: &Server) -> Answer {
    let sites = srv.cfg.game_server_providers.iter().map(|(name, p)| {
        let ip = if p.ip.eq_ignore_ascii_case("auto") { srv.game_server_ip.clone() } else { p.ip.clone() };
        (name.clone(), QosPingSiteInfo { address: Some(ip), port: p.ping_site_port, site_name: Some(name.clone()) })
    }).collect();
    let config = [("connIdleTimeout", "120s"), ("defaultRequestTimeout", "80s"), ("pingPeriod", "20s"),
        ("voipHeadsetUpdateRate", "1000"), ("xlspConnectionIdleTimeout", "300")];
    Ok(PreAuthResponse {
        authentication_source: s("303107"),
        component_ids: Some(vec![1, 4, 5, 7, 9, 10, 11, 12, 13, 15, 21, 25, 28, 2249, 2250, 2251, 2262, 2268, 30722]),
        config: FetchConfigResponse { config: Some(config.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect()) },
        eefa: true,
        esrc: s("nhl-2016-xbl2"),
        inst: s("nhl-2016-xbl2"),
        underage_supported: false,
        persona_namespace: s("cem_ea_id"),
        legal_doc_game_identifier: s("nhl-2016-xbl2"),
        platform: s("xenon"),
        qos_settings: QosConfigInfo {
            bandwidth_ping_site_info: QosPingSiteInfo { address: Some(srv.game_server_ip.clone()), port: 17502, site_name: s("qos") },
            num_latency_probes: 10,
            ping_site_info_by_alias_map: Some(sites),
            service_id: 1161889797,
        },
        registration_source: s("303107"),
        server_version: s(SERVER_NAME),
    }.to_struct())
}

fn telemetry(srv: &Server) -> GetTelemetryServerResponse {
    GetTelemetryServerResponse {
        address: Some(srv.game_server_ip.clone()),
        disable: s("disa"),
        filter: s("filt"),
        is_anonymous: false,
        key: s("key"),
        locale: 1701729619,
        no_toggle_ok: s("nook"),
        port: 6767,
        send_delay: 10,
        send_percentage: 10,
        session_id: s("id"),
        use_server_time: s("true"),
    }
}

pub fn post_auth(srv: &Server) -> Answer {
    Ok(PostAuthResponse {
        telemetry_server: telemetry(srv),
        ticker_server: GetTickerServerResponse { address: Some(srv.game_server_ip.clone()), key: s("key"), port: 6776 },
        user_options: UserOptions { telemetry_opt: TelemetryOpt::TELEMETRY_OPT_OUT, user_id: 301116 },
        ..Default::default()
    }.to_struct())
}

pub fn get_telemetry_server(srv: &Server) -> Answer {
    Ok(telemetry(srv).to_struct())
}

pub fn ping() -> Answer {
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    Ok(PingResponse { server_time: now as u32 }.to_struct())
}

/// The Online Team Play room category (RoomsComponent.OtpCategory).
const OTP_ROOM_CATEGORY: u32 = 2;
const REGIONS: &str = "1=North America,2=Europe,3=Rest of World";

pub fn fetch_client_config(srv: &Server, _req: &Struct) -> Answer {
    let mut config = srv.cfg.config.clone();
    // EASHL's club keys; the config file's own values win.
    for (k, v) in [
        ("OSDK_CLUBS_PING_SITE_BASED_REGIONS_ENABLED", "0".to_string()),
        ("OSDK_CLUBS_PING_SITE_REGIONS_MAP", REGIONS.to_string()),
        ("OSDK_CLUBS_REGIONS_ID_TAG_MAP", REGIONS.to_string()),
        ("OSDK_CLUBS_MIN_USERS_FOR_GAME", "1".to_string()),
        ("OSDK_CLUBS_MIN_USERS_LEAGUE_0", "1".to_string()),
        ("OSDK_OTP_ROOM_CAT_ID", OTP_ROOM_CATEGORY.to_string()),
    ] {
        config.entry(k.to_string()).or_insert(v);
    }
    Ok(FetchConfigResponse { config: pairs(config) }.to_struct())
}

const WELCOME: &str = "Welcome to RinkSide! Play Online Versus (ranked), Team Play, EASHL with your club and Hockey \
Ultimate Team with this season's players. Rosters and pictures update by themselves. Join us on Discord: zamboni.gg/discord";

fn server_string(id: &str) -> Option<&'static str> {
    Some(match id {
        "SDB_EA_ACCT_WELCOME_BACK_HEADER" => "Welcome to RinkSide",
        "SDB_ORIGIN_ACCT_WELCOME_BACK_BODY" | "SDB_EA_ACCT_WELCOME_BACK_BODY_CUSTOM" | "SDB_EA_ACCT_WELCOME_BACK_SEASONTICKET_BODY"
        | "SDB_EA_ACCT_WELCOME_BACK_SEASONTICKET_BODY_CUSTOM" => WELCOME,
        "SDB_CONTINUE" => "Continue",
        "SDB_BACK" => "Back",
        _ => return None,
    })
}

pub fn localize_strings(req: &Struct) -> Answer {
    let req = LocalizeStringsRequest::from_struct(req)?;
    let mut out = BTreeMap::new();
    for id in req.string_ids.unwrap_or_default() {
        let text = server_string(&id).map(String::from).unwrap_or_else(|| id.clone());
        out.entry(id).or_insert(text);
    }
    Ok(LocalizeStringsResponse { localized_strings: pairs(out) }.to_struct())
}

fn sys(e: impl std::fmt::Display) -> Fail {
    log_warn!("UtilComponent", "user settings: {e}");
    Fail::Code(ERR_SYSTEM)
}

pub async fn user_settings_load(srv: &Server, conn: &Conn, req: &Struct) -> Answer {
    let req = UserSettingsLoadRequest::from_struct(req)?;
    // C# dereferences a missing player (ERR_SYSTEM); refused as unauthenticated here.
    let p = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?;
    let key = req.key.as_deref();
    let mut data = match (&srv.db, key) {
        (Some(db), Some(k)) => db.user_setting(p.user.account_id, k).await.map_err(sys)?,
        _ => String::new(),
    };
    // EASHL's pro level (skater, goalie) counts down, 17 a new pro (the game's own value for a
    // level it cannot read): with none stored the game skips its level checks.
    let pro_level = matches!(key, Some("skproglevel" | "glproglevel"));
    if pro_level && data.is_empty() {
        data = "17".to_string();
    }
    if let (true, Some(level)) = (pro_level, std::env::var("RINKSIDE_TEST_PROGLEVEL").ok().filter(|l| !l.is_empty())) {
        data = level;
    }
    Ok(UserSettingsResponse { data: Some(data), key: req.key }.to_struct())
}

pub async fn user_settings_load_all(srv: &Server, conn: &Conn) -> Answer {
    let Some(db) = &srv.db else { return Ok(UserSettingsLoadAllResponse::default().to_struct()) };
    let p = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?;
    let all = db.user_settings(p.user.account_id).await.map_err(sys)?;
    Ok(UserSettingsLoadAllResponse { data_map: Some(all) }.to_struct())
}

pub async fn user_settings_save(srv: &Server, conn: &Conn, req: &Struct) -> Answer {
    let req = UserSettingsSaveRequest::from_struct(req)?;
    let Some(db) = &srv.db else { return Ok(Struct::new()) };
    // C# throws on a missing key or value (ERR_SYSTEM).
    let (Some(key), Some(data)) = (req.key.as_deref(), req.data.as_deref()) else { return Err(Fail::Code(ERR_SYSTEM)) };
    if key == "FirstTimeFlag" {
        return Ok(Struct::new());
    }
    let p = srv.player_of(conn).ok_or(Fail::Code(ERR_AUTHENTICATION_REQUIRED))?;
    db.set_user_setting(p.user.account_id, key, data).await.map_err(sys)?;
    Ok(Struct::new())
}

pub fn filter_for_profanity(req: &Struct) -> Answer {
    let req = FilterUserTextResponse::from_struct(req)?;
    let list = req.filtered_text_list.ok_or(Fail::Code(ERR_SYSTEM))?;
    Ok(FilterUserTextResponse {
        filtered_text_list: Some(list.into_iter().map(|t| FilteredUserText { filtered_text: t.filtered_text, result: FilterResult::FILTER_RESULT_PASSED }).collect()),
    }.to_struct())
}
