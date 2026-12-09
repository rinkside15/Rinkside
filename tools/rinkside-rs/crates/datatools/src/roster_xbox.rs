//! tools/content/roster_xbox.py: roster saves between PS3 and Xbox 360 (only the magic differs).
use crate::args::{self, pystr};
use std::path::Path;

const TITLE_ID: u32 = 0x454109EC;
const XBOX_MAGIC: &[u8] = b"RosterFile";
const PS3_MAGIC: &[u8] = b"PS3RosterFile";
const CONTENT_SAVEGAME: u32 = 1;
const DEVICE_HDD: u32 = 1;
const ROSTER_PREFIX: &str = "ROSTER1";

fn crc32_bzip2(data: &[u8]) -> u32 {
    let mut table = [0u32; 256];
    for (i, t) in table.iter_mut().enumerate() {
        let mut crc = (i as u32) << 24;
        for _ in 0..8 {
            crc = if crc & 0x8000_0000 != 0 { (crc << 1) ^ 0x04C1_1DB7 } else { crc << 1 };
        }
        *t = crc;
    }
    let mut crc = 0xFFFF_FFFFu32;
    for &b in data {
        crc = (crc << 8) ^ table[((crc >> 24) as u8 ^ b) as usize];
    }
    crc ^ 0xFFFF_FFFF
}

fn be32(raw: &[u8], at: usize) -> u32 {
    u32::from_be_bytes(raw[at..at + 4].try_into().unwrap())
}

/// `check`: Err with the reason unless `raw` is an intact roster save of either platform.
pub fn check(raw: &[u8]) -> Result<(), &'static str> {
    if !(raw.starts_with(XBOX_MAGIC) || raw.starts_with(PS3_MAGIC)) {
        return Err("not a roster save (no RosterFile / PS3RosterFile magic)");
    }
    if raw.len() < 0x2C || crc32fast::hash(&raw[0x1C..]) != be32(raw, 0x10) {
        return Err("file CRC mismatch: the roster save is damaged");
    }
    let section = be32(raw, 0x24) as usize;
    if raw.len() != 0x2C + section || crc32_bzip2(&raw[0x2C..]) != be32(raw, 0x28) {
        return Err("section CRC mismatch: the roster save is damaged");
    }
    Ok(())
}

fn with_magic(raw: &[u8], magic: &[u8]) -> Vec<u8> {
    let mut out = magic.to_vec();
    out.resize(0x10, 0);
    out.extend_from_slice(&raw[0x10..]);
    out
}

fn content_header(display: &str, file_name: &str, xuid: u64) -> Vec<u8> {
    let mut h = vec![0u8; 0x148];
    h[0..4].copy_from_slice(&DEVICE_HDD.to_be_bytes());
    h[4..8].copy_from_slice(&CONTENT_SAVEGAME.to_be_bytes());
    let name: Vec<u8> = format!("{ROSTER_PREFIX}{display}").encode_utf16().flat_map(u16::to_be_bytes).take(254).collect();
    h[8..8 + name.len()].copy_from_slice(&name);
    let fname: Vec<u8> = file_name.bytes().take(42).collect();
    h[0x108..0x108 + fname.len()].copy_from_slice(&fname);
    h[0x138..0x140].copy_from_slice(&xuid.to_be_bytes());
    h[0x140..0x144].copy_from_slice(&TITLE_ID.to_be_bytes());
    h
}

pub fn main(argv: &[String]) {
    let usage = "roster_xbox {export,install}";
    let Some(cmd) = argv.first() else { args::parse(usage, &[], &[]).fail("the following arguments are required: cmd") };
    match cmd.as_str() {
        "export" => {
            let a = args::parse("roster_xbox export", &argv[1..], &[]);
            a.only(&[]);
            let p = a.positionals(2, "save, out");
            let raw = args::read(Path::new(&p[0]));
            check(&raw).unwrap_or_else(|e| args::die(e));
            args::write(Path::new(&p[1]), &with_magic(&raw, PS3_MAGIC));
            println!("wrote {}", p[1]);
        }
        "install" => {
            let a = args::parse("roster_xbox install", &argv[1..], &[]);
            a.only(&["--name"]);
            let p = a.positionals(2, "roster, user_data_root");
            let raw = args::read(Path::new(&p[0]));
            check(&raw).unwrap_or_else(|e| args::die(e));
            let raw = with_magic(&raw, XBOX_MAGIC);
            let root = Path::new(&p[1]);
            let mut profiles: Vec<_> = std::fs::read_dir(root)
                .unwrap_or_else(|e| args::die(&format!("{}: {e}", pystr(root))))
                .flatten()
                .filter(|e| e.path().is_dir())
                .map(|e| e.file_name().to_string_lossy().into_owned())
                .filter(|n| n.len() == 16 && n.chars().all(|c| c.is_ascii_hexdigit()))
                .collect();
            // Python lists the folder in the order the file system gives: NTFS by name, so
            // sorted here; elsewhere read_dir already gives that order (ext4: hash order).
            if cfg!(windows) {
                profiles.sort_by_key(|n| n.to_uppercase());
            }
            if profiles.is_empty() {
                args::die(&format!("no profiles in {}: start the game once with this --user_data_root", pystr(root)));
            }
            let now = chrono::Local::now();
            let file_name = format!("ROSTER {}", now.format("%Y%m%d%H%M%S"));
            let display = a.get("--name").map(str::to_string).unwrap_or_else(|| now.format("Roster %Y-%m-%d %H:%M").to_string());
            let title = format!("{TITLE_ID:08X}");
            let kind = format!("{CONTENT_SAVEGAME:08X}");
            for profile in &profiles {
                let t = root.join(profile).join(&title);
                let folder = t.join(&kind).join(&file_name);
                args::mkdirs(&folder);
                args::write(&folder.join(&file_name), &raw);
                let headers = t.join("Headers").join(&kind);
                args::mkdirs(&headers);
                let xuid = u64::from_str_radix(profile, 16).unwrap();
                args::write(&headers.join(format!("{file_name}.header")), &content_header(&display, &file_name, xuid));
                println!("installed '{display}' for profile {profile}");
            }
        }
        other => args::parse(usage, &[], &[]).fail(&format!("argument cmd: invalid choice: '{other}' (choose from export, install)")),
    }
}
