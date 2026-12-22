//! Coins earned outside HUT: the game's other modes pay coins after a full game (its End Of Game Bonus: match time,
//! difficulty, the box score), kept in the player's own save up to 2,500, and Extras > Redeem Coin Reward hands that
//! balance in (setSpecialReward 410, PLAY_OUTSIDE_HUT, PARM).
//!
//! Most of those games are offline, so the amount is the game's word and nothing here can check it. There is no limit
//! on how often a player claims; one claim pays at most MAX_BALANCE, more than which no game holds.

use super::{Hut, R};
use crate::log::log_info;

/// The most the game lets the balance grow to (EOGB_MATCH_BONUS_MAX_BONUS).
pub const MAX_BALANCE: i32 = 2500;

impl Hut {
    /// Pays a balance earned outside HUT: the coins paid (0 without a club).
    pub async fn outside_coins(&self, user: i64, asked: i32) -> R<i32> {
        let coins = asked.min(MAX_BALANCE);
        if coins <= 0 {
            return Ok(0);
        }
        let mut c = self.db.checkout().await?;
        let tx = c.transaction().await?;
        if !self.deposit_on(&tx, user, coins).await? {
            return Ok(0);
        }
        tx.commit().await?;
        log_info!("CardHouseComponent", "HUT: {user} earned {asked} outside HUT: {coins} coins paid");
        Ok(coins)
    }
}
