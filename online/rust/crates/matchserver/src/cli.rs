//! matchserver.py's argparse flags: the same names, defaults, unique-prefix abbreviations and
//! error messages (usage, then "matchserver.py: error: ...", exit 2).

use crate::py;
use std::collections::HashMap;
use std::process::exit;
use std::sync::atomic::{AtomicBool, Ordering};

const HELP: &str = include_str!("help.txt");

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Str,
    Int,
    Float,
    /// int >= 1 (argparse calls the type a <lambda>)
    Days,
    Choice(&'static [&'static str]),
    Two,
    Flag,
}

/// `--test-tuning` (hidden, for the black-box harness): weak password hashing and no cache floor
/// on /api/players and /api/online, as matchserver.py's. Never in production.
static TEST_TUNING: AtomicBool = AtomicBool::new(false);

pub fn test_tuning() -> bool {
    TEST_TUNING.load(Ordering::Relaxed)
}

// In argparse's order (-h first): an ambiguous prefix lists its matches in this order.
const OPTIONS: &[(&str, Kind)] = &[
    ("--help", Kind::Flag),
    ("--db", Kind::Str),
    ("--host", Kind::Str),
    ("--http-port", Kind::Int),
    ("--tunnel-port", Kind::Int),
    ("--role", Kind::Choice(&["all", "tunnel", "api"])),
    ("--control", Kind::Str),
    ("--tunnel-url", Kind::Str),
    ("--api-url", Kind::Str),
    ("--rosters", Kind::Str),
    ("--server-key", Kind::Str),
    ("--server-key-file", Kind::Str),
    ("--set-role", Kind::Two),
    ("--set-verified", Kind::Two),
    ("--reset-password", Kind::Str),
    ("--ips", Kind::Str),
    ("--announce-restart", Kind::Float),
    ("--updates", Kind::Str),
    ("--no-discord-bot", Kind::Flag),
    ("--admins-file", Kind::Str),
    ("--require-hwid", Kind::Flag),
    ("--league-port", Kind::Int),
    ("--gmc-template", Kind::Str),
    ("--public-url", Kind::Str),
    ("--discord-client-id", Kind::Str),
    ("--discord-secret-file", Kind::Str),
    ("--discord-bot-token-file", Kind::Str),
    ("--discord-public-key", Kind::Str),
    ("--discord-webhook-file", Kind::Str),
    ("--discord-chat-webhook-file", Kind::Str),
    ("--staging-url-file", Kind::Str),
    ("--main-server-url", Kind::Str),
    ("--telemetry-dir", Kind::Str),
    ("--telemetry-days", Kind::Days),
    ("--upload-guard", Kind::Choice(&["on", "off"])),
    ("--node-keys", Kind::Str),
    ("--ticklog-dir", Kind::Str),
    ("--ticklog-days", Kind::Days),
    ("--ticklog-max-gb", Kind::Float),
    ("--blaze-api", Kind::Str),
    ("--observer-key-file", Kind::Str),
    ("--rink-key-file", Kind::Str),
    ("--verbose", Kind::Flag),
    ("--test-tuning", Kind::Flag),
    ("--discord-api-base", Kind::Str),
];

pub struct Args {
    values: HashMap<&'static str, String>,
    pairs: HashMap<&'static str, (String, String)>,
    flags: Vec<&'static str>,
    pub http_port: u16,
    pub tunnel_port: u16,
    pub league_port: u16,
    pub telemetry_days: i64,
    pub ticklog_days: i64,
    pub ticklog_max_gb: f64,
    pub announce_restart: Option<f64>,
}

impl Args {
    pub fn get(&self, name: &str) -> Option<&str> {
        self.values.get(name).map(String::as_str)
    }

    /// The flag's value or its default.
    pub fn or(&self, name: &str, default: &'static str) -> String {
        self.get(name).unwrap_or(default).to_string()
    }

    pub fn pair(&self, name: &str) -> Option<&(String, String)> {
        self.pairs.get(name)
    }

    pub fn flag(&self, name: &str) -> bool {
        self.flags.contains(&name)
    }
}

/// `ap.error(message)`: the usage, the message, exit 2.
pub fn error(message: &str) -> ! {
    let usage = HELP.split("\n\n").next().unwrap_or("");
    eprintln!("{usage}\nmatchserver.py: error: {message}");
    exit(2)
}

/// `float(s)` as argparse's type=float.
fn float(s: &str) -> Option<f64> {
    crate::restart::parse_float(s)
}

/// argparse's `_negative_number_matcher`: such an argument is a value, not an option.
fn looks_negative(s: &str) -> bool {
    let rest = &s[1..];
    !rest.is_empty()
        && (rest.bytes().all(|c| c.is_ascii_digit())
            || rest.split_once('.').is_some_and(|(a, b)| a.bytes().all(|c| c.is_ascii_digit()) && !b.is_empty() && b.bytes().all(|c| c.is_ascii_digit())))
}

fn is_option(s: &str) -> bool {
    s.starts_with('-') && s.len() > 1 && !looks_negative(s)
}

fn lookup(name: &str) -> Option<(&'static str, Kind)> {
    if let Some(o) = OPTIONS.iter().find(|(n, _)| *n == name) {
        return Some(*o);
    }
    let hits: Vec<&(&str, Kind)> = OPTIONS.iter().filter(|(n, _)| n.starts_with(name)).collect();
    match hits.len() {
        0 => None,
        1 => Some(*hits[0]),
        _ => {
            let names: Vec<&str> = hits.iter().map(|(n, _)| *n).collect();
            error(&format!("ambiguous option: {name} could match {}", names.join(", ")))
        }
    }
}

fn label(name: &str) -> &str {
    match name {
        "--verbose" => "-v/--verbose",
        "--help" => "-h/--help",
        n => n,
    }
}

pub fn parse(argv: &[String]) -> Args {
    let mut args = Args {
        values: HashMap::new(),
        pairs: HashMap::new(),
        flags: Vec::new(),
        http_port: 8470,
        tunnel_port: 47801,
        league_port: 0,
        telemetry_days: 30,
        ticklog_days: 14,
        ticklog_max_gb: 5.0,
        announce_restart: None,
    };
    let mut unknown: Vec<String> = Vec::new();
    let mut i = 0;
    while i < argv.len() {
        let arg = &argv[i];
        i += 1;
        if arg == "--" {
            unknown.extend(argv[i..].iter().cloned());
            break;
        }
        let (name, inline): (String, Option<String>) = if arg.starts_with("--") {
            match arg.split_once('=') {
                Some((n, v)) => (n.to_string(), Some(v.to_string())),
                None => (arg.clone(), None),
            }
        } else if arg == "-v" {
            ("--verbose".into(), None)
        } else if arg == "-h" {
            ("--help".into(), None)
        } else if let Some(v) = arg.strip_prefix("-v").filter(|_| arg.len() > 2) {
            ("--verbose".into(), Some(v.strip_prefix('=').unwrap_or(v).to_string()))
        } else {
            unknown.push(arg.clone());
            continue;
        };
        let Some((name, kind)) = lookup(&name) else {
            unknown.push(arg.clone());
            continue;
        };
        let mut take = |n: usize, inline: Option<String>| -> Vec<String> {
            if let Some(v) = inline {
                if n == 1 {
                    return vec![v];
                }
                error(&format!("argument {}: expected {n} arguments", label(name)));
            }
            let found: Vec<String> = argv[i..].iter().take_while(|a| !is_option(a)).take(n).cloned().collect();
            if found.len() < n {
                let what = if n == 1 { "expected one argument".to_string() } else { format!("expected {n} arguments") };
                error(&format!("argument {}: {what}", label(name)));
            }
            i += n;
            found
        };
        match kind {
            Kind::Flag => {
                if let Some(v) = inline {
                    error(&format!("argument {}: ignored explicit argument {}", label(name), py::repr_str(&v)));
                }
                if name == "--help" {
                    print!("{HELP}");
                    exit(0);
                }
                args.flags.push(name);
            }
            Kind::Two => {
                let v = take(2, inline);
                args.pairs.insert(name, (v[0].clone(), v[1].clone()));
            }
            Kind::Str => {
                let v = take(1, inline).remove(0);
                args.values.insert(name, v);
            }
            Kind::Int => {
                let v = take(1, inline).remove(0);
                let n = py::int_str(&v).unwrap_or_else(|| error(&format!("argument {name}: invalid int value: {}", py::repr_str(&v))));
                let port = u16::try_from(n).unwrap_or_else(|_| {
                    // Python takes any int and fails when it binds: an OverflowError traceback.
                    eprintln!("OverflowError: bind(): port must be 0-65535.");
                    exit(1)
                });
                match name {
                    "--http-port" => args.http_port = port,
                    "--tunnel-port" => args.tunnel_port = port,
                    _ => args.league_port = port,
                }
            }
            Kind::Float => {
                let v = take(1, inline).remove(0);
                let f = float(&v).unwrap_or_else(|| error(&format!("argument {name}: invalid float value: {}", py::repr_str(&v))));
                if name == "--announce-restart" {
                    args.announce_restart = Some(f);
                } else {
                    args.ticklog_max_gb = f;
                }
            }
            Kind::Days => {
                let v = take(1, inline).remove(0);
                let n = py::int_str(&v)
                    .unwrap_or_else(|| error(&format!("argument {name}: invalid <lambda> value: {}", py::repr_str(&v))));
                if n < 1 {
                    error(&format!("{name} must be at least 1"));
                }
                if name == "--telemetry-days" {
                    args.telemetry_days = n as i64;
                } else {
                    args.ticklog_days = n as i64;
                }
            }
            Kind::Choice(choices) => {
                let v = take(1, inline).remove(0);
                if !choices.contains(&v.as_str()) {
                    error(&format!(
                        "argument {name}: invalid choice: {} (choose from {})",
                        py::repr_str(&v),
                        choices.join(", ")
                    ));
                }
                args.values.insert(name, v);
            }
        }
    }
    if !unknown.is_empty() {
        error(&format!("unrecognized arguments: {}", unknown.join(" ")));
    }
    TEST_TUNING.store(args.flag("--test-tuning"), Ordering::Relaxed);
    args
}
