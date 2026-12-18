//! payload/manifest.toml: pins the game build a release supports. Only the
//! simple `key = value` lines tools/release/package_online.ps1 writes are read.

use std::path::Path;

use crate::errors::{Code, Error, Result};

#[derive(Default, Debug)]
pub struct Manifest {
    pub tool_version: String,
    pub xex_title: String,
    pub xex_sha256: String,
    pub xex_size: u64,
    pub port_exe: String,
}

pub fn load(path: &Path) -> Result<Manifest> {
    let text = std::fs::read_to_string(path)
        .map_err(|_| Error::new(Code::BadPayload, format!("cannot open {}", path.display())))?;
    let mut m = Manifest::default();
    let mut section = String::new();
    for line in text.lines() {
        // Comments (the manifest never has '#' inside strings).
        let line = line.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            section = line[1..line.len() - 1].trim().to_ascii_lowercase();
            continue;
        }
        let Some((key, value)) = line.split_once('=') else { continue };
        let key = key.trim().to_ascii_lowercase();
        let value = value.trim().trim_matches('"').to_string();
        match (section.as_str(), key.as_str()) {
            ("tool", "version") => m.tool_version = value,
            ("xex", "title") => m.xex_title = value,
            ("xex", "sha256") => m.xex_sha256 = value.to_ascii_lowercase(),
            ("xex", "size_bytes") => m.xex_size = value.parse().unwrap_or(0),
            ("port", "exe") => m.port_exe = value,
            _ => {}
        }
    }
    if m.xex_sha256.len() != 64 || m.port_exe.is_empty() {
        return Err(Error::new(
            Code::BadPayload,
            format!("manifest is missing xex.sha256 or port.exe: {}", path.display()),
        ));
    }
    Ok(m)
}
