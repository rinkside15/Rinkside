//! HUT's own files, as C# reads them (YamlDotNet, property names matched ignoring case, unknown
//! keys ignored): `packs.yml` (the store and what each pack holds), `tournaments.yml` and
//! `hut-config.yml` (getConfig's numbers), from the working folder.

use blaze_proto::types::*;

use crate::config::{parse, Node};

#[derive(Clone, Copy, Default)]
pub struct Range {
    pub start: i64,
    pub end: i64,
}

/// A pack filter (HutPackFactory.BuildQuery): numbers and booleans only.
#[derive(Clone, Default)]
pub struct Filters {
    pub rating: Option<Range>,
    pub z_rating: Option<Range>,
    pub zcat: Option<Range>,
    pub rare: Option<i64>,
    pub z_victory: Option<i64>,
    pub z_legendary: Option<i64>,
    pub is_away: Option<bool>,
    pub alternative: Option<bool>,
    pub preferred_position: Option<i64>,
    pub legacy: Option<bool>,
}

#[derive(Clone)]
pub struct CardSpec {
    pub card_type: String,
    pub count: i64,
    pub category: String,
    pub filters: Option<Filters>,
}

#[derive(Clone, Default)]
pub struct Randomized {
    pub count: i64,
    pub weights: Vec<(String, f32)>,
    pub items: Vec<CardSpec>,
}

#[derive(Clone, Default)]
pub struct Loot {
    pub guaranteed: Vec<CardSpec>,
    pub randomized: Vec<Randomized>,
    pub limits: Vec<(String, i64)>,
}

#[derive(Clone, Default)]
pub struct Pack {
    pub pack_id: i64,
    pub pack_store_id: i64,
    pub coin_cost: i64,
    pub attributes: i64,
    pub availability: i64,
    pub start_date: i64,
    pub end_date: i64,
    pub quantity: i64,
    pub sale_type: i64,
    pub state: i64,
    pub name: String,
    pub description: String,
    pub folder: i64,
    pub category: i64,
    pub art_id: i64,
    pub premium: i64,
    pub loot: Loot,
}

pub struct Folder {
    pub id: i64,
    pub name: String,
    pub description: String,
}

#[derive(Default)]
pub struct Tournament {
    pub info: TournamentInfo,
}

pub struct HutFiles {
    pub folders: Vec<Folder>,
    pub packs: Vec<Pack>,
    pub tournaments: Vec<Tournament>,
    pub values: Vec<i32>,
}

impl Pack {
    /// What the store shows (C# `Pack.StorePackTypeData`), C#'s casts kept.
    pub fn store_data(&self) -> StorePackTypeData {
        StorePackTypeData {
            id: StorePackId(self.pack_store_id as i16),
            coin_cost: self.coin_cost as i32,
            attributes: StorePackAttribute(self.attributes as u8),
            availability: StorePackAvailability(self.availability as u8),
            start_date: self.start_date as u32,
            end_date: self.end_date as u32,
            quantity: self.quantity as i32,
            sale_type: StoreSaleType(self.sale_type as u8),
            state: StorePackState(self.state as u8),
            name: Some(self.name.clone()),
            description: Some(self.description.clone()),
            description_extra: Some(String::new()),
            dimensions: Some(String::new()),
            folder: self.folder as u8,
            category: self.category as u8,
            art_id: self.art_id as u16,
            asset_id: self.art_id as u32,
            pack_id: self.pack_store_id as i16,
            pack_type_id: self.pack_id as i16,
            premium: self.premium as u8,
            // No jumbo version of any pack: the purchase popup offers the coin price alone.
            jumbo_pack_id: -1,
            ..Default::default()
        }
    }
}

fn get<'a>(m: &'a [(String, Node)], key: &str) -> Option<&'a Node> {
    m.iter().find(|(k, _)| k.eq_ignore_ascii_case(key)).map(|(_, v)| v)
}

fn text(n: Option<&Node>) -> Option<&str> {
    match n {
        Some(Node::Scalar(s)) if !s.is_empty() => Some(s),
        _ => None,
    }
}

fn int(m: &[(String, Node)], key: &str, default: i64) -> Result<i64, String> {
    match text(get(m, key)) {
        Some(s) => s.trim().parse().map_err(|_| format!("{key}: {s:?} is not a number")),
        None => Ok(default),
    }
}

fn opt_int(m: &[(String, Node)], key: &str) -> Result<Option<i64>, String> {
    text(get(m, key)).map(|s| s.trim().parse().map_err(|_| format!("{key}: {s:?} is not a number"))).transpose()
}

fn opt_bool(m: &[(String, Node)], key: &str) -> Result<Option<bool>, String> {
    text(get(m, key)).map(|s| match s.to_ascii_lowercase().as_str() {
        "true" => Ok(true),
        "false" => Ok(false),
        _ => Err(format!("{key}: {s:?} is not true or false")),
    }).transpose()
}

fn string(m: &[(String, Node)], key: &str, default: &str) -> String {
    text(get(m, key)).unwrap_or(default).to_string()
}

fn map(n: &Node) -> &[(String, Node)] {
    match n {
        Node::Map(m) => m,
        _ => &[],
    }
}

fn list(n: Option<&Node>) -> &[Node] {
    match n {
        Some(Node::List(l)) => l,
        _ => &[],
    }
}

fn range(m: &[(String, Node)], key: &str) -> Result<Option<Range>, String> {
    get(m, key).filter(|n| matches!(n, Node::Map(_))).map(|n| {
        let r = map(n);
        Ok(Range { start: int(r, "RangeStart", 0)?, end: int(r, "RangeEnd", 0)? })
    }).transpose()
}

fn card_spec(n: &Node) -> Result<CardSpec, String> {
    let m = map(n);
    let filters = match get(m, "Filters") {
        Some(f @ Node::Map(_)) => {
            let f = map(f);
            Some(Filters {
                rating: range(f, "Rating")?,
                z_rating: range(f, "ZRating")?,
                zcat: range(f, "Zcat")?,
                rare: opt_int(f, "Rare")?,
                z_victory: opt_int(f, "ZVictory")?,
                z_legendary: opt_int(f, "ZLegendary")?,
                is_away: opt_bool(f, "IsAway")?,
                alternative: opt_bool(f, "Alternative")?,
                preferred_position: opt_int(f, "PreferredPosition")?,
                legacy: opt_bool(f, "Legacy")?,
            })
        }
        _ => None,
    };
    Ok(CardSpec { card_type: string(m, "CardType", ""), count: int(m, "Count", 1)?, category: string(m, "Category", ""), filters })
}

fn pack(n: &Node) -> Result<Pack, String> {
    let m = map(n);
    let mut p = Pack {
        pack_id: int(m, "PackId", 0)?,
        pack_store_id: int(m, "PackStoreId", 0)?,
        coin_cost: int(m, "CoinCost", 0)?,
        attributes: int(m, "Attributes", 0)?,
        availability: int(m, "Availability", 0)?,
        start_date: int(m, "StartDate", 0)?,
        end_date: int(m, "EndDate", 0)?,
        quantity: int(m, "Quantity", 0)?,
        sale_type: int(m, "SaleType", 0)?,
        state: int(m, "State", 0)?,
        name: string(m, "Name", ""),
        description: string(m, "Description", ""),
        folder: int(m, "Folder", 1)?,
        category: int(m, "Category", 0)?,
        art_id: int(m, "ArtId", 0)?,
        premium: int(m, "Premium", 0)?,
        loot: Loot::default(),
    };
    if let Some(l) = get(m, "Loot") {
        let l = map(l);
        p.loot.guaranteed = list(get(l, "Guaranteed")).iter().map(card_spec).collect::<Result<_, _>>()?;
        for r in list(get(l, "Randomized")) {
            let r = map(r);
            let weights = map(get(r, "Weights").unwrap_or(&Node::Map(vec![]))).iter()
                .map(|(k, v)| match v {
                    Node::Scalar(s) => s.trim().parse::<f32>().map(|w| (k.clone(), w)).map_err(|_| format!("Weights {k}: {s:?}")),
                    _ => Err(format!("Weights {k}: not a number")),
                })
                .collect::<Result<_, _>>()?;
            p.loot.randomized.push(Randomized {
                count: int(r, "Count", 0)?,
                weights,
                items: list(get(r, "Items")).iter().map(card_spec).collect::<Result<_, _>>()?,
            });
        }
        p.loot.limits = map(get(l, "Limits").unwrap_or(&Node::Map(vec![]))).iter()
            .map(|(k, v)| match v {
                Node::Scalar(s) => s.trim().parse::<i64>().map(|n| (k.clone(), n)).map_err(|_| format!("Limits {k}: {s:?}")),
                _ => Err(format!("Limits {k}: not a number")),
            })
            .collect::<Result<_, _>>()?;
    }
    Ok(p)
}

fn tournament(n: &Node) -> Result<Tournament, String> {
    let m = map(n);
    let i = |k: &str| int(m, k, 0);
    Ok(Tournament {
        info: TournamentInfo {
            ai_group: AiGroup(i("AiGroup")? as i32),
            blaze_tournament_id: i("BlazeTournamentId")? as i32,
            difficulty: i("Difficulty")? as i32,
            elg1_type: ElgType(i("Elg1Type")? as i32),
            elg1_data: i("Elg1Data")? as i32,
            elg2_type: ElgType(i("Elg2Type")? as i32),
            elg2_data: i("Elg2Data")? as i32,
            end_time: i("EndTime")? as u32,
            match_lenght: i("MatchLenght")? as i32,
            prize: i("Prize")? as i32,
            reward1: i("Reward1")? as i32,
            reward2: i("Reward2")? as i32,
            reward3: i("Reward3")? as i32,
            reward4: i("Reward4")? as i32,
            salary_cap: i("SalaryCap")? as i32,
            start_time: i("StartTime")? as u32,
            trophy_card_db_id: i("TrophyCardDbId")? as i32,
            tournament_id: i("TournamentId")? as i32,
            r#type: i("Type")? as i32,
            trophies_required_to_enter: i("TrophiesRequiredToEnter")? as i32,
        },
    })
}

/// A missing file is C#'s default (it writes that file; this port does not).
fn read(path: &str) -> Result<Option<Node>, String> {
    match std::fs::read_to_string(path) {
        Ok(t) => parse(&t).map(Some).map_err(|e| format!("{path}: {e}")),
        Err(_) => Ok(None),
    }
}

pub fn load() -> Result<HutFiles, String> {
    let packs = read("packs.yml")?;
    let packs = packs.as_ref().map(map).unwrap_or(&[]);
    let folders = match get(packs, "Folders") {
        Some(Node::List(l)) => l.iter().map(|f| {
            let f = map(f);
            Ok(Folder { id: int(f, "Id", 1)?, name: string(f, "Name", "Packs"), description: string(f, "Description", "") })
        }).collect::<Result<_, String>>()?,
        _ => vec![Folder { id: 1, name: "Packs".into(), description: String::new() }],
    };
    let packs = list(get(packs, "Packs")).iter().map(pack).collect::<Result<_, _>>().map_err(|e| format!("packs.yml: {e}"))?;
    let tournaments = read("tournaments.yml")?;
    let tournaments = list(tournaments.as_ref().and_then(|t| get(map(t), "Tournaments"))).iter().map(tournament)
        .collect::<Result<_, _>>().map_err(|e| format!("tournaments.yml: {e}"))?;
    let values = read("hut-config.yml")?;
    let values = list(values.as_ref().and_then(|v| get(map(v), "Values"))).iter().map(|v| match v {
        Node::Scalar(s) => s.trim().parse::<i32>().map_err(|_| format!("hut-config.yml: {s:?} is not a number")),
        _ => Err("hut-config.yml: Values holds a block".to_string()),
    }).collect::<Result<_, _>>()?;
    Ok(HutFiles { folders, packs, tournaments, values })
}
