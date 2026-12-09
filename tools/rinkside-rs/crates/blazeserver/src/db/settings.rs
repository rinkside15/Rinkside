//! user_settings (C# `Database.GetAllUserSettings`, `GetUserSetting`, `SetUserSetting`).

use super::{Db, Error};

impl Db {
    /// Every setting of a user, by key (ordinal order, as the reply's sorted map).
    pub async fn user_settings(&self, user: i64) -> Result<Vec<(String, String)>, Error> {
        let rows = self.rows("SELECT config_key, config_value FROM user_settings WHERE user_id = $1::bigint ORDER BY config_key COLLATE \"C\"",
            &[&user.to_string()]).await?;
        Ok(rows.iter().map(|r| (r.get(0), r.get(1))).collect())
    }

    /// One setting; "" when there is none.
    pub async fn user_setting(&self, user: i64, key: &str) -> Result<String, Error> {
        let rows = self.rows("SELECT config_value FROM user_settings WHERE user_id = $1::bigint AND config_key = $2",
            &[&user.to_string(), key]).await?;
        Ok(rows.first().map(|r| r.get(0)).unwrap_or_default())
    }

    pub async fn set_user_setting(&self, user: i64, key: &str, value: &str) -> Result<(), Error> {
        self.exec("INSERT INTO user_settings (user_id, config_key, config_value) VALUES ($1::bigint, $2, $3) \
                   ON CONFLICT (user_id, config_key) DO UPDATE SET config_value = EXCLUDED.config_value",
            &[&user.to_string(), key, value]).await
    }
}
