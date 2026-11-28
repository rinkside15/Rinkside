//! A minimal HTTP/1.1 client (one connection per request, `Connection: close`) and a minimal
//! HTTP server for the stand-ins the checks need (Discord, Blaze, the main server, a tunnel).
//! Hand-rolled so a check controls every byte: raw bodies, odd lengths, chunked uploads.

use crate::util::{Fail, R};
use serde_json::Value;
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{Shutdown, TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

pub const TIMEOUT: Duration = Duration::from_secs(10);

#[derive(Debug, Clone)]
pub struct Resp {
    pub status: u16,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl Resp {
    /// The body as JSON; an empty body is Null, anything else unparsable is the text as a string.
    pub fn json(&self) -> Value {
        if self.body.is_empty() {
            return Value::Null;
        }
        serde_json::from_slice(&self.body).unwrap_or_else(|_| Value::String(self.text()))
    }
    pub fn text(&self) -> String {
        String::from_utf8_lossy(&self.body).into_owned()
    }
    /// A response header, case-insensitively.
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(k, _)| k.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
}

/// Sends one request to 127.0.0.1:`port` and reads the whole answer.
pub fn request(port: u16, method: &str, path: &str, headers: &[(&str, &str)], body: &[u8]) -> R<Resp> {
    request_timeout(port, method, path, headers, body, TIMEOUT)
}

pub fn request_timeout(port: u16, method: &str, path: &str, headers: &[(&str, &str)], body: &[u8],
                       timeout: Duration) -> R<Resp> {
    let mut s = TcpStream::connect(("127.0.0.1", port)).map_err(|e| Fail(format!("connect :{port}: {e}")))?;
    s.set_read_timeout(Some(timeout))?;
    s.set_write_timeout(Some(timeout))?;
    let _ = s.set_nodelay(true);
    let mut head = format!("{method} {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nConnection: close\r\n");
    let mut has_len = false;
    for (k, v) in headers {
        has_len |= k.eq_ignore_ascii_case("content-length") || k.eq_ignore_ascii_case("transfer-encoding");
        head.push_str(&format!("{k}: {v}\r\n"));
    }
    if !has_len && (!body.is_empty() || !matches!(method, "GET" | "HEAD" | "DELETE")) {
        head.push_str(&format!("Content-Length: {}\r\n", body.len()));
    }
    head.push_str("\r\n");
    s.write_all(head.as_bytes())?;
    // A server may answer (a 413) and close before reading the whole body. Linux then fails the
    // rest of the write with EPIPE or a reset, while the answer already sits in the receive
    // queue, so read it as curl does; Windows buffers the write and never got here.
    if let Err(we) = s.write_all(body) {
        return read_response(&mut s).map_err(|e| Fail(format!("{method} {path}: write: {we}; read: {}", e.0)));
    }
    read_response(&mut s).map_err(|e| Fail(format!("{method} {path}: {}", e.0)))
}

/// Reads one response off a stream: status line, headers, then the body by Content-Length,
/// chunked, or until the server closes.
pub fn read_response(s: &mut TcpStream) -> R<Resp> {
    let mut r = BufReader::new(s);
    let (status, headers) = read_head(&mut r)?;
    let get = |n: &str| headers.iter().find(|(k, _)| k.eq_ignore_ascii_case(n)).map(|(_, v)| v.clone());
    let mut body = Vec::new();
    if get("transfer-encoding").is_some_and(|v| v.eq_ignore_ascii_case("chunked")) {
        loop {
            let mut line = String::new();
            r.read_line(&mut line)?;
            let n = usize::from_str_radix(line.trim().split(';').next().unwrap_or(""), 16)
                .map_err(|_| Fail(format!("bad chunk size {line:?}")))?;
            if n == 0 {
                break;
            }
            let mut chunk = vec![0; n + 2];
            r.read_exact(&mut chunk)?;
            body.extend_from_slice(&chunk[..n]);
        }
    } else if let Some(n) = get("content-length").and_then(|v| v.trim().parse::<usize>().ok()) {
        body.resize(n, 0);
        r.read_exact(&mut body)?;
    } else if status != 204 && status != 304 {
        r.read_to_end(&mut body)?;
    }
    Ok(Resp { status, headers, body })
}

/// Status and headers of a response (or a request: the "status" is then 0 and the first line
/// is returned as the header named ":line").
pub fn read_head(r: &mut impl BufRead) -> R<(u16, Vec<(String, String)>)> {
    let mut line = String::new();
    if r.read_line(&mut line)? == 0 {
        return Err("connection closed before an answer".into());
    }
    let status = line.split_whitespace().nth(1).and_then(|s| s.parse().ok()).unwrap_or(0);
    let mut headers = vec![(":line".to_string(), line.trim_end().to_string())];
    loop {
        let mut h = String::new();
        r.read_line(&mut h)?;
        let h = h.trim_end();
        if h.is_empty() {
            break;
        }
        if let Some((k, v)) = h.split_once(':') {
            headers.push((k.trim().to_string(), v.trim().to_string()));
        }
    }
    Ok((status, headers))
}

// ---------------------------------------------------------------------------------------------
// Stand-in servers
// ---------------------------------------------------------------------------------------------

#[derive(Debug, Clone)]
pub struct Req {
    pub method: String,
    /// Path with its query string.
    pub path: String,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl Req {
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(k, _)| k.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
    pub fn json(&self) -> Value {
        serde_json::from_slice(&self.body).unwrap_or(Value::Null)
    }
}

pub struct Reply {
    pub status: u16,
    pub content_type: &'static str,
    pub body: Vec<u8>,
}

impl Reply {
    pub fn json(status: u16, v: &Value) -> Reply {
        Reply { status, content_type: "application/json", body: v.to_string().into_bytes() }
    }
    pub fn empty(status: u16) -> Reply {
        Reply { status, content_type: "text/plain", body: Vec::new() }
    }
}

type Handler = dyn Fn(&Req) -> Reply + Send + Sync;

/// A stand-in HTTP server on 127.0.0.1 (a thread per connection). Every request is kept in
/// `hits`. Stops when dropped.
pub struct Fake {
    pub port: u16,
    pub hits: Arc<Mutex<Vec<Req>>>,
    stop: Arc<AtomicBool>,
}

impl Fake {
    pub fn start(handler: impl Fn(&Req) -> Reply + Send + Sync + 'static) -> R<Fake> {
        let listener = TcpListener::bind(("127.0.0.1", 0))?;
        let port = listener.local_addr()?.port();
        let hits = Arc::new(Mutex::new(Vec::new()));
        let stop = Arc::new(AtomicBool::new(false));
        let handler: Arc<Handler> = Arc::new(handler);
        let (h2, s2) = (hits.clone(), stop.clone());
        std::thread::spawn(move || {
            for conn in listener.incoming() {
                if s2.load(Ordering::SeqCst) {
                    break;
                }
                let Ok(conn) = conn else { continue };
                let (handler, hits) = (handler.clone(), h2.clone());
                std::thread::spawn(move || {
                    let _ = serve_one(conn, &*handler, &hits);
                });
            }
        });
        Ok(Fake { port, hits, stop })
    }

    pub fn url(&self) -> String {
        format!("http://127.0.0.1:{}", self.port)
    }

    /// The requests so far whose path starts with `prefix`.
    pub fn hits_to(&self, prefix: &str) -> Vec<Req> {
        self.hits.lock().unwrap().iter().filter(|r| r.path.starts_with(prefix)).cloned().collect()
    }
}

impl Drop for Fake {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        let _ = TcpStream::connect_timeout(&([127, 0, 0, 1], self.port).into(), Duration::from_millis(200));
    }
}

fn serve_one(mut conn: TcpStream, handler: &Handler, hits: &Mutex<Vec<Req>>) -> R {
    conn.set_read_timeout(Some(TIMEOUT))?;
    let mut r = BufReader::new(conn.try_clone()?);
    let (_, headers) = read_head(&mut r)?;
    let line = headers[0].1.clone();
    let mut parts = line.split_whitespace();
    let method = parts.next().unwrap_or("").to_string();
    let path = parts.next().unwrap_or("").to_string();
    let len = headers.iter().find(|(k, _)| k.eq_ignore_ascii_case("content-length"))
        .and_then(|(_, v)| v.parse::<usize>().ok()).unwrap_or(0);
    let mut body = vec![0; len];
    r.read_exact(&mut body)?;
    let req = Req { method, path, headers: headers[1..].to_vec(), body };
    hits.lock().unwrap().push(req.clone());
    let reply = handler(&req);
    let head = format!("HTTP/1.1 {} X\r\nContent-Type: {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                       reply.status, reply.content_type, reply.body.len());
    conn.write_all(head.as_bytes())?;
    conn.write_all(&reply.body)?;
    let _ = conn.shutdown(Shutdown::Both);
    Ok(())
}
