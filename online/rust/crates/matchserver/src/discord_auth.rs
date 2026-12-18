//! DiscordAuth (matchserver.py): sign in, sign up, linking and the forgotten-password sign-in
//! with Discord (OAuth2, the identify scope), with the confirm step: nothing happens to an
//! account on Discord's redirect alone; the browser Discord sent back (the SameSite=Strict
//! `rs_discord` cookie) must confirm, next to the short code the launcher shows.
//!
//! Flows live in memory for DISCORD_FLOW_TTL, keyed by sha256(state); the launcher polls with a
//! separate key. Discord's addresses come from `--discord-api-base` (default https://discord.com).

use crate::accounts::Accounts;
use crate::error::{api, too_many, Error, Result};
use crate::py::{self, html_escape, now};
use crate::ratelimit::RateLimit;
use crate::{error, info, warn};
use rusqlite::OptionalExtension;
use serde_json::{json, Map, Value};
use std::collections::HashMap;
use std::sync::{Arc, Mutex};
use std::time::Duration;

pub const DISCORD_FLOW_TTL: i64 = 10 * 60;
pub const DISCORD_COOKIE: &str = "rs_discord";
const DISCORD_STARTS_PER_IP: usize = 30;
const DISCORD_START_WINDOW: f64 = 15.0 * 60.0;
const DISCORD_RESET_TTL: f64 = 15.0 * 60.0;
const DISCORD_CODE_ALPHABET: &[u8] = b"ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // no 0/O or 1/I to mix up
pub const DEFAULT_API_BASE: &str = "https://discord.com";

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

/// `discord_confirm_page`: asks the player to confirm, with the code their launcher shows.
fn confirm_page(state: &str, mode: &str, profile: &Profile, code: &str) -> Vec<u8> {
    let (title, action) = match mode {
        "link" => ("Link this Discord account?", "link it to your RinkSide account"),
        "reset" => ("Reset your RinkSide password?", "sign in and set a new password"),
        _ => ("Sign in to RinkSide?", "sign in to RinkSide"),
    };
    format!(
        "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n\
<title>RinkSide - Discord</title><style>{PAGE_STYLE}</style></head>\n\
<body><main><div class=\"line\" style=\"background:#0033a0\"></div><h1>{}</h1>\n\
<div class=\"who\"><img src=\"{}\" alt=\"\">{}</div>\n\
<p>RinkSide (the launcher, or the RinkSide website) is showing a code where you started. Continue only if it's this same code:</p>\n\
<p class=\"code\">{}</p>\n\
<p class=\"warn\">If someone sent you this link, don't continue: they would get into your account.</p>\n\
<form method=\"post\" action=\"/auth/discord\">\n\
<input type=\"hidden\" name=\"state\" value=\"{}\">\n\
<div class=\"row\"><button class=\"yes\" name=\"answer\" value=\"yes\">Yes, {}</button>\n\
<button class=\"no\" name=\"answer\" value=\"no\">Cancel</button></div>\n\
</form></main></body></html>\n",
        html_escape(title),
        html_escape(&profile.avatar),
        html_escape(&profile.name),
        html_escape(code),
        html_escape(state),
        html_escape(action)
    )
    .into_bytes()
}

/// The Discord profile picture, or Discord's default one when none is set.
pub fn avatar_url(discord_id: &str, avatar: Option<&str>) -> std::result::Result<String, String> {
    match avatar.filter(|a| !a.is_empty()) {
        Some(a) => Ok(format!("https://cdn.discordapp.com/avatars/{discord_id}/{a}.png?size=256")),
        None => {
            let id = py::int_str(discord_id).ok_or_else(|| format!("bad Discord id {discord_id:?}"))?;
            Ok(format!("https://cdn.discordapp.com/embed/avatars/{}.png", (id >> 22).rem_euclid(6)))
        }
    }
}

/// `urllib.parse.urlencode` (quote_plus) of the pairs.
pub fn urlencode(pairs: &[(&str, &str)]) -> String {
    let q = |s: &str| -> String {
        s.bytes()
            .map(|b| match b {
                b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'.' | b'-' | b'~' => (b as char).to_string(),
                b' ' => "+".into(),
                _ => format!("%{b:02X}"),
            })
            .collect()
    };
    pairs.iter().map(|(k, v)| format!("{}={}", q(k), q(v))).collect::<Vec<_>>().join("&")
}

fn sha(secret: &str) -> [u8; 32] {
    py::sha256(secret.as_bytes())
}

fn ct_eq(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len() && a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

#[derive(Clone)]
struct Profile {
    id: String,
    username: String,
    name: String,
    avatar: String,
}

#[derive(Clone, Copy, PartialEq)]
enum Status {
    Pending,
    Working,
    Confirm,
    Done,
    Error,
}

struct Flow {
    poll_hash: [u8; 32],
    mode: String,
    user_id: Option<i64>,
    ip: String,
    expires: f64,
    status: Status,
    code: String,
    profile: Option<Profile>,
    confirm_hash: [u8; 32],
    error: String,
    result_user: i64,
}

#[derive(Default)]
struct State {
    flows: HashMap<[u8; 32], Flow>,      // state hash -> flow
    resets: HashMap<[u8; 32], (i64, f64)>, // reset key hash -> (user id, until)
    by_poll: HashMap<[u8; 32], [u8; 32]>, // poll key hash -> state hash
}

impl State {
    fn sweep(&mut self, now: f64) {
        let old: Vec<[u8; 32]> = self.flows.iter().filter(|(_, f)| f.expires < now).map(|(k, _)| *k).collect();
        for k in old {
            if let Some(f) = self.flows.remove(&k) {
                self.by_poll.remove(&f.poll_hash);
            }
        }
    }
}

pub struct DiscordAuth {
    accounts: Arc<Accounts>,
    client_id: String,
    client_secret: String,
    redirect_uri: String,
    api_base: String,
    starts_by_ip: RateLimit,
    state: Mutex<State>,
}

impl DiscordAuth {
    pub fn new(accounts: Arc<Accounts>, client_id: Option<&str>, client_secret: Option<&str>, public_url: Option<&str>, api_base: &str) -> Self {
        DiscordAuth {
            accounts,
            client_id: client_id.unwrap_or("").into(),
            client_secret: client_secret.unwrap_or("").into(),
            redirect_uri: format!("{}/auth/discord", public_url.unwrap_or("").trim_end_matches('/')),
            api_base: api_base.into(),
            starts_by_ip: RateLimit::new(DISCORD_STARTS_PER_IP, DISCORD_START_WINDOW),
            state: Mutex::new(State::default()),
        }
    }

    /// Python's `enabled`: id, secret and an http(s) public URL.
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

    /// A new flow: {"url": the Discord page to open, "poll": the key to ask with, "code": what
    /// the launcher shows, for the player to match in the browser}.
    pub fn start(&self, mode: &Value, user_id: Option<i64>, ip: &str) -> Result<Value> {
        if !self.configured() {
            return api(503, "Discord sign-in isn't set up on this server");
        }
        let Some(mode) = mode.as_str().filter(|m| ["login", "link", "reset"].contains(m)) else {
            return api(400, "mode must be login, link or reset");
        };
        let wait = self.starts_by_ip.wait(ip);
        if wait > 0 {
            return Err(too_many(wait));
        }
        self.starts_by_ip.add(ip);
        let (state, poll) = (py::token_urlsafe(24), py::token_urlsafe(24));
        let raw: String = (0..6).map(|_| DISCORD_CODE_ALPHABET[py::randbelow(32) as usize] as char).collect();
        let code = format!("{}-{}", &raw[..3], &raw[3..]);
        let now = now();
        {
            let mut st = self.state.lock().unwrap();
            st.sweep(now);
            st.flows.insert(
                sha(&state),
                Flow {
                    poll_hash: sha(&poll),
                    mode: mode.into(),
                    user_id,
                    ip: ip.into(),
                    expires: now + DISCORD_FLOW_TTL as f64,
                    status: Status::Pending,
                    code: code.clone(),
                    profile: None,
                    confirm_hash: [0; 32],
                    error: String::new(),
                    result_user: 0,
                },
            );
            st.by_poll.insert(sha(&poll), sha(&state));
        }
        // Discord always shows its own approval screen (no prompt=none).
        let query = urlencode(&[
            ("client_id", &self.client_id),
            ("response_type", "code"),
            ("redirect_uri", &self.redirect_uri),
            ("scope", "identify"),
            ("state", &state),
        ]);
        Ok(json!({"url": format!("{}/oauth2/authorize?{query}", self.api_base), "poll": poll, "code": code}))
    }

    /// The Discord account a code stands for (blocking: two calls to Discord).
    fn fetch_profile(&self, code: &str) -> std::result::Result<Profile, String> {
        let agent = ureq::AgentBuilder::new().timeout(Duration::from_secs(10)).build();
        let ua = "RinkSide (matchserver, 1)";
        let form = urlencode(&[
            ("client_id", &self.client_id),
            ("client_secret", &self.client_secret),
            ("grant_type", "authorization_code"),
            ("code", code),
            ("redirect_uri", &self.redirect_uri),
        ]);
        let token: Value = agent
            .post(&format!("{}/api/oauth2/token", self.api_base))
            .set("Content-Type", "application/x-www-form-urlencoded")
            .set("User-Agent", ua)
            .send_string(&form)
            .map_err(|e| e.to_string())?
            .into_json()
            .map_err(|e| e.to_string())?;
        let access = token.get("access_token").map(py::str_of).ok_or("no access_token")?;
        let me: Value = agent
            .get(&format!("{}/api/users/@me", self.api_base))
            .set("Authorization", &format!("Bearer {access}"))
            .set("User-Agent", ua)
            .call()
            .map_err(|e| e.to_string())?
            .into_json()
            .map_err(|e| e.to_string())?;
        let id = me.get("id").map(py::str_of).ok_or("no id")?;
        let username = me.get("username").filter(|u| py::truthy(u)).map(py::str_of).unwrap_or_default();
        let avatar = avatar_url(&id, me.get("avatar").and_then(Value::as_str))?;
        Ok(Profile { id, name: username.clone(), username, avatar })
    }

    fn fail(&self, state_hash: &[u8; 32], message: &str) -> Vec<u8> {
        if let Some(f) = self.state.lock().unwrap().flows.get_mut(state_hash) {
            f.status = Status::Error;
            f.error = message.into();
        }
        let mut chars = message.chars();
        let capital = chars.next().map(|c| c.to_uppercase().collect::<String>() + chars.as_str()).unwrap_or_default();
        page(false, &format!("{capital}."))
    }

    /// Discord's redirect back (blocking): learns the Discord account, then asks the player to
    /// confirm. (HTTP status, the page, the confirm cookie to set).
    pub fn callback(&self, query: &HashMap<String, String>) -> (u16, Vec<u8>, Option<String>) {
        let state = query.get("state").map(String::as_str).unwrap_or("");
        let key = sha(state);
        {
            let mut st = self.state.lock().unwrap();
            st.sweep(now());
            match st.flows.get_mut(&key).filter(|f| !state.is_empty() && f.status == Status::Pending) {
                Some(f) => f.status = Status::Working,
                None => return (400, page(false, EXPIRED), None),
            }
        }
        let code = query.get("code").map(String::as_str).unwrap_or("");
        if query.get("error").is_some_and(|e| !e.is_empty()) || code.is_empty() {
            return (400, self.fail(&key, "Discord sign-in was cancelled"), None);
        }
        let profile = match self.fetch_profile(code) {
            Ok(p) => p,
            Err(e) => {
                warn!("discord: code exchange failed: {e}");
                return (400, self.fail(&key, "couldn't reach Discord; try again"), None);
            }
        };
        let cookie = py::token_urlsafe(18);
        let mut st = self.state.lock().unwrap();
        let Some(f) = st.flows.get_mut(&key) else { return (400, page(false, EXPIRED), None) };
        f.status = Status::Confirm;
        f.confirm_hash = sha(&cookie);
        let out = confirm_page(state, &f.mode, &profile, &f.code);
        f.profile = Some(profile);
        (200, out, Some(cookie))
    }

    /// The player's answer on the confirm page: only now is the account signed in to, made or
    /// linked. (status, page).
    pub fn confirm(&self, state: &str, answer: &str, cookie: &str) -> (u16, Vec<u8>) {
        let key = sha(state);
        let (mode, user_id, ip, profile) = {
            let mut st = self.state.lock().unwrap();
            st.sweep(now());
            let Some(f) = st.flows.get_mut(&key).filter(|f| !state.is_empty() && f.status == Status::Confirm) else {
                return (400, page(false, EXPIRED));
            };
            if cookie.is_empty() || !ct_eq(&sha(cookie), &f.confirm_hash) {
                // Not the browser Discord sent back: refused, the flow stays open.
                return (403, page(false, "Confirm in the browser tab Discord opened."));
            }
            f.status = Status::Working;
            (f.mode.clone(), f.user_id, f.ip.clone(), f.profile.clone().expect("a confirm flow has its profile"))
        };
        let done = (|| -> Result<(i64, String)> {
            if answer != "yes" {
                return api(400, "Discord sign-in was cancelled");
            }
            let p = &profile;
            match mode.as_str() {
                "link" => {
                    let uid = user_id.unwrap_or(0);
                    self.accounts.link_discord(uid, &p.id, &p.name, &p.avatar)?;
                    let name = self.accounts.username_of(uid)?.unwrap_or_else(|| uid.to_string());
                    crate::events::discord_link(&self.accounts, uid, &name, true, None);
                    Ok((uid, format!("Linked Discord account {}. You can close this tab and go back to RinkSide.", p.name)))
                }
                "reset" => {
                    // A forgotten password: only an account this Discord account is linked to.
                    let Some((uid, _)) = self.accounts.user_for_discord(&p.id)? else {
                        return api(
                            400,
                            format!(
                                "Discord account {} isn't linked to a RinkSide account. Sign in with your password, then link Discord in Settings",
                                p.name
                            ),
                        );
                    };
                    self.accounts.link_discord(uid, &p.id, &p.name, &p.avatar)?;
                    Ok((uid, "Signed in with Discord. Go back to RinkSide to set a new password.".into()))
                }
                _ => {
                    let uid = match self.accounts.user_for_discord(&p.id)? {
                        Some((uid, _)) => {
                            self.accounts.link_discord(uid, &p.id, &p.name, &p.avatar)?; // the newest name and picture
                            uid
                        }
                        None => {
                            let (uid, name) = self.accounts.register_discord(&p.id, &p.username, &p.name, &p.avatar, &ip)?;
                            info!("discord: new account {name} for Discord {}", p.name);
                            crate::events::account_created(&self.accounts, uid, &name, "Discord", &ip);
                            uid
                        }
                    };
                    Ok((uid, "Signed in with Discord. You can close this tab and go back to RinkSide.".into()))
                }
            }
        })();
        match done {
            Ok((uid, message)) => {
                if let Some(f) = self.state.lock().unwrap().flows.get_mut(&key) {
                    f.status = Status::Done;
                    f.result_user = uid;
                }
                (200, page(true, &message))
            }
            Err(Error::Api(_, m)) => (400, self.fail(&key, &m)),
            Err(e) => {
                // never leave the launcher waiting on a broken flow
                error!("discord: confirm failed: {e:?}");
                (500, self.fail(&key, "something went wrong on the server; try again"))
            }
        }
    }

    /// Where a flow stands: pending, or (once) its outcome: a new session for a sign-in, the
    /// linked account for a link.
    pub fn poll(&self, poll: &str) -> Result<Value> {
        let (mode, status, error, uid) = {
            let mut st = self.state.lock().unwrap();
            st.sweep(now());
            let key = st.by_poll.get(&sha(poll)).copied();
            let Some(f) = key.and_then(|k| st.flows.get(&k)) else {
                return api(404, "this Discord sign-in expired; start again");
            };
            if matches!(f.status, Status::Pending | Status::Working | Status::Confirm) {
                return Ok(json!({"status": "pending"}));
            }
            let f = st.flows.remove(&key.unwrap()).unwrap();
            st.by_poll.remove(&f.poll_hash);
            (f.mode, f.status, f.error, f.result_user)
        };
        if status == Status::Error {
            return api(400, error);
        }
        let info = self.accounts.discord_info(uid)?;
        let mut out = Map::new();
        if mode == "link" {
            out.insert("status".into(), json!("linked"));
            out.extend(info);
            return Ok(Value::Object(out));
        }
        let name: Option<String> = {
            let g = self.accounts.db.lock();
            g.conn.query_row("SELECT username FROM users WHERE id = ?", [uid], |r| r.get(0)).optional()?
        };
        let Some(name) = name else { return Err(Error::Internal("the flow's account is gone".into())) };
        out.insert("status".into(), json!("signed_in"));
        out.insert("token".into(), json!(self.accounts.new_session(uid)?));
        out.insert("username".into(), json!(name));
        out.extend(info);
        out.extend(self.accounts.name_info(uid)?);
        if mode == "reset" {
            // One new password without the current one, within DISCORD_RESET_TTL.
            let key = py::token_urlsafe(24);
            self.state.lock().unwrap().resets.insert(sha(&key), (uid, now() + DISCORD_RESET_TTL));
            out.insert("reset".into(), json!(key));
        }
        Ok(Value::Object(out))
    }

    /// Whether a password-reset key from a reset sign-in is this account's and still good;
    /// `use_it` spends it.
    pub fn take_reset(&self, key: &str, user_id: i64, use_it: bool) -> bool {
        let mut st = self.state.lock().unwrap();
        let now = now();
        st.resets.retain(|_, (_, until)| *until >= now);
        let k = sha(key);
        if st.resets.get(&k).is_none_or(|(uid, _)| *uid != user_id) {
            return false;
        }
        if use_it {
            st.resets.remove(&k);
        }
        true
    }
}
