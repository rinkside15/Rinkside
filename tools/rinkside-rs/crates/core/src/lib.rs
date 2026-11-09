//! What the RinkSide launcher, setup and installer share: the launcher's
//! settings, the community server's API, roster and picture packs, updates,
//! and starting the game (directly on Windows, through Proton or Wine on Linux).

pub mod audio_devices;
pub mod config;
pub mod game_settings;
pub mod http;
pub mod launch;
pub mod mover;
pub mod packs;
pub mod paths;
pub mod runner;
pub mod updater;

use sha2::{Digest, Sha256};

/// Whether NHL Legacy can be installed and played on this system. The launcher
/// itself runs on macOS (sign-in, profile, friends), but the game doesn't yet:
/// there's no Mac way to run it, so installs, game starts and updates are off.
pub const GAME_RUNS_HERE: bool = !cfg!(target_os = "macos");

/// Lowercase hex SHA-256 of `data`.
pub fn sha256_hex(data: &[u8]) -> String {
    hex(&Sha256::digest(data))
}

/// Lowercase hex of `bytes`.
pub fn hex(bytes: &[u8]) -> String {
    const DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        out.push(DIGITS[(b >> 4) as usize] as char);
        out.push(DIGITS[(b & 15) as usize] as char);
    }
    out
}

/// SHA-256 of a file, streamed (the game program is 100+ MB).
pub fn sha256_file(path: &std::path::Path) -> std::io::Result<String> {
    use std::io::Read;
    let mut file = std::fs::File::open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    loop {
        let n = file.read(&mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(hex(&hasher.finalize()))
}

#[cfg(test)]
mod tests {
    #[test]
    fn sha256_of_abc() {
        assert_eq!(
            super::sha256_hex(b"abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }
}
