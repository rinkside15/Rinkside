//! One client connection: a reader task that handles requests one at a time (as BlazeSDK does) and a
//! writer task behind a bounded queue. Notifications that wait for the connection to be free
//! (BlazeSDK `waitUntilFree`, its `IsBusyLock`) are held while a request is being handled and go
//! out right after its reply, in the order they were made. No lock is shared between connections:
//! C# sends every frame of every connection under one static lock.

use std::net::SocketAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use blaze_proto::frame::{Header, MSG_MESSAGE, MSG_NOTIFICATION};
use blaze_proto::Message;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::sync::{mpsc, watch};

use crate::state::Server;
use crate::log::{log_debug, log_info, log_warn};
use crate::net::dispatch;

/// Frames waiting to be written; a client that lets this many pile up is dropped.
const QUEUE: usize = 1024;
/// The largest request accepted, refused from the header before anything is allocated (C#
/// allocates whatever the header claims, up to 4 GiB). The game's own requests are a few KB.
pub const MAX_PAYLOAD: usize = 1 << 20;
/// preAuth tells the game `connIdleTimeout 120s`; it pings every 20 s.
const IDLE: Duration = Duration::from_secs(120);

static NEXT_ID: AtomicU64 = AtomicU64::new(1);

/// BlazeSDK's per-RPC debug line (logger `BlazeUtils`, as C# writes it at level Debug; ops and the
/// rigs search for it): "ID[n], UI[n], CONN_ID[n] Component::name [0xCCCC::0xNNNN]".
fn rpc(h: &Header, conn: u64) -> String {
    use blaze_proto::inventory;
    let name = if h.msg_type == MSG_NOTIFICATION {
        inventory::notification(h.component, h.command).map(|n| n.name)
    } else {
        inventory::command(h.component, h.command).map(|c| c.name)
    };
    format!("ID[{}], UI[{}], CONN_ID[{conn}] {}::{} [0x{:04X}::0x{:04X}]", h.msg_num, h.user_index,
        inventory::component_name(h.component).unwrap_or("?"), name.unwrap_or("?"), h.component, h.command)
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Role {
    Core,
    Redirector,
}

struct Busy {
    busy: bool,
    held: Vec<Vec<u8>>,
}

pub struct Conn {
    pub id: u64,
    pub peer: SocketAddr,
    pub local: SocketAddr,
    tx: mpsc::Sender<Vec<u8>>,
    busy: Mutex<Busy>,
    close: watch::Sender<bool>,
}

impl Conn {
    fn send(&self, frame: Vec<u8>) {
        if let Err(mpsc::error::TrySendError::Full(_)) = self.tx.try_send(frame) {
            log_warn!("Conn", "{}: {QUEUE} frames unsent, dropping the connection", self.id);
            self.close();
        }
    }

    pub fn close(&self) {
        self.close.send_replace(true);
    }

    /// Not closed yet (C# ServerManager.IsConnected).
    pub fn is_open(&self) -> bool {
        !*self.close.borrow()
    }

    /// A notification; `wait_until_free`: after the reply to the request in hand, if any.
    pub fn notify<T: Message>(&self, component: u16, id: u16, body: &T, wait_until_free: bool) {
        let h = Header { component, command: id, msg_type: MSG_NOTIFICATION, ..Header::default() };
        log_debug!("BlazeUtils", "-> async: {}", rpc(&h, self.id));
        let mut frame = Vec::new();
        h.write(&body.encode(), &mut frame);
        let mut b = self.busy.lock().unwrap();
        if wait_until_free && b.busy {
            b.held.push(frame);
        } else {
            drop(b);
            self.send(frame);
        }
    }

    fn begin(&self) {
        self.busy.lock().unwrap().busy = true;
    }

    /// The reply, then what waited for it.
    fn end(&self, reply: Vec<u8>) {
        let mut b = self.busy.lock().unwrap();
        self.send(reply);
        for f in b.held.drain(..) {
            self.send(f);
        }
        b.busy = false;
    }
}

pub async fn serve(srv: Arc<Server>, stream: TcpStream, role: Role) {
    let (Ok(peer), Ok(local)) = (stream.peer_addr(), stream.local_addr()) else { return };
    let _ = stream.set_nodelay(true);
    let (mut rd, wr) = stream.into_split();
    let (tx, rx) = mpsc::channel(QUEUE);
    let (close, closed) = watch::channel(false);
    let conn = Arc::new(Conn { id: NEXT_ID.fetch_add(1, Ordering::Relaxed), peer, local, tx, busy: Mutex::new(Busy { busy: false, held: Vec::new() }), close });
    log_info!("ProtoFireServer", "Connection({}) accepted from {peer}.", conn.id);
    let writer = tokio::spawn(write_loop(wr, rx, closed.clone()));
    if let Err(why) = read_loop(&srv, &conn, &mut rd, closed, role).await {
        log_info!("ProtoFireServer", "Connection({}) closed: {why}", conn.id);
    }
    conn.close();
    let _ = writer.await;
    log_info!("ProtoFireServer", "Connection({}) disconnected.", conn.id);
    if role == Role::Core {
        srv.disconnected(&conn);
    }
}

async fn write_loop(mut wr: tokio::net::tcp::OwnedWriteHalf, mut rx: mpsc::Receiver<Vec<u8>>, mut closed: watch::Receiver<bool>) {
    let mut buf = Vec::new();
    loop {
        tokio::select! {
            f = rx.recv() => {
                let Some(f) = f else { break };
                buf.clear();
                buf.extend_from_slice(&f);
                // Whatever else is queued goes in the same write.
                while let Ok(more) = rx.try_recv() {
                    buf.extend_from_slice(&more);
                }
                if wr.write_all(&buf).await.is_err() {
                    break;
                }
            }
            _ = closed.changed() => break,
        }
    }
    let _ = wr.shutdown().await;
}

async fn read_loop(srv: &Arc<Server>, conn: &Arc<Conn>, rd: &mut tokio::net::tcp::OwnedReadHalf,
    mut closed: watch::Receiver<bool>, role: Role) -> Result<(), String> {
    let mut buf: Vec<u8> = Vec::with_capacity(4096);
    loop {
        // A whole frame in the buffer?
        let parsed = Header::parse(&buf, MAX_PAYLOAD).map_err(|e| format!("frame refused: {e}"))?;
        if let Some((h, hlen, plen)) = parsed {
            if buf.len() >= hlen + plen {
                let body = buf[hlen..hlen + plen].to_vec();
                buf.drain(..hlen + plen);
                if h.msg_type != MSG_MESSAGE {
                    log_debug!("BlazeServer", "Connection({}) message with type {} not handled!", conn.id, h.msg_type);
                    continue;
                }
                conn.begin();
                log_debug!("BlazeUtils", "<- req: {}", rpc(&h, conn.id));
                match dispatch::dispatch(srv, conn, &h, &body, role).await {
                    Ok((error, reply)) => {
                        if error == 0 {
                            log_debug!("BlazeUtils", "-> resp: {}", rpc(&h, conn.id));
                        } else {
                            log_debug!("BlazeUtils", "-> err: {}, ERR[0x{error:08X}]", rpc(&h, conn.id));
                        }
                        let mut frame = Vec::new();
                        h.reply(error).write(&reply, &mut frame);
                        conn.end(frame);
                    }
                    Err(why) => return Err(why),
                }
                continue;
            }
            buf.reserve(hlen + plen - buf.len());
        }
        tokio::select! {
            r = tokio::time::timeout(IDLE, rd.read_buf(&mut buf)) => match r {
                Err(_) => return Err(format!("nothing for {} s", IDLE.as_secs())),
                Ok(Ok(0)) => return Ok(()),
                Ok(Ok(_)) => {}
                Ok(Err(e)) => return Err(e.to_string()),
            },
            _ = closed.changed() => return Ok(()),
        }
    }
}
