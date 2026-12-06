//! Test double for contract B (documentation/servers/orchestrator-design.md section 5). Binds its UDP
//! port on 127.0.0.1 for real, so a taken port gives exit 3. Datagrams to that port
//! drive it: "leave <slot>", "play", "end" (self-stop) and "crash" (exit 7).
//! FAKE_RELAY=hang ignores stop and EOF; FAKE_RELAY=noready never says ready; FAKE_RELAY=deaf says ready and never reads stdin.
//! Both give up after 20 s so a failed test leaves no process behind.

use std::io::BufRead;
use std::net::UdpSocket;
use std::process::exit;
use std::thread;
use std::time::Duration;

fn say(line: &str) {
    println!("{line}");
}

fn linger() -> ! {
    thread::sleep(Duration::from_secs(20));
    exit(0)
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let arg = |name: &str| args.iter().position(|a| a == name).and_then(|i| args.get(i + 1)?.parse::<u16>().ok());
    let (Some(port), Some(max_players)) = (arg("--port"), arg("--max-players")) else { exit(2) };
    if args.first().map(String::as_str) != Some("--managed") || !(1..=12).contains(&max_players) {
        exit(2);
    }
    let Ok(sock) = UdpSocket::bind(("127.0.0.1", port)) else { exit(3) };
    let mode = std::env::var("FAKE_RELAY").unwrap_or_default();
    if mode == "deaf" {
        say(&format!(r#"{{"ev":"ready","port":{port}}}"#));
        linger();
    }
    if mode == "noready" {
        linger();
    }
    say(&format!(r#"{{"ev":"ready","port":{port}}}"#));
    // Reports the observer arguments so a test can see what the node passed.
    say(&format!(
        r#"{{"ev":"observer_args","game_id":{},"key":{}}}"#,
        args.iter().position(|a| a == "--game-id").and_then(|i| args.get(i + 1)).map_or("null".into(), |g| g.clone()),
        std::env::var("NHL_DEDICATED_OBSERVER_KEY").is_ok()
    ));

    thread::spawn(move || {
        let mut buf = [0u8; 512];
        while let Ok(n) = sock.recv(&mut buf) {
            let msg = String::from_utf8_lossy(&buf[..n]).to_string();
            match msg.split_whitespace().collect::<Vec<_>>().as_slice() {
                ["leave", slot] => say(&format!(r#"{{"ev":"player_leaving","slot":{slot}}}"#)),
                ["observer", name, ip] => say(&format!(r#"{{"ev":"observer_hello","name":"{name}","ip":"{ip}"}}"#)),
                ["play"] => say(r#"{"ev":"play_started"}"#),
                ["end"] => {
                    say(r#"{"ev":"stopped"}"#);
                    exit(0)
                }
                ["crash"] => exit(7),
                _ => {}
            }
        }
    });

    for line in std::io::stdin().lock().lines().map_while(Result::ok) {
        let v: serde_json::Value = serde_json::from_str(&line).unwrap_or_default();
        match v["cmd"].as_str() {
            Some("join") => {
                let ok = v["slot"].as_u64().is_some_and(|s| s < max_players as u64);
                say(&format!(r#"{{"ev":"join_result","id":{},"ok":{ok}}}"#, v["id"]));
            }
            Some("revoke") => say(&format!(r#"{{"ev":"revoked","name":{}}}"#, v["name"])),
            Some("stop") => break,
            _ => say(r#"{"ev":"error","msg":"bad command"}"#),
        }
    }
    if mode == "hang" {
        linger();
    }
    say(r#"{"ev":"stopped"}"#);
    exit(0)
}
