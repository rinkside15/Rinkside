//! Opening a pack (C# HutPackFactory): its cards rolled from the static tables as packs.yml says,
//! then its price and its cards in one transaction, so a failure part way takes nothing and gives
//! nothing.

use blaze_proto::types::{CardData, CardSubType, DeckType};

use super::config::{Filters, Pack, Randomized};
use super::store::Version;
use super::{other, Hut, R};

/// A card type's table and, where the table does not say it, its sub type.
fn table(card_type: &str) -> Option<(&'static str, Option<CardSubType>)> {
    Some(match card_type {
        "Badge" => ("fcc_badges", Some(CardSubType::CARDHOUSE_CARD_TYPE_CUSTOM_BADGE)),
        "Contract" => ("fcc_contractcards", Some(CardSubType::CARDHOUSE_CARD_TYPE_CONTRACT_PLAYER)),
        "Kit" => ("fcc_kitcards", None),
        "Player" => ("fcc_playercards", None),
        "Stadium" => ("fcc_stadium", Some(CardSubType::CARDHOUSE_CARD_TYPE_CUSTOM_STADIUM)),
        "Training" => ("fcc_trainingcards", None),
        "Coach" => ("fcc_headcoachcards", Some(CardSubType::CARDHOUSE_CARD_TYPE_STAFF_HEADCOACH)),
        "Healing" => ("fcc_healingcards", None),
        _ => return None,
    })
}

/// A pack may hold the same consumable twice, nothing else.
fn can_repeat(card_type: &str) -> bool {
    matches!(card_type, "Contract" | "Healing" | "Training")
}

/// The roll's query: the table is from the fixed list above and every value is a number or a
/// boolean from packs.yml, so the text holds nothing from a client.
fn query(table: &str, f: Option<&Filters>) -> String {
    let mut c: Vec<String> = Vec::new();
    if let Some(f) = f {
        for (col, r) in [("rating", f.rating), ("zrating", f.z_rating), ("zcat", f.zcat)] {
            if let Some(r) = r {
                c.push(format!("{col} >= {} AND {col} <= {}", r.start, r.end));
            }
        }
        for (col, v) in [("rare", f.rare), ("zvictory", f.z_victory), ("zlegendary", f.z_legendary), ("preferredposition", f.preferred_position)] {
            if let Some(v) = v {
                c.push(format!("{col} = {v}"));
            }
        }
        for (col, v) in [("isaway", f.is_away), ("alternative", f.alternative)] {
            if let Some(v) = v {
                c.push(format!("{col} = {v}"));
            }
        }
    }
    if table == "fcc_playercards" {
        c.push(format!("legacy = {}", if f.and_then(|f| f.legacy) == Some(true) { 1 } else { 0 }));
    }
    let w = if c.is_empty() { String::new() } else { format!("WHERE {}", c.join(" AND ")) };
    format!("SELECT carddbid::bigint FROM {table} {w} ORDER BY RANDOM() LIMIT 1")
}

fn random_unit() -> f64 {
    let mut b = [0u8; 8];
    getrandom::fill(&mut b).expect("system random");
    (u64::from_le_bytes(b) >> 11) as f64 / (1u64 << 53) as f64
}

fn pick(pool: &Randomized) -> R<usize> {
    let mut roll = (random_unit() * pool.weights.iter().map(|w| w.1 as f64).sum::<f64>()) as f32;
    for (i, item) in pool.items.iter().enumerate() {
        let Some(w) = pool.weights.iter().find(|w| w.0 == item.category) else {
            return other(format!("packs.yml: no weight for category {:?}", item.category));
        };
        roll -= w.1;
        if roll < 0.0 {
            return Ok(i);
        }
    }
    if pool.items.is_empty() {
        return other("packs.yml: a randomized pool with no items");
    }
    Ok(pool.items.len() - 1)
}

/// Tries before a roll gives up (C# loops for good when a table runs out of cards to pick).
const MAX_TRIES: usize = 1000;

impl Hut {
    async fn roll_card(&self, card_type: &str, filters: Option<&Filters>, rolled: &[CardData]) -> R<CardData> {
        let Some((table, sub_type)) = table(card_type) else { return other(format!("Card type: {card_type} not mapped to a table")) };
        let sql = query(table, filters);
        let mut db_id = None;
        for _ in 0..MAX_TRIES {
            let r = self.db.rows(&sql, &[]).await?;
            let Some(id) = r.first().and_then(|r| r.get::<_, Option<i64>>(0)) else { return other("Roll returned 0 available matches") };
            let id = id as u32;
            if can_repeat(card_type) || !rolled.iter().any(|c| c.card_db_id == id) {
                db_id = Some(id);
                break;
            }
        }
        let Some(db_id) = db_id else { return other(format!("{card_type}: no card left that the pack lacks")) };
        match (card_type, sub_type) {
            ("Player", _) => self.build_player_card(db_id).await,
            (_, Some(t)) => self.build_non_player_card(db_id, t, 0).await,
            ("Healing", _) => {
                let t = self.healing_card(db_id).await?.0;
                self.build_non_player_card(db_id, CardSubType(t as i16), 0).await
            }
            ("Training", _) => {
                let t = self.training_card(db_id).await?.sub_type;
                self.build_non_player_card(db_id, CardSubType(t as i16), 0).await
            }
            ("Kit", _) => {
                let away = self.kit_is_away(db_id).await?;
                self.build_non_player_card(db_id, CardSubType::CARDHOUSE_CARD_TYPE_CUSTOM_KIT, away as u8).await
            }
            _ => other(format!("Card type {card_type}")),
        }
    }

    async fn roll_pack(&self, pack: &Pack) -> R<Vec<CardData>> {
        let mut cards = Vec::new();
        for spec in &pack.loot.guaranteed {
            for _ in 0..spec.count {
                let c = self.roll_card(&spec.card_type, spec.filters.as_ref(), &cards).await?;
                cards.push(c);
            }
        }
        let mut counts: Vec<(String, i64)> = Vec::new();
        for pool in &pack.loot.randomized {
            for _ in 0..pool.count {
                let mut item = None;
                for _ in 0..MAX_TRIES {
                    let i = &pool.items[pick(pool)?];
                    let limit = pack.loot.limits.iter().find(|l| l.0 == i.card_type).map(|l| l.1);
                    let n = counts.iter().find(|c| c.0 == i.card_type).map(|c| c.1).unwrap_or(0);
                    if limit.is_none_or(|l| n < l) {
                        item = Some(i);
                        break;
                    }
                }
                let Some(item) = item else { return other("packs.yml: every item of a pool is over its limit") };
                let c = self.roll_card(&item.card_type, item.filters.as_ref(), &cards).await?;
                match counts.iter_mut().find(|c| c.0 == item.card_type) {
                    Some(c) => c.1 += 1,
                    None => counts.push((item.card_type.clone(), 1)),
                }
                cards.push(c);
            }
        }
        // Fisher-Yates.
        for i in (1..cards.len()).rev() {
            cards.swap(i, super::random_in(0, i as u32 + 1) as usize);
        }
        Ok(cards)
    }

    /// The pack's cards, saved as the club's; None when the club cannot pay for it.
    pub async fn open_pack(&self, pack: &Pack, user: i64) -> R<Option<Vec<CardData>>> {
        let cost = if self.eco.sandbox() { 0 } else { pack.coin_cost as i32 };
        if cost > 0 && self.general_info(user).await?.is_some_and(|g| g.credits < cost) {
            return Ok(None);
        }
        let rolled = self.roll_pack(pack).await?;
        let mut c = self.db.checkout().await?;
        let tx = c.transaction().await?;
        if cost > 0 && !self.add_pucks(&tx, user, -cost).await? {
            return Ok(None); // rolled back as it drops
        }
        let mut cards = Vec::with_capacity(rolled.len());
        for card in rolled {
            cards.push(self.save_card(&tx, card, user, Some(DeckType::CARDHOUSE_DECK_UNASSIGNED)).await?);
        }
        tx.commit().await?;
        drop(c);
        // The new cards are in the club's unassigned items: the game reloads them on this.
        self.increment_version(user, Version::Unassigned).await?;
        if cost > 0 {
            self.increment_version(user, Version::General).await?;
        }
        Ok(Some(cards))
    }
}
