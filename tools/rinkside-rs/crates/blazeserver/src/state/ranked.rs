//! A ranked game's name labels (C# `RankedPlayerDisplay`): the match server's rank and rating for
//! a player, shown as player attributes beside the gamertag. Presentation only: the name itself
//! never changes, and a client cannot set these attributes.

use std::time::Duration;

use serde_json::Value as Json;

use crate::config::Config;
use crate::links::matchserver::urlencode;
use crate::state::games::set_attr;

const LABEL: &str = "RS_displayName";
const COLOR: &str = "RS_nameColor";
const GLOW: &str = "RS_nameGlow";

pub struct Display {
    label: String,
    color: Option<i64>,
    glow: Option<i64>,
}

impl Display {
    pub fn apply(&self, attrs: &mut Vec<(String, String)>) {
        set_attr(attrs, LABEL, self.label.clone());
        if let Some(c) = self.color {
            set_attr(attrs, COLOR, c.to_string());
        }
        if let Some(g) = self.glow {
            set_attr(attrs, GLOW, g.to_string());
        }
    }
}

/// Team and ready updates replace a player's attributes: the server's labels stay, a client's go.
pub fn preserve(current: &[(String, String)], incoming: Vec<(String, String)>) -> Vec<(String, String)> {
    let mut out = crate::state::games::sorted(Some(incoming)).unwrap_or_default();
    out.retain(|(k, _)| ![LABEL, COLOR, GLOW].contains(&k.as_str()));
    for (k, v) in current.iter().filter(|(k, _)| [LABEL, COLOR, GLOW].contains(&k.as_str())) {
        set_attr(&mut out, k, v.clone());
    }
    out
}

fn rgb(tag: &Json, key: &str) -> Option<i64> {
    tag.get(key)?.as_i64().filter(|v| (0..=0xFF_FFFF).contains(v))
}

/// `GET /api/players/<name>` (2 s); None when the match server has no rating for the name.
pub async fn fetch(cfg: &Config, name: &str) -> Option<Display> {
    if cfg.match_server_url.trim().is_empty() || name.is_empty() {
        return None;
    }
    let url = format!("{}/api/players/{}", cfg.match_server_url.trim_end_matches('/'), urlencode(name));
    let body: Json = tokio::task::spawn_blocking(move || ureq::get(&url).timeout(Duration::from_secs(2)).call().ok()?.into_json().ok())
        .await.ok()??;
    if !body["username"].as_str().is_some_and(|u| u.eq_ignore_ascii_case(name)) {
        return None;
    }
    let elo = body["rating"].as_i64().filter(|r| i32::try_from(*r).is_ok())?;
    let color = body.get("tag").filter(|t| t.is_object()).and_then(|t| rgb(t, "color"));
    let glow = color.and(body.get("tag").and_then(|t| rgb(t, "glow")));
    let rank = body["rank"].as_str().map(str::to_uppercase).unwrap_or_default();
    let mut label = if !rank.is_empty() && rank != "UNRANKED" { format!("{name} [{rank} {elo}]") } else { format!("{name} [ELO: {elo}]") };
    let p = &body["placement"];
    if let (Some(played), Some(required)) = (p["played"].as_i64(), p["required"].as_i64()) {
        if played >= 0 && required > 0 && played < required {
            label = format!("{name} [PLACEMENT {played}/{required}]");
        }
    }
    Some(Display { label, color, glow })
}
