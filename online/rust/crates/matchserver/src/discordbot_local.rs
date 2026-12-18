//! LocalBotData (matchserver.py): the in-process Discord bot's answers from the match server's
//! own records. Unlike Python's, it has `status()` (the server's /api/status): Python's in-process
//! /status always says "Status unavailable" because LocalBotData has none.

use crate::discordbot::{BotData, R};
use crate::handler::{status_json, App};
use crate::records::PLACEMENT_GAMES;
use serde_json::{json, Value};

pub struct LocalBotData<'a>(pub &'a App);

fn e(e: crate::error::Error) -> String {
    format!("{e:?}")
}

impl BotData for LocalBotData<'_> {
    fn leaderboard(&self, limit: i64) -> R<Value> {
        let players = self.0.records.leaderboard("ranked_versus", limit as i128).map_err(e)?;
        Ok(json!({"players": players, "placement_games": PLACEMENT_GAMES}))
    }

    fn player(&self, name: &str) -> R<Option<Value>> {
        match self.0.records.player(name) {
            Ok(p) => Ok(Some(Value::Object(p))),
            Err(crate::error::Error::Api(..)) => Ok(None),
            Err(x) => Err(e(x)),
        }
    }

    fn name_for_discord(&self, discord_id: &str) -> R<Option<String>> {
        Ok(self.0.accounts.user_for_discord(discord_id).map_err(e)?.map(|(_, name)| name))
    }

    fn lobbies(&self) -> R<Value> {
        let p = &self.0.presence;
        let mut games = p.games();
        games.sort_by_key(|g| g.sort_key());
        let games: Vec<Value> = games
            .iter()
            .map(|g| {
                let mut m = g.to_json(&|n| json!(n));
                let score = if g.playing { p.score_of(&g.players).map(Value::Object) } else { None };
                m.insert("score".into(), score.unwrap_or(Value::Null));
                Value::Object(m)
            })
            .collect();
        let mut queues: Vec<(String, i64)> = p.queues().into_iter().collect();
        queues.sort_by_key(|(_, n)| -n);
        let queues: Vec<Value> = queues.into_iter().map(|(m, n)| json!({"mode": m, "players": n})).collect();
        let players: usize = p.rooms().iter().map(|r| r.members.len()).sum();
        Ok(json!({"games": games, "queues": queues, "players": players}))
    }

    fn status(&self) -> (Option<Value>, i64) {
        let t = std::time::Instant::now();
        let s = status_json(self.0);
        (Some(s), t.elapsed().as_millis() as i64)
    }
}
