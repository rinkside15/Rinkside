//! tools/content/art_pack.py: the media in <game>/_mods as picture-pack chunks (roster-pack format),
//! index.json and option-<name>.json.
use crate::args::{self, join, pystr};
use crate::pyjson::{dumps, text_mode, Value};
use crate::roster_pack::{self, hex};
use sha2::{Digest, Sha256};
use regex::Regex;
use std::collections::BTreeMap;
use std::path::Path;
use std::sync::LazyLock;

const PORTRAITS_PER_CHUNK: u64 = 400;

static HEADS: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^fe/ion/artassets/(playerheads(?:small)?)/[^/]+/p(\d+)\.big$").unwrap());
static KIT: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^rendering/(jersey|pant|sock)/[a-z]+_\d+_(\d+)(?:_\d+)*(?:_[a-z]+)?\.rx2$").unwrap());

fn chunk_of(rel: &str) -> String {
    if let Some(m) = HEADS.captures(rel) {
        return format!("{}-{:03}", &m[1], m[2].parse::<u64>().unwrap() / PORTRAITS_PER_CHUNK);
    }
    if let Some(m) = KIT.captures(rel) {
        return format!("3d-{}-{:03}", &m[1], m[2].parse::<u64>().unwrap());
    }
    let parts: Vec<&str> = rel.split('/').collect();
    if rel.starts_with("rendering/") {
        return format!("3d-{}", parts[1]);
    }
    if rel.starts_with("audio/music/") {
        return "music".into();
    }
    if rel.starts_with("audio/sfx/loadloop") {
        return "loadloops".into();
    }
    if rel.starts_with("audio/") {
        return format!("audio-{}", parts[1]);
    }
    parts.get(3).unwrap_or_else(|| args::die(&format!("IndexError: list index out of range ({rel})"))).to_string()
}

fn write_chunk(out: &Path, name: &str, data: &[u8]) -> (String, String) {
    let sha = hex(&Sha256::digest(data));
    let file = format!("{name}-{}.nhlpack", &sha[..12]);
    args::write(&out.join(&file), data);
    args::write(&out.join(format!("{file}.gz")), &crate::zlib::gzip(data, 6));
    (file, sha)
}

fn entry(name: &str, file: String, sha: String, size: usize, files: usize) -> Value {
    Value::Obj(vec![
        ("name".into(), name.into()),
        ("file".into(), file.into()),
        ("sha256".into(), sha.into()),
        ("size".into(), size.into()),
        ("files".into(), files.into()),
    ])
}

pub fn main(argv: &[String]) {
    let a = args::parse("art_pack", argv, &[]);
    a.only(&["--game", "--out", "--option"]);
    a.positionals(0, "");
    let game = Path::new(a.req("--game"));
    let out = Path::new(a.req("--out"));
    args::mkdirs(out);
    for e in std::fs::read_dir(out).unwrap().flatten() {
        let n = e.file_name().to_string_lossy().into_owned();
        if n.contains(".nhlpack") || (n.starts_with("option-") && n.ends_with(".json")) {
            std::fs::remove_file(e.path()).unwrap_or_else(|err| args::die(&format!("{n}: {err}")));
        }
    }
    let mut chunks: BTreeMap<String, Vec<String>> = BTreeMap::new();
    for rel in roster_pack::mod_files(game) {
        if roster_pack::is_media(&rel) {
            chunks.entry(chunk_of(&rel)).or_default().push(rel);
        }
    }
    let (mut index, mut total, mut nfiles, mut largest) = (Vec::new(), 0usize, 0usize, 0usize);
    for (name, rels) in &chunks {
        let data = roster_pack::build(game, rels, name, false, None);
        let (file, sha) = write_chunk(out, name, &data);
        index.push(entry(name, file, sha, data.len(), rels.len()));
        total += data.len();
        nfiles += rels.len();
        largest = largest.max(data.len());
    }
    let n = index.len();
    args::write(&out.join("index.json"), &text_mode(&dumps(&Value::Obj(vec![("chunks".into(), Value::List(index))]), Some(1), true)));
    println!("{n} picture packs, {nfiles} files, {} MB (the largest {} MB) -> {}", total / 1024 / 1024, largest / 1024 / 1024, pystr(out));
    for option in a.all("--option") {
        let (name, folder) = option.split_once('=').unwrap_or((option, ""));
        let ok = !name.is_empty() && name.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit());
        if !ok || folder.is_empty() {
            a.fail(&format!("--option {option}: give NAME=DIR, NAME in lower-case letters and digits"));
        }
        write_option(game, out, name, Path::new(folder), &chunks);
    }
}

fn files_under(folder: &Path) -> Vec<String> {
    let mut out = Vec::new();
    let mut stack = vec![folder.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let Ok(rd) = std::fs::read_dir(&dir) else { continue };
        for e in rd.flatten() {
            let p = e.path();
            if p.is_dir() {
                stack.push(p);
            } else if p.is_file() {
                out.push(p.strip_prefix(folder).unwrap().to_string_lossy().replace('\\', "/"));
            }
        }
    }
    out.sort();
    out
}

fn write_option(game: &Path, out: &Path, name: &str, folder: &Path, chunks: &BTreeMap<String, Vec<String>>) {
    let mut mine: BTreeMap<String, Vec<String>> = BTreeMap::new();
    for rel in files_under(folder) {
        mine.entry(chunk_of(&rel)).or_default().push(rel);
    }
    let tmp = tempfile::tempdir().unwrap_or_else(|e| args::die(&format!("temp dir: {e}")));
    let merged = tmp.path();
    let (mut listing, mut total, mut nfiles) = (Vec::new(), 0usize, 0usize);
    for (base, own) in &mine {
        let mut rels: Vec<String> = chunks.get(base).cloned().unwrap_or_default();
        rels.extend(own.iter().cloned());
        rels.sort();
        rels.dedup();
        for rel in &rels {
            let src = if own.contains(rel) { join(folder, rel) } else { join(&game.join("_mods"), rel) };
            let dst = join(merged, rel);
            args::mkdirs(dst.parent().unwrap());
            args::write(&dst, &args::read(&src));
        }
        let chunk = format!("{name}-{base}");
        let data = roster_pack::build(game, &rels, &chunk, false, Some(merged));
        let (file, sha) = write_chunk(out, &chunk, &data);
        listing.push(entry(&chunk, file, sha, data.len(), rels.len()));
        total += data.len();
        nfiles += rels.len();
    }
    let n = listing.len();
    let replaces: Vec<Value> = mine.keys().map(|k| Value::from(k.as_str())).collect();
    let doc = Value::Obj(vec![("chunks".into(), Value::List(listing)), ("replaces".into(), Value::List(replaces))]);
    args::write(&out.join(format!("option-{name}.json")), &text_mode(&dumps(&doc, Some(1), true)));
    let keys: Vec<&str> = mine.keys().map(String::as_str).collect();
    println!("option {name}: {n} packs, {nfiles} files, {} MB, in place of {}", total / 1024 / 1024, keys.join(", "));
}
