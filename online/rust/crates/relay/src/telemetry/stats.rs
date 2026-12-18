//! RelayTelemetry.cs and PlayerStats.cs: a "player" line per player and a "ticks" line every
//! INTERVAL_MS, events as they happen. Slots only: never an address, port or name. Tick thread only.

use super::sink::{self, V};
use crate::json::{round1, round2};

pub const INTERVAL_MS: f64 = 10000.0;
const SILENCE_MS: f64 = 300.0;
const MAX_SAMPLES: usize = 2000;

/// Nearest rank. Sorts the list.
pub fn percentile(v: &mut [f64], p: f64) -> f64 {
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    let rank = (p / 100.0 * v.len() as f64).ceil() as i64;
    v[(rank - 1).clamp(0, v.len() as i64 - 1) as usize]
}

#[derive(Default)]
pub struct PlayerStats {
    rtts: Vec<f64>,
    jitter_sum: f64,
    last_arrival: Option<f64>,
    gap_max: f64,
    silences: i64,
    offsets: Vec<f64>,
    backlog_max: i64,
    empty_ticks: i64,
    folds: i64,
    resend_requests: i64,
    retransmits: i64,
    catch_up: i64,
    endpoint_changes: i64,
}

impl PlayerStats {
    pub fn rtt(&mut self, ms: f64) {
        if !(0.0..=10000.0).contains(&ms) || self.rtts.len() >= MAX_SAMPLES {
            return;
        }
        if let Some(last) = self.rtts.last() {
            self.jitter_sum += (ms - last).abs();
        }
        self.rtts.push(ms);
    }

    pub fn arrival(&mut self, ms: f64) {
        if let Some(last) = self.last_arrival {
            let gap = ms - last;
            self.gap_max = self.gap_max.max(gap);
            if gap >= SILENCE_MS {
                self.silences += 1;
            }
        }
        self.last_arrival = Some(ms);
    }

    pub fn input(&mut self, offset_ms: f64, backlog: usize) {
        if self.offsets.len() < MAX_SAMPLES {
            self.offsets.push(offset_ms);
        }
        self.backlog_max = self.backlog_max.max(backlog as i64);
    }

    pub fn counters(&mut self, empty: i32, folds: i32, requests: i32, retransmits: i32) {
        self.empty_ticks += empty as i64;
        self.folds += folds as i64;
        self.resend_requests += requests as i64;
        self.retransmits += retransmits as i64;
    }

    pub fn catch_up(&mut self) {
        self.catch_up += 1;
    }

    pub fn endpoint_change(&mut self) {
        self.endpoint_changes += 1;
    }

    fn take(&mut self, interval_s: f64) -> Vec<(&'static str, Option<V>)> {
        let n = self.rtts.len();
        let f = vec![
            ("interval_s", Some(V::F(round1(interval_s)))),
            ("rtt_ms", (n > 0).then(|| V::F(round1(percentile(&mut self.rtts, 50.0))))),
            ("jitter_ms", (n > 1).then(|| V::F(round1(self.jitter_sum / (n - 1) as f64)))),
            ("uplink_gap_max_ms", self.last_arrival.map(|_| V::F(round1(self.gap_max)))),
            ("resend_requests", Some(V::I(self.resend_requests))),
            ("retransmits", Some(V::I(self.retransmits))),
            ("arrival_offset_ms_p50", (!self.offsets.is_empty()).then(|| V::F(round1(percentile(&mut self.offsets, 50.0))))),
            ("arrival_offset_ms_p95", (!self.offsets.is_empty()).then(|| V::F(round1(percentile(&mut self.offsets, 95.0))))),
            ("backlog_max", Some(V::I(self.backlog_max))),
            ("folds", Some(V::I(self.folds))),
            ("empty_ticks", Some(V::I(self.empty_ticks))),
            ("catchup_ticks_caused", Some(V::I(self.catch_up))),
            ("silences", Some(V::I(self.silences))),
            ("endpoint_changes", Some(V::I(self.endpoint_changes))),
        ];
        // The last arrival stays: a gap across two intervals still counts.
        let last = self.last_arrival;
        *self = PlayerStats { last_arrival: last, ..Default::default() };
        f
    }
}

pub struct RelayTelemetry {
    game: u64,
    period_ms: f64,
    players: Vec<(u8, PlayerStats)>,
    intervals: Vec<f64>,
    last_tick: Option<f64>,
    interval_start: Option<f64>,
    back_to_back: i64,
}

impl RelayTelemetry {
    pub fn new(game: u64, period_ms: f64) -> RelayTelemetry {
        RelayTelemetry { game, period_ms, players: vec![], intervals: vec![], last_tick: None, interval_start: None, back_to_back: 0 }
    }

    pub fn player(&mut self, slot: u8) -> &mut PlayerStats {
        let i = match self.players.iter().position(|p| p.0 == slot) {
            Some(i) => i,
            None => {
                self.players.push((slot, PlayerStats::default()));
                self.players.len() - 1
            }
        };
        &mut self.players[i].1
    }

    pub fn tick(&mut self, now: f64) {
        let start = *self.interval_start.get_or_insert(now);
        if let Some(last) = self.last_tick {
            let interval = now - last;
            self.intervals.push(interval);
            // A late tick run right after the one before instead of on its own deadline.
            if interval < self.period_ms / 2.0 {
                self.back_to_back += 1;
            }
        }
        self.last_tick = Some(now);
        if now - start >= INTERVAL_MS {
            self.flush(now);
        }
    }

    pub fn event(&self, evt: &str, slot: Option<u8>, reason: Option<&str>, detail: Option<String>) {
        sink::post(sink::line("relay", self.game, "event", vec![
            ("event", Some(V::S(evt.into()))),
            ("slot", slot.map(|s| V::I(s as i64))),
            ("reason", reason.map(|r| V::S(r.into()))),
            ("detail", detail.map(V::Raw)),
        ]));
    }

    pub fn left(&mut self, slot: u8, now: f64, reason: Option<&str>) {
        if let Some(i) = self.players.iter().position(|p| p.0 == slot) {
            let (slot, mut stats) = self.players.remove(i);
            let line = self.player_line(slot, &mut stats, now);
            sink::post(line);
        }
        self.event("leave", Some(slot), reason, None);
    }

    pub fn end(&mut self, now: f64) {
        self.flush(now);
        self.event("end", None, None, None);
    }

    fn flush(&mut self, now: f64) {
        let Some(start) = self.interval_start else { return };
        let mut players = std::mem::take(&mut self.players);
        for (slot, stats) in players.iter_mut() {
            let line = self.player_line(*slot, stats, now);
            sink::post(line);
        }
        self.players = players;
        if !self.intervals.is_empty() {
            let max = self.intervals.iter().cloned().fold(f64::MIN, f64::max);
            let line = sink::line("relay", self.game, "ticks", vec![
                ("interval_s", Some(V::F(round1((now - start) / 1000.0)))),
                ("ticks", Some(V::I(self.intervals.len() as i64))),
                ("interval_ms_p50", Some(V::F(round2(percentile(&mut self.intervals, 50.0))))),
                ("interval_ms_p99", Some(V::F(round2(percentile(&mut self.intervals, 99.0))))),
                ("interval_ms_max", Some(V::F(round2(max)))),
                ("back_to_back", Some(V::I(self.back_to_back))),
            ]);
            sink::post(line);
        }
        self.intervals.clear();
        self.back_to_back = 0;
        self.interval_start = Some(now);
    }

    fn player_line(&self, slot: u8, stats: &mut PlayerStats, now: f64) -> String {
        let mut fields = stats.take((now - self.interval_start.unwrap_or(now)) / 1000.0);
        fields.push(("slot", Some(V::I(slot as i64))));
        sink::line("relay", self.game, "player", fields)
    }
}
