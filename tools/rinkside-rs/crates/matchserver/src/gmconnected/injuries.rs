//! Injuries end on their end date. The advance counts an injured player's `injuryDaysLeft` down only now and then
//! (prod 2026-12-08: in league 70, 41 of 49 injured players were past their `imsInjuryStatusEndDate` and still
//! out; one player was out 20+ games for an 8-day injury), so each advance's end heals by date (gmconnected.py
//! `heal_injuries`).

use super::json::{J, R};
use super::rules::bio;
use super::store::Inner;
use crate::info;

/// What the game's template holds for a healthy player (eye and scar fields are not the injury).
const HEALTHY: &[&str] = &["imsInjuryStatus", "injurySeverity", "imsInjuryStatusEndDate", "injuryDate", "injuryOrigDays",
    "injurylongterm", "injuryDaysLeft", "isInjuryPlayable", "injuryDailyMinutes"];

/// The days an injury still has on `today`, by its end date (`injuryDate` + `injuryOrigDays` when it has none);
/// None when the record gives no date to go by.
fn days_to_end(b: &J, today: i64) -> Option<i64> {
    let int = |k: &str| b.g(k).int_like().unwrap_or(0);
    let end = match int("imsInjuryStatusEndDate") {
        e if e > 0 => e,
        _ if int("injuryDate") > 0 => int("injuryDate") + int("injuryOrigDays"),
        _ => return None,
    };
    Some(end - today)
}

/// Heals the players whose injury ended by `today` and trims the days left of the others to their end date (never
/// lengthening the game's own count). Returns how many players changed.
pub(crate) fn heal(db: &mut Inner, league: i64, today: i64) -> R<usize> {
    let mut changed = Vec::new();
    let (mut healed, mut trimmed) = (0, 0);
    for p in db.docs(league, "players")? {
        let b = bio(&p)?;
        let left = b.g("injuryDaysLeft").int_like().unwrap_or(0);
        let Some(to_end) = (left > 0).then(|| days_to_end(b, today)).flatten() else { continue };
        if to_end >= left {
            continue;
        }
        let mut rec = (*p).clone();
        let Some(J::Obj(rb)) = rec.get_mut("bio") else { continue };
        if to_end <= 0 {
            for k in HEALTHY {
                rb.set(k, J::Int(0));
            }
            healed += 1;
        } else {
            rb.set("injuryDaysLeft", J::Int(to_end));
            trimmed += 1;
        }
        changed.push(rec);
    }
    let n = changed.len();
    if n > 0 {
        db.put(league, "players", changed)?;
        info!("gmc: league {league} day {today}: {healed} injured players back, {trimmed} with fewer days left");
    }
    Ok(n)
}
