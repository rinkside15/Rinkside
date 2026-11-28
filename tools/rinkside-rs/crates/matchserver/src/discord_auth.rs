//! Seam: DiscordAuth (Discord OAuth sign-in, link and password reset; matchserver.py). Until it
//! is ported no flow can start (`start` answers 503 as an unconfigured Python server does), so
//! poll, the redirect page and the confirm page take their "no such flow" answers -- exactly
//! Python's answers without `--discord-client-id` / secret / `--public-url`.
//!
//! Port contract: flows in memory for DISCORD_FLOW_TTL keyed by sha256(state), poll key apart,
//! confirm code `ABC-123` (DISCORD_CODE_ALPHABET), cookie `rs_discord`, reset keys valid
//! DISCORD_RESET_TTL; account changes go through `Accounts::{link_discord, register_discord,
//! user_for_discord, discord_info, name_info, new_session}`. The router already renders the pages
//! (`page`, `confirm_page` to add) with the headers of Python's `_discord_page`.

use crate::error::{api, Result};
use crate::py::html_escape;
use serde_json::Value;

pub const DISCORD_FLOW_TTL: i64 = 10 * 60;
pub const DISCORD_COOKIE: &str = "rs_discord";

const PAGE_STYLE: &str = r#"
  body { margin: 0; min-height: 100vh; display: grid; place-items: center; background: #f5f5f2; color: #111;
         font: 400 16px/1.5 "Segoe UI", system-ui, sans-serif; }
  main { max-width: 520px; padding: 40px 24px; }
  .line { height: 8px; width: 120px; margin-bottom: 28px; }
  h1 { font-size: 44px; line-height: 1; letter-spacing: -.04em; margin: 0 0 16px; font-weight: 800; }
  p { margin: 0 0 12px; color: #4a4a47; }
  .who { display: flex; align-items: center; gap: 12px; margin: 22px 0; font-weight: 700; font-size: 18px; }
  .who img { width: 48px; height: 48px; border-radius: 50%; }
  .code { font: 800 34px/1 ui-monospace, Consolas, monospace; letter-spacing: .08em; margin: 6px 0 18px; }
  .warn { color: #c8102e; font-weight: 600; }
  .row { display: flex; gap: 10px; margin-top: 26px; }
  button { font: inherit; font-weight: 700; border: 0; border-radius: 999px; padding: 12px 22px; cursor: pointer; }
  .yes { background: #c8102e; color: #fff; }
  .no { background: transparent; color: #111; box-shadow: inset 0 0 0 1.5px rgba(17,17,17,.3); }
"#;

const EXPIRED: &str = "This sign-in link has expired or was already used. Start again from RinkSide.";

/// `discord_page`: the browser tab after Discord, in the site's look.
pub fn page(ok: bool, message: &str) -> Vec<u8> {
    let color = if ok { "#137a4b" } else { "#c8102e" };
    let title = if ok { "You're in" } else { "Discord sign-in failed" };
    format!(
        "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n\
<title>RinkSide - Discord</title><style>{PAGE_STYLE}</style></head>\n\
<body><main><div class=\"line\" style=\"background:{color}\"></div><h1>{}</h1>\n\
<p>{}</p></main></body></html>\n",
        html_escape(title),
        html_escape(message)
    )
    .into_bytes()
}

pub struct DiscordAuth {
    client_id: String,
    client_secret: String,
    redirect_uri: String,
}

impl DiscordAuth {
    pub fn new(client_id: Option<&str>, client_secret: Option<&str>, public_url: Option<&str>) -> Self {
        DiscordAuth {
            client_id: client_id.unwrap_or("").into(),
            client_secret: client_secret.unwrap_or("").into(),
            redirect_uri: format!("{}/auth/discord", public_url.unwrap_or("").trim_end_matches('/')),
        }
    }

    /// Python's `enabled` (id, secret and an http(s) public URL): only for the startup log
    /// until the flows are ported.
    pub fn configured(&self) -> bool {
        !self.client_id.is_empty() && !self.client_secret.is_empty() && self.redirect_uri.starts_with("http")
    }

    pub fn client_id(&self) -> &str {
        &self.client_id
    }

    /// The confirm cookie is Secure on an https public URL.
    pub fn secure(&self) -> bool {
        self.redirect_uri.starts_with("https:")
    }

    pub fn start(&self, _mode: &Value, _user_id: Option<i64>, _ip: &str) -> Result<Value> {
        api(503, "Discord sign-in isn't set up on this server")
    }

    pub fn poll(&self, _poll: &str) -> Result<Value> {
        api(404, "this Discord sign-in expired; start again")
    }

    /// Discord's redirect back: (status, page, confirm cookie to set).
    pub fn callback(&self, _state: &str) -> (u16, Vec<u8>, Option<String>) {
        (400, page(false, EXPIRED), None)
    }

    /// The confirm page's answer: (status, page).
    pub fn confirm(&self, _state: &str, _answer: &str, _cookie: &str) -> (u16, Vec<u8>) {
        (400, page(false, EXPIRED))
    }

    /// A password-reset key from a reset sign-in is this account's and still good.
    pub fn take_reset(&self, _key: &str, _user_id: i64, _use: bool) -> bool {
        false
    }
}
