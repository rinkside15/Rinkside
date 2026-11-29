//! The kick rules (documentation/servers/zamboni.md, "Kick and lag rules"): keepalives and the
//! stall kick (always on), the load deadline, the lag and dropout kick and the sync vote (both
//! off with NHL_DEDICATED_LAGKICK=0; =vote leaves only the vote).

use super::{lag_kick, only_sync_vote, Dedicated, KEEPALIVE_MS, LOAD_LIMIT_MS};
use crate::log::Level;

const STALL_KICK_MS: i64 = 5000;
// Before the match a game can go quiet for a while (loading blocks some copies for seconds).
const STALL_KICK_LOADING_MS: i64 = 30000;
const LOAD_DEADLINE_MS: i64 = 60000;
const LAG_KICK_GRACE_MS: i64 = 30000;
const JOIN_SETTLE_MS: i64 = 5000;
const LAG_KICK_UNACKED_MS: i64 = 1000;
const LAG_RECOVERED_UNACKED_MS: i64 = 500;
const LAG_KICK_SUSTAIN_MS: i64 = 10000;
const LAG_KICK_SILENCE_MS: i64 = 5000;
const HICCUP_LOG_MS: i64 = 300;
const DROPOUT_MS: i64 = 1500;
const DROPOUT_WINDOW_MS: i64 = 90000;
const DROPOUT_KICK_COUNT: usize = 4;

impl Dedicated {
    pub(super) fn keepalive_connections(&mut self) {
        let now = self.clock.ms();
        for i in 0..self.players.len() {
            let Some(p) = self.players[i].as_mut() else { continue };
            p.conn.retransmit_overdue();
            if now - p.conn.last_any_send_ms > KEEPALIVE_MS {
                p.conn.send_sync_ping();
            }
            let silence = now - p.conn.last_receive_ms;
            let limit = if self.match_started_ms < 0 { STALL_KICK_LOADING_MS } else { STALL_KICK_MS };
            if silence >= limit {
                let (slot, name) = (p.slot, p.to_string());
                self.event("kick", Some(slot), Some(&format!("stalled (silent {silence} ms)")), None);
                self.remove_player(i, Some("stalled"));
                crate::log!(Level::Info, "Player {name} stalled. Kicking from server.");
            }
        }
    }

    /// Before the match: drop the games still loading past the deadline, and start once the
    /// games left have all loaded.
    pub(super) fn check_loading(&mut self) {
        if lag_kick() && self.first_ready_ms >= 0 && self.clock.ms() - self.first_ready_ms >= LOAD_DEADLINE_MS {
            for i in 0..self.players.len() {
                if self.players[i].as_ref().is_some_and(|p| !p.ready) {
                    self.kick(i, &format!("still loading {LOAD_DEADLINE_MS} ms after the first game loaded"));
                }
            }
        }
        self.start_if_all_ready();
    }

    pub(super) fn check_lagging_players(&mut self) {
        if !lag_kick() || only_sync_vote() || self.match_started_ms < 0 {
            return;
        }
        let now = self.clock.ms();
        for i in 0..self.players.len() {
            let Some(p) = self.players[i].as_mut() else { continue };
            let start = self.match_started_ms.max(p.joined_ms);
            if p.in_match_since_ms < 0 {
                if p.conn.highest_acked >= p.match_start_seq {
                    p.in_match_since_ms = now;
                    if now - start > JOIN_SETTLE_MS {
                        crate::log!(Level::Info, "Player {p} reached the match {} ms after it started", now - start);
                    }
                } else if now - start >= LOAD_LIMIT_MS {
                    self.kick(i, &format!("still not in the match {} ms after it started", now - start));
                    continue;
                }
            }
            let p = self.players[i].as_mut().unwrap();
            if p.in_match_since_ms < 0 || now - start < LAG_KICK_GRACE_MS || now - p.in_match_since_ms < JOIN_SETTLE_MS {
                p.lag_since_ms = -1;
                continue;
            }
            let silence = now - p.conn.last_receive_ms;
            let unacked = p.conn.oldest_unacked_age_ms();
            if silence < HICCUP_LOG_MS {
                if p.silence_logged {
                    crate::log!(Level::Info, "Player {p} is back after {} ms of silence", p.longest_silence_ms);
                }
                p.silence_logged = false;
                p.dropout_counted = false;
                p.longest_silence_ms = 0;
            } else {
                p.longest_silence_ms = p.longest_silence_ms.max(silence);
                p.silence_logged = true;
                if silence >= DROPOUT_MS && !p.dropout_counted {
                    p.dropout_counted = true;
                    p.dropouts_ms.retain(|t| now - t <= DROPOUT_WINDOW_MS);
                    p.dropouts_ms.push(now);
                    crate::log!(Level::Info, "Player {p} dropped out ({} in {} s)", p.dropouts_ms.len(), DROPOUT_WINDOW_MS / 1000);
                    if p.dropouts_ms.len() >= DROPOUT_KICK_COUNT {
                        let why = format!("{} dropouts in {} s (silent {silence} ms)", p.dropouts_ms.len(), DROPOUT_WINDOW_MS / 1000);
                        self.kick(i, &why);
                        continue;
                    }
                }
            }
            let lagging = unacked >= if p.lag_since_ms >= 0 { LAG_RECOVERED_UNACKED_MS } else { LAG_KICK_UNACKED_MS };
            if !lagging && silence < LAG_KICK_SILENCE_MS {
                if p.lag_since_ms >= 0 {
                    crate::log!(Level::Info, "Player {p} recovered after {} ms of lag", now - p.lag_since_ms);
                }
                p.lag_since_ms = -1;
                continue;
            }
            if p.lag_since_ms < 0 {
                p.lag_since_ms = now;
                crate::log!(Level::Info, "Player {p} is lagging: unacked {unacked} ms, silent {silence} ms");
            }
            if silence >= LAG_KICK_SILENCE_MS || now - p.lag_since_ms >= LAG_KICK_SUSTAIN_MS {
                let why = format!("lagging for {} ms (unacked {unacked} ms, silent {silence} ms)", now - p.lag_since_ms);
                self.kick(i, &why);
            }
        }
    }

    /// A player whose game stays out of step with everyone else's is dropped.
    pub(super) fn check_sync_vote(&mut self) {
        if !lag_kick() || self.match_started_ms < 0 {
            return;
        }
        let connected: Vec<u8> = self.players.iter().flatten().map(|p| p.slot).collect();
        let names: Vec<(u8, String)> = self.players.iter().flatten().map(|p| (p.slot, p.to_string())).collect();
        let name = |slot: u8| names.iter().find(|n| n.0 == slot).map(|n| n.1.clone()).unwrap_or_else(|| format!("slot {slot}"));
        let mut changes: Vec<(Option<u8>, String)> = vec![];
        let drop = self.sync_vote.judge(&connected, self.clock.ms(), &name, &mut |slot, what| changes.push((slot, what.to_string())));
        for (slot, what) in changes {
            self.event("syncvote", slot, Some(&what), None);
        }
        for (slot, why) in drop {
            if let Some(i) = self.players.iter().position(|p| p.as_ref().is_some_and(|p| p.slot == slot)) {
                self.kick(i, &why);
            }
        }
    }
}
