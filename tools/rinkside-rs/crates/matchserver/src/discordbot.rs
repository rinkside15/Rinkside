//! Seam: discordbot.py's DiscordBot run in-process (`/api/discord/interactions`). The route is
//! always on in Python (the bot object is always there); with no public key every request is
//! "invalid request signature", which is what this answers until the Ed25519 check and the
//! commands are ported.
//!
//! Port contract: `handle(signature_hex, timestamp, raw) -> (status, JSON)`: 401 for a bad or
//! stale (MAX_AGE 5 min) signature, 400 invalid JSON / unsupported interaction, PING -> type 1,
//! commands /leaderboard, /lobbies, /stats, /status from Records, Accounts and Presence
//! (LocalBotData). `setup()` learns the public key and registers BOT_COMMANDS when
//! `--discord-client-id` and a bot token are given (and `--no-discord-bot` is not).

use serde_json::{json, Value};

pub struct DiscordBot {
    app_id: String,
    token: Option<String>,
}

impl DiscordBot {
    pub fn new(app_id: Option<&str>, token: Option<String>) -> Self {
        DiscordBot { app_id: app_id.unwrap_or("").into(), token }
    }

    pub fn configured(&self) -> bool {
        !self.app_id.is_empty() && self.token.is_some()
    }

    pub fn handle(&self, _signature: &str, _timestamp: &str, _raw: &[u8]) -> (u16, Value) {
        (401, json!({"error": "invalid request signature"}))
    }
}
