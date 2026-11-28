//! The HTTP API (C# `Api/Api.cs`), as far as the deploy health check and the harness need it this
//! round: `GET /<ApiServerIdentifier>/status`. Everything else answers 404 (the observer routes
//! come with games, phase 4.3). A request is its first 8 KiB at most, read within 10 s.

use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

use serde_json::json;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};

use crate::state::Server;
use crate::log::{log_error, log_info};

pub async fn listen(srv: Arc<Server>, addr: SocketAddr) -> std::io::Result<()> {
    let listener = TcpListener::bind(addr).await.inspect_err(|e| log_error!("Api", "API not started on {addr}: {e}"))?;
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

async fn serve(srv: Arc<Server>, mut s: TcpStream) -> std::io::Result<()> {
    let mut buf = Vec::with_capacity(1024);
    let mut chunk = [0u8; 1024];
    while !buf.windows(4).any(|w| w == b"\r\n\r\n") {
        let n = s.read(&mut chunk).await?;
        if n == 0 || buf.len() + n > 8192 {
            return Ok(());
        }
        buf.extend_from_slice(&chunk[..n]);
    }
    let head = String::from_utf8_lossy(&buf);
    let mut parts = head.split_whitespace();
    let (method, path) = (parts.next().unwrap_or(""), parts.next().unwrap_or(""));
    let path = path.split('?').next().unwrap_or("");
    let (status, body) = if method == "GET" && path == format!("/{}/status", srv.cfg.api_server_identifier) {
        let players = srv.players();
        let names: Vec<&str> = players.iter().map(|p| p.name.as_str()).collect();
        (200, json!({
            "serverVersion": srv.cfg.api_server_identifier,
            "onlineUsersCount": players.len(),
            "onlineUsers": names.join(", "),
            "queuedUsers": 0,
            "activeGames": 0,
        }).to_string())
    } else {
        (404, String::new())
    };
    let reason = if status == 200 { "OK" } else { "Not Found" };
    let ctype = if status == 200 { "Content-Type: application/json; charset=utf-8\r\n" } else { "" };
    let resp = format!("HTTP/1.1 {status} {reason}\r\n{ctype}Content-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
    s.write_all(resp.as_bytes()).await?;
    s.shutdown().await
}
