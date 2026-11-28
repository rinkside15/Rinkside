//! (component, command) -> handler, with the replies BlazeSDK's dispatch makes:
//! ERR_COMPONENT_NOT_FOUND for a component the server does not register, ERR_COMMAND_NOT_FOUND for
//! a command it leaves to the SDK's stub. A command the C# server answers that is not ported yet
//! answers ERR_COMMAND_NOT_FOUND too, logged once.
//!
//! Every request body is decoded (with the request's declared type) before anything else; one the
//! codec refuses (too deep, too many values, lengths past the end, ...) closes the connection.

use std::sync::Arc;

use blaze_proto::frame::Header;
use blaze_proto::{inventory, typed, Limits, Struct};

use crate::components::{authentication, game_lists, game_manager, matchmaking, messaging, redirector, rooms, user_sessions, util};
use crate::state::Server;
use crate::log::log_warn;
use crate::net::conn::{Conn, Role};

// Blaze3RpcError values (BlazeSDK Blaze3RpcError.cs).
pub const ERR_SYSTEM: u32 = 0x4001_0000;
pub const ERR_COMPONENT_NOT_FOUND: u32 = 0x4002_0000;
pub const ERR_COMMAND_NOT_FOUND: u32 = 0x4003_0000;
pub const ERR_AUTHENTICATION_REQUIRED: u32 = 0x4004_0000;

pub enum Fail {
    /// An error reply with this Blaze error code.
    Code(u32),
    /// The request is malformed: drop the connection.
    Close(String),
}

impl From<typed::TypeError> for Fail {
    fn from(e: typed::TypeError) -> Fail {
        Fail::Close(format!("request: {e}"))
    }
}

/// A handler's answer: the response body, or why not.
pub type Answer = Result<Struct, Fail>;

/// Components that serve nobody who has not signed in (the fix pass's rule for game calls,
/// review blaze-games#0, applied to every component past sign-in).
fn needs_sign_in(component: u16) -> bool {
    !matches!(component, 1 | 5 | 9 | 30722)
}

/// The reply (error code, body) to one request, or why the connection must close.
pub async fn dispatch(srv: &Arc<Server>, conn: &Arc<Conn>, h: &Header, body: &[u8], role: Role) -> Result<(u32, Vec<u8>), String> {
    let cmd = inventory::command(h.component, h.command);
    let schema = typed::schema();
    let ty = cmd.map(|c| c.request).filter(|t| schema.structs.contains_key(*t));
    let req = blaze_proto::decode(body, Some(schema), ty, &Limits::default())
        .map_err(|e| format!("request {}/{} refused: {e}", h.component, h.command))?;

    let registered = match role {
        Role::Redirector => h.component == 5,
        // Every component C# registers on the core, but CardHouse (database only).
        Role::Core => h.component != 5 && h.component != 2148 && inventory::COMMANDS.iter().any(|c| c.component == h.component),
    };
    if !registered {
        return Ok((ERR_COMPONENT_NOT_FOUND, Vec::new()));
    }
    let Some(cmd) = cmd else { return Ok((ERR_COMMAND_NOT_FOUND, Vec::new())) };
    if needs_sign_in(h.component) && srv.player_of(conn).is_none() {
        return Ok((ERR_AUTHENTICATION_REQUIRED, Vec::new()));
    }
    let answer = match (h.component, h.command) {
        (5, 1) => redirector::get_server_instance(srv, conn, &req),
        (9, 1) => util::fetch_client_config(srv, &req),
        (9, 2) => util::ping(),
        (9, 4) => util::localize_strings(&req),
        (9, 5) => util::get_telemetry_server(srv),
        (9, 7) => util::pre_auth(srv),
        (9, 8) => util::post_auth(srv),
        (9, 10) => util::user_settings_load(srv, conn, &req),
        (9, 11) | (9, 22) => Ok(Struct::new()),
        (9, 12) => util::user_settings_load_all(),
        (9, 20) => util::filter_for_profanity(&req),
        (1, 29) => authentication::list_user_entitlements2(),
        (1, 30) => authentication::get_account(srv, conn),
        (1, 33) | (1, 70) => Ok(Struct::new()),
        (1, 42) => authentication::get_tos_info(),
        (1, 170) => authentication::xbox_login(srv, conn, &req).await,
        (30722, 8) => Ok(Struct::new()),
        (30722, 12) => user_sessions::lookup_user(srv, conn, &req).await,
        (30722, 13) => user_sessions::lookup_users(srv, conn, &req).await,
        (30722, 20) => user_sessions::update_network_info(srv, conn, &req),
        (4, 1) => game_manager::create_game(srv, conn, &req).await,
        (4, 3) => game_manager::advance_game_state(srv, conn, &req),
        (4, 4) => game_manager::set_game_settings(srv, conn, &req),
        (4, 8) => game_manager::set_player_attributes(srv, conn, &req),
        (4, 9) => game_manager::join_game(srv, conn, &req).await,
        (4, 11) => game_manager::remove_player(srv, conn, &req),
        (4, 13) => matchmaking::start_matchmaking(srv, conn, &req),
        (4, 14) => matchmaking::cancel_matchmaking(srv, conn, &req),
        (4, 15) => game_manager::update_game_session(srv, conn, &req, true),
        (4, 25) => game_manager::reset_dedicated_server(srv, conn, &req).await,
        (4, 26) => game_manager::update_game_session(srv, conn, &req, false),
        (4, 29) => game_manager::update_mesh_connection(srv, conn, &req),
        (4, 101) => game_lists::get_game_list_subscription(srv, conn, &req),
        (4, 102) => game_lists::destroy_game_list(srv, conn, &req),
        (15, 1) => messaging::send_message(srv, conn, &req),
        (15, 2) => messaging::fetch_messages(),
        (21, 10) => rooms::select_view_updates(srv, conn, &req),
        (21, 11) => rooms::select_category_updates(srv, conn, &req),
        (21, 20) => rooms::join_room(srv, conn, &req),
        (21, 21) => rooms::leave_room(srv, conn, &req),
        (21, 31) => rooms::kick_user(srv, conn, &req),
        (21, 40) => rooms::transfer_room_host(srv, conn, &req),
        (21, 102) => rooms::create_room(srv, conn, &req),
        (21, 109) => rooms::get_views(srv, conn),
        (21, 120) => rooms::lookup_room_data(srv, &req),
        (21, 130) => rooms::set_room_attributes(srv, conn, &req),
        (21, 140) => rooms::check_entry_criteria(),
        (21, 150) => Ok(Struct::new()),
        (21, 170) => rooms::set_member_attributes(srv, conn, &req),
        _ => {
            if cmd.answered && srv.first_unported(h.component, h.command) {
                log_warn!("Dispatch", "{}.{} ({}/{}) is not ported yet: ERR_COMMAND_NOT_FOUND", cmd.component_name, cmd.name, h.component, h.command);
            }
            Err(Fail::Code(ERR_COMMAND_NOT_FOUND))
        }
    };
    match answer {
        Ok(s) => Ok((0, blaze_proto::encode(&s))),
        Err(Fail::Code(e)) => Ok((e, Vec::new())),
        Err(Fail::Close(why)) => Err(why),
    }
}
