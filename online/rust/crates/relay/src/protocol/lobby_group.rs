//! LobbyFragmentGrouper.cs: keeps multi-fragment lobby messages whole. The game reassembles them
//! in arrival order with no sender field, so while one sender's message is open (its last
//! fragment was a full one, `full` bytes) other senders' fragments wait, each sender's in order.
//! The fragment layout is unproven (experiment D3): a misjudged end only holds the others for
//! HOLD_LIMIT_MS.

pub const HOLD_LIMIT_MS: i64 = 500;

pub struct Grouper {
    full: usize,
    held: Vec<(u8, Vec<u8>, i64)>,
    open: Option<u8>,
    open_since: i64,
}

impl Grouper {
    pub fn new(full: usize) -> Grouper {
        Grouper { full, held: vec![], open: None, open_since: 0 }
    }

    pub fn held_count(&self) -> usize {
        self.held.len()
    }

    /// What to forward now, in order: nothing (held) or this fragment and any it released.
    pub fn add(&mut self, sender: u8, item: Vec<u8>, now: i64) -> Vec<(u8, Vec<u8>)> {
        let mut ready = vec![];
        if self.open.is_some_and(|o| o != sender) {
            self.held.push((sender, item, now));
            return ready;
        }
        self.pass(sender, item, now, &mut ready);
        self.drain(now, &mut ready);
        ready
    }

    /// Every tick: an open message that stalled stops holding the rest (timed from the oldest
    /// held fragment too, so a sender whose fragments keep coming cannot hold the rest for good).
    pub fn expire(&mut self, now: i64) -> Vec<(u8, Vec<u8>)> {
        let mut ready = vec![];
        let Some(_) = self.open else { return ready };
        if now - self.open_since < HOLD_LIMIT_MS && self.held.first().is_none_or(|h| now - h.2 < HOLD_LIMIT_MS) {
            return ready;
        }
        self.open = None;
        self.drain(now, &mut ready);
        ready
    }

    fn pass(&mut self, sender: u8, item: Vec<u8>, now: i64, ready: &mut Vec<(u8, Vec<u8>)>) {
        self.open = (item.len() >= self.full).then_some(sender);
        self.open_since = now;
        ready.push((sender, item));
    }

    fn drain(&mut self, now: i64, ready: &mut Vec<(u8, Vec<u8>)>) {
        loop {
            let i = match self.open {
                Some(o) => self.held.iter().position(|h| h.0 == o),
                None => (!self.held.is_empty()).then_some(0),
            };
            let Some(i) = i else { return };
            let (sender, item, _) = self.held.remove(i);
            self.pass(sender, item, now, ready);
        }
    }
}
