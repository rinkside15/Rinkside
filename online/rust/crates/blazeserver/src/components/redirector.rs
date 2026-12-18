//! RedirectorComponent (5): getServerInstance answers the core server's address.

use std::net::{IpAddr, Ipv4Addr};

use blaze_proto::types::{RedirectorIpAddress, ServerAddress, ServerInstanceInfo};
use blaze_proto::{Message, Struct};

use crate::state::Server;
use crate::log::log_warn;
use crate::net::dispatch::{Answer, Fail, ERR_SYSTEM};
use crate::net::Conn;

/// RedirectTargetFile's text: the active slot's port, or ip:port (Slots.ParseTarget).
fn parse_target(text: &str) -> Option<(Option<String>, u16)> {
    let text = text.trim();
    let (ip, port) = match text.rfind(':') {
        Some(i) => (Some(&text[..i]), &text[i + 1..]),
        None => (None, text),
    };
    let port: u16 = port.parse().ok().filter(|p| *p != 0)?;
    if let Some(ip) = ip {
        ip.parse::<IpAddr>().ok()?;
    }
    Some((ip.map(String::from), port))
}

/// Read on every redirect, so switching slots needs no restart.
fn redirect_target(file: &str) -> Option<(Option<String>, u16)> {
    if file.is_empty() {
        return None;
    }
    match std::fs::read_to_string(file) {
        Ok(t) => {
            let r = parse_target(&t);
            if r.is_none() {
                log_warn!("Slots", "redirect: {file} names no port; answering with this server's own");
            }
            r
        }
        Err(e) => {
            log_warn!("Slots", "redirect: {file} unreadable ({e}); answering with this server's own");
            None
        }
    }
}

/// A player on this machine or its LAN gets the address they reached the redirector at; anyone
/// else the public one (CoreServerIp). NHL_TEST_CORE_HOST overrides both (test rigs).
fn core_server_host(srv: &Server, conn: &Conn) -> String {
    if let Some(forced) = std::env::var("NHL_TEST_CORE_HOST").ok().filter(|s| !s.is_empty()) {
        return forced;
    }
    let v4 = |ip: IpAddr| match ip {
        IpAddr::V4(a) => Some(a),
        IpAddr::V6(a) => a.to_ipv4_mapped(),
    };
    if let (Some(remote), Some(local)) = (v4(conn.peer.ip()), v4(conn.local.ip())) {
        let b = remote.octets();
        if remote.is_loopback() || b[0] == 10 || (b[0] == 172 && (16..32).contains(&b[1])) || (b[0] == 192 && b[1] == 168) {
            return local.to_string();
        }
    }
    srv.game_server_ip.clone()
}

pub fn get_server_instance(srv: &Server, conn: &Conn, _req: &Struct) -> Answer {
    let target = redirect_target(&srv.cfg.redirect_target_file);
    let host = target.as_ref().and_then(|t| t.0.clone()).unwrap_or_else(|| core_server_host(srv, conn));
    // C# converts with IPAddress.Parse, which throws on a host name: ERR_SYSTEM.
    let ip: Ipv4Addr = host.parse().map_err(|_| Fail::Code(ERR_SYSTEM))?;
    Ok(ServerInstanceInfo {
        address: Some(ServerAddress::IpAddress(Box::new(RedirectorIpAddress {
            hostname: Some(host),
            ip: u32::from(ip),
            port: target.map(|t| t.1).unwrap_or(srv.cfg.core_server_port),
        }))),
        secure: false,
        default_dns_address: 0,
        ..Default::default()
    }.to_struct())
}
