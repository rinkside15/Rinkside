//! BuildAndSendCombinedInputs and BuildAndSendCatchUpTick: one round of everyone's input to
//! everyone (lockstep-sensitive: which inputs go into which round is what every game simulates).

use super::{Dedicated, CATCH_UP_BACKLOG, CATCH_UP_REFILL_TICKS, SEND_EMPTY_TICKS, SHUTDOWN_AFTER_EMPTY_TICKS};
use crate::json::Obj;
use crate::protocol::packet::{Input, Out};

impl Dedicated {
    /// Sends a round: each connected player gets the other players' inputs in slot order and how
    /// many of its own were used. Also the tick log line and the observers' TICK frame.
    fn send_round(&mut self, catch_up: bool, inputs: &[(usize, Input)]) {
        let rv = self.roster.version;
        if let Some(t) = &self.ticklog {
            let mut e = String::from("[");
            for (n, (i, input)) in inputs.iter().enumerate() {
                let p = self.players[*i].as_ref().unwrap();
                if n > 0 {
                    e.push(',');
                }
                e.push_str(&Obj::new().int("s", p.slot).int("k", input.kind).int("c", p.consumed).b64("p", &input.payload).done());
            }
            e.push(']');
            t.write(Obj::new().str("k", "tick").int("n", self.ticks_run).int("cu", catch_up as i64).int("rv", rv).raw("e", &e));
        }
        if let Some(s) = &self.stream {
            let entries: Vec<(u8, &Input)> = inputs.iter().map(|(i, input)| (self.players[*i].as_ref().unwrap().slot, input)).collect();
            s.tick(self.ticks_run as u32, catch_up, rv, &entries);
        }
        for (r, _) in inputs {
            // One input per other player in the roster, in slot order; alone, none (a made-up
            // entry crashed the remaining game of a Versus match).
            let others: Vec<&Input> = inputs.iter().filter(|(i, _)| i != r).map(|(_, input)| input).collect();
            let p = self.players[*r].as_mut().unwrap();
            p.conn.send(&Out::Combined { consumed: p.consumed, rv, others: &others });
            p.consumed = 0;
        }
    }

    pub(super) fn build_and_send_rounds(&mut self) {
        if self.head_to_head_over {
            return;
        }
        let connected: Vec<usize> = (0..self.players.len()).filter(|i| self.players[*i].is_some()).collect();
        if connected.is_empty() {
            return;
        }
        let ps = || connected.iter().map(|i| self.players[*i].as_ref().unwrap());
        if !ps().any(|p| p.ever_sent_input) {
            return;
        }
        let any = ps().any(|p| p.has_pending());
        self.consecutive_empty = if any { 0 } else { self.consecutive_empty + 1 };
        if self.consecutive_empty >= SEND_EMPTY_TICKS {
            if self.consecutive_empty >= SHUTDOWN_AFTER_EMPTY_TICKS {
                self.stop();
            }
            return;
        }
        let inputs: Vec<(usize, Input)> = connected.iter().map(|i| (*i, self.players[*i].as_mut().unwrap().take_for_tick())).collect();
        self.send_round(false, &inputs);
    }

    fn catching_up(&self, i: usize) -> bool {
        let p = self.players[i].as_ref().unwrap();
        p.pending_count() > CATCH_UP_BACKLOG && p.catch_up_credit >= 1.0
    }

    /// One extra round for the players with a backlog: each gets its next input in, every other
    /// player an Empty entry. Nothing is skipped, so every copy simulates the same inputs.
    pub(super) fn build_and_send_catch_up(&mut self) {
        if self.head_to_head_over {
            return;
        }
        let connected: Vec<usize> = (0..self.players.len()).filter(|i| self.players[*i].is_some()).collect();
        let burst = self.catch_up_burst;
        for i in &connected {
            let p = self.players[*i].as_mut().unwrap();
            p.catch_up_credit = burst.min(p.catch_up_credit + 1.0 / CATCH_UP_REFILL_TICKS);
        }
        if connected.len() < 2 || !connected.iter().any(|i| self.catching_up(*i)) {
            return;
        }
        for i in &connected {
            if self.catching_up(*i) {
                let slot = self.players[*i].as_ref().unwrap().slot;
                if let Some(t) = self.telemetry.as_mut() {
                    t.player(slot).catch_up();
                }
            }
        }
        let mut inputs = vec![];
        for i in &connected {
            let input = if self.catching_up(*i) {
                let p = self.players[*i].as_mut().unwrap();
                p.catch_up_credit -= 1.0;
                p.take_for_tick()
            } else {
                Input::empty()
            };
            inputs.push((*i, input));
        }
        self.send_round(true, &inputs);
        self.catch_up_ticks += 1;
    }
}
