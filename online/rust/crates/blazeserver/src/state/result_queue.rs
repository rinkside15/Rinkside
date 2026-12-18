//! The result posts to the match server (C# `ResultQueue`): each carries an Idempotency-Key (its
//! match UUID), so a post is sent again until the match server answers it, 2 s doubling to 5 min.
//! With `ResultRetries` and a `ResultQueuePath` a waiting post is kept in that folder, one file
//! each, and sent again after a restart. The files are C#'s (`{"Path","Key","Body"}`, the same
//! names), so a folder one server left is drained by the other. A file that cannot be parsed or
//! lacks a field is set aside as `.bad` (C# leaves an unparsable one to be tried at every start);
//! one that cannot be read is left for the next start. Neither stops the others.

use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::Duration;

use serde_json::{json, Value as Json};

use crate::links::matchserver;
use crate::log::{log_info, log_warn};
use crate::state::Server;

const LOGGER: &str = "ResultForwarder";

fn folder(srv: &Server) -> Option<PathBuf> {
    (srv.cfg.result_retries && !srv.cfg.result_queue_path.is_empty()).then(|| PathBuf::from(&srv.cfg.result_queue_path))
}

/// C#'s FileName: the path without its leading '/', '/' as '-', then '-' and the key; anything
/// but ASCII letters, digits and '-' becomes '_'.
fn file_name(path: &str, key: &str) -> String {
    let raw = format!("{}-{key}", path.trim_start_matches('/').replace('/', "-"));
    raw.chars().map(|c| if c.is_ascii_alphanumeric() || c == '-' { c } else { '_' }).collect::<String>() + ".json"
}

/// Written to a `.tmp` first, then moved over the name: a crash leaves no half-written `.json`.
fn store(dir: &Path, path: &str, key: &str, body: &str) -> std::io::Result<PathBuf> {
    std::fs::create_dir_all(dir)?;
    let file = dir.join(file_name(path, key));
    let tmp = file.with_extension("json.tmp");
    std::fs::write(&tmp, json!({"Path": path, "Key": key, "Body": body}).to_string())?;
    std::fs::rename(&tmp, &file)?;
    Ok(file)
}

/// Sends a post, kept on disk until it is answered.
pub async fn post(srv: &Server, path: &str, key: &str, body: String) {
    let file = folder(srv).and_then(|dir| match store(&dir, path, key, &body) {
        Ok(f) => Some(f),
        Err(e) => {
            log_warn!(LOGGER, "result not queued on disk: {e}");
            None
        }
    });
    deliver(srv, path, key, body, file).await;
}

/// At start: the posts an earlier run (of either server) left waiting.
pub fn resume(srv: &Arc<Server>) {
    let cfg = &srv.cfg;
    if cfg.match_server_url.is_empty() || cfg.match_server_key.is_empty() {
        return;
    }
    let Some(dir) = folder(srv) else { return };
    let Ok(list) = std::fs::read_dir(&dir) else { return };
    for file in list.flatten().map(|e| e.path()).filter(|p| p.extension().is_some_and(|x| x == "json")) {
        let name = file.file_name().unwrap_or_default().to_string_lossy().into_owned();
        let text = match std::fs::read(&file) {
            Ok(t) => t,
            Err(e) => {
                log_warn!(LOGGER, "queued result {name} unreadable: {e}");
                continue;
            }
        };
        // File.ReadAllText skips a BOM; so does this.
        let text = text.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(&text);
        let entry = serde_json::from_slice::<Json>(text).ok();
        let field = |k: &str| entry.as_ref().and_then(|e| e.get(k)).and_then(Json::as_str).map(String::from);
        let (Some(path), Some(key), Some(body)) = (field("Path"), field("Key"), field("Body")) else {
            // Never sendable: retried, it would be tried forever. Not *.json, so not resumed again.
            log_warn!(LOGGER, "queued result {name} unreadable or incomplete; set aside as .bad");
            let mut bad = file.clone().into_os_string();
            bad.push(".bad");
            if let Err(e) = std::fs::rename(&file, &bad) {
                log_warn!(LOGGER, "queued result {name} not set aside: {e}");
            }
            continue;
        };
        log_info!(LOGGER, "queued result {path} {key} resumed");
        let srv = srv.clone();
        tokio::spawn(async move { deliver(&srv, &path, &key, body, Some(file)).await });
    }
}

/// ResultQueue.Deliver: until the match server answers (a refusal is an answer too); without
/// `ResultRetries` once. A draining server waits for these.
async fn deliver(srv: &Server, path: &str, key: &str, body: String, file: Option<PathBuf>) {
    srv.results_waiting.fetch_add(1, Ordering::SeqCst);
    let mut delay = Duration::from_secs(2);
    loop {
        match matchserver::post(&srv.cfg, path, "application/json", body.clone(), &[("Idempotency-Key", key)], Duration::from_secs(10)).await {
            Ok(code) => {
                // Not the body: it names players.
                log_info!(LOGGER, "result {path} {key} -> {code}");
                if code < 500 && code != 408 && code != 429 {
                    break;
                }
            }
            Err(e) => log_warn!(LOGGER, "result not sent to the match server: {e}"),
        }
        if !srv.cfg.result_retries {
            break;
        }
        log_warn!(LOGGER, "result retried in {} s", delay.as_secs());
        tokio::time::sleep(delay).await;
        delay = (delay * 2).min(Duration::from_secs(300));
    }
    srv.results_waiting.fetch_sub(1, Ordering::SeqCst);
    if let Some(f) = file {
        if let Err(e) = std::fs::remove_file(&f) {
            log_warn!(LOGGER, "queued result not removed: {e}");
        }
    }
}
