//! The UDP game tunnel (packet kinds 1-15, verified games, friends, invites, messages, voice),
//! the split roles (--role api + --role tunnel, their control HTTP and lookups), several
//! tunnels merged, and the two implementations mixed (production swaps them one at a time).

use crate::check::{Check, Ctx};
use crate::http::{self, Fake, Reply};
use crate::server::{Impl, Opts, Server, KEY};
use crate::udp::{name_at, packet, u16_at, u32_at, u64_at, Game};
use crate::util::{sleep_ms, wait_for, xuid_for, Fail, R};
use crate::{ensure, eq};
use serde_json::{json, Value};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const MS: &str = "test_matchserver.MatchServerTest.";

pub fn checks() -> Vec<Check> {
    vec![
        Check { name: "tunnel.hello_and_data", covers: &["test_matchserver.MatchServerTest.test_game_tunnel"], run: hello_and_data },
        Check { name: "tunnel.dropped_datagrams", covers: &[], run: dropped_datagrams },
        Check { name: "tunnel.keepalive_and_online_ttl", covers: &[], run: keepalive },
        Check { name: "tunnel.per_ip_limit", covers: &[], run: many_endpoints },
        Check { name: "tunnel.address_probes_limit", covers: &[], run: probes },
        Check { name: "tunnel.xuid_takeover_rules", covers: &[], run: takeover },
        Check { name: "tunnel.friends_invites_messages",
                covers: &["test_matchserver.MatchServerTest.test_tunnel_friends_and_invites"], run: friends_invites },
        Check { name: "tunnel.voice", covers: &["test_matchserver.MatchServerTest.test_tunnel_voice"], run: voice },
        Check { name: "tunnel.verify_route", covers: &[], run: verify_route },
        Check { name: "tunnel.lookup_route", covers: &[], run: lookup_route },
        Check { name: "friends.routes", covers: &[], run: friends_routes },
        Check { name: "friends.max_friends", covers: &[], run: max_friends },
        Check { name: "split.api_restart_keeps_forwarding",
                covers: &["test_split.SplitTest.test_api_restart_keeps_forwarding"], run: split_api_restart },
        Check { name: "split.lookups_go_to_the_api", covers: &["test_split.SplitTest.test_lookups_go_to_the_api"],
                run: split_lookups },
        Check { name: "split.outdated_and_renamed", covers: &["test_split.SplitTest.test_outdated_and_renamed"],
                run: split_outdated_renamed },
        Check { name: "split.control_needs_the_key", covers: &["test_split.SplitTest.test_control_needs_the_key"],
                run: split_control_key },
        Check { name: "split.tunnels_merge", covers: &["test_split.MergedTunnelsTest.test_states_merge_and_a_quiet_tunnel_drops_out"],
                run: tunnels_merge },
        Check { name: "mixed.tunnel_and_api_other_impl", covers: &[], run: mixed },
    ]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[
    ("test_matchserver.MatchServerTest.test_voice_index_follows_games",
     "checks Tunnel._voice_games, the fan-out index; its observable effect (who hears a frame after joins, moves and leaves) is tunnel.voice"),
];

// --- helpers -----------------------------------------------------------------------------------

fn cat(parts: &[&[u8]]) -> Vec<u8> {
    parts.concat()
}

/// A signed-up player's game registered with its ticket.
fn player_game(s: &Server, name: &str) -> R<(String, Game)> {
    let token = s.register(name)?;
    let ticket = s.ticket(&token, json!({}))?;
    Ok((token, Game::join(s.tunnel_port, xuid_for(name), &ticket)?))
}

fn presence(s: &Server, body: Value) -> R<Value> {
    let (st, b) = s.key_post("/api/server/presence", body)?;
    eq!(st, 200, "{b}");
    Ok(b)
}

fn verify(s: &Server, xuid: u64, ip: &str) -> R<Value> {
    Ok(s.key_get(&format!("/api/server/verify?xuid={xuid}&ip={ip}"))?.1)
}

/// INVITE-ACK (kind 9): (id, status).
fn ack(g: &Game) -> R<(u32, u8)> {
    let d = g.expect(9)?;
    Ok((u32_at(&d, 8), d[12]))
}

fn invite(g: &Game, id: u32, to: u64, info: &[u8]) -> R {
    g.send(7, &cat(&[&id.to_le_bytes(), &to.to_le_bytes(), &[info.len() as u8], info]))
}

fn message(g: &Game, id: u32, to: u64, text: &str) -> R {
    g.send(14, &cat(&[&id.to_le_bytes(), &to.to_le_bytes(), &(text.len() as u16).to_le_bytes(), text.as_bytes()]))
}

/// VOICE-JOIN; returns the VOICE-ROSTER answer.
fn vjoin(g: &Game, game: u64, flags: u8, side: Option<u8>) -> R<Vec<u8>> {
    let mut b = cat(&[&game.to_le_bytes(), &[flags]]);
    if let Some(s) = side {
        b.push(s);
    }
    g.send(12, &b)?;
    g.expect(13)
}

/// (game id, status, count) of a VOICE-ROSTER.
fn roster_head(d: &[u8]) -> (u64, u8, u8) {
    (u64_at(d, 8), d[16], d[17])
}

/// Roster entries: xuid -> (side, voice on).
fn roster_entries(d: &[u8]) -> Vec<(u64, String, u8, u8)> {
    (0..d[17] as usize).map(|i| {
        let at = 18 + i * 26;
        (u64_at(d, at), name_at(d, at + 8, 16), d[at + 24], d[at + 25])
    }).collect()
}

fn voice_pkt(game: u64, seq: u16, flags: u8, payload: &[u8]) -> Vec<u8> {
    cat(&[&game.to_le_bytes(), &seq.to_le_bytes(), &[flags, 0], payload])
}

fn silent_all(games: &[&Game]) -> R {
    for g in games {
        g.silent()?;
    }
    Ok(())
}

/// The league template of test_gmconnected.template(): two NHL teams, two AHL affiliates.
fn gmc_template() -> Value {
    let player = |pid: i64, team: i64, org: i64, pos: i64, status: i64| {
        let mut rec = json!({"bio": {"playerId": pid, "teamID": team, "proTeamID": org, "position": pos, "firstname": "P",
            "lastname": format!("N{pid}"), "birthYear": 1990, "contCurrVal": 200, "contCurr2Way": 0, "contStatus": status}});
        if pos == 4 {
            rec["attributesGoalie"] = json!({"g_overall": 40});
        } else {
            rec["attributesSkater"] = json!({"p_overall": 40});
        }
        rec
    };
    let teams: Vec<Value> = (0..4i64).map(|t| {
        let mut ids = vec![t * 10, t * 10 + 1];
        ids.extend(std::iter::repeat_n(-1, 38));
        json!({"teamId": t, "fullname": format!("Team {t}"), "cityname": format!("City {t}"), "artabbr": format!("T{t}"),
               "artID": t, "league": if t < 2 { 0 } else { 1 }, "ahlAffiliate": if t < 2 { t + 2 } else { -1 },
               "roster": {"numPlayers": 2, "teamId": t, "playerID": ids}})
    }).collect();
    let mut players: Vec<Value> = (0..4i64).flat_map(|t| (0..2i64).map(move |k| (t, k)))
        .map(|(t, k)| player(t * 10 + k, t, t % 2, if k == 1 { 4 } else { 0 }, 0)).collect();
    players.extend((0..5).map(|k| player(100 + k, -1, -1, 0, -1)));
    json!({"teams": teams, "players": players, "nhlTeams": 2,
           "schedule": [{"league": 0, "homeTeamId": 0, "awayTeamId": 1, "month": 9, "day": 9, "round": 0},
                        {"league": 0, "homeTeamId": 1, "awayTeamId": 0, "month": 1, "day": 4, "round": 0}],
           "gmdata": [{"competitionId": 0, "teamId": 0, "salary": 5}, {"competitionId": 0, "teamId": 1, "salary": 6}],
           "draftpicks": (0..4).map(|k| json!({"competitionId": 0, "consoleKey": k, "owner": k % 2, "year": 2016, "round": 1}))
               .collect::<Vec<_>>(),
           "rookies": [{"playerId": 100, "posType": 0, "isFranchise": 0}],
           "strategies": [{"teamId": 0, "defense": 1}, {"teamId": 1, "defense": 2}],
           "arenas": [{"arenaid": 0, "arenaName": "A"}, {"arenaid": 1, "arenaName": "B"}]})
}

/// A GM Connected request as the game sends it, with the player's game ticket.
fn gmc(s: &Server, ticket: &str, method: &str, path: &str, body: Option<Value>) -> R<(u16, Value)> {
    let raw = body.map(|b| b.to_string().into_bytes()).unwrap_or_default();
    let r = s.raw(method, &format!("/nhl16_hm/2016/{path}"), &[("X-RinkSide-Ticket", ticket)], &raw)?;
    Ok((r.status, r.json()))
}

fn new_league(s: &Server, ticket: &str, name: &str) -> R<i64> {
    let (st, b) = gmc(s, ticket, "POST", "protected/global/competition/add", Some(json!({"name": name, "teamid": 0})))?;
    eq!(st, 200, "{b}");
    b["competitionId"].as_i64().ok_or_else(|| Fail(format!("no league id: {b}")))
}

/// League names in a player's Search Leagues order (invited first).
fn league_order(s: &Server, ticket: &str) -> R<Vec<String>> {
    let (st, b) = gmc(s, ticket, "GET", "global/competition/list", None)?;
    eq!(st, 200, "{b}");
    Ok(b["competition"].as_array().cloned().unwrap_or_default().iter()
        .map(|c| c["name"].as_str().unwrap_or("").to_string()).collect())
}

// --- the tunnel, one process -------------------------------------------------------------------

fn hello_and_data(c: &Ctx) -> R {
    let s = c.server()?;
    let port = s.tunnel_port;
    // Game data goes through for games a ticket proved.
    let (_, a) = player_game(&s, "TunA")?;
    // A restarted game (new endpoint) while the old registration lives gets another address,
    // and keeps it when it re-registers (its keepalive).
    let a2 = Game::join(port, xuid_for("TunA"), "")?;
    ensure!(a2.vip != a.vip, "{:?}", a2.vip);
    eq!(a2.hello(8, "")?, a2.vip);
    drop(a2);
    let (_, b) = player_game(&s, "TunB")?;
    ensure!(a.vip != b.vip);
    eq!(&a.vip[..2], &[10u8, 66][..]);
    eq!(&b.vip[..2], &[10u8, 66][..]);
    // DATA out: dest address, u16 dest port, u16 source port; in: source address, u16 source port, u16 dest port.
    a.send(4, &cat(&[&b.vip, &3074u16.to_le_bytes(), &1000u16.to_le_bytes(), b"hello"]))?;
    let d = b.expect(4)?;
    eq!(&d[8..12], &a.vip[..]);
    eq!((u16_at(&d, 12), u16_at(&d, 14)), (1000, 3074));
    eq!(&d[16..], &b"hello"[..]);
    // MAX_DATAGRAM (2048): the game's largest datagram (1264 bytes) plus the 16-byte header goes whole.
    a.send(4, &cat(&[&b.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), &[7u8; 1264]]))?;
    eq!(b.expect(4)?.len(), 16 + 1264, "a large datagram forwarded whole");
    a.send(4, &cat(&[&b.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), &[7u8; 2000]]))?;
    eq!(b.expect(4)?.len(), 16 + 2000, "up to MAX_DATAGRAM");
    // An unverified game's data is dropped, also from a registered endpoint.
    let u = Game::join(port, xuid_for("Nobody_1"), "")?;
    u.send(4, &cat(&[&b.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), b"x"]))?;
    b.silent()?;
    a.send(4, &cat(&[&u.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), b"to u"]))?;
    eq!(&u.expect(4)?[16..], &b"to u"[..], "a verified game reaches an unverified one");
    Ok(())
}

/// A game registering from a loopback address of its own (127.0.0.N): its WELCOME, if any.
fn game_from(ip: &str, port: u16, xuid: u64, ticket: &str) -> R<(Game, Option<[u8; 4]>)> {
    let sock = std::net::UdpSocket::bind((ip, 0))?;
    let mut g = Game { sock, port, xuid, vip: [0; 4] };
    g.sock.send_to(&crate::udp::hello(7, xuid, ticket), ("127.0.0.1", port))?;
    let got = g.recv_within(Duration::from_millis(700)).filter(|d| d.len() >= 16 && d[4] == 2).map(|d| {
        let mut v = [0u8; 4];
        v.copy_from_slice(&d[12..16]);
        v
    });
    if let Some(v) = got {
        g.vip = v;
    }
    Ok((g, got))
}

fn takeover(c: &Ctx) -> R {
    // Who holds an XUID: an unverified HELLO never takes a verified game's place; a ticket that
    // proves the account does (the newest verified wins); a known endpoint changing XUID re-registers.
    let s = c.server()?;
    let port = s.tunnel_port;
    let (token, a) = player_game(&s, "Holder_1")?;
    let x = xuid_for("Holder_1");
    let thief = Game::join(port, x, "")?;
    eq!(verify(&s, x, "127.0.0.1")?, json!({"verified": true, "username": "Holder_1"}));
    // An invite to the account still reaches the verified game, not the copy.
    let (_, friend) = player_game(&s, "Friend_1")?;
    let ft = s.login("Friend_1", crate::server::PW)?;
    s.post_t("/api/friends", json!({"username": "Holder_1"}), &ft)?;
    s.post_t("/api/friends", json!({"username": "Friend_1"}), &token)?;
    invite(&friend, 3, x, b"")?;
    eq!(a.expect(8)?[4], 8);
    eq!(ack(&friend)?, (3, 0));
    thief.silent()?;
    // A second copy with the account's ticket takes over; the first is no longer the account's.
    let ticket = s.ticket(&token, json!({}))?;
    let a2 = Game::join(port, x, &ticket)?;
    ensure!(wait_for(Duration::from_secs(3), || verify(&s, x, "127.0.0.1").is_ok_and(|v| v["verified"] == json!(true))));
    invite(&friend, 4, x, b"")?;
    eq!(a2.expect(8)?[4], 8, "the newest verified copy gets the invite");
    eq!(ack(&friend)?, (4, 0));
    a.silent()?;
    // The displaced game can't send data any more.
    a.send(4, &cat(&[&friend.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), b"x"]))?;
    friend.silent()?;
    // A known endpoint's HELLO with another XUID re-registers: the old XUID's verification goes.
    a2.sock.send_to(&crate::udp::hello(9, xuid_for("Other_1"), ""), ("127.0.0.1", port))?;
    a2.expect(2)?;
    eq!(verify(&s, x, "127.0.0.1")?["verified"], json!(false));
    Ok(())
}

fn probes(c: &Ctx) -> R {
    // TUNNEL_PROBES (64): a new game tries 64 addresses (xuid + i * 7919, mod 62500); when live
    // games hold them all it gets no WELCOME. 64 blockers from two loopback addresses (32 each,
    // TUNNEL_PER_IP), the newcomer from a third.
    let s = c.server()?;
    let target: u64 = xuid_for("Probe_1");
    let mut blockers = Vec::new();
    for i in 0..64u64 {
        let ip = if i < 32 { "127.0.0.1" } else { "127.0.0.2" };
        let (g, w) = game_from(ip, s.tunnel_port, target + i * 7919, "")?;
        ensure!(w.is_some(), "blocker {i} got no WELCOME");
        blockers.push(g);
    }
    let (_, w) = game_from("127.0.0.3", s.tunnel_port, target, "")?;
    eq!(w, None, "every address it may take is held");
    drop(blockers.pop());
    // The quiet one still holds its address until TUNNEL_IDLE_TTL: still no room.
    let (_, w) = game_from("127.0.0.3", s.tunnel_port, target, "")?;
    eq!(w, None);
    Ok(())
}

fn dropped_datagrams(c: &Ctx) -> R {
    let s = c.server()?;
    let port = s.tunnel_port;
    let data = |to: &[u8; 4]| cat(&[to, &1u16.to_le_bytes(), &2u16.to_le_bytes(), b"x"]);
    // Unverified games (no ticket) can't send data either (tunnel.hello_and_data); these two are
    // verified so the rest is about the packets themselves.
    let a = { let t = s.register("user_1")?; Game::join(port, xuid_for("user_1"), &s.ticket(&t, json!({}))?)? };
    let b = { let t = s.register("user_2")?; Game::join(port, xuid_for("user_2"), &s.ticket(&t, json!({}))?)? };
    // An endpoint that never registered can't send.
    let stranger = Game::socket(port)?;
    stranger.send(4, &data(&b.vip))?;
    b.silent()?;
    // To an address nobody holds, too short, bad magic, an unknown kind: nothing happens.
    a.send(4, &data(&[10, 66, 250, 250]))?;
    a.send(4, &cat(&[&b.vip, &[1, 0]]))?;
    a.send_raw(&cat(&[b"XXXX", &[4, 0, 0, 0], &b.vip, &[1, 0, 2, 0], b"x"]))?;
    a.send_raw(b"NHL")?;
    a.send(99, b"whatever")?;
    a.send(1, &[1, 2, 3])?; // a HELLO too short to register
    b.silent()?;
    a.silent()?;
    // Still forwarding after all that.
    a.send(4, &data(&b.vip))?;
    let d = b.expect(4)?;
    eq!(&d[8..12], &a.vip[..], "the source is always the sender's own address");
    // FRIENDS? from an unregistered endpoint gets no answer.
    stranger.send(5, &9u32.to_le_bytes())?;
    stranger.silent()?;
    // An unverified game: FRIENDS? is an empty list at once, INVITE and MESSAGE status 2.
    let u = Game::join(port, xuid_for("user_3"), "")?;
    u.send(5, &11u32.to_le_bytes())?;
    let f = u.expect(6)?;
    eq!((u32_at(&f, 8), f[12]), (11, 0));
    invite(&u, 12, xuid_for("user_1"), b"")?;
    eq!(ack(&u)?, (12, 2));
    message(&u, 13, xuid_for("user_1"), "hi")?;
    eq!(ack(&u)?, (13, 2));
    a.silent()?;
    Ok(())
}

fn keepalive(c: &Ctx) -> R {
    // TUNNEL_ONLINE_TTL (30 s): a game that keeps sending KEEPALIVE (kind 3) stays online and
    // verified; one that goes quiet drops out of /api/summary's count and the Blaze sign-in.
    let s = c.server()?;
    let (_, kept) = player_game(&s, "Kept_1")?;
    let (_, quiet) = player_game(&s, "Quiet_1")?;
    eq!(s.get("/api/summary")?.1["online"], json!(2));
    let end = Instant::now() + Duration::from_secs(33);
    while Instant::now() < end {
        kept.send(3, &[])?;
        sleep_ms(3000);
    }
    eq!(s.get("/api/summary")?.1["online"], json!(1));
    eq!(verify(&s, xuid_for("Kept_1"), "127.0.0.1")?["verified"], json!(true));
    eq!(verify(&s, xuid_for("Quiet_1"), "127.0.0.1")?["verified"], json!(false));
    // Still registered (within TUNNEL_IDLE_TTL 60 s): a re-register keeps its address.
    let vip = quiet.vip;
    eq!(quiet.hello(9, "")?, vip);
    Ok(())
}

fn many_endpoints(c: &Ctx) -> R {
    // TUNNEL_PER_IP (32) live registrations per source address: 32 games behind one address
    // register, get addresses of their own and forward; the 33rd gets no WELCOME (it plays direct),
    // while another address still registers.
    let s = c.server()?;
    let games: Vec<Game> = (0..32).map(|i| {
        let name = format!("user_{i}");
        let t = s.register(&name)?;
        Game::join(s.tunnel_port, xuid_for(&name), &s.ticket(&t, json!({}))?)
    }).collect::<R<_>>()?;
    let mut vips: Vec<[u8; 4]> = games.iter().map(|g| g.vip).collect();
    vips.sort();
    vips.dedup();
    eq!(vips.len(), 32);
    let (_, w) = game_from("127.0.0.1", s.tunnel_port, xuid_for("user_99"), "")?;
    eq!(w, None, "a 33rd game from one address");
    let (_, w) = game_from("127.0.0.2", s.tunnel_port, xuid_for("user_99"), "")?;
    ensure!(w.is_some(), "another address registers");
    // A registered game's re-register (its keepalive) is no new registration.
    eq!(games[0].hello(8, "")?, games[0].vip);
    for (i, g) in games.iter().enumerate() {
        let to = &games[(i + 1) % games.len()];
        g.send(4, &cat(&[&to.vip, &1u16.to_le_bytes(), &2u16.to_le_bytes(), &(i as u32).to_le_bytes()]))?;
    }
    for (i, g) in games.iter().enumerate() {
        let d = g.expect(4)?;
        let from = (i + games.len() - 1) % games.len();
        eq!(u32_at(&d, 16), from as u32);
    }
    eq!(s.get("/api/summary")?.1["online"], json!(33));
    Ok(())
}

fn friends_invites(c: &Ctx) -> R {
    let s0 = c.server()?;
    let tpl = s0.dir.join("tpl.json");
    std::fs::write(&tpl, gmc_template().to_string())?;
    drop(s0);
    let s = c.start(Opts::new().arg("--gmc-template").arg(tpl.to_string_lossy().to_string()))?;
    let port = s.tunnel_port;
    let (ta, tb, tc) = (s.register("Alice")?, s.register("Bob")?, s.register("Cara")?);
    let (td, te) = (s.register("Dan")?, s.register("Eve")?);
    for (t, other) in [(&ta, "Bob"), (&tb, "Alice"), (&ta, "Eve"), (&te, "Alice")] {
        eq!(s.post_t("/api/friends", json!({"username": other}), t)?.0, 200);
    }
    let (xa, xb, xc, xd, xe) = (xuid_for("Alice"), xuid_for("Bob"), xuid_for("Cara"), xuid_for("Dan"), xuid_for("Eve"));
    let ticket = |t: &str| s.ticket(t, json!({}));

    // A game claiming Alice's XUID with no ticket, or with Bob's, proves nothing.
    let fake = Game::join(port, xa, "")?;
    eq!(verify(&s, xa, "127.0.0.1")?, json!({"verified": false, "username": null}));
    fake.send(5, &41u32.to_le_bytes())?;
    let d = fake.expect(6)?;
    eq!((u32_at(&d, 8), d[12]), (41, 0), "an unverified game has no friends");
    fake.send(7, &cat(&[&3u32.to_le_bytes(), &xb.to_le_bytes(), &[0]]))?;
    eq!(ack(&fake)?, (3, 2), "an unverified game can't invite");
    drop(fake);
    let fake = Game::join(port, xa, &ticket(&tb)?)?;
    eq!(verify(&s, xa, "127.0.0.1")?["verified"], json!(false));
    drop(fake);

    let a = Game::join(port, xa, &ticket(&ta)?)?;
    let b = Game::join(port, xb, &ticket(&tb)?)?;
    let cg = Game::join(port, xc, &ticket(&tc)?)?;
    let dg = Game::join(port, xd, &ticket(&td)?)?;
    eq!(verify(&s, xa, "127.0.0.1")?, json!({"verified": true, "username": "Alice"}));
    eq!(verify(&s, xa, "192.0.2.9")?["verified"], json!(false));
    eq!(s.get(&format!("/api/server/verify?xuid={xa}&ip=127.0.0.1"))?.0, 403);

    // FRIENDS: count, then (u64 xuid, u8 flags, char name[16]) each.
    a.send(5, &42u32.to_le_bytes())?;
    let d = a.expect(6)?;
    eq!((u32_at(&d, 8), d[12]), (42, 2));
    let entries: Vec<(u64, u8, String)> = (0..2).map(|i| (u64_at(&d, 13 + i * 25), d[21 + i * 25], name_at(&d, 22 + i * 25, 16))).collect();
    eq!(entries, vec![(xb, 1, "Bob".to_string()), (xe, 0, "Eve".to_string())]);
    let fr = s.get_t("/api/friends", &ta)?.1;
    eq!(fr["friends"][0], json!({"username": "Bob", "online": true, "status": "In menus", "avatar": ""}));
    eq!(fr["friends"][1]["online"], json!(false));

    // INVITE to a friend in the game: delivered with the session info; no mode known: no "what".
    let info: Vec<u8> = (0..60).collect();
    invite(&a, 5, xb, &info)?;
    let d = b.expect(8)?;
    eq!((u32_at(&d, 8), u64_at(&d, 12), name_at(&d, 20, 16)), (5, xa, "Alice".to_string()));
    eq!(&d[37..37 + d[36] as usize], &info[..]);
    eq!(d[37 + info.len()], 0);
    eq!(ack(&a)?, (5, 0));
    // From a Versus lobby: the invite says so.
    presence(&s, json!({"players": {"Alice": "Lobby: Versus", "Bob": "In menus"}}))?;
    invite(&a, 15, xb, &info)?;
    let d = b.expect(8)?;
    let at = 37 + info.len();
    eq!(String::from_utf8_lossy(&d[at + 1..at + 1 + d[at] as usize]), "a Versus game");
    eq!(ack(&a)?, (15, 0));
    presence(&s, json!({"players": {"Alice": "In menus", "Bob": "In menus"}}))?;
    // A friend not in the game: status 1. Not friends: 2.
    invite(&a, 16, xe, &[])?;
    eq!(ack(&a)?, (16, 1));
    invite(&cg, 6, xa, &[])?;
    eq!(ack(&cg)?, (6, 2));
    a.silent()?;

    // GMs of one GM Connected league: delivered, friends or not.
    let (tka, tkc) = (ticket(&ta)?, ticket(&tc)?);
    let owls = new_league(&s, &tkc, "Owls")?;
    let (st, asked) = gmc(&s, &tka, "GET", &format!("protected/competition/{owls}/member/1/join"), None)?;
    eq!((st, asked["member"][0]["role"].clone()), (200, json!("pending")), "{asked}");
    let (_, mail) = gmc(&s, &tkc, "GET", &format!("protected/competition/{owls}/mailboxitem/list?mailBoxItemType=join"), None)?;
    let mid = mail["mailBoxItem"][0]["mailBoxItemId"].as_i64().unwrap_or(-1);
    eq!(gmc(&s, &tkc, "GET", &format!("protected/competition/{owls}/member/{mid}/approve"), None)?.0, 200, "{mail}");
    let (_, joined) = gmc(&s, &tka, "GET", &format!("protected/competition/{owls}/member/info"), None)?;
    eq!(joined["member"][0]["role"], json!("gm"), "{joined}");
    invite(&cg, 7, xa, &[])?;
    let d = a.expect(8)?;
    eq!((u32_at(&d, 8), u64_at(&d, 12)), (7, xc));
    eq!(ack(&cg)?, (7, 0));
    // Alice leaves the league: refused again.
    let member = joined["member"][0]["id"].as_i64().unwrap_or(-1);
    eq!(gmc(&s, &tka, "GET", &format!("protected/competition/{owls}/member/{member}/delete"), None)?.0, 200);
    invite(&cg, 70, xa, &[])?;
    eq!(ack(&cg)?, (70, 2));

    // Players in one lobby room (Blaze presence): delivered; in different rooms: refused.
    let room = json!({"name": "Team Play Lobby", "kind": "team_play", "members": ["Alice", "Cara"]});
    presence(&s, json!({"players": {"Alice": "In menus", "Cara": "In menus"}, "rooms": [room]}))?;
    invite(&cg, 8, xa, &[])?;
    eq!((u32_at(&a.expect(8)?, 8), ack(&cg)?), (8, (8, 0)));
    let mut alone = room.clone();
    alone["members"] = json!(["Alice"]);
    presence(&s, json!({"players": {"Alice": "In menus", "Cara": "In menus"}, "rooms": [alone]}))?;
    invite(&cg, 9, xa, &[])?;
    eq!(ack(&cg)?, (9, 2));

    // MESSAGE (GM Connected's Invite Friends) to a friend: delivered with the league it names,
    // and the league service keeps the invite (the friend's Search Leagues lists it first).
    let (tkb, tkd, tke) = (ticket(&tb)?, ticket(&td)?, ticket(&te)?);
    new_league(&s, &tkd, "Alpha")?;
    new_league(&s, &tka, "Pros")?;
    eq!(league_order(&s, &tkb)?, vec!["Owls", "Alpha", "Pros"]);
    let text = "Join my new league Pros.";
    message(&a, 21, xb, text)?;
    let d = b.expect(15)?;
    eq!((u32_at(&d, 8), u64_at(&d, 12), name_at(&d, 20, 16)), (21, xa, "Alice".to_string()));
    let n = u16_at(&d, 36) as usize;
    eq!(String::from_utf8_lossy(&d[38..38 + n]), text);
    eq!(String::from_utf8_lossy(&d[39 + n..39 + n + d[38 + n] as usize]), "Pros");
    eq!(ack(&a)?, (21, 0));
    ensure!(wait_for(Duration::from_secs(3), || league_order(&s, &tkb).is_ok_and(|o| o[0] == "Pros")),
            "{:?}", league_order(&s, &tkb));
    // Not friends: refused, nothing kept (Dan's only league stays unlisted for Alice).
    message(&dg, 22, xa, "Join my league Alpha.")?;
    eq!(ack(&dg)?, (22, 2));
    a.silent()?;
    sleep_ms(300);
    eq!(league_order(&s, &tka)?[0], "Owls");
    // A friend who isn't in the game: kept for when they look (status 1).
    message(&a, 23, xe, text)?;
    eq!(ack(&a)?, (23, 1));
    ensure!(wait_for(Duration::from_secs(3), || league_order(&s, &tke).is_ok_and(|o| o[0] == "Pros")));
    let _ = MS;
    Ok(())
}

fn voice(c: &Ctx) -> R {
    let s = c.server()?;
    let (_, a) = player_game(&s, "VoiceA")?;
    let (_, b) = player_game(&s, "VoiceB")?;
    let (_, cg) = player_game(&s, "VoiceC")?; // a player of the game who hasn't turned voice on
    let (_, d) = player_game(&s, "VoiceD")?; // signed in, in another game
    let u = Game::join(s.tunnel_port, xuid_for("Nobody"), "")?; // no ticket: not verified
    let (xa, xb, xc) = (xuid_for("VoiceA"), xuid_for("VoiceB"), xuid_for("VoiceC"));
    let abc = json!(["VoiceA", "VoiceB", "VoiceC"]);
    let both = json!({"players": {}, "games": [{"id": "77", "players": abc, "playing": true},
                                               {"id": "78", "players": ["VoiceD"], "playing": true}]});
    let only77 = |players: Value| json!({"players": {}, "games": [{"id": "77", "players": players, "playing": true}]});
    let send_voice = |g: &Game, seq: u16, payload: &[u8], game: u64| g.send(10, &voice_pkt(game, seq, 0, payload));

    // The game is in its lobby: voice waits for the match (status 4).
    presence(&s, json!({"players": {}, "games": [{"id": "77", "players": abc, "playing": false}]}))?;
    eq!(roster_head(&vjoin(&a, 77, 0, None)?), (77, 4, 0));
    presence(&s, both.clone())?;
    // Refused: not verified (1). D asks for 77 but plays 78: joined to 78.
    eq!(roster_head(&vjoin(&u, 77, 0, None)?), (77, 1, 0));
    eq!(roster_head(&vjoin(&d, 77, 0, None)?), (78, 0, 0));
    // In no game at all: refused (2).
    presence(&s, only77(abc.clone()))?;
    eq!(roster_head(&vjoin(&d, 77, 0, None)?), (77, 2, 0));
    presence(&s, both.clone())?;
    // Joining under a game the player isn't in: answered with the player's own game.
    eq!(roster_head(&vjoin(&a, 999, 0, None)?), (77, 0, 0));
    eq!(roster_head(&vjoin(&a, 77, 0, None)?), (77, 0, 0));
    let r = vjoin(&b, 77, 0, None)?;
    eq!(roster_head(&r), (77, 0, 1));
    eq!(roster_entries(&r), vec![(xa, "VoiceA".to_string(), 255, 1)]);
    // A frame reaches the other joined player only.
    a.send(10, &voice_pkt(77, 19, 1, b"opus"))?;
    let f = b.expect(11)?;
    eq!((u64_at(&f, 8), u64_at(&f, 16), name_at(&f, 24, 16)), (77, xa, "VoiceA".to_string()));
    eq!(&f[40..44], &[19u8, 0, 1, 0][..]);
    eq!(&f[44..], &b"opus"[..]);
    silent_all(&[&a, &cg, &d])?;
    // Not joined, too big, or for a game the sender isn't in: dropped. Empty payload too.
    send_voice(&cg, 1, b"opus", 77)?;
    send_voice(&a, 2, &[b'x'; 401], 77)?;
    send_voice(&a, 3, b"opus", 78)?;
    send_voice(&a, 4, b"", 77)?;
    b.silent()?;
    // 400 bytes is the largest frame.
    send_voice(&a, 5, &[b'y'; 400], 77)?;
    eq!(b.expect(11)?.len(), 44 + 400);
    sleep_ms(400);
    // The rate limit: a burst of 20, then about 60 a second.
    for i in 0..40 {
        send_voice(&a, 100 + i, b"opus", 77)?;
    }
    let mut got = 0;
    while b.recv_within(Duration::from_millis(150)).is_some() {
        got += 1;
    }
    ensure!((19..40).contains(&got), "{got} of 40 frames passed the limit");
    // A player who leaves the game (presence) is heard no more.
    presence(&s, only77(json!(["VoiceB", "VoiceC"])))?;
    sleep_ms(400);
    send_voice(&a, 200, b"opus", 77)?;
    b.silent()?;
    presence(&s, only77(abc.clone()))?;
    // Leaving voice (flag 1): status 3, at once.
    eq!(roster_head(&vjoin(&a, 77, 1, None)?), (77, 3, 0));
    send_voice(&b, 5, b"opus", 77)?;
    a.silent()?;
    // Joins expire after VOICE_TTL (6 s) without a refresh.
    vjoin(&a, 77, 0, None)?;
    sleep_ms(7000);
    presence(&s, only77(abc.clone()))?;
    eq!(roster_head(&vjoin(&b, 77, 0, None)?), (77, 0, 0), "A is gone from the roster");
    send_voice(&b, 6, b"opus", 77)?;
    a.silent()?;
    // EASHL: side-only voice (flag 4). A and C on side 0, B on side 1: A is heard by C only.
    vjoin(&a, 77, 1, None)?;
    vjoin(&b, 77, 1, None)?;
    eq!(roster_head(&vjoin(&a, 77, 4, Some(0))?), (77, 0, 0));
    eq!(roster_head(&vjoin(&b, 77, 4, Some(1))?), (77, 0, 1));
    let r = vjoin(&cg, 77, 4, Some(0))?;
    eq!(roster_head(&r), (77, 0, 2));
    let mut e: Vec<(u64, u8, u8)> = roster_entries(&r).into_iter().map(|(x, _, side, on)| (x, side, on)).collect();
    e.sort();
    let mut want = vec![(xa, 0, 1), (xb, 1, 1)];
    want.sort();
    eq!(e, want);
    send_voice(&a, 300, b"opus", 77)?;
    let f = cg.expect(11)?;
    eq!((u64_at(&f, 8), u64_at(&f, 16)), (77, xa));
    b.silent()?;
    send_voice(&b, 301, b"opus", 77)?;
    silent_all(&[&a, &cg])?;
    // Voice off (flag 2): listed with voice 0, never heard and hears no one.
    eq!(roster_head(&vjoin(&cg, 77, 4 | 2, Some(0))?), (77, 0, 2));
    let r = vjoin(&a, 77, 4, Some(0))?;
    let offc = roster_entries(&r).into_iter().find(|x| x.0 == xc).map(|x| (x.2, x.3));
    eq!(offc, Some((0, 0)));
    send_voice(&a, 302, b"opus", 77)?;
    silent_all(&[&b, &cg])?;
    send_voice(&cg, 303, b"opus", 77)?;
    silent_all(&[&a, &b])?;
    Ok(())
}

fn verify_route(c: &Ctx) -> R {
    let s = c.server()?;
    let (_, _g) = player_game(&s, "user_1")?;
    let x = xuid_for("user_1");
    eq!(verify(&s, x, "127.0.0.1")?, json!({"verified": true, "username": "user_1"}));
    eq!(verify(&s, x + 1, "127.0.0.1")?, json!({"verified": false, "username": null}));
    eq!(s.key_get("/api/server/verify?xuid=abc&ip=127.0.0.1")?.0, 400);
    eq!(s.call("GET", &format!("/api/server/verify?xuid={x}&ip=127.0.0.1"), None, None, &[("X-Server-Key", "wrong")])?.0, 403);
    // A server without a key refuses every server-key route.
    let nokey = c.start(Opts::new().no_key())?;
    eq!(nokey.key_get(&format!("/api/server/verify?xuid={x}&ip=127.0.0.1"))?.0, 403);
    Ok(())
}

fn lookup_route(c: &Ctx) -> R {
    // POST /api/server/tunnel: the tunnel process's lookups (answered by any api).
    let s = c.server()?;
    let (ta, tb) = (s.register("Ann_1")?, s.register("Ben_1")?);
    s.post_t("/api/friends", json!({"username": "Ben_1"}), &ta)?;
    s.post_t("/api/friends", json!({"username": "Ann_1"}), &tb)?;
    let ticket = s.ticket(&ta, json!({"version": "0.17.1", "platform": "linux"}))?;
    let op = |b: Value| s.key_post("/api/server/tunnel", b);
    let (st, u) = op(json!({"op": "ticket", "ticket": ticket}))?;
    eq!(st, 200);
    let user = &u["user"];
    eq!((user["username"].clone(), user["version"].clone(), user["platform"].clone(), user["xuid"].clone()),
        (json!("Ann_1"), json!("0.17.1"), json!("linux"), json!(xuid_for("Ann_1"))));
    let ann = user["id"].as_i64().unwrap_or(0);
    eq!(op(json!({"op": "ticket", "ticket": "nope"}))?.1, json!({"user": null}));
    eq!(op(json!({"op": "friends", "user_id": ann}))?.1, json!({"friends": [{"username": "Ben_1", "xuid": xuid_for("Ben_1")}]}));
    let (_, ben) = op(json!({"op": "user_for_xuid", "xuid": xuid_for("Ben_1")}))?;
    eq!(ben["user"]["username"], json!("Ben_1"));
    let ben_id = ben["user"]["id"].as_i64().unwrap_or(0);
    eq!(op(json!({"op": "user_for_xuid", "xuid": 5}))?.1, json!({"user": null}));
    eq!(op(json!({"op": "are_friends", "a": ann, "b": ben_id}))?.1, json!({"friends": true}));
    eq!(op(json!({"op": "are_friends", "a": ann, "b": ann + 100}))?.1, json!({"friends": false}));
    eq!(op(json!({"op": "league_mates", "a": 1, "b": 2}))?.1, json!({"mates": false}), "no league service");
    eq!(op(json!({"op": "note_invite", "sender": 1, "invitee": 2, "text": "x"}))?.1, json!({"leagues": []}));
    let (st, p) = op(json!({"op": "presence"}))?;
    eq!(st, 200);
    ensure!(p["presence"].is_object(), "{p}");
    eq!(p["releases"], json!({"windows": "", "linux": ""}), "no --updates: no releases");
    eq!(op(json!({"op": "nope"}))?.0, 400);
    eq!(op(json!({"op": "ticket"}))?, (400, json!({"error": "bad lookup"})));
    eq!(op(json!({"op": "friends", "user_id": "x"}))?.0, 400);
    eq!(s.post("/api/server/tunnel", json!({"op": "presence"}))?.0, 403);
    Ok(())
}

fn friends_routes(c: &Ctx) -> R {
    let s = c.server()?;
    let (ta, tb, tc) = (s.register("Ann_1")?, s.register("Ben_1")?, s.register("Cal_1")?);
    eq!(s.get("/api/friends")?.0, 401);
    eq!(s.post_t("/api/friends", json!({"username": "Ann_1"}), &ta)?.0, 400, "that's you");
    eq!(s.post_t("/api/friends", json!({"username": "Nobody"}), &ta)?.0, 404);
    eq!(s.post_t("/api/friends", json!({"username": "Ben_1"}), &ta)?.1, json!({"status": "requested"}));
    eq!(s.post_t("/api/friends", json!({"username": "Ben_1"}), &ta)?.1, json!({"status": "requested"}), "asking again");
    eq!(s.post_t("/api/friends", json!({"username": "Ann_1"}), &tc)?.1, json!({"status": "requested"}));
    let ann = s.get_t("/api/friends", &ta)?.1;
    eq!((ann["friends"].clone(), ann["incoming"].clone(), ann["outgoing"].clone(), ann["avatars"].clone()),
        (json!([]), json!(["Cal_1"]), json!(["Ben_1"]), json!({})));
    // Asking back accepts.
    eq!(s.post_t("/api/friends", json!({"username": "Ann_1"}), &tb)?.1, json!({"status": "friends"}));
    eq!(s.post_t("/api/friends", json!({"username": "Ben_1"}), &ta)?.1, json!({"status": "friends"}));
    let ann = s.get_t("/api/friends", &ta)?.1;
    eq!(ann["friends"], json!([{"username": "Ben_1", "online": false, "status": "In launcher", "avatar": ""}]));
    eq!(s.get_t("/api/friends", &tb)?.1["friends"][0]["username"], json!("Ann_1"));
    // DELETE ends a friendship either way, and a request either way.
    eq!(s.call("DELETE", "/api/friends/Ann_1", None, Some(&tb), &[])?, (200, json!({"status": "removed"})));
    eq!(s.get_t("/api/friends", &ta)?.1["friends"], json!([]));
    eq!(s.call("DELETE", "/api/friends/Cal_1", None, Some(&ta), &[])?.0, 200);
    eq!(s.get_t("/api/friends", &ta)?.1["incoming"], json!([]));
    eq!(s.call("DELETE", "/api/friends/Nobody", None, Some(&ta), &[])?.0, 404);
    eq!(s.call("DELETE", "/api/friends/Ben_1", None, None, &[])?.0, 401);
    Ok(())
}

fn max_friends(c: &Ctx) -> R {
    // MAX_FRIENDS (100): the game's friends list holds that many.
    let s = c.server()?;
    let me = s.register("Hub_1")?;
    for i in 0..100 {
        let t = s.register(&format!("Pal_{i}"))?;
        eq!(s.post_t("/api/friends", json!({"username": "Hub_1"}), &t)?.0, 200);
        eq!(s.post_t("/api/friends", json!({"username": format!("Pal_{i}")}), &me)?.1, json!({"status": "friends"}));
    }
    s.register("Pal_100")?;
    let (st, b) = s.post_t("/api/friends", json!({"username": "Pal_100"}), &me)?;
    eq!(st, 400, "{b}");
    eq!(s.get_t("/api/friends", &me)?.1["friends"].as_array().map(Vec::len), Some(100));
    Ok(())
}

// --- split roles ---------------------------------------------------------------------------------

pub(crate) struct Split {
    pub(crate) api: Server,
    pub(crate) tun: Server,
}

/// A `--role api` and a `--role tunnel` pointing at each other. The api starts first (its
/// address goes in the tunnel's --api-url), then restarts with the tunnel's --tunnel-url.
pub(crate) fn split(api_imp: &Impl, tun_imp: &Impl, api_args: &[String]) -> R<Split> {
    let mut api = Server::start(api_imp, Opts::new().role("api").args(api_args.iter().cloned()))?;
    let tun = Server::start(tun_imp, Opts::new().role("tunnel").args(["--api-url".to_string(), api.base()]))?;
    api.opts.args.extend(["--tunnel-url".to_string(), format!("http://127.0.0.1:{}", tun.control_port)]);
    api.restart()?;
    Ok(Split { api, tun })
}

fn control(sp: &Split, method: &str, path: &str, key: &str, body: &[u8]) -> R<(u16, Value)> {
    let r = http::request(sp.tun.control_port, method, path, &[("X-Server-Key", key), ("Content-Type", "application/json")], body)?;
    Ok((r.status, r.json()))
}

/// A player signed up on the api whose game registered with the tunnel and was verified there.
pub(crate) fn split_player(sp: &Split, name: &str, ticket_body: Value) -> R<(String, Game)> {
    let token = sp.api.register(name)?;
    let ticket = sp.api.ticket(&token, ticket_body)?;
    let g = Game::join(sp.tun.tunnel_port, xuid_for(name), &ticket)?;
    let x = xuid_for(name);
    // The ticket is looked up in the api on the tunnel's lookup threads; the game re-registers.
    let ok = wait_for(Duration::from_secs(10), || {
        let _ = g.hello(7, &ticket);
        control(sp, "GET", &format!("/verify?xuid={x}&ip=127.0.0.1"), KEY, b"").is_ok_and(|(_, b)| b["username"] == json!(name))
    });
    ensure!(ok, "{name} never verified in the tunnel:\n{}", sp.tun.log_tail(15));
    Ok((token, g))
}

fn split_api_restart(c: &Ctx) -> R {
    let mut sp = split(&c.imp, &c.imp, &[])?;
    let (_, ga) = split_player(&sp, "Ann_1", json!({}))?;
    let (_, gb) = split_player(&sp, "Ben_1", json!({}))?;
    ga.drain();
    gb.drain();
    let stop = Arc::new(AtomicBool::new(false));
    let sent = Arc::new(Mutex::new(0u32));
    let got: Arc<Mutex<Vec<(u32, Instant)>>> = Arc::new(Mutex::new(Vec::new()));
    let (sa, sb) = (ga.sock.try_clone()?, gb.sock.try_clone()?);
    let (port, vb) = (sp.tun.tunnel_port, gb.vip);
    let sender = {
        let (stop, sent) = (stop.clone(), sent.clone());
        std::thread::spawn(move || {
            while !stop.load(Ordering::SeqCst) {
                let mut n = sent.lock().unwrap();
                let p = packet(4, &cat(&[&vb, &3074u16.to_le_bytes(), &3074u16.to_le_bytes(), &n.to_le_bytes()]));
                let _ = sa.send_to(&p, ("127.0.0.1", port));
                *n += 1;
                drop(n);
                std::thread::sleep(Duration::from_millis(5));
            }
        })
    };
    let receiver = {
        let (stop, got) = (stop.clone(), got.clone());
        std::thread::spawn(move || {
            let _ = sb.set_read_timeout(Some(Duration::from_millis(500)));
            let mut buf = [0u8; 256];
            while !stop.load(Ordering::SeqCst) {
                if let Ok((n, _)) = sb.recv_from(&mut buf) {
                    if n >= 20 && buf[4] == 4 {
                        got.lock().unwrap().push((u32_at(&buf, 16), Instant::now()));
                    }
                }
            }
        })
    };
    let result = (|| -> R {
        sleep_ms(500);
        sp.api.stop();
        // The api is down: a new game still gets its address; its ticket waits for the api.
        let cal = Game::socket(sp.tun.tunnel_port)?;
        cal.send_raw(&crate::udp::hello(7, xuid_for("Cal_1"), &"x".repeat(32)))?;
        eq!(cal.expect(2)?.len(), 16);
        sleep_ms(500);
        sp.api.restart()?;
        sleep_ms(500);
        Ok(())
    })();
    stop.store(true, Ordering::SeqCst);
    let _ = sender.join();
    let _ = receiver.join();
    result?;
    let got = got.lock().unwrap().clone();
    let sent = *sent.lock().unwrap();
    let seqs: Vec<u32> = got.iter().map(|g| g.0).collect();
    ensure!(seqs.len() > 100, "{} forwarded", seqs.len());
    let mut sorted = seqs.clone();
    sorted.sort();
    eq!(seqs, sorted, "in order");
    ensure!(seqs.len() as u32 + 10 >= sent, "{} of {sent} arrived", seqs.len());
    let gap = got.windows(2).map(|w| w[1].1 - w[0].1).max().unwrap_or_default();
    // Python's test allows 0.25 s; 0.5 s here for a busy machine. An api restart takes ~1 s.
    ensure!(gap < Duration::from_millis(500), "forwarding paused {gap:?} while the api restarted");
    // The new api process sees the games the tunnel kept, verified.
    let (st, out) = sp.api.key_get(&format!("/api/server/verify?xuid={}&ip=127.0.0.1", xuid_for("Ann_1")))?;
    eq!((st, out["username"].clone()), (200, json!("Ann_1")));
    eq!(sp.api.get("/api/summary")?.1["online"], json!(3));
    let names: Vec<Value> = sp.api.get("/api/online")?.1["players"].as_array().cloned().unwrap_or_default()
        .iter().map(|p| p["username"].clone()).collect();
    eq!(names, vec![json!("Ann_1"), json!("Ben_1")]);
    drop(ga);
    Ok(())
}

fn split_lookups(c: &Ctx) -> R {
    let sp = split(&c.imp, &c.imp, &[])?;
    lookups_body(&sp)
}

fn lookups_body(sp: &Split) -> R {
    let (ta, ga) = split_player(sp, "Ann_1", json!({}))?;
    let (tb, gb) = split_player(sp, "Ben_1", json!({}))?;
    sp.api.post_t("/api/friends", json!({"username": "Ben_1"}), &ta)?;
    sp.api.post_t("/api/friends", json!({"username": "Ann_1"}), &tb)?;
    // FRIENDS? -> FRIENDS, answered from the api's accounts.
    ga.send(5, &9u32.to_le_bytes())?;
    let r = ga.expect(6)?;
    eq!(r[12], 1);
    eq!((u64_at(&r, 13), r[21], name_at(&r, 22, 16)), (xuid_for("Ben_1"), 1, "Ben_1".to_string()));
    // An invite reaches the friend's game.
    ga.send(7, &cat(&[&5u32.to_le_bytes(), &xuid_for("Ben_1").to_le_bytes(), &[2], b"hi"]))?;
    eq!(gb.expect(8)?[4], 8);
    eq!(ack(&ga)?, (5, 0));
    // A message too.
    message(&ga, 6, xuid_for("Ben_1"), "hello")?;
    eq!(gb.expect(15)?[4], 15);
    eq!(ack(&ga)?, (6, 0));
    // The api reads the tunnel: online, friends' status, Blaze sign-in.
    let friends = sp.api.get_t("/api/friends", &ta)?.1["friends"].clone();
    eq!((friends[0]["username"].clone(), friends[0]["online"].clone()), (json!("Ben_1"), json!(true)));
    eq!(sp.api.key_get(&format!("/api/server/verify?xuid={}&ip=127.0.0.1", xuid_for("Ann_1")))?.1["username"], json!("Ann_1"));
    // Presence reaches the tunnel by its pull (every 2 s): voice for game 77 opens.
    let (st, _) = sp.api.call("POST", "/api/server/presence", Some(&json!({"players": {"Ann_1": "Playing Versus"}, "games": [
        {"id": "77", "players": ["Ann_1", "Ben_1"], "playing": true}]})), None, &[("X-Server-Key", KEY), ("X-Blaze-Slot", "a")])?;
    eq!(st, 200);
    let joined = wait_for(Duration::from_secs(8), || {
        vjoin(&ga, 77, 0, None).is_ok_and(|r| roster_head(&r) == (77, 0, 0))
    });
    ensure!(joined, "presence never reached the tunnel");
    eq!(roster_head(&vjoin(&gb, 77, 0, None)?), (77, 0, 1));
    ga.send(10, &voice_pkt(77, 1, 0, b"opus"))?;
    eq!(u64_at(&gb.expect(11)?, 16), xuid_for("Ann_1"));
    Ok(())
}

fn split_outdated_renamed(c: &Ctx) -> R {
    let base = Server::start(&c.imp, Opts::new().role("api"))?;
    let updates = base.dir.join("updates");
    drop(base);
    std::fs::create_dir_all(updates.join("linux"))?;
    let sp = split(&c.imp, &c.imp, &["--updates".to_string(), updates.to_string_lossy().to_string()])?;
    let (ta, _ga) = split_player(&sp, "Ann_1", json!({}))?; // no version: an old launcher
    for f in [updates.join("manifest.json"), updates.join("linux/manifest.json")] {
        std::fs::write(f, r#"{"version": "0.17.2"}"#)?;
    }
    let outdated = || sp.api.key_post("/api/server/presence", json!({"players": {}})).map(|r| r.1["outdated"].clone());
    ensure!(wait_for(Duration::from_secs(10), || outdated().is_ok_and(|o| o == json!(["ann_1"]))), "{:?}", outdated());
    // The tunnel refuses the outdated game's Blaze sign-in.
    eq!(sp.api.key_get(&format!("/api/server/verify?xuid={}&ip=127.0.0.1", xuid_for("Ann_1")))?.1["verified"], json!(false));
    // A rename reaches the tunnel: its game goes by the new name, with the XUID of the first.
    eq!(sp.api.post_t("/api/account/username", json!({"username": "Ann_2"}), &ta)?.0, 200);
    let (st, state) = control(&sp, "GET", "/state", KEY, b"")?;
    eq!(st, 200);
    eq!((state["users"].clone(), state["xuids"].clone(), state["count"].clone(), state["outdated"].clone()),
        (json!(["Ann_2"]), json!([xuid_for("Ann_1")]), json!(1), json!(["Ann_2"])));
    ensure!(wait_for(Duration::from_secs(5), || outdated().is_ok_and(|o| o == json!(["ann_2"]))), "{:?}", outdated());
    Ok(())
}

fn split_control_key(c: &Ctx) -> R {
    let sp = split(&c.imp, &c.imp, &[])?;
    eq!(control(&sp, "GET", "/state", "wrong", b"")?.0, 403);
    eq!(control(&sp, "GET", "/verify?xuid=1&ip=127.0.0.1", "wrong", b"")?.0, 403);
    eq!(control(&sp, "POST", "/renamed", "wrong", br#"{"user_id":1,"username":"x","xuid":1}"#)?.0, 403);
    eq!(control(&sp, "GET", "/state", KEY, b"")?, (200, json!({"users": [], "xuids": [], "count": 0, "outdated": []})));
    eq!(control(&sp, "GET", "/verify?xuid=1&ip=127.0.0.1", KEY, b"")?, (200, json!({"username": null})));
    eq!(control(&sp, "GET", "/verify?xuid=abc", KEY, b"")?.0, 400);
    eq!(control(&sp, "POST", "/renamed", KEY, b"{}")?.0, 400);
    eq!(control(&sp, "POST", "/renamed", KEY, b"junk")?.0, 400);
    eq!(control(&sp, "POST", "/renamed", KEY, br#"{"user_id":1,"username":"x","xuid":1}"#)?, (200, json!({})));
    eq!(control(&sp, "GET", "/nope", KEY, b"")?.0, 404);
    eq!(sp.api.post("/api/server/tunnel", json!({"op": "presence"}))?.0, 403);
    eq!(sp.api.key_post("/api/server/tunnel", json!({"op": "nope"}))?.0, 400);
    // --role tunnel and --role api refuse to start without the server key.
    let (code, _) = crate::server::run_once(&c.imp, &["--role".into(), "tunnel".into(), "--control".into(),
        format!("127.0.0.1:{}", crate::util::free_port())])?;
    ensure!(code != 0, "--role tunnel started without a key");
    let (code, _) = crate::server::run_once(&c.imp, &["--role".into(), "api".into(), "--db".into(),
        sp.api.dir.join("nokey.db").to_string_lossy().to_string()])?;
    ensure!(code != 0, "--role api started without a key");
    Ok(())
}

fn tunnels_merge(c: &Ctx) -> R {
    // Two tunnels' states merge in the api; one that stops answering counts with its last state
    // for TUNNEL_ONLINE_TTL (a restart), then drops out.
    let state_a = json!({"users": ["Ann_1"], "xuids": [1], "count": 2, "outdated": ["Ann_1"]});
    let state_b = json!({"users": ["ben_1"], "xuids": [2], "count": 1, "outdated": []});
    let fake = |state: Value| Fake::start(move |r| if r.path.starts_with("/state") {
        Reply::json(200, &state)
    } else {
        Reply::json(200, &json!({"username": null}))
    });
    let (fa, fb) = (fake(state_a)?, fake(state_b)?);
    let s = c.start(Opts::new().role("api").args(["--tunnel-url".to_string(), format!("{},{}", fa.url(), fb.url())]))?;
    s.register("Ann_1")?;
    s.register("ben_1")?;
    let names = || -> R<Vec<String>> {
        Ok(s.get("/api/online")?.1["players"].as_array().cloned().unwrap_or_default().iter()
            .map(|p| p["username"].as_str().unwrap_or("").to_string()).collect())
    };
    eq!(names()?, vec!["Ann_1", "ben_1"]);
    eq!(s.get("/api/summary")?.1["online"], json!(3));
    eq!(s.key_post("/api/server/presence", json!({"players": {}}))?.1["outdated"], json!(["ann_1"]));
    ensure!(!fa.hits_to("/state").is_empty() && !fb.hits_to("/state").is_empty());
    let first = fa.hits_to("/state");
    eq!(first[0].header("X-Server-Key"), Some(KEY), "the api sends the key");
    drop(fb);
    sleep_ms(2500);
    eq!(s.get("/api/summary")?.1["online"], json!(3), "its last state, for a restart's length");
    let gone = wait_for(Duration::from_secs(40), || names().is_ok_and(|n| n == vec!["Ann_1"]));
    ensure!(gone, "{:?}", names());
    eq!(s.get("/api/summary")?.1["online"], json!(2));
    Ok(())
}

fn mixed(c: &Ctx) -> R {
    // Production swaps the two processes one at a time: each implementation's tunnel with the
    // other's api, both ways.
    let other = c.other()?.clone();
    for (api, tun) in [(&other, &c.imp), (&c.imp, &other)] {
        let sp = split(api, tun, &[])?;
        lookups_body(&sp).map_err(|e| Fail(format!("{} api + {} tunnel: {}", api.name(), tun.name(), e.0)))?;
    }
    Ok(())
}
