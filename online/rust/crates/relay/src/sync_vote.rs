//! SyncVote.cs: who is out of step. An input carrying a sync record has bit 0x80 in its third
//! byte and ends with it: a tag byte (a per-copy frame count, ignored), three more, then two
//! big-endian u32, the game state and the game time. The vote goes by state alone; a player out
//! of step is dropped only after OUT_OF_STEP_KICK_MS (env NHL_DEDICATED_DESYNC_KICK_MS, 0 never).

use crate::log::Level;
use crate::protocol::packet::Input;
use std::collections::BTreeMap;
use std::sync::OnceLock;

const RECORD: usize = 12;
const WAIT_MS: i64 = 2000;
const FORGET_MS: i64 = 10000;

pub fn kick_ms() -> i64 {
    static V: OnceLock<i64> = OnceLock::new();
    *V.get_or_init(|| std::env::var("NHL_DEDICATED_DESYNC_KICK_MS").ok().and_then(|v| v.trim().parse().ok()).unwrap_or(60000))
}

pub fn has_record(input: &Input) -> bool {
    input.payload.len() >= 3 + RECORD && input.payload[2] & 0x80 != 0
}

struct Time {
    first_ms: i64,
    /// (slot, tag, state) in arrival order; a slot's newer record replaces its older in place.
    records: Vec<(u8, u8, u32)>,
}

#[derive(Clone, Copy)]
struct Run {
    time: u32,
    ms: i64,
    records: i32,
}

#[derive(Default)]
pub struct SyncVote {
    by_time: BTreeMap<u32, Time>,
    out_of_step: Vec<(u8, Run)>,
    no_majority_logged_ms: i64,
}

impl SyncVote {
    pub fn new() -> SyncVote {
        SyncVote { no_majority_logged_ms: -5000, ..Default::default() }
    }

    pub fn add(&mut self, slot: u8, input: &Input, now: i64) {
        if !has_record(input) {
            return;
        }
        let r = &input.payload[input.payload.len() - RECORD..];
        let (tag, state, time) = (r[0], u32::from_be_bytes(r[4..8].try_into().unwrap()), u32::from_be_bytes(r[8..12].try_into().unwrap()));
        let entry = self.by_time.entry(time).or_insert_with(|| Time { first_ms: now, records: vec![] });
        match entry.records.iter_mut().find(|x| x.0 == slot) {
            Some(x) => *x = (slot, tag, state),
            None => entry.records.push((slot, tag, state)),
        }
    }

    fn run(&mut self, slot: u8) -> Option<&mut Run> {
        self.out_of_step.iter_mut().find(|x| x.0 == slot).map(|x| &mut x.1)
    }

    fn take_run(&mut self, slot: u8) -> Option<Run> {
        let i = self.out_of_step.iter().position(|x| x.0 == slot)?;
        Some(self.out_of_step.remove(i).1)
    }

    /// Judges the complete records; returns the players to drop. `changed`: telemetry events.
    pub fn judge(&mut self, players: &[u8], now: i64, name: &dyn Fn(u8) -> String, changed: &mut dyn FnMut(Option<u8>, &str)) -> Vec<(u8, String)> {
        let mut drop = vec![];
        let times: Vec<u32> = self.by_time.keys().copied().collect();
        for time in times {
            let t = &self.by_time[&time];
            let complete = players.iter().all(|p| t.records.iter().any(|r| r.0 == *p));
            if !complete && now - t.first_ms < WAIT_MS {
                continue;
            }
            let t = self.by_time.remove(&time).unwrap();
            if players.len() < 3 || t.records.len() < 3 {
                continue;
            }
            // Groups by state in first-seen order, then largest first (a stable sort).
            let mut groups: Vec<(u32, Vec<u8>)> = vec![];
            for r in t.records.iter().filter(|r| players.contains(&r.0)) {
                match groups.iter_mut().find(|g| g.0 == r.2) {
                    Some(g) => g.1.push(r.0),
                    None => groups.push((r.2, vec![r.0])),
                }
            }
            groups.sort_by(|a, b| b.1.len().cmp(&a.1.len()));
            let voters: usize = groups.iter().map(|g| g.1.len()).sum();
            // Records can wait here while their senders leave: only current players count.
            if voters < 3 {
                continue;
            }
            let mut sorted = t.records.clone();
            sorted.sort_by_key(|r| r.0);
            let slots = sorted.iter().map(|r| format!("{}:{}/{:08X}", r.0, r.1, r.2)).collect::<Vec<_>>().join(" ");
            if groups.len() > 1 && groups[0].1.len() * 2 <= voters {
                if now - self.no_majority_logged_ms < 5000 {
                    continue;
                }
                self.no_majority_logged_ms = now;
                changed(None, "no majority");
                crate::log!(Level::Warn, "DESYNC no majority at game time {time} ({voters} players; slot tag/state: {slots})");
                continue;
            }
            let majority = groups[0].1.len();
            for &slot in &groups[0].1 {
                if let Some(run) = self.take_run(slot) {
                    changed(Some(slot), "back in step");
                    crate::log!(Level::Warn, "DESYNC {} back in step at game time {time} after {} record(s) out of step (from game time {}, {} ms)", name(slot), run.records, run.time, now - run.ms);
                }
            }
            let still = |sv: &mut SyncVote, slot: u8, detail: String, drop: &mut Vec<(u8, String)>| {
                let run = sv.run(slot).unwrap();
                run.records += 1;
                let run = *run;
                let k = kick_ms();
                if k <= 0 || now - run.ms < k {
                    return;
                }
                sv.take_run(slot);
                drop.push((slot, format!("its game is out of step with the other {majority} of {voters} since game time {} ({} records, {} ms; {detail})", run.time, run.records, now - run.ms)));
            };
            for g in &groups[1..] {
                for &slot in &g.1 {
                    if self.run(slot).is_none() {
                        self.out_of_step.push((slot, Run { time, ms: now, records: 0 }));
                        changed(Some(slot), "out of step");
                        crate::log!(Level::Warn, "DESYNC {} out of step with {majority} of {voters} at game time {time} (slot tag/state: {slots})", name(slot));
                    }
                    still(self, slot, format!("at game time {time} slot tag/state: {slots}"), &mut drop);
                }
            }
            // A player already out of step that sent nothing for this time has gone its own way
            // (its records come at other game times): it stays out of step until one agrees.
            if majority >= 3 {
                let quiet: Vec<u8> = self.out_of_step.iter().map(|x| x.0).filter(|s| players.contains(s) && !t.records.iter().any(|r| r.0 == *s)).collect();
                for slot in quiet {
                    still(self, slot, format!("no record of its own at game time {time}, which {majority} others agree on"), &mut drop);
                }
            }
        }
        self.by_time.retain(|_, t| now - t.first_ms <= FORGET_MS);
        drop
    }

    pub fn forget(&mut self, slot: u8) {
        if let Some(run) = self.take_run(slot) {
            crate::log!(Level::Warn, "DESYNC slot {slot} left while out of step (since game time {}, {} record(s))", run.time, run.records);
        }
    }
}
