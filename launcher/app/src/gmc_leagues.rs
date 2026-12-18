//! GM Connected leagues this account is the commissioner of (/api/gmc/leagues), to delete one; the server also
//! deletes one nobody advanced for its `unused_days` (online/matchserver/gmconnected.py drop_unused).

use serde::Serialize;

const DAY: f64 = 86400.0;

#[derive(Serialize, Clone, Default, PartialEq, Debug)]
pub struct GmcLeague {
    pub id: i64,
    pub name: String,
    /// Members, last advance and when it goes unused.
    pub detail: String,
}

/// The rows the Rosters card lists for the server's answer, at `now` (Unix seconds).
pub fn leagues(body: &serde_json::Value, now: f64) -> Vec<GmcLeague> {
    let unused = body.get("unused_days").and_then(|v| v.as_i64()).unwrap_or(90);
    let Some(list) = body.get("leagues").and_then(|v| v.as_array()) else { return Vec::new() };
    list.iter()
        .filter_map(|l| {
            let id = l.get("id")?.as_i64()?;
            let num = |k: &str| l.get(k).and_then(|v| v.as_f64()).unwrap_or(now);
            let members = l.get("members").and_then(|v| v.as_i64()).unwrap_or(1);
            let ago = ((now - num("advanced")) / DAY).floor().max(0.0) as i64;
            let left = ((num("deletes_at") - now) / DAY).ceil().max(0.0) as i64;
            let last = match ago {
                0 => "advanced today".to_string(),
                1 => "advanced yesterday".to_string(),
                n => format!("last advanced {n} days ago"),
            };
            let name = l.get("name").and_then(|v| v.as_str()).filter(|n| !n.is_empty()).unwrap_or("League");
            Some(GmcLeague {
                id,
                name: name.to_string(),
                detail: format!(
                    "{members} {} · {last} · deleted in {left} {} unless it advances (after {unused} days unused)",
                    if members == 1 { "member" } else { "members" },
                    if left == 1 { "day" } else { "days" }
                ),
            })
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lists_each_league_with_when_it_goes() {
        let now = 1_000_000_000.0;
        let body = serde_json::json!({"unused_days": 90, "leagues": [
            {"id": 4, "name": "Fantasy", "members": 3, "advanced": now - 10.0 * DAY, "deletes_at": now + 80.0 * DAY},
            {"id": 9, "name": "", "members": 1, "advanced": now - 100.0, "deletes_at": now + 0.5 * DAY},
            {"name": "no id"}]});
        let rows = leagues(&body, now);
        assert_eq!(rows.len(), 2);
        assert_eq!((rows[0].id, rows[0].name.as_str()), (4, "Fantasy"));
        assert!(rows[0].detail.starts_with("3 members · last advanced 10 days ago · deleted in 80 days"));
        assert_eq!(rows[1].name, "League");
        assert!(rows[1].detail.contains("1 member · advanced today · deleted in 1 day "));
        assert!(leagues(&serde_json::json!({}), now).is_empty());
    }
}
