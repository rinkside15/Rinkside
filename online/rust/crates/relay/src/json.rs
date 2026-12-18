//! JSON text as System.Text.Json writes it with its default encoder, so managed events,
//! telemetry and tick-log lines are byte for byte the C# relay's.

use std::fmt::Write;

/// A JSON string literal (with quotes). The default encoder escapes controls, `"` and `\`, the
/// HTML-sensitive `& ' + < > \``, and everything outside ASCII, as `\uXXXX` (upper-case hex),
/// except the short forms \b \f \n \r \t \" \\.
pub fn string(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{8}' => out.push_str("\\b"),
            '\u{c}' => out.push_str("\\f"),
            '&' | '\'' | '+' | '<' | '>' | '`' => {
                let _ = write!(out, "\\u{:04X}", c as u32);
            }
            c if (c as u32) < 0x20 || (c as u32) > 0x7E => {
                let mut buf = [0u16; 2];
                for u in c.encode_utf16(&mut buf) {
                    let _ = write!(out, "\\u{:04X}", u);
                }
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// A double as .NET Core writes it (shortest round-trip; whole numbers without ".0").
pub fn num(x: f64) -> String {
    if x == x.trunc() && x.abs() < 1e15 {
        format!("{}", x as i64)
    } else {
        format!("{x}")
    }
}

/// Math.Round(x, 1): to even at the midpoint, as .NET does.
pub fn round1(x: f64) -> f64 {
    (x * 10.0).round_ties_even() / 10.0
}

pub fn round2(x: f64) -> f64 {
    (x * 100.0).round_ties_even() / 100.0
}

/// A JSON object built field by field, in order.
pub struct Obj(String);

impl Obj {
    pub fn new() -> Obj {
        Obj(String::from("{"))
    }
    fn key(&mut self, k: &str) {
        if self.0.len() > 1 {
            self.0.push(',');
        }
        self.0.push_str(&string(k));
        self.0.push(':');
    }
    pub fn raw(mut self, k: &str, v: &str) -> Obj {
        self.key(k);
        self.0.push_str(v);
        self
    }
    /// Base64 as Utf8JsonWriter.WriteBase64String writes it: quoted, never escaped.
    pub fn b64(self, k: &str, v: &[u8]) -> Obj {
        let v = format!("\"{}\"", crate::ticklog::b64(v));
        self.raw(k, &v)
    }
    pub fn str(self, k: &str, v: &str) -> Obj {
        let v = string(v);
        self.raw(k, &v)
    }
    pub fn int(self, k: &str, v: impl Into<i128>) -> Obj {
        let v = v.into().to_string();
        self.raw(k, &v)
    }
    pub fn f(self, k: &str, v: f64) -> Obj {
        let v = num(v);
        self.raw(k, &v)
    }
    pub fn opt_str(self, k: &str, v: Option<&str>) -> Obj {
        match v {
            Some(v) => self.str(k, v),
            None => self.raw(k, "null"),
        }
    }
    pub fn done(mut self) -> String {
        self.0.push('}');
        self.0
    }
}
