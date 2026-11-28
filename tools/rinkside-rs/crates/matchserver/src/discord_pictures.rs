//! Seam: DiscordPictures (keeps linked players' Discord names and pictures current with the
//! bot token, `--discord-bot-token-file`). Not ported: pictures then refresh on Discord sign-in
//! only, as in Python without a token.
//!
//! Port contract: a thread/task looking one account up every PACE (1 s): `poke(uid)` from
//! `/api/me` when the picture is older than POKE_AFTER (6 h), else `Accounts::discord_due(now -
//! DAY, 1)`; `GET https://discord.com/api/v10/users/{id}` with `Bot <token>`; results through
//! `Accounts::refresh_discord`; a 401 turns it off, a 429 waits `retry_after`.

pub struct DiscordPictures {
    token: Option<String>,
}

impl DiscordPictures {
    pub fn new(token: Option<String>) -> Self {
        DiscordPictures { token }
    }

    pub fn configured(&self) -> bool {
        self.token.is_some()
    }

    /// A player opened RinkSide: look their picture up soon if it's old.
    pub fn poke(&self, _user_id: i64) {}
}
