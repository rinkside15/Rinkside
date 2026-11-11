//! Automatic updates. The server lists the current release in a manifest
//! (tools/deploy/publish_update.ps1): `/updates/manifest.json` for Windows,
//! `/updates/linux/manifest.json` for Linux. The launcher downloads the files
//! whose SHA-256 differs from its own (gzip over HTTPS), checks them, and swaps
//! them in: its own files beside it (the launcher itself included: renamed to
//! .old while it runs, then restarted), and the game files of the payload into
//! the install folder ("install" in the manifest).

use serde_json::{json, Map, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU32, Ordering};

use crate::http;
use crate::paths;
use crate::sha256_hex;

/// The server folder this system's releases are published in.
pub fn channel() -> &'static str {
    if cfg!(windows) {
        "/updates"
    } else {
        "/updates/linux"
    }
}

#[derive(Clone, Debug, Default)]
pub struct UpdateResult {
    /// The release now installed.
    pub version: String,
    /// Files replaced.
    pub changed: usize,
    /// The launcher itself was replaced: start the new one and quit.
    pub restart: bool,
}

/// The launcher's name before it became RinkSide.exe. Updates still carry it so
/// those launchers update themselves; it then hands over to RinkSide.exe.
pub const LEGACY_LAUNCHER: &str = "NHL Legacy Online.exe";

/// SHA-256 of files, cached by size and modification time (hashing the 100+ MB
/// game program on every start would be slow).
struct HashCache {
    file: PathBuf,
    cache: Map<String, Value>,
}

impl HashCache {
    fn open(file: PathBuf) -> Self {
        let cache = std::fs::read(&file)
            .ok()
            .and_then(|b| serde_json::from_slice::<Value>(&b).ok())
            .and_then(|v| v.as_object().cloned())
            .unwrap_or_default();
        Self { file, cache }
    }

    fn sha(&mut self, p: &Path) -> String {
        let Ok(meta) = std::fs::metadata(p) else { return String::new() };
        let key = p.to_string_lossy().into_owned();
        if let Some(hit) = self.cache.get(&key) {
            if hit["size"].as_u64() == Some(meta.len()) && hit["time"].as_str() == Some(stamp(&meta).as_str()) {
                return hit["sha"].as_str().unwrap_or("").to_string();
            }
        }
        let Ok(sha) = crate::sha256_file(p) else { return String::new() };
        self.seed(p, &sha);
        sha
    }

    /// Records the SHA-256 of a file just written (checked as it arrived), so
    /// the next start doesn't hash it again.
    fn seed(&mut self, p: &Path, sha: &str) {
        if let Ok(meta) = std::fs::metadata(p) {
            let entry = json!({"size": meta.len(), "time": stamp(&meta), "sha": sha});
            self.cache.insert(p.to_string_lossy().into_owned(), entry);
        }
    }
}

fn stamp(meta: &std::fs::Metadata) -> String {
    meta.modified()
        .ok()
        .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
        .map(|d| d.as_nanos().to_string())
        .unwrap_or_default()
}

impl Drop for HashCache {
    fn drop(&mut self) {
        let _ = std::fs::write(&self.file, Value::Object(std::mem::take(&mut self.cache)).to_string());
    }
}

fn with_suffix(p: &Path, suffix: &str) -> PathBuf {
    let mut s = p.as_os_str().to_owned();
    s.push(suffix);
    PathBuf::from(s)
}

/// Moves `from` over `to`. Windows can't overwrite a running program but can
/// rename it, so the caller renames the launcher away first.
fn replace(from: &Path, to: &Path) -> std::io::Result<()> {
    match std::fs::rename(from, to) {
        Ok(()) => Ok(()),
        Err(_) => {
            std::fs::copy(from, to)?;
            std::fs::remove_file(from)
        }
    }
}

/// Programs and scripts a Linux release carries need the executable bit; the
/// download doesn't keep it.
#[cfg(unix)]
fn mark_executable(p: &Path) {
    use std::os::unix::fs::PermissionsExt;
    let program = p.extension().is_none()
        || p.extension().map(|e| e == "sh" || e == "AppImage").unwrap_or(false);
    if program {
        let _ = std::fs::set_permissions(p, std::fs::Permissions::from_mode(0o755));
    }
}

#[cfg(not(unix))]
fn mark_executable(_p: &Path) {}

fn join_rel(base: &Path, rel: &str) -> Option<PathBuf> {
    if rel.is_empty() || rel.contains("..") || rel.starts_with('/') || rel.contains(':') {
        return None;
    }
    let mut p = base.to_path_buf();
    for part in rel.split(['/', '\\']).filter(|s| !s.is_empty()) {
        p.push(part);
    }
    Some(p)
}

/// Brings the launcher folder (`app_dir`) and the game install (`install`, may
/// be None) up to the server's release. `progress` is updated in thousandths.
pub fn run_update(
    server: &str,
    app_dir: &Path,
    install: Option<&Path>,
    cache_file: PathBuf,
    progress: &AtomicU32,
    token: &str,
) -> Result<UpdateResult, String> {
    // The account's token ("" signed out): the staging server serves devs only.
    let get = |path: &str| http::request("GET", server, path, http::Body::None, token);
    let mut r = UpdateResult::default();
    let m = get(&format!("{}/manifest.json", channel()));
    if m.status == 404 {
        return Ok(r); // the server publishes no updates for this system
    }
    if !m.ok() || !m.body.is_object() {
        return Err(if m.error.is_empty() { "no update information".into() } else { m.error });
    }
    r.version = m.body["version"].as_str().unwrap_or("").to_string();
    let files = m.body["files"].as_array().cloned().unwrap_or_default();
    let mut hashes = HashCache::open(cache_file);
    let self_path = paths::self_path();
    let self_canonical = std::fs::canonicalize(&self_path).unwrap_or(self_path.clone());
    let self_is_legacy = self_path.file_name().map(|n| n == LEGACY_LAUNCHER).unwrap_or(false);

    // 1. Download what differs, next to its target as <name>.new, checked.
    let mut staged: Vec<(PathBuf, PathBuf, &str)> = Vec::new();
    let count = files.len().max(1);
    for (i, f) in files.iter().enumerate() {
        progress.store((i * 1000 / count) as u32, Ordering::Relaxed);
        let rel = f["path"].as_str().unwrap_or("");
        let sha = f["sha256"].as_str().unwrap_or("");
        if rel == LEGACY_LAUNCHER && !self_is_legacy {
            continue;
        }
        let Some(target) = join_rel(app_dir, rel) else { continue };
        if hashes.sha(&target) == sha {
            continue;
        }
        let d = get(&format!("{}/{}", channel(), http::url_path(&format!("{}/{rel}", r.version))));
        if !d.ok() {
            return Err(format!("downloading {rel}: {}", d.error));
        }
        if sha256_hex(&d.raw) != sha {
            return Err(format!("{rel} arrived damaged; try again"));
        }
        let staged_file = with_suffix(&target, ".new");
        if let Some(parent) = staged_file.parent() {
            let _ = std::fs::create_dir_all(parent);
        }
        std::fs::write(&staged_file, &d.raw).map_err(|_| format!("can't write {rel}"))?;
        mark_executable(&staged_file);
        staged.push((staged_file, target, sha));
    }

    // 2. Swap them in. A running program (this launcher) is renamed, not overwritten.
    for (from, to, sha) in &staged {
        let to_canonical = std::fs::canonicalize(to).unwrap_or(to.clone());
        if to_canonical == self_canonical {
            let _ = std::fs::rename(to, with_suffix(to, ".old"));
            r.restart = true;
        }
        replace(from, to).map_err(|_| {
            format!(
                "can't replace {} (close the game and try again)",
                to.file_name().unwrap_or_default().to_string_lossy()
            )
        })?;
        hashes.seed(to, sha);
        r.changed += 1;
    }

    // 3. The game program and its runtime: payload -> install folder.
    if let (Some(install), Some(map)) = (install, m.body["install"].as_object()) {
        for (from_rel, to_rel) in map {
            let to_rel = to_rel.as_str().unwrap_or("");
            let (Some(from), Some(to)) = (join_rel(app_dir, from_rel), join_rel(install, to_rel)) else { continue };
            if !from.is_file() {
                continue;
            }
            let sha = hashes.sha(&from);
            if sha == hashes.sha(&to) {
                continue;
            }
            let tmp = with_suffix(&to, ".new");
            let copied = std::fs::copy(&from, &tmp).is_ok() && replace(&tmp, &to).is_ok();
            if !copied {
                let _ = std::fs::remove_file(&tmp);
                return Err(format!("can't update the game's {to_rel} (close the game and try again)"));
            }
            hashes.seed(&to, &sha);
            r.changed += 1;
        }
    }
    progress.store(1000, Ordering::Relaxed);
    Ok(r)
}

/// Removes what a previous self-update left behind (the old launcher, and the
/// launcher under its old name).
pub fn clean_old_files(dir: &Path) {
    if let Ok(entries) = std::fs::read_dir(dir) {
        for e in entries.flatten() {
            if e.path().extension().map(|x| x == "old").unwrap_or(false) {
                let _ = std::fs::remove_file(e.path());
            }
        }
    }
    let self_is_legacy = paths::self_path().file_name().map(|n| n == LEGACY_LAUNCHER).unwrap_or(false);
    if !self_is_legacy {
        let _ = std::fs::remove_file(dir.join(LEGACY_LAUNCHER));
    }
}

/// The release a launcher folder holds, from payload/manifest.toml ("dev" for
/// a development tree).
pub fn release_version(app_dir: &Path) -> String {
    let Ok(toml) = std::fs::read_to_string(app_dir.join("payload").join("manifest.toml")) else {
        return "dev".into();
    };
    toml.lines()
        .map(str::trim)
        .find(|l| l.starts_with("version"))
        .and_then(|l| l.split('"').nth(1))
        .unwrap_or("?")
        .to_string()
}

/// Only a packaged release updates itself, not a development tree.
pub fn packaged_release(app_dir: &Path) -> bool {
    app_dir.join("payload").join("manifest.toml").is_file()
}

#[cfg(test)]
mod tests {
    use std::io::{BufRead, BufReader, Write};
    use std::net::TcpListener;
    use std::sync::atomic::AtomicU32;

    /// Serves `answers` (body bytes, one connection each) and hands back each request's head.
    fn serve(answers: Vec<Vec<u8>>) -> (String, std::thread::JoinHandle<Vec<String>>) {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let base = format!("http://{}", listener.local_addr().unwrap());
        let t = std::thread::spawn(move || {
            let mut heads = Vec::new();
            for body in answers {
                let (mut s, _) = listener.accept().unwrap();
                let mut reader = BufReader::new(s.try_clone().unwrap());
                let mut head = String::new();
                loop {
                    let mut line = String::new();
                    if reader.read_line(&mut line).unwrap() == 0 || line == "\r\n" {
                        break;
                    }
                    head.push_str(&line.to_ascii_lowercase());
                }
                let _ = write!(s, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
                let _ = s.write_all(&body);
                heads.push(head);
            }
            heads
        });
        (base, t)
    }

    fn update(token: &str) -> Vec<String> {
        let dir = std::env::temp_dir().join(format!("rinkside-update-test-{}-{}", std::process::id(), token.len()));
        let _ = std::fs::create_dir_all(&dir);
        let manifest = serde_json::json!({"version": "1.0", "files": [{"path": "a.txt", "sha256": crate::sha256_hex(b"hi")}]});
        let (base, server) = serve(vec![manifest.to_string().into_bytes(), b"hi".to_vec()]);
        let r = super::run_update(&base, &dir, None, dir.join("hashes.json"), &AtomicU32::new(0), token);
        assert_eq!(r.unwrap().changed, 1);
        assert_eq!(std::fs::read(dir.join("a.txt")).unwrap(), b"hi");
        let _ = std::fs::remove_dir_all(&dir);
        server.join().unwrap()
    }

    #[test]
    fn sends_the_token_with_the_manifest_and_files() {
        // The staging server serves updates to signed-in devs only.
        let heads = update("tok123");
        assert_eq!(heads.len(), 2);
        assert!(heads.iter().all(|h| h.contains("authorization: bearer tok123\r\n")), "{heads:?}");
    }

    #[test]
    fn works_signed_out() {
        // Production serves updates to anyone.
        assert!(update("").iter().all(|h| !h.contains("authorization")));
    }
}
