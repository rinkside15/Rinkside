//! Seam: gmconnected.py (GM Connected league service, `--gmc-template`). Until ported `open`
//! returns None: `/nhl16_hm/...` is not routed (it falls through to the static files, 404),
//! `status_of` never says "Playing GM Connected", and the tunnel lookups `league_mates` /
//! `note_invite` answer false / [] -- all as Python without `--gmc-template`.
//!
//! Port contract: `handle(method, path_with_query, headers, raw_body, ip, conn) -> (status,
//! JSON)` (answered compact, `ensure_ascii=False`), `in_league(xuid)`, `league_mates(a, b)`,
//! `note_invite(sender, invitee, text) -> leagues`, `restart_for_template()` at startup. The
//! database is `gmconnected.db` beside `--db`; players are identified by the game ticket in
//! `X-RinkSide-Ticket` (`Accounts::user_for_ticket`, then `xuid_for(username)`).
#![allow(dead_code)]

pub struct GmConnected;

impl GmConnected {
    pub fn open(_db: &std::path::Path, _template: &str) -> Option<GmConnected> {
        None
    }

    pub fn in_league(&self, _xuid: u64) -> bool {
        false
    }

    pub fn league_mates(&self, _a: i128, _b: i128) -> bool {
        false
    }

    pub fn note_invite(&self, _sender: i128, _invitee: i128, _text: &str) -> Vec<String> {
        Vec::new()
    }
}
