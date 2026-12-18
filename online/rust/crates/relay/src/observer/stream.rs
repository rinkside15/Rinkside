//! ObserverStream.cs: the observers' input stream, TCP on the relay's UDP port number. The
//! observer says "RSOBS 1 <token>\n" and gets "OK\n" (or "NO <why>\n" and a close), then the
//! newest faceoff checkpoint and every frame of the match from its first round, and about once a
//! second a LIVE frame. Frames: u32 length (of what follows), u8 type, body; little-endian.
//!   TICK (1): u32 tick, u8 flags (bit 0 catch-up), u8 roster version, u8 count, then per player
//!             u8 slot, u8 kind, u16 length, the input.  LIVE (2): u32 the newest tick.
//!   LOBBY (3): u32 tick, u8 sender, u16 length, the message.  SNAP (4): a faceoff checkpoint.
//! Players' games upload checkpoints on the same port ("RSC1 1" store, "RSC1 2" agreement).
//!
//! The tick thread appends each frame once to a shared log of 64 KB blocks (the oldest spill to a
//! temp file past 32 MB) and wakes one fan-out thread at most once a tick; that thread sends each
//! observer what is new without blocking (a full socket waits for the next wake, an observer that
//! stays behind is dropped).

use super::checkpoint::{self, Compare};
use crate::log::Level;
use crate::protocol::packet::{Input, Out};
use crate::protocol::reliable::{Clock, Reliable};
use crate::ticklog::TickLog;
use crate::json::Obj;
use std::collections::{HashMap, HashSet, VecDeque};
use std::fmt;
use std::fs::File;
use std::io::{ErrorKind, Read, Seek, SeekFrom, Write};
use std::net::{IpAddr, Shutdown, SocketAddr, TcpListener, TcpStream};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::{Duration, Instant};

const HELLO_LIMIT: usize = 512;
const HELLO_TIMEOUT_MS: u64 = 5000;
const QUEUE_LIMIT_MS: i64 = 30000;
// A joiner's catch-up (the match so far) must go within this, then the 30 s rule holds.
const BACKLOG_MS: i64 = 300000;
const HELLOS_PER_MINUTE: i32 = 20;
const BLOCK_SHIFT: u32 = 16;
const BLOCK: usize = 1 << BLOCK_SHIFT;
const MEMORY_BLOCKS: usize = (32 << 20) / BLOCK;
// At most this much of one observer's log per send, so one joiner's catch-up cannot hold the others.
const SEND_CHUNK: u64 = 256 * 1024;
const SNAP_LIMIT: i32 = 64 * 1024;
pub const TICK: u8 = 1;
pub const LIVE: u8 = 2;
pub const LOBBY: u8 = 3;
pub const SNAP: u8 = 4;
// Under the game's own wait (kAgreeWaitMs, 1.5 s per receive), with room for the transfer.
const AGREE_WAIT_MS: i64 = 1000;
// A faceoff ordinal starts over every period: a vote joins a faceoff only with X within this
// many records (33.3 ms) of its first.
const FACEOFF_MAX_APART: u32 = 1800;

/// What the relay tells the stream about its players (kept by the tick thread).
#[derive(Default)]
pub struct PlayerDir {
    /// (address, the player as logged) per connected player, in slot order.
    pub players: Mutex<Vec<(IpAddr, String)>>,
}

impl PlayerDir {
    fn is_player(&self, a: IpAddr) -> bool {
        self.players.lock().unwrap().iter().any(|p| p.0 == a)
    }
    fn at(&self, a: IpAddr) -> String {
        self.players.lock().unwrap().iter().filter(|p| p.0 == a).map(|p| p.1.clone()).collect::<Vec<_>>().join("+")
    }
    fn count(&self) -> usize {
        self.players.lock().unwrap().len()
    }
    fn slots_at(&self, a: IpAddr) -> usize {
        self.players.lock().unwrap().iter().filter(|p| p.0 == a).count()
    }
}

/// An observer's game as the relay's DirtySDK peer (Dedicated): under the observer's lock.
#[derive(Default)]
pub struct Game {
    pub connection: Option<Reliable>,
    pub endpoint: Option<SocketAddr>,
    pub ready: bool,
    pub ready_sent: bool,
    pub ignored: i32,
    pub packet_second: i64,
    pub packets_this_second: i32,
    lobby_sent: usize,
}

#[derive(Default)]
struct Fan {
    cursor: u64,
    chunk_end: u64,
    behind_since: i64,
    caught_up: bool,
    live: [u8; 9],
    live_left: usize,
    live_at: i64,
}

pub struct Observer {
    pub address: IpAddr,
    pub name: String,
    pub game: Mutex<Game>,
    pub lobby_ready: AtomicBool,
    socket: TcpStream,
    joined_ms: i64,
    gone_why: Mutex<Option<String>>,
    fan: Mutex<Fan>,
}

impl Observer {
    pub fn gone(&self) -> bool {
        self.gone_why.lock().unwrap().is_some()
    }
}

impl fmt::Display for Observer {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        // try_lock: the tick thread may hold it while it logs (C# locks are re-entrant).
        match self.game.try_lock().ok().and_then(|g| g.endpoint) {
            Some(e) => write!(f, "[{}][{e}]", self.name),
            None => write!(f, "[{}][{}]", self.name, self.address),
        }
    }
}

/// The frame log: sealed 64 KB blocks (None: in the spill file at the same offset), the block
/// being written, and per block the end of the last frame that ends in it.
#[derive(Default)]
struct Log {
    sealed: Vec<Option<Arc<Vec<u8>>>>,
    head: Vec<u8>,
    len: u64,
    boundary: Vec<u64>,
}

struct Agreement {
    ordinal: Option<u32>,
    // The milestone's take tick (offset 16): copies of one faceoff share it, two faceoffs never do.
    // Without it a shootout attempt or a short period's faceoff with a repeated ordinal inside
    // FACEOFF_MAX_APART got an earlier faceoff's decision and every copy went back to it (#368).
    take_tick: Option<u32>,
    x: u32,
    votes: Vec<(IpAddr, Vec<u8>, Arc<Vec<u8>>)>,
    first_ms: i64,
    decided: Option<Arc<Vec<u8>>>,
    appended: bool,
}

pub type HelloFn = Box<dyn Fn(&str, IpAddr) + Send + Sync>;

pub struct ObserverStream {
    key: String,
    game: u64,
    max: usize,
    listener: TcpListener,
    clock: Clock,
    ticklog: Option<Arc<TickLog>>,
    pub dir: Arc<PlayerDir>,
    on_hello: Option<HelloFn>,
    log: Mutex<Log>,
    published: AtomicU64,
    first_in_memory: AtomicUsize,
    last_tick: AtomicU32,
    dirty: AtomicBool,
    observers: Mutex<Vec<Arc<Observer>>>,
    live: Mutex<Arc<Vec<Arc<Observer>>>>,
    gone: Mutex<VecDeque<Arc<Observer>>>,
    hellos: Mutex<HashMap<IpAddr, (i64, i32)>>,
    revoked: Mutex<HashSet<String>>,
    pre_match: Mutex<Vec<Vec<u8>>>,
    wake: (Mutex<bool>, Condvar),
    snaps: Mutex<VecDeque<(Vec<u8>, String)>>,
    latest_snap: Mutex<Option<(u32, Arc<Vec<u8>>)>>,
    agreements: Mutex<Vec<Arc<Mutex<Agreement>>>>,
    compare: Mutex<Compare>,
    spill_path: PathBuf,
    closing: AtomicBool,
    closed: AtomicBool,
    fan_out: Mutex<Option<thread::JoinHandle<()>>>,
}

impl ObserverStream {
    /// None unless NHL_DEDICATED_OBSERVER_KEY is set; a taken TCP port costs the observers, never the match.
    pub fn open(bind: IpAddr, port: u16, game: u64, clock: Clock, ticklog: Option<Arc<TickLog>>, dir: Arc<PlayerDir>, on_hello: Option<HelloFn>) -> Option<Arc<ObserverStream>> {
        let key = std::env::var("NHL_DEDICATED_OBSERVER_KEY").ok().filter(|k| !k.is_empty())?;
        let max = std::env::var("NHL_DEDICATED_OBSERVER_MAX").ok().and_then(|m| m.trim().parse::<i64>().ok()).filter(|m| *m > 0).unwrap_or(64) as usize;
        let listener = match TcpListener::bind((bind, port)) {
            Ok(l) => l,
            Err(e) => {
                crate::log!(Level::Warn, "[game {game} port {port}] Observers off: {e}");
                return None;
            }
        };
        let _ = listener.set_nonblocking(true);
        let mut rnd = [0u8; 16];
        let _ = getrandom::fill(&mut rnd);
        let tag: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
        let spill_path = std::env::temp_dir().join(format!("rinkside-observers-{game}-{port}-{tag}.bin"));
        Some(Arc::new(ObserverStream {
            key, game, max, listener, clock, ticklog, dir, on_hello,
            log: Mutex::default(),
            published: AtomicU64::new(0),
            first_in_memory: AtomicUsize::new(0),
            last_tick: AtomicU32::new(0),
            dirty: AtomicBool::new(false),
            observers: Mutex::default(),
            live: Mutex::new(Arc::new(vec![])),
            gone: Mutex::default(),
            hellos: Mutex::default(),
            revoked: Mutex::default(),
            pre_match: Mutex::default(),
            wake: (Mutex::new(false), Condvar::new()),
            snaps: Mutex::default(),
            latest_snap: Mutex::new(None),
            agreements: Mutex::default(),
            compare: Mutex::default(),
            spill_path,
            closing: AtomicBool::new(false),
            closed: AtomicBool::new(false),
            fan_out: Mutex::new(None),
        }))
    }

    pub fn start(self: &Arc<Self>) {
        let me = self.clone();
        thread::Builder::new().name("ObserverAccept".into()).spawn(move || me.accept_loop()).unwrap();
        let me = self.clone();
        *self.fan_out.lock().unwrap() = Some(thread::Builder::new().name("ObserverFanOut".into()).spawn(move || me.fan_out()).unwrap());
    }

    /// The observers that said a good hello and are still here.
    pub fn live(&self) -> Arc<Vec<Arc<Observer>>> {
        self.live.lock().unwrap().clone()
    }

    pub fn take_gone(&self) -> Option<Arc<Observer>> {
        self.gone.lock().unwrap().pop_front()
    }

    fn set_wake(&self) {
        *self.wake.0.lock().unwrap() = true;
        self.wake.1.notify_all();
    }

    pub fn wake(&self) {
        self.set_wake();
    }

    pub fn revoke(&self, name: &str) {
        self.revoked.lock().unwrap().insert(name.to_string());
        for o in self.live().iter() {
            if o.name == name {
                self.drop_observer(o, "Blaze took it out of the game");
            }
        }
    }

    pub fn drop_observer(&self, o: &Arc<Observer>, why: &str) {
        {
            let mut obs = self.observers.lock().unwrap();
            let mut gone = o.gone_why.lock().unwrap();
            if gone.is_some() {
                return;
            }
            *gone = Some(why.to_string());
            obs.retain(|x| !Arc::ptr_eq(x, o));
            *self.live.lock().unwrap() = Arc::new(obs.clone());
        }
        let ignored = o.game.try_lock().map(|g| g.ignored).unwrap_or(0);
        crate::log!(Level::Info, "Observer {o} left: {why} (it sent {ignored} messages, dropped)");
        if let Some(t) = &self.ticklog {
            t.write(Obj::new().str("k", "observer").str("ev", "leave").str("name", &o.name).str("why", why));
        }
        let _ = o.socket.shutdown(Shutdown::Both);
        self.gone.lock().unwrap().push_back(o.clone());
    }

    /// Tick thread, once per tick after the round's frames.
    pub fn kick(&self) {
        let now = self.clock.ms();
        let snaps: Vec<_> = self.snaps.lock().unwrap().drain(..).collect();
        {
            let mut c = self.compare.lock().unwrap();
            for (cp, who) in snaps {
                c.add(who, &cp, now);
            }
        }
        let mut agreed = vec![];
        {
            let list = self.agreements.lock().unwrap();
            for a in list.iter() {
                let mut a = a.lock().unwrap();
                if !a.appended {
                    if let Some(c) = self.decide(&mut a) {
                        a.appended = true;
                        agreed.push(c);
                    }
                }
            }
        }
        for c in agreed {
            self.append_snap(&c);
        }
        self.compare.lock().unwrap().judge(self.dir.count(), now);
        // With nobody watching the fan-out still moves old blocks to the spill file.
        let spill = (self.published.load(Ordering::SeqCst) >> BLOCK_SHIFT) as usize - self.first_in_memory.load(Ordering::SeqCst).min((self.published.load(Ordering::SeqCst) >> BLOCK_SHIFT) as usize) >= MEMORY_BLOCKS;
        if (!self.live().is_empty() || spill) && self.dirty.swap(false, Ordering::SeqCst) {
            self.set_wake();
        }
    }

    fn append_snap(&self, cp: &[u8]) {
        let x = u32::from_le_bytes(cp[8..12].try_into().unwrap());
        {
            let latest = self.latest_snap.lock().unwrap();
            if self.closed.load(Ordering::SeqCst) || latest.as_ref().is_some_and(|l| x <= l.0) {
                return;
            }
        }
        let mut frame = Vec::with_capacity(5 + cp.len());
        frame.extend_from_slice(&(1 + cp.len() as u32).to_le_bytes());
        frame.push(SNAP);
        frame.extend_from_slice(cp);
        self.append(&frame);
        *self.latest_snap.lock().unwrap() = Some((x, Arc::new(frame)));
        crate::log!(Level::Info, "Observers: faceoff checkpoint for record {x} ({} bytes)", cp.len());
        if let Some(t) = &self.ticklog {
            t.write(Obj::new().str("k", "observer").str("ev", "snap").int("x", x).int("bytes", cp.len() as i64));
        }
    }

    /// One input round, as built for the players' CombinedInputs (tick thread).
    pub fn tick(&self, n: u32, catch_up: bool, rv: u8, entries: &[(u8, &Input)]) {
        if self.closed.load(Ordering::SeqCst) {
            return;
        }
        let size = 12 + entries.iter().map(|e| 4 + e.1.payload.len()).sum::<usize>();
        let mut f = Vec::with_capacity(size);
        f.extend_from_slice(&((size - 4) as u32).to_le_bytes());
        f.push(TICK);
        f.extend_from_slice(&n.to_le_bytes());
        f.push(catch_up as u8);
        f.push(rv);
        f.push(entries.len() as u8);
        for (slot, input) in entries {
            f.push(*slot);
            f.push(input.kind);
            f.extend_from_slice(&(input.payload.len() as u16).to_le_bytes());
            f.extend_from_slice(&input.payload);
        }
        self.append(&f);
        self.last_tick.store(n, Ordering::SeqCst);
    }

    /// A lobby message forwarded during the match, in order with the TICK frames.
    pub fn lobby(&self, n: u32, sender: u8, payload: &[u8]) {
        if self.closed.load(Ordering::SeqCst) {
            return;
        }
        let mut f = Vec::with_capacity(12 + payload.len());
        f.extend_from_slice(&(8 + payload.len() as u32).to_le_bytes());
        f.push(LOBBY);
        f.extend_from_slice(&n.to_le_bytes());
        f.push(sender);
        f.extend_from_slice(&(payload.len() as u16).to_le_bytes());
        f.extend_from_slice(payload);
        self.append(&f);
    }

    /// A lobby message forwarded before the match: the fan-out sends these over each observer's
    /// game's DirtySDK connection once that game is ready.
    pub fn pre_match_lobby(&self, fragment: Vec<u8>) {
        self.pre_match.lock().unwrap().push(fragment);
        self.dirty.store(true, Ordering::SeqCst);
    }

    /// True once the match's first round is in the log.
    pub fn ticking(&self) -> bool {
        self.published.load(Ordering::SeqCst) > 0
    }

    fn append(&self, frame: &[u8]) {
        let mut l = self.log.lock().unwrap();
        let mut done = 0;
        while done < frame.len() {
            let n = (frame.len() - done).min(BLOCK - l.head.len());
            l.head.extend_from_slice(&frame[done..done + n]);
            done += n;
            if l.head.len() == BLOCK {
                let full = std::mem::replace(&mut l.head, Vec::with_capacity(BLOCK));
                l.sealed.push(Some(Arc::new(full)));
            }
        }
        l.len += frame.len() as u64;
        let b = ((l.len - 1) >> BLOCK_SHIFT) as usize;
        if l.boundary.len() <= b {
            l.boundary.resize(b + 1, 0);
        }
        l.boundary[b] = l.len;
        self.published.store(l.len, Ordering::SeqCst);
        self.dirty.store(true, Ordering::SeqCst);
    }

    /// At the relay's end: what is not sent yet gets up to 2 s, then every stream closes.
    pub fn close(&self) {
        self.closing.store(true, Ordering::SeqCst);
        self.set_wake();
        if let Some(h) = self.fan_out.lock().unwrap().take() {
            let deadline = Instant::now() + Duration::from_secs(3);
            while !h.is_finished() && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(10));
            }
        }
        self.closed.store(true, Ordering::SeqCst);
        for o in self.live().iter() {
            self.drop_observer(o, "the relay stopped");
        }
        let _ = std::fs::remove_file(&self.spill_path);
    }

    fn accept_loop(self: Arc<Self>) {
        crate::log!(Level::Info, "Observers: listening on TCP {}", self.listener.local_addr().map(|a| a.to_string()).unwrap_or_default());
        while !self.closing.load(Ordering::SeqCst) {
            match self.listener.accept() {
                Ok((tcp, peer)) => {
                    let me = self.clone();
                    thread::spawn(move || me.serve(tcp, peer.ip().to_canonical()));
                }
                Err(e) if e.kind() == ErrorKind::WouldBlock => thread::sleep(Duration::from_millis(20)),
                Err(_) => thread::sleep(Duration::from_millis(20)),
            }
        }
    }

    /// False when the address said too many hellos this minute.
    fn count_hello(&self, peer: IpAddr) -> bool {
        let now = self.clock.ms();
        let mut h = self.hellos.lock().unwrap();
        if h.len() > 4096 {
            h.clear();
        }
        let (mut window, mut count) = h.get(&peer).copied().unwrap_or((now, 0));
        if now - window >= 60000 {
            (window, count) = (now, 0);
        }
        h.insert(peer, (window, count + 1));
        count < HELLOS_PER_MINUTE
    }

    fn serve(self: Arc<Self>, mut tcp: TcpStream, peer: IpAddr) {
        let _ = tcp.set_nonblocking(false);
        if !self.count_hello(peer) {
            crate::log!(Level::Debug, "Observer stream from {peer}: over {HELLOS_PER_MINUTE} hellos a minute, closed");
            return;
        }
        let _ = tcp.set_nodelay(true);
        let start = Instant::now();
        let mut buf = vec![0u8; HELLO_LIMIT];
        let mut len = 0;
        let end = loop {
            if let Some(e) = buf[..len].iter().position(|b| *b == b'\n') {
                break e;
            }
            if len == HELLO_LIMIT {
                return refuse(&mut tcp, peer, "bad-token");
            }
            let left = Duration::from_millis(HELLO_TIMEOUT_MS).checked_sub(start.elapsed());
            let Some(left) = left.filter(|l| !l.is_zero()) else {
                crate::log!(Level::Debug, "Observer stream from {peer}: no hello in {HELLO_TIMEOUT_MS} ms");
                return;
            };
            let _ = tcp.set_read_timeout(Some(left));
            match tcp.read(&mut buf[len..]) {
                Ok(0) => return,
                Ok(n) => len += n,
                Err(e) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {
                    crate::log!(Level::Debug, "Observer stream from {peer}: no hello in {HELLO_TIMEOUT_MS} ms");
                    return;
                }
                Err(_) => return,
            }
        };
        // Encoding.ASCII: a byte outside ASCII reads as '?'.
        let hello: String = buf[..end].iter().map(|b| if *b < 0x80 { *b as char } else { '?' }).collect();
        let hello = hello.trim_end_matches('\r').to_string();
        if hello == "RSC1 1" || hello == "RSC1 2" {
            let early = buf[end + 1..len].to_vec();
            return self.take_snap(&mut tcp, peer, early, hello == "RSC1 2");
        }
        let mut name = String::new();
        let mut why = match hello.strip_prefix("RSOBS 1 ") {
            None => Some("bad-token"),
            Some(token) => match super::token::check(&self.key, token, self.game, chrono::Utc::now().timestamp()) {
                Ok(n) => {
                    name = n;
                    None
                }
                Err(w) => Some(w),
            },
        };
        {
            let obs = self.observers.lock().unwrap();
            if why.is_none() && self.revoked.lock().unwrap().contains(&name) {
                why = Some("expired");
            }
            // ponytail: two hellos at once may both pass this by one; Blaze holds the real cap.
            if why.is_none() && (obs.iter().filter(|o| o.name != name).count() >= self.max || self.closing.load(Ordering::SeqCst)) {
                why = Some("full");
            }
        }
        if let Some(why) = why {
            return refuse(&mut tcp, peer, why);
        }
        // OK first on the stream, then the newest checkpoint, so a joiner knows where to start.
        let _ = tcp.write_all(b"OK\n");
        let snap = self.latest_snap.lock().unwrap().as_ref().map(|s| s.1.clone());
        if let Some(snap) = snap {
            let _ = tcp.write_all(&snap);
        }
        let Ok(socket) = tcp.try_clone() else { return };
        let _ = socket.set_nonblocking(true); // the fan-out never waits on a full socket
        let o = Arc::new(Observer {
            address: peer,
            name: name.clone(),
            game: Mutex::new(Game { packet_second: -1, ..Default::default() }),
            lobby_ready: AtomicBool::new(false),
            socket,
            joined_ms: self.clock.ms(),
            gone_why: Mutex::new(None),
            fan: Mutex::new(Fan { behind_since: -1, live_at: i64::MIN / 2, ..Default::default() }),
        });
        let replaced = {
            let mut obs = self.observers.lock().unwrap();
            let r = obs.iter().find(|x| x.name == name).cloned();
            obs.push(o.clone());
            *self.live.lock().unwrap() = Arc::new(obs.clone());
            r
        };
        // One stream per token: a reconnect replaces the old one.
        if let Some(r) = replaced {
            self.drop_observer(&r, "its token opened a new stream");
        }
        // A revoke between the check above and the add found nothing to end (C# has this window too).
        if self.revoked.lock().unwrap().contains(&name) {
            return self.drop_observer(&o, "Blaze took it out of the game");
        }
        crate::log!(Level::Info, "Observer {o} joined ({} bytes to catch up)", self.published.load(Ordering::SeqCst));
        if let Some(t) = &self.ticklog {
            t.write(Obj::new().str("k", "observer").str("ev", "join").str("name", &name));
        }
        if let Some(h) = &self.on_hello {
            h(&name, peer);
        }
        self.set_wake();
        // It sends nothing after the hello: a byte or its close ends it.
        if len > end + 1 {
            return self.drop_observer(&o, "sent bytes after its hello");
        }
        let mut one = [0u8; 1];
        loop {
            if o.gone() {
                return;
            }
            match tcp.read(&mut one) {
                Ok(0) => return self.drop_observer(&o, "closed its stream"),
                Ok(_) => return self.drop_observer(&o, "sent bytes after its hello"),
                Err(e) if e.kind() == ErrorKind::WouldBlock => thread::sleep(Duration::from_millis(100)),
                Err(e) => return self.drop_observer(&o, &format!("stream error: {e}")),
            }
        }
    }

    /// A player's checkpoint after its hello: u32 length, then the checkpoint (`early` came with
    /// the hello). "RSC1 2" waits for the faceoff's agreement and answers "C1 <len>\n" and it.
    fn take_snap(&self, tcp: &mut TcpStream, peer: IpAddr, early: Vec<u8>, agree: bool) {
        if !self.dir.is_player(peer) {
            return refuse(tcp, peer, "not-a-player");
        }
        let deadline = Instant::now() + Duration::from_millis(HELLO_TIMEOUT_MS);
        let mut have = early;
        let mut read_to = |n: usize, have: &mut Vec<u8>| -> bool {
            let mut buf = [0u8; 8192];
            while have.len() < n {
                let Some(left) = deadline.checked_duration_since(Instant::now()) else { return false };
                let _ = tcp.set_read_timeout(Some(left.max(Duration::from_millis(1))));
                match tcp.read(&mut buf[..(n - have.len()).min(8192)]) {
                    Ok(0) | Err(_) => return false,
                    Ok(k) => have.extend_from_slice(&buf[..k]),
                }
            }
            true
        };
        if !read_to(4, &mut have) {
            return;
        }
        let size = i32::from_le_bytes(have[..4].try_into().unwrap());
        if !(12..=SNAP_LIMIT).contains(&size) {
            return refuse(tcp, peer, "bad-size");
        }
        if !read_to(4 + size as usize, &mut have) {
            return;
        }
        let cp = Arc::new(have[4..4 + size as usize].to_vec());
        if &cp[..4] != b"RSC1" {
            return refuse(tcp, peer, "bad-checkpoint");
        }
        let who = self.dir.at(peer);
        self.snaps.lock().unwrap().push_back((cp.to_vec(), if who.is_empty() { peer.to_string() } else { who }));
        let a = self.vote(peer, cp.clone());
        let version = u32::from_le_bytes(cp[4..8].try_into().unwrap());
        let mut agreed = None;
        if agree && version == 2 {
            // Decided at the latest AGREE_WAIT_MS after the faceoff's first vote.
            loop {
                agreed = {
                    let _list = self.agreements.lock().unwrap();
                    let mut g = a.lock().unwrap();
                    self.decide(&mut g)
                };
                if agreed.is_some() || self.closing.load(Ordering::SeqCst) {
                    break;
                }
                thread::sleep(Duration::from_millis(5));
            }
        }
        let _ = tcp.set_write_timeout(Some(Duration::from_secs(5)));
        match agreed {
            // The copy loads this already (take tick, archive, scales): no ~20 KB echo. An older
            // client reads any answer but "C1" as "keep your own", the same thing (#367).
            Some(c) if same_load(&c, &cp) => {
                let _ = tcp.write_all(b"SAME\n");
            }
            Some(c) => {
                let _ = tcp.write_all(format!("C1 {}\n", c.len()).as_bytes());
                let _ = tcp.write_all(&c);
            }
            None => {
                let _ = tcp.write_all(b"OK\n");
            }
        }
        let _ = tcp.shutdown(Shutdown::Write);
    }

    fn vote(&self, from: IpAddr, cp: Arc<Vec<u8>>) -> Arc<Mutex<Agreement>> {
        let key = vote_key(&cp);
        let x = u32::from_le_bytes(cp[8..12].try_into().unwrap());
        let v2 = cp.len() >= 32 && u32::from_le_bytes(cp[4..8].try_into().unwrap()) == 2;
        let ordinal = v2.then(|| u32::from_le_bytes(cp[20..24].try_into().unwrap()));
        let take_tick = v2.then(|| u32::from_le_bytes(cp[16..20].try_into().unwrap()));
        let mut list = self.agreements.lock().unwrap();
        let found = list.iter().rev().find(|g| {
            let g = g.lock().unwrap();
            g.ordinal == ordinal && g.take_tick == take_tick
                && if ordinal.is_none() { g.x == x } else { g.x.abs_diff(x) <= FACEOFF_MAX_APART }
        }).cloned();
        let a = match found {
            Some(a) => a,
            None => {
                let a = Arc::new(Mutex::new(Agreement { ordinal, take_tick, x, votes: vec![], first_ms: self.clock.ms(), decided: None, appended: false }));
                list.push(a.clone());
                // The 32 newest faceoffs, oldest out first.
                if list.len() > 32 {
                    list.remove(0);
                }
                a
            }
        };
        {
            let mut g = a.lock().unwrap();
            let mine = g.votes.iter().filter(|v| v.0 == from).count();
            if g.decided.is_none() && mine < self.dir.slots_at(from).max(1) {
                g.votes.push((from, key, cp));
            }
        }
        a
    }

    /// The faceoff's answer, kept once there is one: the checkpoint more than half the players
    /// sent; failing that, once every player voted or AGREE_WAIT_MS after the first vote, the
    /// first one taken (a split 2-player match is still healed).
    // ponytail: with no majority the first uploader decides; only an archive the relay can check
    // itself would close that.
    fn decide(&self, a: &mut Agreement) -> Option<Arc<Vec<u8>>> {
        if let Some(d) = &a.decided {
            return Some(d.clone());
        }
        if a.votes.is_empty() {
            return None;
        }
        let players = self.dir.count().max(1);
        let mut groups: Vec<(&Vec<u8>, usize, &Arc<Vec<u8>>)> = vec![];
        for v in &a.votes {
            match groups.iter_mut().find(|g| *g.0 == v.1) {
                Some(g) => g.1 += 1,
                None => groups.push((&v.1, 1, &v.2)),
            }
        }
        // MaxBy: the first of the largest.
        let best = groups.iter().fold(None::<&(&Vec<u8>, usize, &Arc<Vec<u8>>)>, |b, g| if b.is_none_or(|b| g.1 > b.1) { Some(g) } else { b }).unwrap();
        // When the votes still to come cannot make another checkpoint a majority, the answer is the
        // first vote's whatever comes, so it is given now: always so in a 2-player match, where the
        // first copy at the restore used to wait up to AGREE_WAIT_MS for its own answer (#367).
        let remaining = players.saturating_sub(a.votes.len());
        let other_best = groups.iter().filter(|g| *g.0 != a.votes[0].1).map(|g| g.1).max().unwrap_or(0);
        let decided = if best.1 * 2 > players {
            best.2.clone()
        } else if a.votes.len() >= players
            || (other_best + remaining) * 2 <= players
            || self.clock.ms() - a.first_ms >= AGREE_WAIT_MS
        {
            a.votes[0].2.clone()
        } else {
            return None;
        };
        a.decided = Some(decided.clone());
        a.votes.clear();
        Some(decided)
    }

    // One thread for every observer of this relay: woken by the tick thread when there is
    // something new (at most once a tick), else once a second (LIVE, the lateness rule).
    fn fan_out(self: Arc<Self>) {
        let mut close_by = 0i64;
        let mut spill: Option<File> = None;
        let mut spill_failed = false;
        loop {
            {
                let closing = self.closing.load(Ordering::SeqCst);
                let timeout = if closing { Duration::from_millis(50) } else if self.live().is_empty() { Duration::from_secs(3600) } else { Duration::from_secs(1) };
                let mut w = self.wake.0.lock().unwrap();
                if !*w {
                    w = self.wake.1.wait_timeout(w, timeout).unwrap().0;
                }
                *w = false;
            }
            let now = self.clock.ms();
            let closing = self.closing.load(Ordering::SeqCst);
            if closing && close_by == 0 {
                close_by = now + 2000;
            }
            let end = self.published.load(Ordering::SeqCst);
            let (mut again, mut done) = (false, true);
            for o in self.live().iter() {
                if o.gone() {
                    continue;
                }
                self.send_lobby(o);
                match self.pump(o, end, now, &mut spill) {
                    Ok(a) => again |= a,
                    Err(e) => {
                        self.drop_observer(o, &format!("send failed: {e}"));
                        continue;
                    }
                }
                {
                    let f = o.fan.lock().unwrap();
                    if f.cursor < end || f.live_left > 0 {
                        done = false;
                    }
                }
                self.late(o, end, now, closing);
            }
            self.spill(end, &mut spill, &mut spill_failed);
            if closing && (done || now >= close_by) {
                return;
            }
            if again {
                self.set_wake();
            }
        }
    }

    /// Sends what it can from the observer's cursor (LIVE frames on frame boundaries, about once
    /// a second). True when it read the spill file and wants another turn at once.
    fn pump(&self, o: &Observer, end: u64, now: i64, spill: &mut Option<File>) -> std::io::Result<bool> {
        let mut f = o.fan.lock().unwrap();
        if f.live_left > 0 && !send_live(o, &mut f)? {
            return Ok(false);
        }
        loop {
            if f.cursor >= f.chunk_end {
                // On a frame boundary. Also during a joiner's catch-up: LIVE tells it how far to go.
                if end > 0 && now - f.live_at >= 1000 {
                    f.live_at = now;
                    f.live[..4].copy_from_slice(&5u32.to_le_bytes());
                    f.live[4] = LIVE;
                    f.live[5..].copy_from_slice(&self.last_tick.load(Ordering::SeqCst).to_le_bytes());
                    f.live_left = 9;
                    if !send_live(o, &mut f)? {
                        return Ok(false);
                    }
                }
                if f.cursor >= end {
                    return Ok(false);
                }
                let (mut stop, want) = (end, f.cursor + SEND_CHUNK);
                if want < end {
                    let l = self.log.lock().unwrap();
                    let e = l.boundary.get((want >> BLOCK_SHIFT) as usize).copied().unwrap_or(0);
                    if e > f.cursor && e < end {
                        stop = e;
                    }
                }
                f.chunk_end = stop;
            }
            let (bytes, from_file) = self.read(f.cursor, f.chunk_end, spill)?;
            let mut sent = 0;
            while sent < bytes.len() {
                match (&o.socket).write(&bytes[sent..]) {
                    Ok(0) => return Err(std::io::Error::new(ErrorKind::WriteZero, "closed")),
                    Ok(n) => sent += n,
                    Err(e) if e.kind() == ErrorKind::WouldBlock => break,
                    Err(e) => return Err(e),
                }
            }
            f.cursor += sent as u64;
            if sent < bytes.len() {
                return Ok(false); // its socket is full: the next wake goes on
            }
            if from_file {
                return Ok(true); // more from the file, after the others had a turn
            }
        }
    }

    /// The log's bytes [from, to): from memory, or one block's part read back from the spill file.
    fn read(&self, from: u64, to: u64, spill: &mut Option<File>) -> std::io::Result<(Vec<u8>, bool)> {
        let mut out = Vec::with_capacity((to - from) as usize);
        let mut at = from;
        let l = self.log.lock().unwrap();
        while at < to {
            let b = (at >> BLOCK_SHIFT) as usize;
            let off = (at as usize) & (BLOCK - 1);
            let n = ((BLOCK - off) as u64).min(to - at) as usize;
            if b < l.sealed.len() {
                match &l.sealed[b] {
                    Some(block) => out.extend_from_slice(&block[off..off + n]),
                    None => {
                        if !out.is_empty() {
                            break;
                        }
                        drop(l);
                        let f = spill.as_mut().ok_or_else(|| std::io::Error::other("spilled block without a file"))?;
                        f.seek(SeekFrom::Start(((b as u64) << BLOCK_SHIFT) + off as u64))?;
                        let mut part = vec![0u8; n];
                        f.read_exact(&mut part)?;
                        return Ok((part, true));
                    }
                }
            } else {
                out.extend_from_slice(&l.head[off..off + n]);
            }
            at += n as u64;
        }
        Ok((out, false))
    }

    // An observer that stays behind is dropped: 30 s once caught up, 5 min for a first catch-up.
    fn late(&self, o: &Arc<Observer>, end: u64, now: i64, closing: bool) {
        let why = {
            let mut f = o.fan.lock().unwrap();
            if f.cursor >= end && f.live_left == 0 {
                f.behind_since = -1;
                f.caught_up = true;
                return;
            }
            if f.behind_since < 0 {
                f.behind_since = now;
            }
            if closing {
                return;
            }
            if f.caught_up && now - f.behind_since > QUEUE_LIMIT_MS {
                format!("its stream fell {} s behind", QUEUE_LIMIT_MS / 1000)
            } else if !f.caught_up && now - o.joined_ms > BACKLOG_MS {
                "its catch-up took too long".to_string()
            } else {
                return;
            }
        };
        self.drop_observer(o, &why);
    }

    // The pre-match lobby to the observer's game once it is ready for it. Never under the list
    // lock while sending: the tick thread holds the observer's lock and then takes others.
    fn send_lobby(&self, o: &Observer) {
        let (sent, ready) = {
            let g = o.game.lock().unwrap();
            (g.lobby_sent, g.connection.is_some())
        };
        let count = self.pre_match.lock().unwrap().len();
        if !ready || !o.lobby_ready.load(Ordering::SeqCst) || sent >= count {
            return;
        }
        let copy: Vec<Vec<u8>> = self.pre_match.lock().unwrap()[sent..].to_vec();
        for fragment in &copy {
            let mut g = o.game.lock().unwrap();
            if let Some(c) = g.connection.as_mut() {
                c.send(&Out::Lobby(fragment));
            }
            g.lobby_sent += 1;
        }
        if sent == 0 {
            crate::log!(Level::Info, "Observer {o}: the pre-match lobby so far went to its game ({} fragments)", copy.len());
        }
    }

    // Past MEMORY_BLOCKS the oldest whole blocks go to the spill file (written from this thread,
    // outside the log's lock) and their memory is freed.
    fn spill(&self, end: u64, spill: &mut Option<File>, failed: &mut bool) {
        let head = (end >> BLOCK_SHIFT) as usize;
        while !*failed && head - self.first_in_memory.load(Ordering::SeqCst).min(head) >= MEMORY_BLOCKS {
            let b = self.first_in_memory.load(Ordering::SeqCst);
            let block = self.log.lock().unwrap().sealed.get(b).cloned().flatten();
            let Some(block) = block else { return };
            let r = (|| -> std::io::Result<()> {
                if spill.is_none() {
                    *spill = Some(std::fs::OpenOptions::new().read(true).write(true).create_new(true).open(&self.spill_path)?);
                }
                let f = spill.as_mut().unwrap();
                f.seek(SeekFrom::Start((b as u64) << BLOCK_SHIFT))?;
                f.write_all(&block)
            })();
            if let Err(e) = r {
                crate::log!(Level::Warn, "Observers: spill file failed ({e}); the frame log stays in memory");
                *failed = true;
                return;
            }
            self.log.lock().unwrap().sealed[b] = None;
            self.first_in_memory.store(b + 1, Ordering::SeqCst);
        }
    }
}

fn send_live(o: &Observer, f: &mut Fan) -> std::io::Result<bool> {
    let from = 9 - f.live_left;
    match (&o.socket).write(&f.live[from..]) {
        Ok(n) => f.live_left -= n,
        Err(e) if e.kind() == ErrorKind::WouldBlock => {}
        Err(e) => return Err(e),
    }
    Ok(f.live_left == 0)
}

fn refuse(tcp: &mut TcpStream, peer: IpAddr, why: &str) {
    crate::log!(Level::Info, "Observer stream from {peer} refused: {why}");
    let _ = tcp.set_write_timeout(Some(Duration::from_secs(5)));
    let _ = tcp.write_all(format!("NO {why}\n").as_bytes());
    let _ = tcp.shutdown(Shutdown::Write);
}

/// Whether a copy that sent `own` loads exactly `agreed`: same take tick, archive and trailer
/// after the controllers (the height scales c1_capture.cpp also takes from an answer).
fn same_load(agreed: &Arc<Vec<u8>>, own: &Arc<Vec<u8>>) -> bool {
    if Arc::ptr_eq(agreed, own) {
        return true;
    }
    let loaded = |cp: &[u8]| -> Option<Vec<u8>> {
        let (parts, _, end) = checkpoint::parts_end(cp)?;
        let mut v: Vec<u8> = parts.iter().filter(|p| p.0 == "take tick" || p.0 == "archive").flat_map(|p| p.1.clone()).collect();
        v.extend_from_slice(cp.get(end..)?);
        Some(v)
    };
    matches!((loaded(agreed), loaded(own)), (Some(a), Some(b)) if a == b)
}

/// What a copy loads from the answer: the take tick and the archive; the whole checkpoint when
/// it does not parse.
fn vote_key(cp: &[u8]) -> Vec<u8> {
    match checkpoint::parts(cp) {
        None => cp.to_vec(),
        Some((parts, _)) => parts.iter().filter(|p| p.0 == "take tick" || p.0 == "archive").flat_map(|p| p.1.clone()).collect(),
    }
}
