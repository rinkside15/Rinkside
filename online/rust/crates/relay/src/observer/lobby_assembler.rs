//! LobbyAssembler (ObserverStream.cs): whole lobby messages for LOBBY frames, from "gamedata" on.
//! HYPOTHESIS (the fragment layout is unproven, D3): everything before "gamedata" in a message's
//! first fragment is a header each later fragment repeats; a fragment shorter than `full`
//! (NHL_DEDICATED_LOBBY_GROUP) ends a message; without `full` every fragment is whole.

use std::collections::HashMap;

pub struct Assembler {
    full: usize,
    open: HashMap<u8, (usize, Vec<u8>)>,
}

impl Assembler {
    pub fn new(full: usize) -> Assembler {
        Assembler { full, open: HashMap::new() }
    }

    /// The whole messages this fragment completes; one that neither starts nor continues a
    /// message goes out as it came.
    pub fn add(&mut self, sender: u8, fragment: &[u8]) -> Vec<Vec<u8>> {
        let start = fragment.windows(8).position(|w| w == b"gamedata");
        let body = if let Some(start) = start {
            self.open.insert(sender, (start, fragment[start..].to_vec()));
            &mut self.open.get_mut(&sender).unwrap().1
        } else if let Some((header, body)) = self.open.get_mut(&sender) {
            body.extend_from_slice(&fragment[(*header).min(fragment.len())..]);
            body
        } else {
            return vec![fragment.to_vec()];
        };
        // A LOBBY frame's length is 16 bits: a message that outgrows it is no real one.
        if body.len() > u16::MAX as usize {
            self.open.remove(&sender);
            return vec![];
        }
        if self.full > 0 && fragment.len() >= self.full {
            return vec![];
        }
        vec![self.open.remove(&sender).unwrap().1]
    }
}
