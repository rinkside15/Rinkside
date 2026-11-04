//! rinkside-node end to end: real TCP control connections, fake-relay children.
//! Each test runs its own node on its own UDP port range.

use serde_json::{json, Value};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream, UdpSocket};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{self, Receiver};
use std::thread;
use std::time::{Duration, Instant};

fn guid(n: u32) -> String {
    format!("00000000-0000-4000-8000-{n:012}")
}

fn reserve(g: &str, topology: u8, protocol: &str, blaze_port: u16) -> String {
    format!(
        r#"{{"Id":1,"Request":{{"GameId":7,"Guid":"{g}","Topology":{topology},"GameProtocolVersion":"{protocol}","MaxPlayers":12,"MatchMakerZProtocolPort":{blaze_port}}},"Version":3}}"#
    )
}
fn destroy(g: &str) -> String {
    format!(r#"{{"Id":2,"Guid":"{g}","Version":3}}"#)
}
fn reset(protocol: &str) -> String {
    format!(r#"{{"Id":3,"GameProtocolVersions":["{protocol}"],"Version":3}}"#)
}
fn join(g: &str, slot: u8) -> String {
    format!(r#"{{"Id":4,"IpAddress":"192.0.2.10","Slot":{slot},"Guid":"{g}","Version":3}}"#)
}

fn merge(a: &mut Value, b: Value) {
    match (a, b) {
        (Value::Object(a), Value::Object(b)) => {
            for (k, v) in b {
                merge(a.entry(k).or_insert(Value::Null), v);
            }
        }
        (a, b) => *a = b,
    }
}

fn udp(port: u16, msg: &str) {
    let s = UdpSocket::bind("127.0.0.1:0").unwrap();
    s.send_to(msg.as_bytes(), ("127.0.0.1", port)).unwrap();
}

fn port_free(port: u16) -> bool {
    UdpSocket::bind(("127.0.0.1", port)).is_ok()
}

struct Node {
    child: Child,
    events: Receiver<Value>,
    control: u16,
    cfg: std::path::PathBuf,
}

impl Node {
    fn start(name: &str, ports: (u16, u16), extra: Value) -> Node {
        let control = TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
        let mut cfg = json!({
            "public_host": "127.0.0.1",
            "control": {"port": control},
            "port_range_start": ports.0,
            "port_range_end": ports.1,
            "relay": {"command": env!("CARGO_BIN_EXE_fake-relay"), "env": {"NHL_DEDICATED_BIND": "127.0.0.1"}},
        });
        merge(&mut cfg, extra);
        let path = std::env::temp_dir().join(format!("rinkside-node-{}-{name}.json", std::process::id()));
        std::fs::write(&path, cfg.to_string()).unwrap();
        let mut child = Command::new(env!("CARGO_BIN_EXE_rinkside-node"))
            .arg("--config")
            .arg(&path)
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        let out = child.stdout.take().unwrap();
        let (tx, events) = mpsc::channel();
        thread::spawn(move || {
            for line in BufReader::new(out).lines().map_while(Result::ok) {
                let v: Value = serde_json::from_str(&line).unwrap_or_else(|e| panic!("not JSON: {line}: {e}"));
                let _ = tx.send(v);
            }
        });
        let node = Node { child, events, control, cfg: path };
        node.expect("node_started", |_| true);
        node
    }

    fn send(&self, frame: &str) -> Option<Value> {
        let mut c = TcpStream::connect(("127.0.0.1", self.control)).unwrap();
        c.set_read_timeout(Some(Duration::from_secs(15))).unwrap();
        let _ = c.write_all(format!("{frame}\n").as_bytes());
        let mut s = String::new();
        let _ = c.read_to_string(&mut s);
        (!s.is_empty()).then(|| {
            assert!(s.ends_with('\n') && s.matches('\n').count() == 1, "one LF-framed response: {s:?}");
            serde_json::from_str(&s).unwrap()
        })
    }

    fn status(&self, frame: &str) -> i64 {
        self.send(frame).expect("a response")["Status"].as_i64().unwrap()
    }

    fn expect(&self, event: &str, pred: impl Fn(&Value) -> bool) -> Value {
        let deadline = Instant::now() + Duration::from_secs(15);
        while let Some(left) = deadline.checked_duration_since(Instant::now()) {
            match self.events.recv_timeout(left) {
                Ok(v) if v["event"] == event && pred(&v) => return v,
                Ok(_) => {}
                Err(_) => break,
            }
        }
        panic!("no {event} event");
    }
}

impl Drop for Node {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
        let _ = std::fs::remove_file(&self.cfg);
    }
}

#[test]
fn reserve_join_leave_destroy() {
    let node = Node::start("basic", (47600, 47610), json!({}));
    let blaze = TcpListener::bind("127.0.0.1:0").unwrap();
    let blaze_port = blaze.local_addr().unwrap().port();
    let g1 = guid(1);

    let r = node.send(&reserve(&g1, 2, "NHL16_1.00", blaze_port)).unwrap();
    assert_eq!(r, json!({"Id":2,"GameInstanceInfo":{"Host":"127.0.0.1","Port":47600},"Version":3,"Status":1}));
    node.expect("instance_ready", |v| v["uuid"] == g1.as_str() && v["port"] == 47600);

    assert_eq!(node.status(&join(&g1, 3)), 1);
    assert_eq!(node.status(&join(&g1, 12)), 2, "the relay refused it");
    assert_eq!(node.status(&join(&guid(99), 0)), 2, "unknown instance");

    // The relay's player_leaving goes to Blaze as ZProtocol 5, at the Reserve source IP.
    let fake_blaze = thread::spawn(move || {
        let (mut c, _) = blaze.accept().unwrap();
        let mut line = Vec::new();
        BufReader::new(&c).read_until(b'\n', &mut line).unwrap();
        c.write_all(b"{\"Id\":1,\"Version\":3,\"Status\":1}\n").unwrap();
        String::from_utf8(line).unwrap()
    });
    udp(47600, "leave 3");
    assert_eq!(fake_blaze.join().unwrap(), format!("{{\"Id\":5,\"Slot\":3,\"Guid\":\"{g1}\",\"Version\":3}}\n"));
    node.expect("player_leaving", |v| v["slot"] == 3 && v["delivered"] == true);
    udp(47600, "play");
    node.expect("play_started", |v| v["uuid"] == g1.as_str());

    assert_eq!(node.status(&destroy(&g1)), 1);
    node.expect("instance_stopped", |v| v["uuid"] == g1.as_str() && v["requested"] == true && v["code"] == 0);
    assert_eq!(node.status(&destroy(&g1)), 2);
    // FIFO: the freed port went to the back.
    assert_eq!(node.send(&reserve(&guid(2), 2, "NHL16_1.00", blaze_port)).unwrap()["GameInstanceInfo"]["Port"], 47601);
}

#[test]
fn reset_stops_matching_protocols() {
    let node = Node::start("reset", (47610, 47620), json!({}));
    let (old, new) = (guid(1), guid(2));
    assert_eq!(node.status(&reserve(&old, 2, "OLD", 3939)), 1);
    assert_eq!(node.status(&reserve(&new, 2, "NEW", 3939)), 1);
    assert_eq!(node.status(&reset("OLD")), 1);
    node.expect("reset", |v| v["stopped"] == 1);
    node.expect("instance_stopped", |v| v["uuid"] == old.as_str() && v["requested"] == true);
    assert_eq!(node.status(&join(&old, 0)), 2);
    assert_eq!(node.status(&join(&new, 0)), 1);
}

#[test]
fn crash_and_self_stop_hold_the_port_until_destroy() {
    let node = Node::start("crash", (47620, 47621), json!({}));
    let (a, b, c) = (guid(1), guid(2), guid(3));
    assert_eq!(node.status(&reserve(&a, 2, "P", 3939)), 1);
    udp(47620, "crash");
    node.expect("instance_exit", |v| v["uuid"] == a.as_str() && v["abnormal"] == true && v["code"] == 7);
    assert_eq!(node.status(&join(&a, 0)), 2);
    assert_eq!(node.status(&reserve(&b, 2, "P", 3939)), 3, "port held after a crash");
    node.expect("no_capacity", |v| v["uuid"] == b.as_str() && v["total"] == 1);
    assert_eq!(node.status(&destroy(&a)), 1);

    assert_eq!(node.status(&reserve(&b, 2, "P", 3939)), 1);
    udp(47620, "end");
    node.expect("instance_stopped", |v| v["uuid"] == b.as_str() && v["requested"] == false);
    assert_eq!(node.status(&reserve(&c, 2, "P", 3939)), 3, "port held after a self-stop");
    assert_eq!(node.status(&destroy(&b)), 1);
    assert_eq!(node.status(&reserve(&c, 2, "P", 3939)), 1);
}

#[test]
fn bind_failure_moves_to_the_next_port() {
    let node = Node::start("bind", (47630, 47633), json!({}));
    let _taken = UdpSocket::bind("127.0.0.1:47630").unwrap();
    let r = node.send(&reserve(&guid(1), 2, "P", 3939)).unwrap();
    assert_eq!(r["GameInstanceInfo"]["Port"], 47631);
    node.expect("relay_start_failed", |v| v["port"] == 47630 && v["code"] == 3 && v["attempt"] == 1);
}

#[test]
fn bind_failure_gives_up_after_three_tries() {
    let node = Node::start("bind3", (47690, 47694), json!({}));
    let _taken: Vec<_> = (47690..47693).map(|p| UdpSocket::bind(("127.0.0.1", p)).unwrap()).collect();
    assert_eq!(node.status(&reserve(&guid(1), 2, "P", 3939)), 2);
    node.expect("relay_start_failed", |v| v["port"] == 47692 && v["attempt"] == 3);
    // All three went back to the queue, behind the untried one.
    assert_eq!(node.send(&reserve(&guid(2), 2, "P", 3939)).unwrap()["GameInstanceInfo"]["Port"], 47693);
}

#[test]
fn hung_relay_is_killed_after_5s_and_only_then_frees_its_port() {
    let node = Node::start("hang", (47640, 47641), json!({"relay": {"env": {"FAKE_RELAY": "hang"}}}));
    let a = guid(1);
    assert_eq!(node.status(&reserve(&a, 2, "P", 3939)), 1);
    let t0 = Instant::now();
    assert_eq!(node.status(&destroy(&a)), 1);
    assert_eq!(node.status(&reserve(&guid(2), 2, "P", 3939)), 3, "port still held while the relay runs");
    node.expect("instance_stopped", |v| v["uuid"] == a.as_str() && v["requested"] == true);
    let waited = t0.elapsed();
    assert!(waited >= Duration::from_millis(4500) && waited < Duration::from_secs(8), "{waited:?}");
    assert!(port_free(47640));
}

#[test]
fn relay_that_never_reads_stdin_is_still_killed() {
    let node = Node::start("deaf", (47710, 47711), json!({"relay": {"env": {"FAKE_RELAY": "deaf"}}}));
    let a = guid(1);
    assert_eq!(node.status(&reserve(&a, 2, "P", 3939)), 1);
    // Big joins fill the pipe so a join write blocks while holding the stdin lock.
    let big = "1".repeat(8000);
    let frame = join(&a, 0).replace("192.0.2.10", &big);
    let control = node.control;
    for _ in 0..16 {
        let frame = frame.clone();
        thread::spawn(move || {
            if let Ok(mut c) = TcpStream::connect(("127.0.0.1", control)) {
                let _ = c.write_all(format!("{frame}
").as_bytes());
                let _ = c.read_to_string(&mut String::new());
            }
        });
    }
    thread::sleep(Duration::from_millis(1500));
    let t0 = Instant::now();
    assert_eq!(node.status(&destroy(&a)), 1);
    node.expect("instance_stopped", |v| v["uuid"] == a.as_str() && v["requested"] == true);
    assert!(t0.elapsed() < Duration::from_secs(8), "{:?}", t0.elapsed());
    assert!(port_free(47710));
}

#[test]
fn ready_timeout_answers_error_and_frees_the_port() {
    let node = Node::start(
        "noready",
        (47650, 47651),
        json!({"relay": {"ready_timeout_ms": 300, "env": {"FAKE_RELAY": "noready"}}}),
    );
    let a = guid(1);
    assert_eq!(node.status(&reserve(&a, 2, "P", 3939)), 2);
    node.expect("relay_start_failed", |v| v["uuid"] == a.as_str() && v["code"].is_null());
    node.expect("instance_stopped", |v| v["uuid"] == a.as_str() && v["requested"] == true);
    assert!(port_free(47650));
}

#[test]
fn node_exit_makes_relays_exit() {
    let node = Node::start("exit", (47660, 47662), json!({}));
    assert_eq!(node.status(&reserve(&guid(1), 2, "P", 3939)), 1);
    assert_eq!(node.status(&reserve(&guid(2), 2, "P", 3939)), 1);
    assert!(!port_free(47660) && !port_free(47661));
    drop(node); // killed: the relays see stdin EOF
    let deadline = Instant::now() + Duration::from_secs(5);
    while !(port_free(47660) && port_free(47661)) {
        assert!(Instant::now() < deadline, "relays outlived the node");
        thread::sleep(Duration::from_millis(50));
    }
}

#[test]
fn h2h_forwards_and_port_alert_has_hysteresis() {
    // 5 ports: alert at ceil(4.0) = 4 in use, cleared below floor(3.5) = 3.
    let node = Node::start("h2h", (47670, 47675), json!({}));
    let gs: Vec<String> = (1..=4).map(guid).collect();
    for g in &gs {
        assert_eq!(node.status(&reserve(g, 1, "P", 3939)), 1);
    }
    node.expect("port_alert", |v| v["in_use"] == 4 && v["total"] == 5 && v["pct"] == 80);

    let (a, b) = (UdpSocket::bind("127.0.0.1:0").unwrap(), UdpSocket::bind("127.0.0.1:0").unwrap());
    a.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    a.send_to(b"first", "127.0.0.1:47670").unwrap();
    thread::sleep(Duration::from_millis(100));
    b.send_to(b"hello", "127.0.0.1:47670").unwrap();
    let mut buf = [0u8; 16];
    let n = a.recv(&mut buf).unwrap();
    assert_eq!(&buf[..n], b"hello");
    assert_eq!(node.status(&join(&gs[0], 0)), 2, "both endpoints seen");
    assert_eq!(node.status(&join(&gs[1], 0)), 1);

    assert_eq!(node.status(&destroy(&gs[0])), 1);
    assert_eq!(node.status(&destroy(&gs[1])), 1);
    node.expect("port_alert_cleared", |v| v["in_use"] == 2);
}

#[test]
fn rejects_blocked_sources_and_bad_frames() {
    let blocked = Node::start("blocked", (47680, 47681), json!({"control": {"allow": ["192.0.2.1"]}}));
    assert_eq!(blocked.send(&reserve(&guid(1), 2, "P", 3939)), None);
    blocked.expect("control_rejected", |v| v["reason"] == "blocked");

    let node = Node::start("badframe", (47680, 47681), json!({}));
    let g = guid(1);
    for bad in [
        "not json".to_string(),
        format!(r#"{{"Id":2,"Guid":"{g}","Version":9}}"#),
        format!(r#"{{"Id":5,"Slot":0,"Guid":"{g}","Version":3}}"#),
        "x".repeat(70_000),
    ] {
        assert_eq!(node.send(&bad), None, "{bad:.40}");
        node.expect("control_rejected", |_| true);
    }
}

/// Opt-in: RINKSIDE_RELAY_EXE is a ZamboniDedicated with --managed (an .exe, or a .dll run by dotnet).
#[test]
fn real_relay_reserve_and_destroy() {
    let Ok(exe) = std::env::var("RINKSIDE_RELAY_EXE") else {
        eprintln!("skipped: RINKSIDE_RELAY_EXE not set");
        return;
    };
    let relay = if exe.ends_with(".dll") {
        json!({"command": "dotnet", "args": [exe]})
    } else {
        json!({"command": exe})
    };
    let node = Node::start("real", (47700, 47702), json!({ "relay": relay }));
    let a = guid(1);
    assert_eq!(node.status(&reserve(&a, 2, "P", 3939)), 1);
    let ready = node.expect("instance_ready", |v| v["uuid"] == a.as_str());
    let pid = ready["pid"].as_u64().unwrap();
    eprintln!("ready_ms {} rss_kb {:?}", ready["ready_ms"], rss_kb(pid));
    assert_eq!(node.status(&destroy(&a)), 1);
    node.expect("instance_stopped", |v| v["uuid"] == a.as_str() && v["requested"] == true);
}

fn rss_kb(pid: u64) -> Option<u64> {
    if cfg!(windows) {
        let out = Command::new("tasklist").args(["/FI", &format!("PID eq {pid}"), "/FO", "CSV", "/NH"]).output().ok()?;
        let text = String::from_utf8_lossy(&out.stdout);
        text.rsplit("\",\"").next()?.chars().filter(char::is_ascii_digit).collect::<String>().parse().ok()
    } else {
        let status = std::fs::read_to_string(format!("/proc/{pid}/status")).ok()?;
        let line = status.lines().find(|l| l.starts_with("VmRSS:"))?;
        line.split_whitespace().nth(1)?.parse().ok()
    }
}
