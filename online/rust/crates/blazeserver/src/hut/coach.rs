//! Training and the head coach (C# HutHelper.Train, HutCoach, HutManager's training queries). A
//! player card's training (TRNG, `list_training_cards`) is its five category boosts (skater:
//! skating, shooting, hands, checking, defence; goalie: high, low, quickness, positioning, rebound
//! control), which the game adds to the card's categories. Training lasts one game: playGame's end
//! clears it from the cards that played.
//!
//! A club's head coach (its active squad's manager card) boosts every one of its players:
//! `fcc_headcoachcards.amount` packs ten 3-bit boosts, the skater categories then the goalie ones.
//! They are added to each player card as it is read (Hut::card), never stored with it: an update
//! of a card leaves `list_training_cards` alone (store.rs save_card).

use blaze_proto::types::{CardData, CardSubType};

use super::{Hut, R};
use crate::args;
use crate::db::arr;

pub const VALUES: usize = 10;
pub const TRAINING_SLOTS: usize = 5;
pub const MAX_TRAINING: i32 = 40;

pub fn decode(amount: i32) -> [i32; VALUES] {
    std::array::from_fn(|i| (amount >> (3 * i)) & 7)
}

/// A training card's amount on its slot (-1: every slot), each slot at most MAX_TRAINING.
pub fn train(training: &[i32], slot: i32, amount: i32) -> Vec<i32> {
    (0..TRAINING_SLOTS).map(|i| {
        let b = training.get(i).copied().unwrap_or(0);
        if slot < 0 || slot == i as i32 { MAX_TRAINING.min(b + amount) } else { b }
    }).collect()
}

/// A player card as sent: its own training plus its club's coach (none: unchanged).
pub fn add_to(card: &mut CardData, coach: &[i32; VALUES]) {
    if card.card_sub_type_id.0 > CardSubType::CARDHOUSE_CARD_TYPE_PLAYER_GK.0 || coach.iter().all(|v| *v == 0) {
        return;
    }
    let offset = if card.card_sub_type_id == CardSubType::CARDHOUSE_CARD_TYPE_PLAYER_GK { TRAINING_SLOTS } else { 0 };
    let own = card.list_training_cards.take().unwrap_or_default();
    card.list_training_cards = Some((0..TRAINING_SLOTS).map(|i| own.get(i).copied().unwrap_or(0) + coach[offset + i]).collect());
}

impl Hut {
    /// Reads the club's coach again: after a sign-in load or a squad change.
    pub async fn refresh_coach(&self, user: i64) -> R<()> {
        let rows = self.db.rows("SELECT c.amount::int FROM hut_squad_info s \
            JOIN hut_cards h ON h.card_id = s.manager AND h.user_id = s.user_id \
            JOIN fcc_headcoachcards c ON c.carddbid = h.db_id WHERE s.user_id = $1::bigint AND s.active LIMIT 1", args![user]).await?;
        let amount = rows.first().and_then(|r| r.get::<_, Option<i32>>(0)).unwrap_or(0);
        self.coaches.lock().unwrap().insert(user, decode(amount));
        Ok(())
    }

    /// A card's own training, as stored (without its coach's).
    pub async fn training(&self, card_id: i64, user: i64) -> R<Vec<i32>> {
        let rows = self.db.rows("SELECT list_training_cards FROM hut_cards WHERE card_id = $1::bigint AND user_id = $2::bigint",
            args![card_id, user]).await?;
        Ok(rows.first().and_then(|r| r.get::<_, Option<Vec<i32>>>(0)).unwrap_or_default())
    }

    /// Only the owner's card, and not one up for trade.
    pub async fn set_training(&self, card_id: i64, user: i64, training: &[i32]) -> R<()> {
        self.db.exec("UPDATE hut_cards SET list_training_cards = $3::int[] WHERE card_id = $1::bigint AND user_id = $2::bigint \
            AND state_id <> 4", args![card_id, user, arr(training)]).await?;
        Ok(())
    }

    /// The club's cards that played a game lose their training.
    pub async fn clear_training(&self, user: i64, cards: &[i64]) -> R<()> {
        if cards.is_empty() {
            return Ok(());
        }
        self.db.exec("UPDATE hut_cards SET list_training_cards = '{}' WHERE user_id = $1::bigint AND card_id = ANY($2::bigint[]) \
            AND cardinality(list_training_cards) > 0", args![user, arr(cards)]).await?;
        Ok(())
    }
}

