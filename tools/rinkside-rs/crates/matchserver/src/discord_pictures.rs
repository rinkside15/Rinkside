//! DiscordPictures (matchserver.py): keeps linked players' Discord names and pictures current.
//! Discord drops an old picture's address when a player changes it, so a stored one goes stale.
//! With the bot token (`--discord-bot-token-file`) a thread looks each linked account up
//! (GET /api/v10/users/{id}): a player opening RinkSide whose picture is older than POKE_AFTER,
//! and everyone once a DAY, one lookup every PACE. Off without a token, and for good after a 401.

use crate::accounts::Accounts;
use crate::discord_auth::avatar_url;
use crate::{error, warn};
use indexmap::IndexSet;
use serde_json::Value;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::Duration;

const POKE_AFTER: f64 = 6.0 * 3600.0;
const DAY: f64 = 24.0 * 3600.0;
const PACE: Duration = Duration::from_secs(1);

/// What one step ran into.
enum Trouble {
    Http(u16, String),
    Other(String),
}

pub struct DiscordPictures {
    accounts: Arc<Accounts>,
    token: Option<String>,
    api: String,
    refused: AtomicBool,
    poked: Mutex<IndexSet<i64>>,
    wake: Condvar,
}

impl DiscordPictures {
    pub fn new(accounts: Arc<Accounts>, token: Option<String>, api_base: &str) -> Self {
        DiscordPictures {
            accounts,
            token,
            api: format!("{api_base}/api/v10/users/"),
            refused: AtomicBool::new(false),
            poked: Mutex::new(IndexSet::new()),
            wake: Condvar::new(),
        }
    }

    pub fn configured(&self) -> bool {
        self.token.is_some()
    }

    fn enabled(&self) -> bool {
        self.token.is_some() && !self.refused.load(Ordering::Relaxed)
    }

    /// A player opened RinkSide: look their picture up soon if it's old.
    pub fn poke(&self, user_id: i64) {
        if !self.enabled() {
            return;
        }
        if let Ok(Some((_, checked))) = self.accounts.discord_link_of(user_id) {
            if crate::py::now() - checked > POKE_AFTER {
                self.poked.lock().unwrap().insert(user_id);
                self.wake.notify_all();
            }
        }
    }

    /// {"name", "avatar"} for a Discord account, None when it no longer exists.
    fn fetch_user(&self, discord_id: &str) -> Result<Option<(String, String)>, Trouble> {
        let token = self.token.as_deref().unwrap_or("");
        let url = format!("{}{}", self.api, crate::discordbot::quote(discord_id));
        let r = ureq::AgentBuilder::new()
            .timeout(Duration::from_secs(10))
            .build()
            .get(&url)
            .set("Authorization", &format!("Bot {token}"))
            .set("User-Agent", "DiscordBot (https://zamboni.gg/rinkside, 1)")
            .call();
        let user: Value = match r {
            Ok(r) => r.into_json().map_err(|e| Trouble::Other(e.to_string()))?,
            Err(ureq::Error::Status(404, _)) => return Ok(None),
            Err(ureq::Error::Status(code, r)) => return Err(Trouble::Http(code, r.into_string().unwrap_or_default())),
            Err(e) => return Err(Trouble::Other(e.to_string())),
        };
        let name = user.get("username").filter(|u| crate::py::truthy(u)).map(crate::py::str_of).unwrap_or_default();
        let avatar = avatar_url(discord_id, user.get("avatar").and_then(Value::as_str)).map_err(Trouble::Other)?;
        Ok(Some((name, avatar)))
    }

    /// The next account to look up: a poked one, else the longest unchecked one due.
    fn next_up(&self) -> Result<Option<(i64, String)>, Trouble> {
        let db = |e: crate::error::Error| Trouble::Other(format!("{e:?}"));
        loop {
            let Some(uid) = self.poked.lock().unwrap().shift_remove_index(0) else { break };
            if let Some((id, _)) = self.accounts.discord_link_of(uid).map_err(db)? {
                return Ok(Some((uid, id)));
            }
        }
        Ok(self.accounts.discord_due(crate::py::now() - DAY, 1).map_err(db)?.into_iter().next())
    }

    /// Looks one account up. False when nothing is due.
    fn step(&self) -> Result<bool, Trouble> {
        let Some((uid, discord_id)) = self.next_up()? else { return Ok(false) };
        let user = self.fetch_user(&discord_id)?;
        // the Discord account is gone: keep what we have
        self.accounts
            .refresh_discord(uid, &discord_id, user.as_ref().map(|(n, a)| (n.as_str(), a.as_str())))
            .map_err(|e| Trouble::Other(format!("{e:?}")))?;
        Ok(true)
    }

    /// The refresh loop (blocking: run it on a thread of its own).
    pub fn run(&self) {
        while self.enabled() {
            let busy = match self.step() {
                Ok(b) => b,
                Err(Trouble::Http(401, _)) => {
                    error!("Discord pictures: the bot token was refused; picture refresh is off");
                    self.refused.store(true, Ordering::Relaxed);
                    return;
                }
                Err(Trouble::Http(code, body)) => {
                    let mut wait = 60.0;
                    if code == 429 {
                        if let Some(r) = crate::pyjson::loads(body.as_bytes()).ok().and_then(|v| v.get("retry_after").and_then(Value::as_f64)) {
                            wait = r;
                        }
                    }
                    warn!("Discord pictures: HTTP {code}, waiting {wait:.0}s");
                    std::thread::sleep(Duration::from_secs_f64(wait.clamp(1.0, 600.0)));
                    continue;
                }
                Err(Trouble::Other(e)) => {
                    // network trouble: try again later
                    warn!("Discord pictures: {e}");
                    false
                }
            };
            if busy {
                std::thread::sleep(PACE);
            } else {
                let poked = self.poked.lock().unwrap();
                if poked.is_empty() {
                    let _ = self.wake.wait_timeout(poked, Duration::from_secs(600));
                }
            }
        }
    }
}
