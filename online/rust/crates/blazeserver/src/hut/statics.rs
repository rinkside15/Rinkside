//! The static card tables (`fcc_*`) in memory: each pack filter's candidate cards and the rows a new
//! card is built from, so opening a pack asks PostgreSQL nothing until it saves the cards.
//!
//! Those tables change only when a server loads a new card set (schema.rs `load_one`, C#'s
//! LoadStaticTables); that is at start-up, but the other blue/green slot's start-up replaces them
//! under this one while it runs. Each load writes its file's SHA-256 to hut_static_files in the
//! same transaction, so `Hut::statics` compares those against the copy's and reloads on any change.

use std::collections::HashMap;
use std::sync::Arc;

use blaze_proto::types::CardSubType;

use super::config::Pack;
use super::store::Training;
use super::{other, Hut, HutError, R};
use crate::db::{Db, Q};

const STAMP: &str = "SELECT COALESCE(string_agg(file || ':' || COALESCE(sha, ''), ',' ORDER BY file), '') FROM hut_static_files";

pub struct Statics {
    stamp: String,
    /// Each roll query's carddbid of every row it matches (one entry a row, as ORDER BY RANDOM()
    /// weighs them), or the query's error.
    rolls: HashMap<String, Result<Vec<Option<i64>>, String>>,
    /// fcc_playercards: rating, attribute1..8, formationid, injuryduration, injury,
    /// preferredposition, rare, fieldpos, teamid (NULL as 0).
    players: HashMap<u32, [i32; 16]>,
    /// teamid of fcc_badges, else of fcc_kitcards.
    teams: HashMap<u32, i32>,
    training: HashMap<u32, Training>,
    contracts: HashMap<u32, i32>,
    healing: HashMap<u32, (i32, i32)>,
    kits_away: HashMap<u32, bool>,
}

/// Each row's first column as a card db id and the rest as ints, NULL as 0; the first row of an id wins.
async fn by_id<const N: usize>(db: &Db, sql: &str) -> Result<HashMap<u32, [i32; N]>, tokio_postgres::Error> {
    let mut m = HashMap::new();
    for r in db.rows(sql, &[]).await? {
        let Some(id) = r.get::<_, Option<i32>>(0) else { continue };
        let mut v = [0; N];
        for (i, x) in v.iter_mut().enumerate() {
            *x = r.get::<_, Option<i32>>(i + 1).unwrap_or(0);
        }
        m.entry(id as u32).or_insert(v);
    }
    Ok(m)
}

impl Statics {
    pub async fn load(db: &Db, packs: &[Pack]) -> Result<Statics, tokio_postgres::Error> {
        let stamp: String = db.rows(STAMP, &[]).await?[0].get(0);
        let mut rolls = HashMap::new();
        // Collected before the first await: the iterator's closures are not Send across one.
        let queries: Vec<String> = packs.iter()
            .flat_map(|p| p.loot.guaranteed.iter().chain(p.loot.randomized.iter().flat_map(|r| &r.items)))
            .filter_map(|s| super::packs::roll_query(&s.card_type, s.filters.as_ref())).collect();
        for sql in queries {
            if rolls.contains_key(&sql) {
                continue;
            }
            let ids = db.rows(&sql, &[]).await.map(|r| r.iter().map(|r| r.get::<_, Option<i64>>(0)).collect())
                .map_err(|e| format!("database: {}", crate::db::describe(&e)));
            rolls.insert(sql, ids);
        }
        let players = by_id::<16>(db, "SELECT carddbid::int, rating::int, attribute1::int, attribute2::int, attribute3::int, \
            attribute4::int, attribute5::int, attribute6::int, attribute7::int, attribute8::int, formationid::int, injuryduration::int, \
            injury::int, preferredposition::int, rare::int, fieldpos::int, teamid::int FROM fcc_playercards").await?;
        let mut teams: HashMap<u32, i32> = by_id::<1>(db, "SELECT carddbid::int, teamid::int FROM fcc_badges").await?
            .into_iter().map(|(k, v)| (k, v[0])).collect();
        for (k, v) in by_id::<1>(db, "SELECT carddbid::int, teamid::int FROM fcc_kitcards").await? {
            teams.entry(k).or_insert(v[0]);
        }
        let training = by_id::<4>(db, "SELECT carddbid::int, cardsubtype::int, amount::int, indexedconsumableid::int, attributeslot::int \
            FROM fcc_trainingcards").await?.into_iter()
            .map(|(k, v)| (k, Training { sub_type: v[0], amount: v[1], indexed_consumable_id: v[2], attribute_slot: v[3] })).collect();
        let contracts = by_id::<1>(db, "SELECT carddbid::int, value::int FROM fcc_contractcards").await?
            .into_iter().map(|(k, v)| (k, v[0])).collect();
        let healing = by_id::<2>(db, "SELECT carddbid::int, cardsubtype::int, amount::int FROM fcc_healingcards").await?
            .into_iter().map(|(k, v)| (k, (v[0], v[1]))).collect();
        let kits_away = by_id::<1>(db, "SELECT carddbid::int, CASE WHEN isaway THEN 1 ELSE 0 END FROM fcc_kitcards").await?
            .into_iter().map(|(k, v)| (k, v[0] != 0)).collect();
        Ok(Statics { stamp, rolls, players, teams, training, contracts, healing, kits_away })
    }

    /// A row the roll query matches, each as likely; None for a NULL carddbid.
    pub fn roll(&self, sql: &str) -> R<Option<i64>> {
        let ids = match self.rolls.get(sql) {
            Some(Ok(ids)) => ids,
            Some(Err(e)) => return other(e.clone()),
            None => return other(format!("no roll query {sql}")),
        };
        if ids.is_empty() {
            return other("Roll returned 0 available matches");
        }
        let mut b = [0u8; 8];
        getrandom::fill(&mut b).expect("system random");
        // A u64 over at most a few thousand rows: the modulo's bias is under 1e-15.
        Ok(ids[(u64::from_le_bytes(b) % ids.len() as u64) as usize])
    }

    pub fn player(&self, db_id: u32) -> R<&[i32; 16]> {
        self.players.get(&db_id).ok_or_else(|| HutError::Other(format!("No player card {db_id}")))
    }

    pub fn team_id(&self, db_id: u32) -> i32 {
        self.teams.get(&db_id).copied().unwrap_or(0)
    }

    pub fn training(&self, db_id: u32) -> R<&Training> {
        self.training.get(&db_id).ok_or_else(|| HutError::Other(format!("no training card {db_id}")))
    }

    pub fn contract_value(&self, db_id: u32) -> R<i32> {
        self.contracts.get(&db_id).copied().ok_or_else(|| HutError::Other(format!("no contract card {db_id}")))
    }

    /// (sub type, amount)
    pub fn healing(&self, db_id: u32) -> R<(i32, i32)> {
        self.healing.get(&db_id).copied().ok_or_else(|| HutError::Other(format!("no healing card {db_id}")))
    }

    pub fn kit_is_away(&self, db_id: u32) -> R<bool> {
        self.kits_away.get(&db_id).copied().ok_or_else(|| HutError::Other(format!("no kit card {db_id}")))
    }

    /// A consumable shows its amount in every attribute slot.
    pub fn consumable_attributes(&self, db_id: u32, t: CardSubType) -> R<Vec<u8>> {
        let amount = if t == CardSubType::CARDHOUSE_CARD_TYPE_CONTRACT_PLAYER || t == CardSubType::CARDHOUSE_CARD_TYPE_CONTRACT_STAFF {
            self.contract_value(db_id)?
        } else if super::training_types().contains(&t) {
            self.training(db_id)?.amount
        } else if super::HEALING_TYPES.contains(&t) {
            self.healing(db_id)?.1
        } else {
            return Ok(vec![]);
        };
        Ok(vec![amount.clamp(0, 255) as u8; 8])
    }
}

impl Hut {
    /// The tables as they are now: one query of hut_static_files, and a reload when another server
    /// loaded a new card set since.
    pub async fn statics(&self) -> R<Arc<Statics>> {
        self.statics_on(self.db.as_ref()).await
    }

    /// The same, hut_static_files read on `c` (a pack's own transaction).
    pub async fn statics_on(&self, c: &impl Q) -> R<Arc<Statics>> {
        let stamp: String = c.rows(STAMP, &[]).await?[0].get(0);
        let mut s = self.statics.lock().await;
        if s.stamp != stamp {
            *s = Arc::new(Statics::load(&self.db, &self.files.packs).await?);
        }
        Ok(s.clone())
    }
}
