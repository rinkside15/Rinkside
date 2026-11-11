//! A small blocking JSON-over-HTTPS client for the community server. Call it
//! from worker threads, never the UI thread.

use serde_json::Value;
use std::io::Read;
use std::sync::OnceLock;
use std::time::Duration;

/// What a request returned.
#[derive(Clone, Debug, Default)]
pub struct HttpResult {
    /// HTTP status, 0 = the server couldn't be reached.
    pub status: u16,
    /// The body parsed as JSON (Null when it isn't JSON).
    pub body: Value,
    /// The body as received (binary downloads).
    pub raw: Vec<u8>,
    /// A readable failure ("" on 2xx).
    pub error: String,
}

impl HttpResult {
    pub fn ok(&self) -> bool {
        (200..300).contains(&self.status)
    }

    /// A finished job with no HTTP call behind it.
    pub fn done(error: String) -> Self {
        Self {
            status: if error.is_empty() { 200 } else { 0 },
            error,
            ..Default::default()
        }
    }

    pub fn str(&self, key: &str) -> String {
        self.body.get(key).and_then(Value::as_str).unwrap_or("").to_string()
    }
}

/// The request body.
pub enum Body<'a> {
    None,
    Json(&'a Value),
    /// Sent as is, with its content type.
    Raw(&'a [u8], &'a str),
}

/// One agent for every request, so its connections (and their TLS sessions) are reused.
fn agent() -> &'static ureq::Agent {
    static AGENT: OnceLock<ureq::Agent> = OnceLock::new();
    AGENT.get_or_init(|| {
        ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(5))
            .timeout_read(Duration::from_secs(60))
            .timeout_write(Duration::from_secs(60))
            .user_agent("RinkSide/1")
            .build()
    })
}

/// `method` is "GET", "POST" or "DELETE"; `base` "http(s)://host[:port]";
/// `path` "/api/...".
pub fn request(method: &str, base: &str, path: &str, body: Body, token: &str) -> HttpResult {
    let url = format!("{}{}", base.trim_end_matches('/'), path);
    let mut req = agent().request(method, &url);
    if !token.is_empty() {
        req = req.set("Authorization", &format!("Bearer {token}"));
    }
    let response = match body {
        Body::None if method == "GET" || method == "DELETE" => req.call(),
        Body::None => req.set("Content-Type", "application/json").send_bytes(&[]),
        Body::Json(v) => req.set("Content-Type", "application/json").send_string(&v.to_string()),
        Body::Raw(bytes, content_type) => req.set("Content-Type", content_type).send_bytes(bytes),
    };
    let response = match response {
        Ok(r) => r,
        Err(ureq::Error::Status(_, r)) => r,
        Err(ureq::Error::Transport(t)) => {
            let error = match t.kind() {
                ureq::ErrorKind::InvalidUrl | ureq::ErrorKind::UnknownScheme => "bad server address",
                _ => "can't reach the server",
            };
            return HttpResult { error: error.into(), ..Default::default() };
        }
    };
    let status = response.status();
    let mut raw = Vec::new();
    let read = response.into_reader().take(2 << 30).read_to_end(&mut raw);
    let mut result = HttpResult {
        status,
        body: serde_json::from_slice(&raw).unwrap_or(Value::Null),
        raw,
        error: String::new(),
    };
    if read.is_err() {
        result.status = 0;
        result.error = "the download stopped".into();
    } else if !result.ok() {
        result.error = match result.body.get("error").and_then(Value::as_str) {
            Some(e) => e.to_string(),
            None => format!("server error {status}"),
        };
    }
    result
}

pub fn get(base: &str, path: &str) -> HttpResult {
    request("GET", base, path, Body::None, "")
}

/// Streams `url` into `out`, calling `progress(done, total)` as it goes (total
/// is 0 when the server doesn't say). `cancel` stops it.
pub fn download_to(
    url: &str,
    out: &mut dyn std::io::Write,
    progress: &mut dyn FnMut(u64, u64),
    cancel: &dyn Fn() -> bool,
) -> Result<(), String> {
    let response = match agent().get(url).call() {
        Ok(r) => r,
        Err(ureq::Error::Status(code, _)) => {
            return Err(format!("the server has no release to download right now (HTTP {code})"))
        }
        Err(_) => return Err(format!("couldn't reach {}. Check your internet connection", crate::config::shown_host(url))),
    };
    let total: u64 = response.header("Content-Length").and_then(|v| v.parse().ok()).unwrap_or(0);
    let mut reader = response.into_reader();
    let mut buf = vec![0u8; 1 << 16];
    let mut done = 0u64;
    loop {
        if cancel() {
            return Err("cancelled".into());
        }
        let n = reader.read(&mut buf).map_err(|_| "the download stopped".to_string())?;
        if n == 0 {
            break;
        }
        out.write_all(&buf[..n]).map_err(|_| "couldn't save the download (disk full?)".to_string())?;
        done += n as u64;
        progress(done, total);
    }
    if total != 0 && done != total {
        return Err("the download was cut short; try again".into());
    }
    Ok(())
}

/// Percent-encodes a path for a URL ("NHL Legacy Online.exe" ->
/// "NHL%20Legacy%20Online.exe").
pub fn url_path(path: &str) -> String {
    let mut out = String::with_capacity(path.len());
    for b in path.bytes() {
        if b.is_ascii_alphanumeric() || b"/-_.~".contains(&b) {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

#[cfg(test)]
mod tests {
    #[test]
    fn url_path_escapes() {
        assert_eq!(super::url_path("0.9.0/NHL Legacy Online.exe"), "0.9.0/NHL%20Legacy%20Online.exe");
    }
}
