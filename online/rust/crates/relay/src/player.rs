//! Player.cs and Roster.cs.

use crate::protocol::packet::{Input, SUPERSEDABLE};
use crate::protocol::reliable::Reliable;
use std::collections::VecDeque;
use std::fmt;
use std::net::SocketAddr;

pub struct Player {
    pub id: u32,
    pub endpoint: SocketAddr,
    pub conn: Reliable,
    pub slot: u8,
    pub ready: bool,
    // Each pending input stands for `weight` inputs the player sent: a newer input replaces a
    // pending Supersedable one, and the replaced ones are counted when the entry is used, so the
    // player's own game applies the same inputs as everyone else's (counting at replacement
    // time had its copy drift).
    pending: VecDeque<(Input, u8)>,
    pub ever_sent_input: bool,
    pub starved_ticks: i32,
    pub folds: i32,
    pub consumed: u8,
    pub inputs_received: i32,
    pub lag_since_ms: i64,
    pub silence_logged: bool,
    pub dropout_counted: bool,
    pub longest_silence_ms: i64,
    pub dropouts_ms: Vec<i64>,
    pub match_start_seq: u32,
    pub in_match_since_ms: i64,
    pub joined_ms: i64,
    pub catch_up_credit: f64,
}

impl Player {
    pub fn new(id: u32, endpoint: SocketAddr, conn: Reliable, slot: u8, joined_ms: i64, credit: f64) -> Player {
        Player {
            id,
            endpoint,
            conn,
            slot,
            ready: false,
            pending: VecDeque::new(),
            ever_sent_input: false,
            starved_ticks: 0,
            folds: 0,
            consumed: 0,
            inputs_received: 0,
            lag_since_ms: -1,
            silence_logged: false,
            dropout_counted: false,
            longest_silence_ms: 0,
            dropouts_ms: vec![],
            match_start_seq: 0,
            in_match_since_ms: -1,
            joined_ms,
            catch_up_credit: credit,
        }
    }

    pub fn pending_count(&self) -> usize {
        self.pending.len()
    }

    pub fn has_pending(&self) -> bool {
        !self.pending.is_empty()
    }

    pub fn enqueue(&mut self, input: Input) {
        self.ever_sent_input = true;
        self.inputs_received += 1;
        if let Some(tail) = self.pending.back_mut() {
            if tail.0.kind == SUPERSEDABLE && tail.1 < u8::MAX {
                tail.0 = input;
                tail.1 += 1;
                self.folds += 1;
                return;
            }
        }
        self.pending.push_back((input, 1));
    }

    pub fn take_for_tick(&mut self) -> Input {
        match self.pending.pop_front() {
            None => {
                self.starved_ticks += 1;
                Input::empty()
            }
            Some((input, weight)) => {
                self.consumed = self.consumed.saturating_add(weight);
                input
            }
        }
    }
}

impl fmt::Display for Player {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "[[{}][{}][slot {}]]", self.id, self.endpoint, self.slot)
    }
}

#[derive(Default)]
pub struct Roster {
    pub version: u8,
    pub mask: u32,
}

impl Roster {
    pub fn update(&mut self, players: &[Option<Player>]) {
        self.mask = players.iter().enumerate().filter(|(_, p)| p.is_some()).fold(0, |m, (i, _)| m | (1u32 << i));
        self.version = (self.version + 1) % 32;
    }
}
