//! The HTTP API (C# `Api/Api.cs`): `GET /<ApiServerIdentifier>/status`, and with `ObserverKey`
//! set the observer routes, which need the key in `X-Observer-Key` (compared in constant time):
//! `POST /observers` (`{"player"}`: a name and relay token for a hidden copy that plays the game
//! that player is in), `GET /observers` (who watches which game) and `GET /spectatable` (the
//! matches a player can watch). Only a game on a relay with an input stream takes observers, and
//! without the game server link (next round) no game has one: every mint answers 404 and both
//! lists are empty. A request is its first 8 KiB at most, read within 10 s.

use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

use serde_json::{json, Value as Json};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;

use crate::log::{log_error, log_info};
use crate::state::Server;

const MAX_REQUEST: usize = 8192;

pub async fn listen(srv: Arc<Server>, addr: SocketAddr) -> std::io::Result<()> {
    let listener = crate::net::bind(addr).inspect_err(|e| log_error!("Api", "API not started on {addr}: {e}"))?;
    log_info!("Api", "Now listening on: http://{addr}");
    loop {
        let Ok((stream, _)) = listener.accept().await else {
            tokio::time::sleep(Duration::from_millis(10)).await;
            continue;
        };
        let srv = srv.clone();
        tokio::spawn(async move {
            let _ = tokio::time::timeout(Duration::from_secs(10), serve(srv, stream)).await;
        });
    }
}

/// Equal without saying where they differ (FixedTimeEquals; the length is not secret).
fn same(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len() && a.iter().zip(b).fold(0u8, |d, (x, y)| d | (x ^ y)) == 0
}

fn header<'a>(head: &'a str, name: &str) -> Option<&'a str> {
    head.lines().skip(1).find_map(|l| l.split_once(':').filter(|(k, _)| k.trim().eq_ignore_ascii_case(name)).map(|(_, v)| v.trim()))
}

async fn serve(srv: Arc<Server>, mut s: TcpStream) -> std::io::Result<()> {
    let mut buf = Vec::with_capacity(1024);
    let mut chunk = [0u8; 1024];
    let head_end = loop {
        if let Some(i) = buf.windows(4).position(|w| w == b"\r\n\r\n") {
            break i + 4;
        }
        let n = s.read(&mut chunk).await?;
        if n == 0 || buf.len() + n > MAX_REQUEST {
            return Ok(());
        }
        buf.extend_from_slice(&chunk[..n]);
    };
    let head = String::from_utf8_lossy(&buf[..head_end]).into_owned();
    let mut parts = head.split_whitespace();
    let (method, path) = (parts.next().unwrap_or(""), parts.next().unwrap_or(""));
    let path = path.split('?').next().unwrap_or("");
    let length: usize = header(&head, "content-length").and_then(|v| v.parse().ok()).unwrap_or(0);
    if head_end + length > MAX_REQUEST {
        return Ok(());
    }
    while buf.len() < head_end + length {
        let n = s.read(&mut chunk).await?;
        if n == 0 {
            return Ok(());
        }
        buf.extend_from_slice(&chunk[..n]);
    }
    let body = &buf[head_end..(head_end + length).min(buf.len())];
    let id = &srv.cfg.api_server_identifier;
    let key = &srv.cfg.observer_key;
    let key_ok = || same(header(&head, "x-observer-key").unwrap_or("").as_bytes(), key.as_bytes());
    let observers = !key.is_empty();
    let (status, body) = match (method, path) {
        ("GET", p) if p == format!("/{id}/status") => {
            let players = srv.players();
            let names: Vec<&str> = players.iter().map(|p| p.name.as_str()).collect();
            let gm = srv.gm.lock().unwrap();
            (200, json!({
                "serverVersion": id,
                "onlineUsersCount": players.len(),
                "onlineUsers": names.join(", "),
                "queuedUsers": gm.queue.len(),
                "activeGames": gm.games.len(),
            }).to_string())
        }
        ("POST", p) if observers && p == format!("/{id}/observers") => {
            if !key_ok() {
                (403, String::new())
            } else {
                match serde_json::from_slice::<Json>(body).ok().and_then(|j| j.get("player").cloned()) {
                    // C#: a missing member or one that is not a string (or null) cannot be read.
                    Some(Json::String(_)) | Some(Json::Null) => (404, String::new()),
                    _ => (400, String::new()),
                }
            }
        }
        ("GET", p) if observers && (p == format!("/{id}/observers") || p == format!("/{id}/spectatable")) => {
            if key_ok() { (200, "{}".to_string()) } else { (403, String::new()) }
        }
        _ => (404, String::new()),
    };
    let reason = match status {
        200 => "OK",
        400 => "Bad Request",
        403 => "Forbidden",
        _ => "Not Found",
    };
    let ctype = if status == 200 { "Content-Type: application/json; charset=utf-8\r\n" } else { "" };
    let resp = format!("HTTP/1.1 {status} {reason}\r\n{ctype}Content-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
    s.write_all(resp.as_bytes()).await?;
    s.shutdown().await
}
