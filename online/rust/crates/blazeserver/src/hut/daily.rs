//! The daily reward (the HUT hub's "HUT REWARDS" popup: login's DLRW and COND, getDailyRewardsInfo 817):
//! coins for the first HUT login of each UTC day, more for each day in a row, back to day 1 after day 7 or a missed
//! day. The claim is one compare-and-swap on the club's row (hut_tournaments, tournament_type
//! DAILY_ROW: "<day>:<streak>"), so a day pays once however many requests come, from either
//! Blaze slot; the day is taken and its coins paid in one transaction, so a day is never used up
//! unpaid. Days are UTC days since 1970 from the server's clock (the client's is not asked).

use super::{Hut, R};
use crate::args;
use crate::db::Q;
use crate::log::log_info;

pub const DAILY_ROW: i32 = 11;

/// Coins for day 1 ... 7 of a streak: about one and a half games a week in all.
pub const DAILY_COINS: [i32; 7] = [250, 300, 400, 500, 600, 750, 1000];

pub struct Daily {
    /// The streak's day today (1-7).
    pub streak: usize,
    /// Paid by this call (the day's first).
    pub new: bool,
}

fn parse(s: &str) -> Option<(i64, usize)> {
    let (d, k) = s.split_once(':')?;
    Some((d.parse().ok()?, k.parse().ok()?))
}

impl Hut {
    /// Today's reward, paid if it was not yet. A new club's coin row is made first: the login
    /// may come before the getDeckInfo that makes it, and day 1 was used up with nothing paid.
    pub async fn daily_reward(&self, user: i64) -> R<Daily> {
        self.general_info_or_new(user).await?;
        let today = super::now() as i64 / 86_400;
        let old = self.db.rows("SELECT convert_from(tournament_data, 'UTF8') FROM hut_tournaments WHERE user_id = $1::bigint AND tournament_type = $2::int",
            args![user, DAILY_ROW]).await?.first().and_then(|r| r.get::<_, Option<String>>(0));
        let last = old.as_deref().and_then(parse);
        if let Some((_, streak)) = last.filter(|&(d, _)| d == today) {
            return Ok(Daily { streak: streak.clamp(1, 7), new: false });
        }
        let streak = match last {
            Some((day, k)) if day == today - 1 && k < DAILY_COINS.len() => k + 1,
            _ => 1,
        };
        let new = format!("{today}:{streak}");
        let mut c = self.db.checkout().await?;
        let tx = c.transaction().await?;
        // Only if the row is still what was read: a second request the same day pays nothing.
        let won = match &old {
            Some(o) => tx.rows("UPDATE hut_tournaments SET tournament_data = convert_to($3, 'UTF8') \
                    WHERE user_id = $1::bigint AND tournament_type = $2::int AND convert_from(tournament_data, 'UTF8') = $4 RETURNING 1",
                args![user, DAILY_ROW, new, o]).await?,
            None => tx.rows("INSERT INTO hut_tournaments (user_id, tournament_type, tournament_data) \
                    VALUES ($1::bigint, $2::int, convert_to($3, 'UTF8')) ON CONFLICT (user_id, tournament_type) DO NOTHING RETURNING 1",
                args![user, DAILY_ROW, new]).await?,
        };
        if won.is_empty() {
            return Ok(Daily { streak, new: false });
        }
        let coins = DAILY_COINS[streak - 1];
        if !self.deposit_on(&tx, user, coins).await? {
            return super::other("daily reward: no hut_general_info row to pay"); // rolled back: not claimed
        }
        tx.commit().await?;
        log_info!("CardHouseComponent", "HUT: {user} daily reward day {streak}: {coins} coins");
        Ok(Daily { streak, new: true })
    }
}
