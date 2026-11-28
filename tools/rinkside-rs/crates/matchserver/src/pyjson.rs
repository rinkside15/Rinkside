//! JSON as Python's `json` module writes and reads it: `json.dumps` defaults (", " and ": "
//! separators, `ensure_ascii`, float `repr`), so answers are byte-for-byte the Python server's.

use crate::py;
use serde_json::Value;

pub fn dumps(v: &Value) -> Vec<u8> {
    let mut out = Vec::with_capacity(256);
    write(&mut out, v);
    out
}

pub fn write(out: &mut Vec<u8>, v: &Value) {
    match v {
        Value::Null => out.extend_from_slice(b"null"),
        Value::Bool(true) => out.extend_from_slice(b"true"),
        Value::Bool(false) => out.extend_from_slice(b"false"),
        Value::Number(n) => match n.as_f64() {
            Some(f) if n.is_f64() => {
                // json.dumps writes the float repr, NaN and Infinity as those words.
                let r = py::float_repr(f);
                out.extend_from_slice(match r.as_str() {
                    "nan" => b"NaN".as_slice(),
                    "inf" => b"Infinity",
                    "-inf" => b"-Infinity",
                    s => s.as_bytes(),
                });
            }
            _ => out.extend_from_slice(n.to_string().as_bytes()),
        },
        Value::String(s) => write_str(out, s),
        Value::Array(a) => {
            out.push(b'[');
            for (i, x) in a.iter().enumerate() {
                if i > 0 {
                    out.extend_from_slice(b", ");
                }
                write(out, x);
            }
            out.push(b']');
        }
        Value::Object(o) => {
            out.push(b'{');
            for (i, (k, x)) in o.iter().enumerate() {
                if i > 0 {
                    out.extend_from_slice(b", ");
                }
                write_str(out, k);
                out.extend_from_slice(b": ");
                write(out, x);
            }
            out.push(b'}');
        }
    }
}

pub fn write_str(out: &mut Vec<u8>, s: &str) {
    out.push(b'"');
    for c in s.chars() {
        match c {
            '"' => out.extend_from_slice(b"\\\""),
            '\\' => out.extend_from_slice(b"\\\\"),
            '\n' => out.extend_from_slice(b"\\n"),
            '\r' => out.extend_from_slice(b"\\r"),
            '\t' => out.extend_from_slice(b"\\t"),
            '\u{8}' => out.extend_from_slice(b"\\b"),
            '\u{c}' => out.extend_from_slice(b"\\f"),
            ' '..='~' => out.push(c as u8),
            c => {
                let mut buf = [0u16; 2];
                for unit in c.encode_utf16(&mut buf) {
                    out.extend_from_slice(format!("\\u{unit:04x}").as_bytes());
                }
            }
        }
    }
    out.push(b'"');
}

pub enum LoadError {
    /// `json.JSONDecodeError`
    Json,
    /// `UnicodeDecodeError` (a ValueError, but not a JSONDecodeError)
    Unicode,
}

/// `json.loads(raw)` of a request body.
pub fn loads(raw: &[u8]) -> Result<Value, LoadError> {
    let text = std::str::from_utf8(raw).map_err(|_| LoadError::Unicode)?;
    serde_json::from_str(text).map_err(|_| LoadError::Json)
}
