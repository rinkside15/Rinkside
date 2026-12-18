//! gmc_custom.py: commissioners' own rosters (the launcher's Rosters card uploads a roster save).
//!
//! A player's custom roster is kept as a league template of its own (`roster::overlay` of the
//! official one) in gmc_custom_rosters (persona, name, uploaded, summary, template: gzip JSON).
//! While he has one, the leagues he creates start from it and his Team Select shows its teams.
//! One per player: a new upload replaces it; leagues already made keep their players either way.

use super::json::{self, Fail, J, R};
use super::roster::{self, Refused};
use super::GmConnected;
use rusqlite::OptionalExtension;
use serde_json::Value;
use std::io::{Read, Write};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// The parsed custom template is dropped when unused this long (tens of MB parsed: one at a time).
const IDLE: Duration = Duration::from_secs(600);
const MAX_NAME: usize = 64;

/// The parsed custom template of the player who last asked (Team Select asks for each team in turn):
/// (persona, its upload time, the template, when last used).
#[derive(Default)]
pub struct Cache(Mutex<Option<(i64, f64, Arc<J>, Instant)>>);

impl Cache {
    fn clear(&self) {
        *self.0.lock().unwrap_or_else(|e| e.into_inner()) = None;
    }

    pub fn drop_if_idle(&self) {
        let mut slot = self.0.lock().unwrap_or_else(|e| e.into_inner());
        if slot.as_ref().is_some_and(|c| c.3.elapsed() >= IDLE) {
            *slot = None;
            drop(slot);
            super::release_memory();
        }
    }
}

impl GmConnected {
    /// `CustomRosters.upload`: makes `raw` (a roster save) the player's custom roster; its info.
    pub fn custom_upload(&self, persona: i64, name: &str, raw: &[u8]) -> Result<Value, Refused> {
        let official = self.template()?;
        let tables = roster::read_roster(raw, &roster::meta_path())?;
        let (tpl, s) = roster::overlay(&official, &tables)?;
        drop((tables, official));
        let text = json::dumps(&tpl, json::ANSWER);
        drop(tpl);
        let mut gz = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::new(6));
        gz.write_all(text.as_bytes()).and_then(|_| gz.flush()).map_err(|e| Fail(format!("gzip: {e}")))?;
        drop(text);
        let blob = gz.finish().map_err(|e| Fail(format!("gzip: {e}")))?;
        let name = crate::py::cut(crate::py::strip(name), MAX_NAME);
        let name = if name.is_empty() { "Custom roster" } else { name };
        let summary = format!(r#"{{"players": {}, "added": {}, "released": {}}}"#, s.players, s.added, s.released);
        self.store.tx(|db| {
            db.exec("INSERT OR REPLACE INTO gmc_custom_rosters VALUES (?, ?, ?, ?, ?)",
                rusqlite::params![persona, name, crate::py::now(), summary, blob])?;
            Ok(())
        })?;
        self.custom.clear();
        Ok(self.custom_info(persona)?.unwrap_or(Value::Null))
    }

    /// `CustomRosters.info`: {"players", "added", "released", "name", "uploaded"}, or None.
    pub fn custom_info(&self, persona: i64) -> R<Option<Value>> {
        let row: Option<(String, f64, String)> = {
            let reader = self.store.reader.lock().unwrap_or_else(|e| e.into_inner());
            reader.query_row("SELECT name, uploaded, summary FROM gmc_custom_rosters WHERE persona = ?", [persona],
                |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?))).optional()?
        };
        let Some((name, uploaded, summary)) = row else { return Ok(None) };
        let Ok(Value::Object(mut info)) = crate::pyjson::loads(summary.as_bytes()) else { return json::fail("TypeError: summary") };
        info.insert("name".into(), Value::String(name));
        info.insert("uploaded".into(), serde_json::Number::from_f64(uploaded).map_or(Value::Null, Value::Number));
        Ok(Some(Value::Object(info)))
    }

    /// `CustomRosters.remove`
    pub fn custom_remove(&self, persona: i64) -> R<()> {
        self.store.tx(|db| {
            db.exec("DELETE FROM gmc_custom_rosters WHERE persona = ?", [persona])?;
            Ok(())
        })?;
        self.custom.clear();
        Ok(())
    }

    /// `CustomRosters.template`: the player's custom template, parsed (None without one).
    pub(super) fn custom_template(&self, persona: i64) -> R<Option<Arc<J>>> {
        let one = |sql: &str| -> R<Option<rusqlite::types::Value>> {
            let reader = self.store.reader.lock().unwrap_or_else(|e| e.into_inner());
            Ok(reader.query_row(sql, [persona], |r| r.get(0)).optional()?)
        };
        let Some(uploaded) = one("SELECT uploaded FROM gmc_custom_rosters WHERE persona = ?")? else { return Ok(None) };
        let uploaded = match uploaded {
            rusqlite::types::Value::Real(f) => f,
            rusqlite::types::Value::Integer(i) => i as f64,
            _ => f64::NAN,
        };
        let mut slot = self.custom.0.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(c) = slot.as_mut().filter(|c| c.0 == persona && c.1 == uploaded) {
            c.3 = Instant::now();
            return Ok(Some(c.2.clone()));
        }
        let Some(rusqlite::types::Value::Blob(blob)) = one("SELECT template FROM gmc_custom_rosters WHERE persona = ?")? else {
            return Ok(None);
        };
        let mut raw = Vec::new();
        flate2::read::MultiGzDecoder::new(&blob[..]).read_to_end(&mut raw).map_err(|e| Fail(format!("gzip: {e}")))?;
        drop(blob);
        let mut tpl = json::loads(&raw).map_err(|_| Fail("custom template: not JSON".into()))?;
        drop(raw);
        super::prepare(&mut tpl)?;
        let tpl = Arc::new(tpl);
        *slot = Some((persona, uploaded, tpl.clone(), Instant::now()));
        Ok(Some(tpl))
    }

    /// `template_for`: the template a player's new league starts from (his custom roster's, else the official one).
    pub(super) fn template_for(&self, persona: i64) -> R<Arc<J>> {
        match self.custom_template(persona)? {
            Some(t) => Ok(t),
            None => self.template(),
        }
    }
}
