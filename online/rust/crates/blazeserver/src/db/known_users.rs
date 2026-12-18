//! known_users (C# `KnownUsers.Store`, `Stored`): every player who signed in, so an id the game
//! looks up while its player is offline (GM Connected's leagues) can be named after a restart or a
//! slot switch.

use super::{now, Db, Error};

impl Db {
    pub async fn store_known_user(&self, blaze_id: i64, xuid: u64, name: &str) -> Result<(), Error> {
        self.exec("INSERT INTO known_users (blaze_id, xuid, name, seen) VALUES ($1::bigint, $2::bigint, $3, $4::bigint) \
                   ON CONFLICT (blaze_id) DO UPDATE SET xuid = EXCLUDED.xuid, name = EXCLUDED.name, seen = EXCLUDED.seen",
            &[&blaze_id.to_string(), &(xuid as i64).to_string(), name, &now().to_string()]).await
    }

    /// The id of the player last seen under this name (any case), if any.
    pub async fn known_user_by_name(&self, name: &str) -> Result<Option<i64>, Error> {
        let rows = self.rows("SELECT blaze_id FROM known_users WHERE lower(name) = lower($1) ORDER BY seen DESC LIMIT 1", &[name]).await?;
        Ok(rows.first().map(|r| r.get::<_, i64>(0)))
    }

    /// (xuid, name) of a stored id.
    pub async fn known_user(&self, blaze_id: i64) -> Result<Option<(u64, String)>, Error> {
        let rows = self.rows("SELECT xuid, name FROM known_users WHERE blaze_id = $1::bigint", &[&blaze_id.to_string()]).await?;
        Ok(rows.first().map(|r| (r.get::<_, i64>(0) as u64, r.get(1))))
    }
}
