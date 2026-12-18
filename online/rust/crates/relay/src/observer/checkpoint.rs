//! CheckpointCompare.cs: every player's copy sends its checkpoint of each faceoff ("RSC1"
//! version 2, online/client/diagnostics/c1_capture.cpp); this compares them, one line per faceoff: "C1 record X:
//! N copies agree" or each differing part with its groups (largest first) and where bytes part.

use crate::log::Level;
use std::collections::BTreeMap;

const WAIT_MS: i64 = 5000;

pub type Parts = Vec<(String, Vec<u8>)>;

/// A version-2 checkpoint's named parts and its record X; None when it is not one.
pub fn parts(c: &[u8]) -> Option<(Parts, u32)> {
    parts_end(c).map(|(p, x, _)| (p, x))
}

/// As `parts`, with where the controllers end (what follows is the client's trailer, its height scales).
pub fn parts_end(c: &[u8]) -> Option<(Parts, u32, usize)> {
    let mut at = 4usize;
    let take = |n: usize, at: &mut usize| -> Option<Vec<u8>> {
        let b = c.get(*at..*at + n)?.to_vec();
        *at += n;
        Some(b)
    };
    let u32_at = |b: &[u8]| u32::from_le_bytes(b.try_into().unwrap());
    if c.len() < 8 || &c[..4] != b"RSC1" || u32_at(&take(4, &mut at)?) != 2 {
        return None;
    }
    let x = u32_at(&take(4, &mut at)?);
    let mut p: Parts = vec![];
    for name in ["R", "take tick", "ordinal", "seq", "skip counter"] {
        p.push((name.into(), take(4, &mut at)?));
    }
    p.push(("staged inputs".into(), take(96, &mut at)?));
    let used = u32_at(&take(4, &mut at)?) as i32;
    if used < 0 || used as usize > c.len() - at {
        return None;
    }
    p.push(("archive".into(), take(used as usize, &mut at)?));
    for (name, n) in [("sitcom", 0x48), ("line", 2), ("fight", 16), ("sync counter", 2)] {
        p.push((name.into(), take(n, &mut at)?));
    }
    let n = u32_at(&take(4, &mut at)?);
    for i in 0..n.min(64) {
        let mut code = take(4, &mut at)?;
        code.extend(take(0x4C, &mut at)?);
        p.push((format!("controller {i}"), code));
    }
    Some((p, x, at))
}

#[derive(Default)]
pub struct Compare {
    by_x: BTreeMap<u32, (i64, Vec<(String, Parts)>)>,
}

impl Compare {
    pub fn add(&mut self, who: String, checkpoint: &[u8], now: i64) {
        let Some((p, x)) = parts(checkpoint) else { return };
        self.by_x.entry(x).or_insert_with(|| (now, vec![])).1.push((who, p));
    }

    /// Judges each faceoff once every player's copy came, or WAIT_MS after the first.
    pub fn judge(&mut self, players: usize, now: i64) {
        let xs: Vec<u32> = self.by_x.keys().copied().collect();
        for x in xs {
            let (first, copies) = &self.by_x[&x];
            if copies.len() < players && now - first < WAIT_MS {
                continue;
            }
            let (_, copies) = self.by_x.remove(&x).unwrap();
            if copies.len() < 2 {
                continue;
            }
            let line = describe(x, &copies);
            if line.contains(" differ") {
                crate::log!(Level::Warn, "{line}");
            } else {
                crate::log!(Level::Info, "{line}");
            }
        }
    }
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02X}")).collect()
}

fn describe(x: u32, copies: &[(String, Parts)]) -> String {
    let mut names: Vec<&str> = vec![];
    for (_, p) in copies {
        for (n, _) in p {
            if !names.contains(&n.as_str()) {
                names.push(n);
            }
        }
    }
    let mut differing = vec![];
    for name in names {
        let mut groups: Vec<(Vec<u8>, Vec<&str>)> = vec![];
        for (who, p) in copies {
            let bytes = p.iter().find(|(n, _)| n == name).map(|(_, b)| b.clone()).unwrap_or_default();
            match groups.iter_mut().find(|g| g.0 == bytes) {
                Some(g) => g.1.push(who),
                None => groups.push((bytes, vec![who])),
            }
        }
        groups.sort_by(|a, b| b.1.len().cmp(&a.1.len()));
        if groups.len() < 2 {
            continue;
        }
        let mut text = format!("{name} ");
        for (i, (bytes, who)) in groups.iter().enumerate() {
            text.push_str(if i == 0 { "(" } else { " | " });
            text.push_str(&who.join(","));
            if bytes.len() <= 8 {
                text.push_str(&format!(": {}", hex(bytes)));
            } else if i > 0 {
                text.push_str(&format!(": {}", where_(&groups[0].0, bytes)));
            }
        }
        text.push(')');
        differing.push(text);
    }
    if differing.is_empty() {
        format!("C1 record {x}: {} copies agree", copies.len())
    } else {
        format!("C1 record {x}: {} copies differ in {}", copies.len(), differing.join("; "))
    }
}

fn where_(majority: &[u8], bytes: &[u8]) -> String {
    if majority.len() != bytes.len() {
        return format!("{} bytes vs {}", bytes.len(), majority.len());
    }
    let at: Vec<usize> = (0..bytes.len()).filter(|i| bytes[*i] != majority[*i]).collect();
    let first = at.iter().take(8).map(|i| format!("+{:X}:{:02X}>{:02X}", i, majority[*i], bytes[*i])).collect::<Vec<_>>().join(" ");
    format!("{} bytes differ, {first}{}", at.len(), if at.len() > 8 { " ..." } else { "" })
}
