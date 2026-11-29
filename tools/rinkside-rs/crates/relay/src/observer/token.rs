//! ObserverToken.cs: "<gameId>:<expiryUnix>:<mac>:<name>", mac = the first 32 lowercase hex
//! characters of HMAC-SHA256(key, "<gameId>:<expiryUnix>:<name>"). Blaze mints it with the
//! shared key; the relay checks it, so the two never talk about observers.

use hmac::{Hmac, Mac};
use sha2::Sha256;

pub fn mac(key: &str, game: u64, expiry: i64, name: &str) -> String {
    let mut m = Hmac::<Sha256>::new_from_slice(key.as_bytes()).expect("any key length");
    m.update(format!("{game}:{expiry}:{name}").as_bytes());
    m.finalize().into_bytes()[..16].iter().map(|b| format!("{b:02x}")).collect()
}

/// The name when the token is good for this game now, else why not: bad-token, wrong-game, expired.
pub fn check(key: &str, token: &str, game: u64, now: i64) -> Result<String, &'static str> {
    let parts: Vec<&str> = token.splitn(4, ':').collect();
    // .NET's integer parse allows surrounding white space and a sign; so does this.
    let (Some(g), Some(e)) = (parts.first().and_then(|s| s.trim().parse::<u64>().ok()), parts.get(1).and_then(|s| s.trim().parse::<i64>().ok())) else {
        return Err("bad-token");
    };
    if parts.len() != 4 || parts[3].is_empty() {
        return Err("bad-token");
    }
    let expected = mac(key, g, e, parts[3]);
    // Fixed time over equal lengths, as CryptographicOperations.FixedTimeEquals.
    let given = parts[2].as_bytes();
    if expected.len() != given.len() || expected.bytes().zip(given).fold(0u8, |acc, (a, b)| acc | (a ^ b)) != 0 {
        return Err("bad-token");
    }
    if g != game {
        return Err("wrong-game");
    }
    if e <= now {
        return Err("expired");
    }
    Ok(parts[3].to_string())
}
