//! Load generators: HTTP request loops, tunnel DATA between game pairs, voice fan-out, and
//! held connections (rink event streams, Watch long-polls).

use crate::http;
use crate::udp::{packet, Game};
use std::io::{BufReader, Read, Write};
use std::net::TcpStream;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

/// One request to make.
pub struct Req {
    pub method: &'static str,
    pub path: String,
    pub headers: Vec<(&'static str, String)>,
    pub body: Vec<u8>,
}

/// What a load loop measured.
#[derive(Default)]
pub struct Load {
    pub ok: u64,
    pub errors: u64,
    /// Latencies of the answered requests, microseconds.
    pub lat_us: Vec<u32>,
    pub wall_s: f64,
    /// A few error answers ("429 /api/chat"), for the report.
    pub error_kinds: Vec<String>,
}

/// `threads` loops each sending `make(i)` (i counts up across threads), one connection a
/// request, for `dur` or until `limit` requests are made.
pub fn http_load(port: u16, threads: usize, dur: Duration, limit: Option<u64>, make: &(dyn Fn(u64) -> Req + Sync)) -> Load {
    let counter = AtomicU64::new(0);
    let out = Mutex::new(Load::default());
    let t0 = Instant::now();
    std::thread::scope(|sc| {
        for _ in 0..threads {
            sc.spawn(|| {
                let mut mine = Load::default();
                while t0.elapsed() < dur {
                    let i = counter.fetch_add(1, Ordering::SeqCst);
                    if limit.is_some_and(|l| i >= l) {
                        break;
                    }
                    let r = make(i);
                    let h: Vec<(&str, &str)> = r.headers.iter().map(|(k, v)| (*k, v.as_str())).collect();
                    let s = Instant::now();
                    match request(port, r.method, &r.path, &h, &r.body) {
                        Ok(resp) if resp.status < 400 => {
                            mine.ok += 1;
                            mine.lat_us.push(s.elapsed().as_micros() as u32);
                        }
                        other => {
                            mine.errors += 1;
                            if mine.error_kinds.len() < 3 {
                                mine.error_kinds.push(match other {
                                    Ok(resp) => format!("{} {} {}", resp.status, r.method, r.path),
                                    Err(e) => format!("{} {}: {}", r.method, r.path, e.0),
                                });
                            }
                        }
                    }
                }
                let mut o = out.lock().unwrap();
                o.ok += mine.ok;
                o.errors += mine.errors;
                o.lat_us.extend(mine.lat_us);
                if o.error_kinds.len() < 5 {
                    o.error_kinds.extend(mine.error_kinds);
                }
            });
        }
    });
    let mut o = out.into_inner().unwrap();
    o.wall_s = t0.elapsed().as_secs_f64();
    o
}

/// One request as http::request makes it, but the connection is dropped only after the server
/// closes it. Closing first leaves the client's port in TIME_WAIT, and at a few thousand
/// requests a second Windows runs out of ports (os error 10048) within a minute.
fn request(port: u16, method: &str, path: &str, headers: &[(&str, &str)], body: &[u8]) -> crate::util::R<http::Resp> {
    let mut s = TcpStream::connect(("127.0.0.1", port))?;
    s.set_read_timeout(Some(http::TIMEOUT))?;
    let _ = s.set_nodelay(true);
    let mut head = format!("{method} {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nConnection: close\r\n");
    for (k, v) in headers {
        head.push_str(&format!("{k}: {v}\r\n"));
    }
    if !body.is_empty() || method == "POST" {
        head.push_str(&format!("Content-Length: {}\r\n", body.len()));
    }
    head.push_str("\r\n");
    s.write_all(head.as_bytes())?;
    s.write_all(body)?;
    let r = http::read_response(&mut s)?;
    let mut rest = [0u8; 512];
    while matches!(s.read(&mut rest), Ok(n) if n > 0) {}
    Ok(r)
}

fn clock() -> &'static Instant {
    static C: OnceLock<Instant> = OnceLock::new();
    C.get_or_init(Instant::now)
}
fn now_ns() -> u64 {
    clock().elapsed().as_nanos() as u64
}

/// Datagram results: sent, received, one-way latencies.
#[derive(Default)]
pub struct Flow {
    pub sent: u64,
    pub received: u64,
    pub lat_us: Vec<u32>,
    pub wall_s: f64,
}

/// DATA between game pairs (a sends to b), each sender at `pps`, for `dur`. 100-byte payloads
/// carry a send timestamp; one-way latency is measured on arrival (same clock: one machine).
pub fn tunnel_data(pairs: &[(Game, Game)], pps: u64, dur: Duration) -> Flow {
    let stop = AtomicBool::new(false);
    let out = Mutex::new(Flow::default());
    let t0 = Instant::now();
    std::thread::scope(|sc| {
        for (a, b) in pairs {
            let (out, stop) = (&out, &stop);
            sc.spawn(move || {
                let mut sent = 0u64;
                let start = Instant::now();
                while start.elapsed() < dur {
                    // Send what the schedule owes, then nap a few milliseconds.
                    let due = (start.elapsed().as_secs_f64() * pps as f64) as u64;
                    while sent < due {
                        let mut body = b.vip.to_vec();
                        body.extend_from_slice(&3074u16.to_le_bytes());
                        body.extend_from_slice(&3074u16.to_le_bytes());
                        body.extend_from_slice(&now_ns().to_le_bytes());
                        body.resize(4 + 4 + 100, 0xAB);
                        let _ = a.sock.send_to(&packet(4, &body), ("127.0.0.1", a.port));
                        sent += 1;
                    }
                    std::thread::sleep(Duration::from_millis(2));
                }
                out.lock().unwrap().sent += sent;
            });
            sc.spawn(move || {
                let (mut got, mut lat) = (0u64, Vec::new());
                let _ = b.sock.set_read_timeout(Some(Duration::from_millis(200)));
                let mut buf = [0u8; 2048];
                loop {
                    match b.sock.recv_from(&mut buf) {
                        Ok((n, _)) if n >= 24 && buf[4] == 4 => {
                            let t = u64::from_le_bytes(buf[16..24].try_into().unwrap());
                            lat.push((now_ns().saturating_sub(t) / 1000) as u32);
                            got += 1;
                        }
                        Ok(_) => {}
                        Err(_) if stop.load(Ordering::SeqCst) => break,
                        Err(_) => {}
                    }
                }
                let mut o = out.lock().unwrap();
                o.received += got;
                o.lat_us.extend(lat);
            });
        }
        // Stop receivers once the senders are done and stragglers had time to arrive.
        sc.spawn(|| {
            std::thread::sleep(dur + Duration::from_millis(500));
            stop.store(true, Ordering::SeqCst);
        });
    });
    let mut o = out.into_inner().unwrap();
    o.wall_s = t0.elapsed().as_secs_f64() - 0.5;
    o
}

/// Voice: every game sends `pps` VOICE frames for game `game_id`; each reaches every other
/// joined game (fan-out). `keep` runs every 2 s (re-join, presence) so joins don't expire.
pub fn voice(games: &[Game], game_id: u64, pps: u64, dur: Duration, keep: &(dyn Fn() + Sync)) -> Flow {
    let stop = AtomicBool::new(false);
    let out = Mutex::new(Flow::default());
    let t0 = Instant::now();
    std::thread::scope(|sc| {
        for g in games {
            let out = &out;
            sc.spawn(move || {
                let (mut sent, start) = (0u64, Instant::now());
                while start.elapsed() < dur {
                    let due = (start.elapsed().as_secs_f64() * pps as f64) as u64;
                    while sent < due {
                        let mut body = game_id.to_le_bytes().to_vec();
                        body.extend_from_slice(&(sent as u16).to_le_bytes());
                        body.extend_from_slice(&[0, 0]);
                        body.extend_from_slice(&now_ns().to_le_bytes());
                        body.resize(12 + 80, 0x5A); // an Opus frame's size
                        let _ = g.sock.send_to(&packet(10, &body), ("127.0.0.1", g.port));
                        sent += 1;
                    }
                    std::thread::sleep(Duration::from_millis(5));
                }
                out.lock().unwrap().sent += sent;
            });
        }
        for g in games {
            let (out, stop) = (&out, &stop);
            sc.spawn(move || {
                let (mut got, mut lat) = (0u64, Vec::new());
                let mut buf = [0u8; 2048];
                // A separate handle on the same socket: reads here, the sender writes there.
                let sock = g.sock.try_clone().unwrap();
                let _ = sock.set_read_timeout(Some(Duration::from_millis(200)));
                loop {
                    match sock.recv_from(&mut buf) {
                        Ok((n, _)) if n >= 52 && buf[4] == 11 => {
                            let t = u64::from_le_bytes(buf[44..52].try_into().unwrap());
                            lat.push((now_ns().saturating_sub(t) / 1000) as u32);
                            got += 1;
                        }
                        Ok(_) => {}
                        Err(_) if stop.load(Ordering::SeqCst) => break,
                        Err(_) => {}
                    }
                }
                let mut o = out.lock().unwrap();
                o.received += got;
                o.lat_us.extend(lat);
            });
        }
        let stop = &stop;
        sc.spawn(move || {
            let start = Instant::now();
            while start.elapsed() < dur {
                std::thread::sleep(Duration::from_secs(2));
                keep();
            }
            std::thread::sleep(Duration::from_millis(500));
            stop.store(true, Ordering::SeqCst);
        });
    });
    let mut o = out.into_inner().unwrap();
    o.wall_s = t0.elapsed().as_secs_f64() - 0.5;
    o
}

/// Opens `n` GET connections to `path` and reads their answer heads; returns the streams
/// (still open) and how many got 200. `per_conn` gives each connection its headers.
pub fn hold(port: u16, n: usize, path: &str, per_conn: &dyn Fn(usize) -> Vec<(&'static str, String)>,
            read_head: bool) -> (Vec<TcpStream>, usize) {
    let mut streams = Vec::new();
    let mut ok = 0;
    for i in 0..n {
        let Ok(mut s) = TcpStream::connect(("127.0.0.1", port)) else { continue };
        let _ = s.set_read_timeout(Some(Duration::from_secs(40)));
        let mut head = format!("GET {path} HTTP/1.1\r\nHost: 127.0.0.1\r\n");
        for (k, v) in per_conn(i) {
            head.push_str(&format!("{k}: {v}\r\n"));
        }
        head.push_str("\r\n");
        if s.write_all(head.as_bytes()).is_err() {
            continue;
        }
        if read_head {
            let mut r = BufReader::new(s.try_clone().unwrap());
            if matches!(http::read_head(&mut r), Ok((200, _))) {
                ok += 1;
            }
            // Keep reading the events in the background so the server never blocks on a full socket.
            std::thread::spawn(move || {
                let mut buf = [0u8; 4096];
                while matches!(r.read(&mut buf), Ok(n) if n > 0) {}
            });
        }
        streams.push(s);
    }
    (streams, ok)
}
