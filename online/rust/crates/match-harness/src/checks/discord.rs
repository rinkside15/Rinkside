//! Discord: sign in / sign up / link / forgotten password over OAuth (with a stand-in Discord
//! reached through the hidden --discord-api-base flag), the picture refresh with the bot token,
//! and the slash-command bot (in-process, and discordbot.py run as its own service against the
//! server under test). Interactions are signed here with Ed25519 as Discord does.

use crate::check::{Check, Ctx};
use crate::http::{Fake, Reply, Req};
use crate::server::{Opts, Server, KEY, PW};
use crate::util::{free_port, now_unix, repo_root, wait_for, Fail, R};
use crate::{ensure, eq};
use ed25519_dalek::{Signer, SigningKey};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::Path;
use std::process::{Child, Stdio};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const T: &str = "test_matchserver.MatchServerTest.";
const BOT_TOKEN: &str = "YOUR_BOT_TOKEN_HERE";
const SITE: &str = "https://example.org";
const BOT_RED: i64 = 0xC8102E;
const BOT_GREEN: i64 = 0x127A55;
const BOT_AMBER: i64 = 0xA07000;

pub fn checks() -> Vec<Check> {
    macro_rules! c {
        ($name:expr, [$($t:expr),*], $f:expr) => { Check { name: $name, covers: &[$(concat!("test_matchserver.MatchServerTest.", $t)),*], run: $f } };
    }
    vec![
        c!("discord.confirm_needs_the_browser_discord_sent_back", ["test_discord_confirm_needs_the_browser_discord_sent_back"], confirm_needs_browser),
        c!("discord.confirm_cancel", ["test_discord_confirm_cancel"], confirm_cancel),
        c!("discord.sign_up_then_sign_in", ["test_discord_sign_up_then_sign_in"], sign_up_then_sign_in),
        c!("discord.sign_up_takes_a_free_username", ["test_discord_sign_up_takes_a_free_username"], free_username),
        c!("discord.sign_up_drops_a_refused_name", ["test_discord_sign_up_drops_a_refused_name"], refused_name),
        c!("discord.link_existing_account", ["test_discord_link_existing_account"], link_existing),
        c!("discord.pictures_stay_current_with_the_bot_token", ["test_discord_pictures_stay_current_with_the_bot_token"], pictures),
        c!("discord.forgot_password", ["test_discord_forgot_password"], forgot_password),
        c!("discord.cancel_and_reuse", ["test_discord_cancel_and_reuse"], cancel_and_reuse),
        c!("discord.routes", [], routes),
        c!("discord.admin_reset_avatar_stays_off", [], admin_reset_avatar),
        c!("discord.ed25519_rfc8032", ["test_ed25519_matches_rfc8032"], ed25519_rfc),
        c!("discord.bot_commands", ["test_discord_bot_commands"], bot_commands),
        c!("discord.bot_status_and_cache", ["test_discord_bot_status", "test_discord_bot_status_cache_and_slow"], bot_status),
        c!("discord.bot_setup_and_no_discord_bot", ["test_discord_bot_as_its_own_service"], bot_setup),
        c!("discord.bot_as_its_own_service", ["test_discord_bot_as_its_own_service"], bot_service),
    ]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[];

// ---------------------------------------------------------------------------------------------
// The stand-in Discord
// ---------------------------------------------------------------------------------------------

/// Discord's side: OAuth codes -> the user they stand for (a Discord user object: id,
/// username, avatar hash), users by id for the bot-token lookups, the application's key.
struct Discord {
    fake: Fake,
    codes: Arc<Mutex<HashMap<String, Value>>>,
    users: Arc<Mutex<HashMap<String, Value>>>,
}

impl Discord {
    fn start(verify_key: &str) -> R<Discord> {
        let codes: Arc<Mutex<HashMap<String, Value>>> = Arc::default();
        let users: Arc<Mutex<HashMap<String, Value>>> = Arc::default();
        let (c2, u2, vk) = (codes.clone(), users.clone(), verify_key.to_string());
        let fake = Fake::start(move |r: &Req| {
            let path = r.path.split('?').next().unwrap_or("");
            match (r.method.as_str(), path) {
                ("POST", "/api/oauth2/token") => {
                    let form = String::from_utf8_lossy(&r.body).to_string();
                    let code = form_get(&form, "code").unwrap_or_default();
                    if c2.lock().unwrap().contains_key(&code) {
                        Reply::json(200, &json!({"access_token": format!("at-{code}"), "token_type": "Bearer"}))
                    } else {
                        Reply::json(400, &json!({"error": "invalid_grant"}))
                    }
                }
                ("GET", "/api/users/@me") => {
                    let code = r.header("Authorization").and_then(|a| a.strip_prefix("Bearer at-")).unwrap_or("");
                    match c2.lock().unwrap().get(code) {
                        Some(u) => Reply::json(200, u),
                        None => Reply::json(401, &json!({"message": "401: Unauthorized"})),
                    }
                }
                ("GET", "/api/v10/applications/@me") => Reply::json(200, &json!({"id": "1", "verify_key": vk})),
                ("PUT", p) if p.starts_with("/api/v10/applications/") => Reply::json(200, &r.json()),
                ("GET", p) if p.starts_with("/api/v10/users/") => {
                    if r.header("Authorization") != Some(&format!("Bot {BOT_TOKEN}")) {
                        return Reply::json(401, &json!({"message": "401: Unauthorized"}));
                    }
                    match u2.lock().unwrap().get(&p["/api/v10/users/".len()..]) {
                        Some(u) => Reply::json(200, u),
                        None => Reply::json(404, &json!({"message": "Unknown User"})),
                    }
                }
                _ => Reply::json(404, &json!({"message": "404: Not Found"})),
            }
        })?;
        Ok(Discord { fake, codes, users })
    }

    /// A code standing for a Discord account (avatar: its hash, or null for the default picture).
    fn code(&self, code: &str, id: &str, username: &str, avatar: Option<&str>) {
        self.codes.lock().unwrap().insert(code.into(), json!({"id": id, "username": username, "avatar": avatar}));
    }

    fn lookups(&self, id: &str) -> usize {
        self.fake.hits_to(&format!("/api/v10/users/{id}")).len()
    }
}

/// The picture URL the server makes of a Discord avatar hash.
fn pic(id: &str, hash: &str) -> String {
    format!("https://cdn.discordapp.com/avatars/{id}/{hash}.png?size=256")
}

fn form_get(form: &str, key: &str) -> Option<String> {
    form.split('&').find_map(|kv| kv.split_once('=').filter(|(k, _)| *k == key).map(|(_, v)| unquote(v)))
}

fn unquote(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() + 0 && i + 2 <= b.len() - 1 {
            if let Ok(v) = u8::from_str_radix(&s[i + 1..i + 3], 16) {
                out.push(v);
                i += 3;
                continue;
            }
        }
        out.push(if b[i] == b'+' { b' ' } else { b[i] });
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// A server started with Discord sign-in on (client id 123, a secret file, --public-url) and
/// `extra` flags; files the flags name are written into its folder first (so it restarts once).
fn with_discord(c: &Ctx, d: &Discord, signin: bool, extra: &[&str], files: &[(&str, &str)]) -> R<Server> {
    let mut s = c.server()?;
    write_files(&s.dir, &[("discord.secret", "YOUR_DISCORD_SECRET_HERE"), ("bot.token", BOT_TOKEN)])?;
    write_files(&s.dir, files)?;
    let p = |f: &str| s.dir.join(f).to_string_lossy().to_string();
    let mut args = vec!["--discord-api-base".to_string(), d.fake.url()];
    if signin {
        args.extend(["--public-url".into(), SITE.into(), "--discord-client-id".into(), "123".into(),
                     "--discord-secret-file".into(), p("discord.secret")]);
    }
    for a in extra {
        args.push(match *a {
            "@token" => p("bot.token"),
            a if a.starts_with('@') => p(&a[1..]),
            a => a.to_string(),
        });
    }
    s.opts.args.extend(args);
    s.restart()?;
    Ok(s)
}

fn write_files(dir: &Path, files: &[(&str, &str)]) -> R {
    for (name, text) in files {
        std::fs::write(dir.join(name), text)?;
    }
    Ok(())
}

/// Starts a flow: (the start answer, the state in the Discord URL), checking the URL.
fn start(s: &Server, d: &Discord, mode: &str, token: Option<&str>) -> R<(Value, String)> {
    let ip = s.next_ip();
    let (st, b) = s.call("POST", "/api/discord/start", Some(&json!({"mode": mode})), token, &[("X-Forwarded-For", &ip)])?;
    eq!(st, 200, "start {mode}: {b}");
    let url = b["url"].as_str().unwrap_or_default().to_string();
    let (base, query) = url.split_once('?').ok_or_else(|| Fail(format!("no query in {url}")))?;
    eq!(base.to_string(), format!("{}/oauth2/authorize", d.fake.url()));
    eq!((form_get(query, "scope"), form_get(query, "redirect_uri"), form_get(query, "client_id"),
         form_get(query, "response_type")),
        (Some("identify".to_string()), Some(format!("{SITE}/auth/discord")), Some("123".to_string()), Some("code".to_string())));
    ensure!(form_get(query, "prompt").is_none(), "Discord always shows its approval screen: {url}");
    let code = b["code"].as_str().unwrap_or("");
    ensure!(code.len() == 7 && code.as_bytes()[3] == b'-', "code {code}");
    let state = form_get(query, "state").ok_or("no state")?;
    Ok((b, state))
}

fn poll(s: &Server, start: &Value) -> R<(u16, Value)> {
    s.post("/api/discord/poll", json!({"poll": start["poll"]}))
}

fn page_get(s: &Server, query: &str) -> R<crate::http::Resp> {
    s.raw("GET", &format!("/auth/discord?{query}"), &[], b"")
}

fn page_post(s: &Server, state: &str, answer: &str, cookie: Option<&str>) -> R<crate::http::Resp> {
    let mut h = vec![("Content-Type", "application/x-www-form-urlencoded")];
    if let Some(c) = cookie {
        h.push(("Cookie", c));
    }
    s.raw("POST", "/auth/discord", &h, format!("state={state}&answer={answer}").as_bytes())
}

/// start, the browser's return to /auth/discord, the confirm, then poll:
/// (confirm page status, poll status, poll answer).
fn flow(s: &Server, d: &Discord, code: &str, mode: &str, token: Option<&str>, answer: &str) -> R<(u16, u16, Value)> {
    let (st, state) = start(s, d, mode, token)?;
    eq!(poll(s, &st)?, (200, json!({"status": "pending"})));
    let r = page_get(s, &format!("code={code}&state={state}"))?;
    if r.status != 200 {
        let (ps, pb) = poll(s, &st)?;
        return Ok((r.status, ps, pb));
    }
    // The confirm page shows the launcher's code; nothing has happened yet.
    ensure!(r.text().contains(st["code"].as_str().unwrap_or("?")), "confirm page lacks the code");
    let cookie = r.header("Set-Cookie").ok_or("no confirm cookie")?.to_string();
    ensure!(cookie.contains("SameSite=Strict"), "{cookie}");
    eq!(poll(s, &st)?, (200, json!({"status": "pending"})));
    let c = cookie.split(';').next().unwrap_or("").to_string();
    let done = page_post(s, &state, answer, Some(&c))?;
    let (ps, pb) = poll(s, &st)?;
    Ok((done.status, ps, pb))
}

fn err_has(v: &Value, text: &str) -> bool {
    v["error"].as_str().is_some_and(|e| e.contains(text))
}

// ---------------------------------------------------------------------------------------------
// Sign-in flows
// ---------------------------------------------------------------------------------------------

fn confirm_needs_browser(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    d.code("c1", "42", "puck", Some("pic"));
    let (st, state) = start(&s, &d, "login", None)?;
    let r = page_get(&s, &format!("code=c1&state={state}"))?;
    eq!(r.status, 200, "{}", r.text());
    // Not framed, not cached, no referrer; the cookie only for this path, the https site's.
    eq!((r.header("Cache-Control"), r.header("X-Frame-Options"), r.header("Referrer-Policy")),
        (Some("no-store"), Some("DENY"), Some("no-referrer")));
    ensure!(r.header("Content-Security-Policy").is_some_and(|v| v.contains("frame-ancestors 'none'")));
    let cookie = r.header("Set-Cookie").unwrap_or("").to_string();
    for part in ["rs_discord=", "Path=/auth/discord", "Max-Age=600", "HttpOnly", "SameSite=Strict", "Secure"] {
        ensure!(cookie.contains(part), "cookie lacks {part}: {cookie}");
    }
    // Without the cookie (another browser, or a site posting the form): refused, still open.
    let no = page_post(&s, &state, "yes", None)?;
    eq!(no.status, 403);
    ensure!(no.header("Set-Cookie").is_none(), "a refusal leaves the cookie alone");
    eq!(page_post(&s, &state, "yes", Some("rs_discord=guess"))?.status, 403);
    eq!(poll(&s, &st)?.1, json!({"status": "pending"}));
    let ok = page_post(&s, &state, "yes", Some(cookie.split(';').next().unwrap()))?;
    eq!(ok.status, 200);
    ensure!(ok.header("Set-Cookie").is_some_and(|v| v.contains("Max-Age=0")), "the cookie is cleared after");
    eq!(poll(&s, &st)?.1["status"], json!("signed_in"));
    // The same state again: used up.
    eq!(page_post(&s, &state, "yes", Some(cookie.split(';').next().unwrap()))?.status, 400);
    Ok(())
}

fn confirm_cancel(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    d.code("c1", "42", "puck", Some("pic"));
    let (page, ps, body) = flow(&s, &d, "c1", "login", None, "no")?;
    eq!((page, ps), (400, 400));
    ensure!(err_has(&body, "cancelled"), "{body}");
    eq!(s.get("/api/players/puck")?.0, 404, "no account was made");
    Ok(())
}

fn sign_up_then_sign_in(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    d.code("c1", "42", "puck.head", Some("abc"));
    let (page, ps, b) = flow(&s, &d, "c1", "login", None, "yes")?;
    eq!((page, ps, b["status"].clone()), (200, 200, json!("signed_in")), "{b}");
    // The username comes from Discord's, made to fit; no password until one is set.
    eq!(b["username"], json!("puck_head"));
    eq!(b["discord"], json!({"id": "42", "name": "puck.head", "avatar": pic("42", "abc")}));
    eq!(b["has_password"], json!(false));
    let me = s.get_t("/api/me", b["token"].as_str().unwrap_or(""))?.1;
    eq!((me["username"].clone(), me["discord"]["id"].clone(), me["has_password"].clone()),
        (json!("puck_head"), json!("42"), json!(false)));
    eq!(s.get("/api/players/puck_head")?.1["avatar"], json!(pic("42", "abc")));
    // The same Discord account signs in to that account again.
    let (_, _, again) = flow(&s, &d, "c1", "login", None, "yes")?;
    eq!((again["status"].clone(), again["username"].clone()), (json!("signed_in"), json!("puck_head")));
    let t = again["token"].as_str().unwrap_or("").to_string();
    // It can't be unlinked before it has a password; its first one needs no current one.
    eq!(s.post_t("/api/discord/unlink", json!({}), &t)?.0, 409);
    let (st, pw) = s.post_t("/api/password", json!({"new_password": "a new password"}), &t)?;
    eq!(st, 200, "{pw}");
    eq!(s.post("/api/login", json!({"username": "puck_head", "password": "a new password"}))?.0, 200);
    eq!(s.get_t("/api/me", pw["token"].as_str().unwrap_or(""))?.1["has_password"], json!(true));
    Ok(())
}

fn valid_name(n: &str) -> bool {
    (3..=15).contains(&n.len()) && n.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
        && n.bytes().any(|b| b.is_ascii_alphabetic()) && !n.starts_with('_') && !n.ends_with('_') && !n.contains("__")
}

fn free_username(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    s.register("puck_head")?;
    d.code("c1", "42", "puck_head", Some("x"));
    let b = flow(&s, &d, "c1", "login", None, "yes")?.2;
    let name = b["username"].as_str().unwrap_or("").to_string();
    ensure!(name.to_lowercase() != "puck_head" && name.starts_with("puck_head") && valid_name(&name), "{b}");
    Ok(())
}

fn refused_name(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    d.code("c1", "43", "big.d1ck", Some("x"));
    d.code("c2", "44", "__ab__cd__", None);
    let name = flow(&s, &d, "c1", "login", None, "yes")?.2["username"].as_str().unwrap_or("").to_string();
    ensure!(name.starts_with("player") && valid_name(&name), "{name}");
    let b = flow(&s, &d, "c2", "login", None, "yes")?.2;
    eq!(b["username"], json!("ab_cd"));
    // No Discord picture: Discord's default one for that id ((id >> 22) % 6).
    eq!(b["discord"]["avatar"], json!("https://cdn.discordapp.com/embed/avatars/0.png"));
    Ok(())
}

fn link_existing(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    let token = s.register("Erin")?;
    let other = s.register("Frank")?;
    d.code("c1", "7", "erin", Some("pic"));
    // Linking needs a sign-in.
    eq!(s.post("/api/discord/start", json!({"mode": "link"}))?.0, 401);
    let (page, ps, b) = flow(&s, &d, "c1", "link", Some(&token), "yes")?;
    eq!((page, ps, b["status"].clone()), (200, 200, json!("linked")), "{b}");
    eq!((b["discord"]["id"].clone(), b["has_password"].clone()), (json!("7"), json!(true)));
    ensure!(b.get("token").is_none(), "a link makes no new session: {b}");
    eq!(s.get_t("/api/me", &token)?.1["discord"]["name"], json!("erin"));
    // Signing in with that Discord account now opens Erin's account.
    eq!(flow(&s, &d, "c1", "login", None, "yes")?.2["username"], json!("Erin"));
    // One RinkSide account per Discord account.
    let (page, ps, b) = flow(&s, &d, "c1", "link", Some(&other), "yes")?;
    eq!((page, ps), (400, 400));
    ensure!(err_has(&b, "already linked to Erin"), "{b}");
    // Erin has a password, so she can unlink.
    let (st, b) = s.post_t("/api/discord/unlink", json!({}), &token)?;
    eq!((st, b["discord"].clone(), b["status"].clone()), (200, json!(null), json!("unlinked")));
    eq!(s.get("/api/players/Erin")?.1["avatar"], json!(""));
    Ok(())
}

fn forgot_password(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    let token = s.register("Lena")?;
    let other = s.register("Milo")?;
    d.code("c1", "11", "lena", Some("p"));
    d.code("c3", "12", "stranger", Some("p"));
    eq!(flow(&s, &d, "c1", "link", Some(&token), "yes")?.2["status"], json!("linked"));
    // A Discord account linked to nobody can't reset anything, and no account is made.
    let (page, ps, b) = flow(&s, &d, "c3", "reset", None, "yes")?;
    eq!((page, ps), (400, 400));
    ensure!(err_has(&b, "isn't linked"), "{b}");
    eq!(s.get("/api/players/stranger")?.0, 404);
    // Lena forgot her password: Discord signs her in with a one-time reset key.
    let (page, ps, b) = flow(&s, &d, "c1", "reset", None, "yes")?;
    eq!((page, ps, b["status"].clone(), b["username"].clone()), (200, 200, json!("signed_in"), json!("Lena")), "{b}");
    let (fresh, key) = (b["token"].as_str().unwrap_or("").to_string(), b["reset"].clone());
    ensure!(key.as_str().is_some_and(|k| !k.is_empty()));
    // A new password that's too short doesn't use the key up.
    eq!(s.post_t("/api/password", json!({"reset": key, "new_password": "short"}), &fresh)?.0, 400);
    // Only her own session can use it, and only once.
    eq!(s.post_t("/api/password", json!({"reset": key, "new_password": "brand new pw"}), &other)?.0, 403);
    let (st, b) = s.post_t("/api/password", json!({"reset": key, "new_password": "brand new pw"}), &fresh)?;
    eq!(st, 200, "{b}");
    let newer = b["token"].as_str().unwrap_or("").to_string();
    eq!(s.post_t("/api/password", json!({"reset": key, "new_password": "another pw 2"}), &newer)?.0, 403);
    eq!(s.post("/api/login", json!({"username": "Lena", "password": "brand new pw"}))?.0, 200);
    eq!(s.post("/api/login", json!({"username": "Lena", "password": PW}))?.0, 401);
    // Without a key the current password is still needed.
    eq!(s.post_t("/api/password", json!({"new_password": "another pw 2"}), &newer)?.0, 403);
    Ok(())
}

fn cancel_and_reuse(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    let (st, state) = start(&s, &d, "login", None)?;
    for _ in 0..2 {  // the second visit finds the flow used up
        eq!(page_get(&s, &format!("error=access_denied&state={state}"))?.status, 400);
    }
    let (ps, b) = poll(&s, &st)?;
    eq!(ps, 400);
    ensure!(err_has(&b, "cancelled"), "{b}");
    // The outcome is given once; a made-up key is unknown.
    eq!(poll(&s, &st)?.0, 404);
    eq!(s.post("/api/discord/poll", json!({"poll": "made-up"}))?.0, 404);
    // A state Discord never saw.
    eq!(page_get(&s, "code=c9&state=made-up")?.status, 400);
    Ok(())
}

fn routes(c: &Ctx) -> R {
    // Discord sign-in not configured.
    let off = c.server()?;
    let t = off.register("user_1")?;
    eq!(off.get("/api/discord/app")?.0, 404);
    eq!(off.post("/api/discord/start", json!({"mode": "login"}))?.0, 503);
    eq!(off.post("/api/discord/start", json!({"mode": "link"}))?.0, 401);
    eq!(off.post_t("/api/discord/start", json!({"mode": "link"}), &t)?.0, 503);
    eq!(off.post("/api/discord/poll", json!({"poll": "x"}))?.0, 404);
    eq!(off.post("/api/discord/unlink", json!({}))?.0, 401);
    eq!(page_get(&off, "code=x&state=y")?.status, 400);
    eq!(page_post(&off, "y", "yes", None)?.status, 400);
    // PYTHON NOTE: the docs say the interactions route exists only with the in-process bot on;
    // matchserver.py's `... and bot` is always true (a DiscordBot object), so it answers 401.
    eq!(off.post("/api/discord/interactions", json!({"type": 1}))?.0, 401);
    drop(off);

    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &[], &[])?;
    eq!(s.get("/api/discord/app")?, (200, json!({"client_id": "123"})));
    eq!(s.post("/api/discord/start", json!({"mode": "steal"}))?.0, 400);
    // 30 starts per 15 minutes per address.
    for i in 0..30 {
        let r = s.call("POST", "/api/discord/start", Some(&json!({"mode": "login"})), None, &[("X-Forwarded-For", "203.0.113.200")])?;
        eq!(r.0, 200, "start {i}");
    }
    let r = s.call("POST", "/api/discord/start", Some(&json!({"mode": "login"})), None, &[("X-Forwarded-For", "203.0.113.200")])?;
    eq!(r.0, 429, "{}", r.1);
    eq!(s.call("POST", "/api/discord/start", Some(&json!({"mode": "login"})), None, &[("X-Forwarded-For", "203.0.113.201")])?.0, 200);
    Ok(())
}

fn admin_reset_avatar(c: &Ctx) -> R {
    let d = Discord::start("")?;
    let s = with_discord(c, &d, true, &["--admins-file", "@admins.txt"], &[("admins.txt", "# admins\n1\n")])?;
    let boss = s.register("Boss_1")?;
    let erin = s.register("Erin")?;
    d.code("b", "1", "boss", Some("bb"));
    d.code("e", "7", "erin", Some("a7"));
    eq!(flow(&s, &d, "b", "link", Some(&boss), "yes")?.2["status"], json!("linked"));
    eq!(flow(&s, &d, "e", "link", Some(&erin), "yes")?.2["status"], json!("linked"));
    eq!(s.get("/api/players/Erin")?.1["avatar"], json!(pic("7", "a7")));
    eq!(s.post_t("/api/admin/players/Erin/reset-avatar", json!({}), &erin)?.0, 403);
    eq!(s.post_t("/api/admin/players/Erin/reset-avatar", json!({}), &boss)?, (200, json!({"username": "Erin"})));
    eq!(s.get("/api/players/Erin")?.1["avatar"], json!(""));
    eq!(s.post_t("/api/admin/players/Erin/reset-avatar", json!({}), &boss)?.0, 400, "no picture left");
    eq!(s.post_t("/api/admin/players/Nobody/reset-avatar", json!({}), &boss)?.0, 404);
    // Signing in with Discord again brings the same picture back: it stays off.
    eq!(flow(&s, &d, "e", "login", None, "yes")?.2["username"], json!("Erin"));
    eq!(s.get("/api/players/Erin")?.1["avatar"], json!(""));
    // A new picture on Discord shows.
    d.code("e", "7", "erin", Some("b7"));
    flow(&s, &d, "e", "login", None, "yes")?;
    eq!(s.get("/api/players/Erin")?.1["avatar"], json!(pic("7", "b7")));
    let log = s.get_t("/api/admin/log", &boss)?.1;
    ensure!(log["entries"][0]["action"] == json!("reset picture") && log["entries"][0]["target"] == json!("Erin"), "{log}");
    Ok(())
}

// ---------------------------------------------------------------------------------------------
// Pictures
// ---------------------------------------------------------------------------------------------

fn set_checked(s: &mut Server, name: &str, ago: f64) -> R {
    s.stop();
    let db = rusqlite::Connection::open(&s.db)?;
    db.execute("UPDATE users SET discord_checked = ?1 WHERE username = ?2", rusqlite::params![now_unix() - ago, name])?;
    drop(db);
    s.restart()
}

fn pictures(c: &Ctx) -> R {
    const SIX_H: f64 = 6.0 * 3600.0;
    const DAY: f64 = 24.0 * 3600.0;
    let d = Discord::start("")?;
    let mut s = with_discord(c, &d, true, &["--discord-bot-token-file", "@token", "--no-discord-bot"], &[])?;
    let token = s.register("Joe")?;
    let plain = s.register("Kim")?;
    d.code("c1", "9", "jo", Some("old"));
    eq!(flow(&s, &d, "c1", "link", Some(&token), "yes")?.2["status"], json!("linked"));
    d.users.lock().unwrap().insert("9".into(), json!({"id": "9", "username": "jo_new", "avatar": "new"}));
    // Just linked: not due, and opening RinkSide doesn't ask yet.
    s.get_t("/api/me", &token)?;
    std::thread::sleep(Duration::from_millis(2500));
    eq!(d.lookups("9"), 0);
    // Six hours on, opening RinkSide looks it up; the unlinked account never is.
    set_checked(&mut s, "Joe", SIX_H + 5.0)?;
    std::thread::sleep(Duration::from_millis(1500));
    eq!(d.lookups("9"), 0, "not due for the daily pass");
    s.get_t("/api/me", &token)?;
    s.get_t("/api/me", &plain)?;
    ensure!(wait_for(Duration::from_secs(8), || d.lookups("9") == 1), "no lookup after the poke");
    let new = pic("9", "new");
    ensure!(wait_for(Duration::from_secs(5), || s.get("/api/players/Joe").is_ok_and(|r| r.1["avatar"] == json!(new))));
    eq!(s.get_t("/api/me", &token)?.1["discord"]["name"], json!("jo_new"));
    std::thread::sleep(Duration::from_millis(2000));
    eq!(d.lookups("9"), 1, "looked up once");
    eq!(d.fake.hits_to("/api/v10/users/").len(), 1, "only the linked account");
    // Once a day, everyone linked; a Discord account that's gone keeps its last picture.
    d.users.lock().unwrap().clear();
    set_checked(&mut s, "Joe", DAY + 5.0)?;
    ensure!(wait_for(Duration::from_secs(8), || d.lookups("9") == 2), "no daily lookup");
    std::thread::sleep(Duration::from_millis(2500));
    eq!(d.lookups("9"), 2);
    eq!(s.get("/api/players/Joe")?.1["avatar"], json!(new));
    Ok(())
}

// ---------------------------------------------------------------------------------------------
// The bot
// ---------------------------------------------------------------------------------------------

fn key_of(secret: &[u8; 32]) -> SigningKey {
    SigningKey::from_bytes(secret)
}

fn key_hex(k: &SigningKey) -> String {
    hex::encode(k.verifying_key().to_bytes())
}

/// Sends a raw interaction body to /api/discord/interactions on `port`, signed (timestamp +
/// body) with `key` unless `sig` overrides the signature hex.
fn interact_raw(port: u16, raw: &[u8], key: &SigningKey, ts: i64, sig: Option<String>) -> R<(u16, Value)> {
    let ts = ts.to_string();
    let mut msg = ts.as_bytes().to_vec();
    msg.extend_from_slice(raw);
    let sig = sig.unwrap_or_else(|| hex::encode(key.sign(&msg).to_bytes()));
    let r = crate::http::request(port, "POST", "/api/discord/interactions",
                                 &[("Content-Type", "application/json"), ("X-Signature-Ed25519", &sig),
                                   ("X-Signature-Timestamp", &ts)], raw)?;
    Ok((r.status, r.json()))
}

fn now_s() -> i64 {
    now_unix() as i64
}

/// A slash command as Discord sends it: (the embed, whether only the asker sees it).
fn command(port: u16, key: &SigningKey, name: &str, user_id: &str, options: &[(&str, &str)]) -> R<(Value, bool)> {
    let body = json!({"type": 2, "data": {"name": name, "options": options.iter().map(|(k, v)| json!({"name": k, "value": v})).collect::<Vec<_>>()},
                      "member": {"user": {"id": user_id}}});
    let (st, a) = interact_raw(port, body.to_string().as_bytes(), key, now_s(), None)?;
    eq!((st, a["type"].clone()), (200, json!(4)), "{a}");
    Ok((a["data"]["embeds"][0].clone(), a["data"]["flags"] == json!(64)))
}

fn fields(embed: &Value) -> HashMap<String, String> {
    embed["fields"].as_array().into_iter().flatten()
        .map(|f| (f["name"].as_str().unwrap_or("").to_string(), f["value"].as_str().unwrap_or("").to_string())).collect()
}

fn ed25519_rfc(c: &Ctx) -> R {
    // RFC 8032 section 7.1, tests 1 and 2: the harness's signer first, then the server's check.
    let secret: [u8; 32] = hex::decode("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60").unwrap().try_into().unwrap();
    let key = key_of(&secret);
    eq!(key_hex(&key), "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a".to_string());
    eq!(hex::encode(key.sign(b"").to_bytes()), "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bac\
c61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b".to_string());
    let sig2 = "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e\
458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00";
    let s = c.start(Opts::new().args(["--discord-public-key", &key_hex(&key)]))?;
    let ping = br#"{"type": 1}"#;
    eq!(interact_raw(s.http_port, ping, &key, now_s(), None)?, (200, json!({"type": 1})));
    // Another key's signature, a flipped bit, a tampered body, an old or bad timestamp: refused.
    eq!(interact_raw(s.http_port, ping, &key_of(&[b'x'; 32]), now_s(), None)?.0, 401);
    let ts = now_s();
    let mut msg = ts.to_string().into_bytes();
    msg.extend_from_slice(ping);
    let mut sig = key.sign(&msg).to_bytes();
    sig[63] ^= 1;
    eq!(interact_raw(s.http_port, ping, &key, ts, Some(hex::encode(sig)))?.0, 401);
    sig[63] ^= 1;
    eq!(interact_raw(s.http_port, br#"{"type": 1 }"#, &key, ts, Some(hex::encode(sig)))?.0, 401);
    eq!(interact_raw(s.http_port, ping, &key, ts, Some(sig2.to_string()))?.0, 401);
    eq!(interact_raw(s.http_port, ping, &key, now_s() - 3600, None)?.0, 401);
    eq!(interact_raw(s.http_port, ping, &key, now_s(), Some("not hex".into()))?.0, 401);
    let r = crate::http::request(s.http_port, "POST", "/api/discord/interactions", &[("X-Signature-Ed25519", &hex::encode(sig)),
                                 ("X-Signature-Timestamp", "soon")], ping)?;
    eq!(r.status, 401);
    // Signed but not JSON, or not a command.
    eq!(interact_raw(s.http_port, b"not json", &key, now_s(), None)?.0, 400);
    eq!(interact_raw(s.http_port, br#"{"type": 3}"#, &key, now_s(), None)?, (400, json!({"error": "unsupported interaction"})));
    Ok(())
}

/// A bot server: in-process bot with key `k*32`, the site for links.
fn bot_server(c: &Ctx, d: &Discord, key: &SigningKey) -> R<Server> {
    let hexkey = key_hex(key);
    with_discord(c, d, false, &["--public-url", SITE, "--discord-client-id", "1", "--discord-bot-token-file", "@token",
                                "--discord-public-key", &hexkey], &[])
}

/// Ranked records written straight into the database while the server is stopped.
fn seed_stats(s: &mut Server, rows: &[(&str, i64, i64, i64)], link: Option<(&str, &str, &str)>) -> R {
    s.stop();
    let db = rusqlite::Connection::open(&s.db)?;
    for (name, rating, wins, losses) in rows {
        db.execute("INSERT OR REPLACE INTO stats (user_id, rating, games, wins, losses, draws, goals_for, goals_against, ranked_games) \
                    VALUES ((SELECT id FROM users WHERE username = ?1), ?2, 10, ?3, ?4, 1, 30, 20, 10)",
                   rusqlite::params![name, rating, wins, losses])?;
    }
    if let Some((name, id, avatar)) = link {
        db.execute("UPDATE users SET discord_id = ?1, discord_name = 'ace', discord_avatar = ?2 WHERE username = ?3",
                   rusqlite::params![id, avatar, name])?;
    }
    drop(db);
    s.restart()
}

fn bot_commands(c: &Ctx) -> R {
    let key = key_of(&[b'k'; 32]);
    let d = Discord::start("")?;
    let mut s = bot_server(c, &d, &key)?;
    let p = s.http_port;
    let (embed, private) = command(p, &key, "leaderboard", "500", &[])?;
    ensure!(embed["description"].as_str().unwrap_or("").contains("No one has placed yet"), "{embed}");
    ensure!(!private);
    let pic = "https://cdn.discordapp.com/avatars/500/a.png";
    let rows = [("Ace_1", 1520, 9, 0), ("Bob", 1310, 8, 1), ("Cyd", 1105, 7, 2), ("Dia", 950, 6, 3), ("Eddy", 880, 5, 4), ("Finn", 870, 4, 5)];
    for (name, ..) in rows {
        s.register(name)?;
    }
    s.register("Newbie")?;
    seed_stats(&mut s, &rows, Some(("Ace_1", "500", pic)))?;
    let p = s.http_port;
    let (embed, _) = command(p, &key, "leaderboard", "500", &[])?;
    let desc = embed["description"].as_str().unwrap_or("").to_string();
    let lines: Vec<&str> = desc.split('\n').collect();
    eq!(lines.len(), 5, "{desc}");
    ensure!(lines[0].contains("**1.** [Ace\\_1](https://example.org/player/Ace_1)  **1520**  Hall of Fame  (9-0-1)"), "{desc}");
    ensure!(!desc.contains("Finn"));
    eq!((embed["thumbnail"]["url"].clone(), embed["url"].clone()), (json!(pic), json!("https://example.org/#standings")));
    ensure!(embed["footer"]["text"].as_str().unwrap_or("").contains("after 5 ranked games"), "{embed}");
    // /stats with a name, without one (linked), unlinked, and someone who doesn't exist.
    let (embed, private) = command(p, &key, "stats", "500", &[("player", "bob")])?;
    eq!((embed["title"].clone(), private), (json!("Bob"), false));
    let f = fields(&embed);
    eq!((f["Rating"].as_str(), f["Rank"].as_str(), f["Record"].as_str()), ("1310", "All-Star", "8-1-1"));
    eq!((embed["thumbnail"]["url"].clone(), embed["color"].clone(), embed["url"].clone()),
        (json!("https://example.org/ranks/all-star.png"), json!(0x7A3FC0), json!("https://example.org/player/Bob")));
    let (embed, _) = command(p, &key, "stats", "500", &[])?;
    eq!((embed["title"].clone(), embed["thumbnail"]["url"].clone()), (json!("Ace_1"), json!(pic)));
    let (embed, private) = command(p, &key, "stats", "999", &[])?;
    let text = embed["description"].as_str().unwrap_or("");
    ensure!(private && embed["title"].as_str().unwrap_or("").contains("isn't linked") && text.contains("Link Discord")
            && text.contains("https://example.org/#signin"), "{embed}");
    let (embed, private) = command(p, &key, "stats", "500", &[("player", "nobody")])?;
    ensure!(private && embed["description"].as_str().unwrap_or("").contains("nobody"), "{embed}");
    // Placement players show their progress.
    let f = fields(&command(p, &key, "stats", "500", &[("player", "Newbie")])?.0);
    eq!(f["Placement"].as_str(), "0/5 games");
    let (embed, private) = command(p, &key, "whatever", "500", &[])?;
    ensure!(private && embed["title"] == json!("Unknown command"), "{embed}");
    let (embed, _) = command(p, &key, "lobbies", "500", &[])?;
    ensure!(embed["description"].as_str().unwrap_or("").contains("No games being played"), "{embed}");
    Ok(())
}

fn telemetry(s: &Server, rtt: i64) -> R {
    let now = now_s();
    let lines: Vec<String> = [0, 1].iter().map(|slot| json!({"v": 1, "src": "relay", "game": 7, "ts": now, "kind": "player",
        "slot": slot, "interval_s": 10, "rtt_ms": rtt, "jitter_ms": 4, "resend_requests": 0}).to_string()).collect();
    let r = s.raw("POST", "/api/server/telemetry", &[("X-Server-Key", KEY)], lines.join("\n").as_bytes())?;
    eq!(r.status, 200, "{}", r.text());
    Ok(())
}

fn presence(s: &Server) -> R {
    let report = json!({"players": {"Alice": "Playing", "bob": "Playing", "cy": "In menus"}, "rooms": [],
        "games": [{"id": "7", "mode": "Ranked", "playing": true, "minutes": 2, "capacity": 2, "players": ["Alice", "bob"], "clubs": null}]});
    eq!(s.key_post("/api/server/presence", report)?.0, 200);
    Ok(())
}

fn bot_status(c: &Ctx) -> R {
    let key = key_of(&[b'k'; 32]);
    let d = Discord::start("")?;
    let s = bot_server(c, &d, &key)?;
    // PYTHON NOTE: matchserver.py's in-process bot has no status source (LocalBotData has no
    // status()), so its /status always says "Status unavailable". rinkside-match answers from
    // its own /api/status (a fixed deviation): Blaze never reported here, so it is down.
    let (own, _) = command(s.http_port, &key, "status", "500", &[])?;
    if c.imp.kind == crate::server::Kind::Rust {
        eq!((own["title"].clone(), own["description"].clone()),
            (json!("RinkSide servers"), json!("**Down: Blaze (login and lobbies)**")), "{own}");
    } else {
        eq!(own["title"], json!("Status unavailable"), "{own}");
    }
    // /status from the bot service reading the server's /api/status: run it against the
    // server under test.
    let (st, api) = s.get("/api/status")?;
    eq!(st, 200);
    for k in ["uptime_s", "blaze", "matches", "tunnel_games", "latency", "release", "restart_at"] {
        ensure!(api.get(k).is_some(), "/api/status lacks {k}: {api}");
    }
    eq!((api["blaze"]["up"].clone(), api["latency"].clone(), api["tunnel_games"].clone(), api["restart_at"].clone()),
        (json!(false), json!(null), json!(0), json!(null)));
    let bot = Bot::start(c, &s.base(), Some(&s.db), &key)?;
    let p = bot.1;
    let status = || -> R<Value> { Ok(command(p, &key, "status", "500", &[])?.0) };
    // Blaze never reported: the match server is up but Blaze counts as down; no ping data.
    let first = status()?;
    let t0 = Instant::now();
    eq!((first["description"].clone(), first["color"].clone()), (json!("**Down: Blaze (login and lobbies)**"), json!(BOT_RED)));
    let f = fields(&first);
    ensure!(f["Blaze (login and lobbies)"].contains("Not responding") && f["Latency"].contains("No ping data")
            && f["Game tunnel"].contains("0 games connected"), "{first}");
    // Healthy: Blaze reports, a relay game with a 40 ms ping. The answer is reused for STATUS_TTL.
    presence(&s)?;
    telemetry(&s, 40)?;
    eq!(status()?, first, "cached for 20 s");
    let wait_past = |t: f64| std::thread::sleep(Duration::from_secs_f64((t - t0.elapsed().as_secs_f64()).max(0.0)));
    wait_past(21.0);
    let embed = status()?;
    let t1 = Instant::now();
    eq!((embed["description"].clone(), embed["color"].clone()), (json!("**All systems normal**"), json!(BOT_GREEN)), "{embed}");
    let f = fields(&embed);
    ensure!(f["Blaze (login and lobbies)"].contains("3 players online, 1 match in progress"), "{embed}");
    ensure!(f["Latency"].contains("**40 ms** average ping") && f["Match server"].contains("Answered in")
            && f["Game tunnel"].contains("0 games connected") && f["Release"].contains("Release"), "{embed}");
    ensure!(embed.get("timestamp").is_some() && !embed.to_string().contains("Alice"), "{embed}");
    // Cached: a new fact doesn't show until STATUS_TTL passes.
    telemetry(&s, 220)?;
    eq!(status()?, embed);
    let wait_t1 = |t: f64| std::thread::sleep(Duration::from_secs_f64((t - t1.elapsed().as_secs_f64()).max(0.0)));
    wait_t1(17.0);
    presence(&s)?;  // Blaze's next report (it sends every 20 s)
    wait_t1(21.0);
    let embed = status()?;
    let t2 = Instant::now();
    eq!((embed["description"].clone(), embed["color"].clone()), (json!("**Degraded: Players' connections are poor**"), json!(BOT_AMBER)));
    // A pending restart is a notice, not a fault.
    let (code, out) = s.oneshot(&["--announce-restart", "10"])?;
    eq!(code, 0, "{out}");
    std::thread::sleep(Duration::from_secs_f64((17.0 - t2.elapsed().as_secs_f64()).max(0.0)));
    presence(&s)?;
    telemetry(&s, 220)?;
    std::thread::sleep(Duration::from_secs_f64((21.0 - t2.elapsed().as_secs_f64()).max(0.0)));
    let embed = status()?;
    ensure!(fields(&embed)["Release"].contains("Restart announced for <t:"), "{embed}");
    eq!(embed["description"], json!("**Degraded: Players' connections are poor**"));
    Ok(())
}

fn bot_setup(c: &Ctx) -> R {
    // With the token and no public key, the bot learns the key from Discord and registers its
    // commands; with --no-discord-bot it does neither, but the picture refresh keeps the token.
    let key = key_of(&[b'q'; 32]);
    let d = Discord::start(&key_hex(&key))?;
    let on = with_discord(c, &d, false, &["--discord-client-id", "1", "--discord-bot-token-file", "@token"], &[])?;
    ensure!(wait_for(Duration::from_secs(8), || !d.fake.hits_to("/api/v10/applications/1/commands").is_empty()), "no commands registered");
    let put = d.fake.hits_to("/api/v10/applications/1/commands").remove(0);
    eq!(put.method, "PUT");
    let names: Vec<String> = put.json().as_array().into_iter().flatten().map(|c| c["name"].as_str().unwrap_or("").to_string()).collect();
    eq!(names, vec!["leaderboard", "lobbies", "stats", "status"]);
    let want = format!("Bot {BOT_TOKEN}");
    eq!(put.header("Authorization"), Some(want.as_str()));
    ensure!(!d.fake.hits_to("/api/v10/applications/@me").is_empty());
    eq!(interact_raw(on.http_port, br#"{"type": 1}"#, &key, now_s(), None)?, (200, json!({"type": 1})), "the learned key");
    drop(on);

    let d = Discord::start(&key_hex(&key))?;
    let mut quiet = with_discord(c, &d, false, &["--discord-client-id", "1", "--discord-bot-token-file", "@token", "--no-discord-bot"], &[])?;
    quiet.register("user_1")?;
    quiet.stop();
    let db = rusqlite::Connection::open(&quiet.db)?;
    db.execute("UPDATE users SET discord_id = '77', discord_checked = 0 WHERE username = 'user_1'", [])?;
    drop(db);
    d.users.lock().unwrap().insert("77".into(), json!({"id": "77", "username": "u1", "avatar": "h"}));
    quiet.restart()?;
    ensure!(wait_for(Duration::from_secs(8), || d.lookups("77") == 1), "the picture refresh is on");
    ensure!(wait_for(Duration::from_secs(5), || quiet.get("/api/players/user_1").is_ok_and(|r| r.1["avatar"] == json!(pic("77", "h")))));
    eq!(d.fake.hits_to("/api/v10/applications").len(), 0, "--no-discord-bot registers nothing");
    // PYTHON NOTE: the in-process route stays (see routes); unsigned or no key known: 401.
    eq!(interact_raw(quiet.http_port, br#"{"type": 1}"#, &key, now_s(), None)?.0, 401);
    Ok(())
}

/// The bot as its own service (production's nhl-bot), killed when dropped: discordbot.py, or
/// rinkside-bot (beside the Rust server's executable) when the implementation under test is Rust.
struct Bot(Child, u16);

impl Bot {
    fn start(c: &Ctx, match_server: &str, db: Option<&Path>, key: &SigningKey) -> R<Bot> {
        let port = free_port();
        let mut cmd = if c.imp.kind == crate::server::Kind::Rust {
            let exe = c.imp.program.with_file_name(if cfg!(windows) { "rinkside-bot.exe" } else { "rinkside-bot" });
            ensure!(exe.is_file(), "no {} (cargo build --release -p rinkside-match)", exe.display());
            std::process::Command::new(exe)
        } else {
            let py = crate::server::Impl::python()?;
            let mut cmd = std::process::Command::new(&py.program);
            cmd.arg("-B").arg(repo_root().join("online/matchserver/discordbot.py"));
            for (k, v) in &py.env {
                cmd.env(k, v);
            }
            cmd
        };
        cmd.args(["--match-server", match_server, "--port", &port.to_string(), "--host", "127.0.0.1",
                  "--public-url", SITE, "--discord-public-key", &key_hex(key)])
            .current_dir(repo_root()).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
        if let Some(db) = db {
            cmd.arg("--db").arg(db);
        }
        let child = crate::proc::spawn(&mut cmd)?;
        let bot = Bot(child, port);
        ensure!(wait_for(Duration::from_secs(15), || crate::http::request(port, "POST", "/api/discord/interactions", &[], b"{}").is_ok()),
                "the bot service did not start");
        Ok(bot)
    }
}

impl Drop for Bot {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

fn bot_service(c: &Ctx) -> R {
    let key = key_of(&[b'k'; 32]);
    let mut s = c.server()?;
    s.register("Ace_1")?;
    seed_stats(&mut s, &[("Ace_1", 1520, 9, 0)], Some(("Ace_1", "500", "https://cdn.discordapp.com/a.png")))?;
    let bot = Bot::start(c, &s.base(), Some(&s.db), &key)?;
    let ask = |name: &str, user: &str, opts: &[(&str, &str)]| command(bot.1, &key, name, user, opts);
    let (lb, _) = ask("leaderboard", "500", &[])?;
    ensure!(lb["description"].as_str().unwrap_or("").contains("[Ace\\_1](https://example.org/player/Ace_1)"), "{lb}");
    ensure!(lb["footer"]["text"].as_str().unwrap_or("").contains("after 5 ranked games"), "{lb}");
    eq!(ask("stats", "500", &[])?.0["title"], json!("Ace_1"), "linked: the Discord id from the database");
    eq!(ask("stats", "500", &[("player", "ace_1")])?.0["fields"][0]["value"], json!("1520"));
    let (none, private) = ask("stats", "999", &[])?;
    ensure!(private && none["title"].as_str().unwrap_or("").contains("isn't linked"), "{none}");
    let (nobody, private) = ask("stats", "500", &[("player", "nobody")])?;
    ensure!(private && nobody["title"] == json!("No player by that name"), "{nobody}");
    ensure!(ask("lobbies", "500", &[])?.0["description"].as_str().unwrap_or("").contains("No games being played"));
    let st = ask("status", "500", &[])?.0;
    eq!(st["description"], json!("**Down: Blaze (login and lobbies)**"), "{st}");
    // Unsigned: refused.
    eq!(crate::http::request(bot.1, "POST", "/api/discord/interactions", &[], b"{}")?.status, 401);
    // The match server can't be reached: still an answer.
    let down = Bot::start(c, &format!("http://127.0.0.1:{}", free_port()), None, &key)?;
    let st = command(down.1, &key, "status", "500", &[])?.0;
    eq!((st["description"].clone(), st["color"].clone()), (json!("**Down: Match server**"), json!(BOT_RED)));
    let f = fields(&st);
    eq!(f["Match server"].as_str(), "Not reachable");
    ensure!(st["footer"]["text"].as_str().unwrap_or("").contains("whole server is down"));
    let _ = T;
    Ok(())
}
