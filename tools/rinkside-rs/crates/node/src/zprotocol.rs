//! Contract A: ZProtocol v3, the line format Blaze and the provider speak
//! (docs/orchestrator-design.md section 4). Byte-compatible with ZProtocol.cs.

use serde::de::DeserializeOwned;
use serde::Deserialize;
use serde_json::Value;
use std::io::{self, BufRead, BufReader, Read};

pub const MAX_LINE: usize = 64 * 1024;

#[derive(Debug, Clone, PartialEq)]
pub enum Command {
    Reserve(Reserve),
    Destroy { guid: String },
    ResetAll { protocols: Vec<String> },
    PlayerJoining { ip: String, slot: u8, guid: String },
    PlayerLeaving { slot: u8, guid: String },
}

#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(rename_all = "PascalCase")]
pub struct Reserve {
    pub game_id: u64,
    pub guid: String,
    pub topology: i64,
    pub game_protocol_version: String,
    pub max_players: i32,
    pub match_maker_z_protocol_port: u16,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Status {
    Ok = 1,
    Error = 2,
    NoCapacity = 3,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Response {
    Generic(Status),
    Reserve { host: String, port: u16, status: Status },
}

// ponytail: strings go through serde_json, which escapes less than .NET's default
// encoder (non-ASCII, <>&'+). The node only writes GUIDs and a config-validated
// host, so the bytes match; add a JavaScriptEncoder clone if free text is ever sent.
fn s(v: &str) -> String {
    serde_json::to_string(v).unwrap()
}

impl Command {
    pub fn encode(&self) -> Vec<u8> {
        let body = match self {
            Command::Reserve(r) => format!(
                r#""Id":1,"Request":{{"GameId":{},"Guid":{},"Topology":{},"GameProtocolVersion":{},"MaxPlayers":{},"MatchMakerZProtocolPort":{}}}"#,
                r.game_id,
                s(&r.guid),
                r.topology,
                s(&r.game_protocol_version),
                r.max_players,
                r.match_maker_z_protocol_port
            ),
            Command::Destroy { guid } => format!(r#""Id":2,"Guid":{}"#, s(guid)),
            Command::ResetAll { protocols } => format!(
                r#""Id":3,"GameProtocolVersions":{}"#,
                serde_json::to_string(protocols).unwrap()
            ),
            Command::PlayerJoining { ip, slot, guid } => {
                format!(r#""Id":4,"IpAddress":{},"Slot":{slot},"Guid":{}"#, s(ip), s(guid))
            }
            Command::PlayerLeaving { slot, guid } => {
                format!(r#""Id":5,"Slot":{slot},"Guid":{}"#, s(guid))
            }
        };
        format!("{{{body},\"Version\":3}}\n").into_bytes()
    }

    pub fn decode(line: &[u8]) -> Result<Command, String> {
        let v = parse(line)?;
        Ok(match v.get("Id").and_then(Value::as_i64) {
            Some(1) => {
                let mut r: Reserve = field(&v, "Request")?;
                r.guid = guid(&r.guid)?;
                Command::Reserve(r)
            }
            Some(2) => Command::Destroy { guid: guid_field(&v)? },
            Some(3) => Command::ResetAll { protocols: field(&v, "GameProtocolVersions")? },
            Some(4) => Command::PlayerJoining {
                ip: field(&v, "IpAddress")?,
                slot: field(&v, "Slot")?,
                guid: guid_field(&v)?,
            },
            Some(5) => Command::PlayerLeaving { slot: field(&v, "Slot")?, guid: guid_field(&v)? },
            _ => return Err("unknown command".into()),
        })
    }
}

impl Response {
    pub fn encode(&self) -> Vec<u8> {
        let line = match self {
            Response::Generic(st) => format!(r#"{{"Id":1,"Version":3,"Status":{}}}"#, *st as u8),
            Response::Reserve { host, port, status } => format!(
                r#"{{"Id":2,"GameInstanceInfo":{{"Host":{},"Port":{port}}},"Version":3,"Status":{}}}"#,
                s(host),
                *status as u8
            ),
        };
        format!("{line}\n").into_bytes()
    }

    pub fn decode(line: &[u8]) -> Result<Response, String> {
        let v = parse(line)?;
        let status = match v.get("Status").and_then(Value::as_i64) {
            Some(1) => Status::Ok,
            Some(2) => Status::Error,
            Some(3) => Status::NoCapacity,
            _ => return Err("bad Status".into()),
        };
        Ok(match v.get("Id").and_then(Value::as_i64) {
            Some(1) => Response::Generic(status),
            Some(2) => {
                #[derive(Deserialize)]
                #[serde(rename_all = "PascalCase")]
                struct Info {
                    host: String,
                    port: u16,
                }
                let i: Info = field(&v, "GameInstanceInfo")?;
                Response::Reserve { host: i.host, port: i.port, status }
            }
            _ => return Err("unknown response".into()),
        })
    }
}

fn parse(line: &[u8]) -> Result<Value, String> {
    let v: Value = serde_json::from_slice(line).map_err(|e| e.to_string())?;
    if !v.is_object() {
        return Err("not an object".into());
    }
    match v.get("Version") {
        None => {}
        Some(n) if n.as_i64() == Some(3) => {}
        Some(n) => return Err(format!("Version {n}")),
    }
    Ok(v)
}

fn field<T: DeserializeOwned>(v: &Value, name: &str) -> Result<T, String> {
    let f = v.get(name).ok_or_else(|| format!("no {name}"))?;
    T::deserialize(f).map_err(|e| format!("{name}: {e}"))
}

fn guid_field(v: &Value) -> Result<String, String> {
    guid(&field::<String>(v, "Guid")?)
}

/// .NET reads only the 36-character hyphenated form, in either case.
pub fn guid(g: &str) -> Result<String, String> {
    let ok = g.len() == 36
        && g.char_indices().all(|(i, c)| match i {
            8 | 13 | 18 | 23 => c == '-',
            _ => c.is_ascii_hexdigit(),
        });
    if ok {
        Ok(g.to_ascii_lowercase())
    } else {
        Err(format!("bad Guid {g:?}"))
    }
}

/// One frame: bytes up to LF, at most MAX_LINE of them. The caller sets the read timeout.
pub fn read_frame(r: impl Read) -> io::Result<Vec<u8>> {
    let mut buf = Vec::new();
    BufReader::new(r.take(MAX_LINE as u64 + 1)).read_until(b'\n', &mut buf)?;
    if buf.last() == Some(&b'\n') {
        buf.pop();
        Ok(buf)
    } else if buf.len() > MAX_LINE {
        Err(io::Error::new(io::ErrorKind::InvalidData, "line over 64 KiB"))
    } else {
        Err(io::ErrorKind::UnexpectedEof.into())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const G: &str = "0f8fad5b-d9cb-469f-a165-70867728950e";

    fn golden(name: &str) -> Vec<u8> {
        let path = format!("{}/tests/golden/{name}.txt", env!("CARGO_MANIFEST_DIR"));
        std::fs::read(&path).unwrap_or_else(|e| panic!("{path}: {e}"))
    }

    fn commands() -> Vec<(&'static str, Command)> {
        vec![
            (
                "reserve",
                Command::Reserve(Reserve {
                    game_id: 42,
                    guid: G.into(),
                    topology: 2,
                    game_protocol_version: "NHL16_1.00".into(),
                    max_players: 12,
                    match_maker_z_protocol_port: 3939,
                }),
            ),
            ("destroy", Command::Destroy { guid: G.into() }),
            ("reset", Command::ResetAll { protocols: vec!["NHL16_1.00".into()] }),
            (
                "joining",
                Command::PlayerJoining { ip: "192.0.2.10".into(), slot: 3, guid: G.into() },
            ),
            ("leaving", Command::PlayerLeaving { slot: 3, guid: G.into() }),
        ]
    }

    fn responses() -> Vec<(&'static str, Response)> {
        vec![
            (
                "reserve_ok",
                Response::Reserve { host: "192.0.2.1".into(), port: 17600, status: Status::Ok },
            ),
            ("generic_ok", Response::Generic(Status::Ok)),
            ("generic_error", Response::Generic(Status::Error)),
            ("generic_nocapacity", Response::Generic(Status::NoCapacity)),
        ]
    }

    #[test]
    fn golden_frames_round_trip_byte_for_byte() {
        for (name, c) in commands() {
            let bytes = golden(name);
            assert_eq!(String::from_utf8(c.encode()).unwrap(), String::from_utf8(bytes.clone()).unwrap(), "{name}");
            assert_eq!(Command::decode(&bytes[..bytes.len() - 1]).unwrap(), c, "{name}");
        }
        for (name, r) in responses() {
            let bytes = golden(name);
            assert_eq!(String::from_utf8(r.encode()).unwrap(), String::from_utf8(bytes.clone()).unwrap(), "{name}");
            assert_eq!(Response::decode(&bytes[..bytes.len() - 1]).unwrap(), r, "{name}");
        }
        assert_eq!(golden("reserve").len(), 186);
        assert_eq!(golden("reserve_ok").len(), 85);
    }

    #[test]
    fn decode_follows_dotnet_reader() {
        let upper = format!(r#"{{"Id":2,"Guid":"{}","Version":3}}"#, G.to_uppercase());
        assert_eq!(Command::decode(upper.as_bytes()).unwrap(), Command::Destroy { guid: G.into() });
        let unknown = format!(r#"{{"Id":2,"Guid":"{G}","Extra":[1],"Version":3}}"#);
        assert!(Command::decode(unknown.as_bytes()).is_ok());
        let no_version = format!(r#"{{"Id":2,"Guid":"{G}"}}"#);
        assert!(Command::decode(no_version.as_bytes()).is_ok());
        for bad in [
            format!(r#"{{"Id":2,"Guid":"{}","Version":3}}"#, G.replace('-', "")),
            format!(r#"{{"Id":2,"Guid":"{G}","Version":9}}"#),
            format!(r#"{{"Id":2,"guid":"{G}","Version":3}}"#),
            format!(r#"{{"Id":7,"Guid":"{G}","Version":3}}"#),
            r#"{"Id":4,"IpAddress":"x","Slot":256,"Guid":"0f8fad5b-d9cb-469f-a165-70867728950e"}"#.into(),
            "[1]".into(),
        ] {
            assert!(Command::decode(bad.as_bytes()).is_err(), "{bad}");
        }
    }

    #[test]
    fn read_frame_limits_length() {
        let mut ok = vec![b'x'; MAX_LINE];
        ok.push(b'\n');
        assert_eq!(read_frame(&ok[..]).unwrap().len(), MAX_LINE);
        let mut long = vec![b'x'; MAX_LINE + 1];
        long.push(b'\n');
        assert_eq!(read_frame(&long[..]).unwrap_err().kind(), io::ErrorKind::InvalidData);
        assert_eq!(read_frame(&b"{}"[..]).unwrap_err().kind(), io::ErrorKind::UnexpectedEof);
    }
}
