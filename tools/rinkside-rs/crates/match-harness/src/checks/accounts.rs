//! Accounts and sign-in, usernames, passwords, staging and main-server sign-in, the website,
//! HTTP edge cases (bodies, chunked, refusals), one-shot admin commands and databases written
//! by the other implementation.

use crate::check::{Check, Ctx};
use crate::server::{KEY, PW};
use crate::util::R;
use crate::{ensure, eq};
use serde_json::json;
use std::io::{Read, Write};
use std::net::TcpStream;
use std::time::Duration;

const MS: &str = "test_matchserver.MatchServerTest.";

pub fn checks() -> Vec<Check> {
    vec![
        Check { name: "accounts.sign_up_and_in", covers: &["test_matchserver.MatchServerTest.test_accounts"], run: sign_up_and_in },
        Check { name: "accounts.password_change_and_logout",
                covers: &["test_matchserver.MatchServerTest.test_password_change_and_logout"], run: password_change },
        Check { name: "accounts.login_rate_limit", covers: &["test_matchserver.MatchServerTest.test_login_rate_limit"],
                run: login_rate_limit },
        Check { name: "http.refusal_reads_the_body_first",
                covers: &["test_matchserver.MatchServerTest.test_refusal_reads_the_body_first"], run: refusal_reads_body },
        Check { name: "http.chunked_server_result", covers: &["test_matchserver.MatchServerTest.test_server_result_chunked"],
                run: chunked_result },
    ]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[];

fn sign_up_and_in(c: &Ctx) -> R {
    let s = c.server()?;
    let token = s.register("Alice_1")?;
    eq!(s.get_t("/api/me", &token)?.1["username"], json!("Alice_1"));
    // Usernames are unique case-insensitively; too short a name or password is refused.
    eq!(s.post("/api/register", json!({"username": "alice_1", "password": "whatever123"}))?.0, 409);
    eq!(s.post("/api/register", json!({"username": "x", "password": "whatever123"}))?.0, 400);
    eq!(s.post("/api/register", json!({"username": "Bobby", "password": "short"}))?.0, 400);
    eq!(s.post("/api/login", json!({"username": "alice_1", "password": "nope nope"}))?.0, 401);
    let (st, b) = s.post("/api/login", json!({"username": "alice_1", "password": PW}))?;
    eq!((st, b["username"].clone(), b["id_name"].clone()), (200, json!("Alice_1"), json!("Alice_1")));
    ensure!(b["token"].as_str().is_some_and(|t| !t.is_empty()));
    eq!(s.get_t("/api/me", "bogus")?.0, 401);
    eq!(s.get("/api/me")?.0, 401);
    let me = s.get_t("/api/me", &token)?.1;
    for k in ["user_id", "username", "discord", "has_password", "id_name", "next_rename", "admin"] {
        ensure!(me.get(k).is_some(), "/api/me lacks {k}: {me}");
    }
    eq!((me["has_password"].clone(), me["admin"].clone(), me["discord"].clone()), (json!(true), json!(false), json!(null)));
    Ok(())
}

fn password_change(c: &Ctx) -> R {
    let s = c.server()?;
    let token = s.register_pw("Carol", "first password")?;
    let other = s.login("Carol", "first password")?;
    eq!(s.post_t("/api/password", json!({"password": "wrong one!", "new_password": "x".repeat(10)}), &token)?.0, 403);
    let (st, b) = s.post_t("/api/password", json!({"password": "first password", "new_password": "second password"}), &token)?;
    eq!(st, 200, "{b}");
    let new = b["token"].as_str().unwrap_or_default().to_string();
    // Every other sign-in ended; the new password works, the old one does not.
    eq!(s.get_t("/api/me", &other)?.0, 401);
    eq!(s.get_t("/api/me", &new)?.0, 200);
    eq!(s.post("/api/login", json!({"username": "carol", "password": "first password"}))?.0, 401);
    eq!(s.post("/api/login", json!({"username": "carol", "password": "second password"}))?.0, 200);
    eq!(s.post_t("/api/logout", json!({}), &new)?.0, 200);
    eq!(s.get_t("/api/me", &new)?.0, 401);
    Ok(())
}

fn login_rate_limit(c: &Ctx) -> R {
    let s = c.server()?;
    s.register_pw("Dave", "the right one")?;
    // LOGIN_FAILS_PER_USER (10) failed tries in LOGIN_WINDOW, from different addresses.
    for i in 0..10 {
        let ip = format!("192.0.2.{}", 100 + i);
        let r = s.call("POST", "/api/login", Some(&json!({"username": "dave", "password": "guess"})), None,
                       &[("X-Forwarded-For", &ip)])?;
        eq!(r.0, 401, "try {i}");
    }
    // Locked out, even with the right password.
    let (st, b) = s.post("/api/login", json!({"username": "Dave", "password": "the right one"}))?;
    eq!(st, 429, "{b}");
    ensure!(b["error"].as_str().unwrap_or("").contains("try again"), "{b}");
    // LOGIN_FAILS_PER_IP (20) from one address, over other names: that address is locked out too.
    for i in 0..20 {
        let r = s.call("POST", "/api/login", Some(&json!({"username": format!("nobody{i}"), "password": "guess"})), None,
                       &[("X-Forwarded-For", "198.51.100.77")])?;
        eq!(r.0, 401, "ip try {i}");
    }
    s.register_pw("Erin", "the right one")?;
    let r = s.call("POST", "/api/login", Some(&json!({"username": "Erin", "password": "the right one"})), None,
                   &[("X-Forwarded-For", "198.51.100.77")])?;
    eq!(r.0, 429);
    eq!(s.post("/api/login", json!({"username": "Erin", "password": "the right one"}))?.0, 200);
    Ok(())
}

fn refusal_reads_body(c: &Ctx) -> R {
    // The body arrives after the headers, as a later segment: a server that answers and closes
    // without reading it gets it on a closed socket and resets the connection, losing its answer.
    let s = c.server()?;
    for (path, status) in [("/api/live", "401"), ("/api/no-such-route", "404")] {
        let mut t = TcpStream::connect(("127.0.0.1", s.http_port))?;
        t.set_read_timeout(Some(Duration::from_secs(5)))?;
        t.write_all(format!("POST {path} HTTP/1.0\r\nContent-Length: 2\r\n\r\n").as_bytes())?;
        std::thread::sleep(Duration::from_millis(200));
        t.write_all(b"{}")?;
        std::thread::sleep(Duration::from_millis(200));
        let mut got = Vec::new();
        t.read_to_end(&mut got)?;
        let text = String::from_utf8_lossy(&got);
        eq!(text.split(' ').nth(1).unwrap_or(""), status, "{path}: {text}");
    }
    Ok(())
}

fn chunked_result(c: &Ctx) -> R {
    // The Blaze server's HttpClient may send the body chunked (no Content-Length).
    let s = c.server()?;
    s.register("Alice")?;
    s.register("Bob")?;
    let body = json!({"match_id": "m-chunk", "mode": "ranked_versus", "host": "Alice", "guest": "Bob",
                      "host_score": 3, "guest_score": 2}).to_string();
    let chunked = format!("{:x}\r\n{body}\r\n0\r\n\r\n", body.len());
    let r = s.raw("POST", "/api/server/results", &[("Content-Type", "application/json"), ("X-Server-Key", KEY),
                  ("Transfer-Encoding", "chunked")], chunked.as_bytes())?;
    eq!((r.status, r.json()["status"].clone()), (200, json!("confirmed")), "{}", r.text());
    eq!(s.get("/api/players/Alice")?.1["wins"], json!(1));
    let _ = MS;
    Ok(())
}
