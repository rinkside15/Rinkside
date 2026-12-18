//! JSON as Python's `json` module reads and writes it: objects keep their key order (dicts
//! are insertion-ordered), ints and floats stay apart, floats print as `repr(float)`, and
//! `dumps` escapes like `ensure_ascii=True`. serde_json's `preserve_order` would do the order
//! but is a workspace-wide feature (it would change the other crates' JSON).
use std::fmt::Write;

#[derive(Clone, Debug, PartialEq)]
pub enum Value {
    Null,
    Bool(bool),
    Int(i128),
    Float(f64),
    Str(String),
    List(Vec<Value>),
    Obj(Vec<(String, Value)>),
}

impl Value {
    pub fn get(&self, key: &str) -> Option<&Value> {
        match self {
            Value::Obj(o) => o.iter().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }
    pub fn get_mut(&mut self, key: &str) -> Option<&mut Value> {
        match self {
            Value::Obj(o) => o.iter_mut().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }
    /// `d[key] = v`: replaces in place, else appends.
    pub fn set(&mut self, key: &str, v: Value) {
        if let Value::Obj(o) = self {
            match o.iter_mut().find(|(k, _)| k == key) {
                Some(slot) => slot.1 = v,
                None => o.push((key.to_string(), v)),
            }
        }
    }
    pub fn as_str(&self) -> Option<&str> {
        if let Value::Str(s) = self { Some(s) } else { None }
    }
    pub fn as_list(&self) -> Option<&Vec<Value>> {
        if let Value::List(l) = self { Some(l) } else { None }
    }
    /// Python's truthiness.
    pub fn truthy(&self) -> bool {
        match self {
            Value::Null => false,
            Value::Bool(b) => *b,
            Value::Int(i) => *i != 0,
            Value::Float(f) => *f != 0.0,
            Value::Str(s) => !s.is_empty(),
            Value::List(l) => !l.is_empty(),
            Value::Obj(o) => !o.is_empty(),
        }
    }
}

impl From<&str> for Value {
    fn from(s: &str) -> Self { Value::Str(s.to_string()) }
}
impl From<String> for Value {
    fn from(s: String) -> Self { Value::Str(s) }
}
impl From<i64> for Value {
    fn from(i: i64) -> Self { Value::Int(i as i128) }
}
impl From<usize> for Value {
    fn from(i: usize) -> Self { Value::Int(i as i128) }
}
impl From<bool> for Value {
    fn from(b: bool) -> Self { Value::Bool(b) }
}

/// `json.loads`.
pub fn loads(text: &str) -> Result<Value, String> {
    let mut p = Parser { s: text.as_bytes(), i: 0 };
    p.ws();
    let v = p.value()?;
    p.ws();
    if p.i != p.s.len() {
        return Err(format!("Extra data at char {}", p.i));
    }
    Ok(v)
}

/// `json.loads` of a top-level array, handing each element to `f` as soon as it is parsed so the
/// whole tree never exists at once. Ok(false) if the document is not an array.
pub fn loads_items(text: &str, mut f: impl FnMut(Value)) -> Result<bool, String> {
    let mut p = Parser { s: text.as_bytes(), i: 0 };
    p.ws();
    if !p.eat("[") {
        return Ok(false);
    }
    p.ws();
    if !p.eat("]") {
        loop {
            p.ws();
            f(p.value()?);
            p.ws();
            if p.eat(",") {
                continue;
            }
            if p.eat("]") {
                break;
            }
            return Err(format!("expected ',' or ']' at {}", p.i));
        }
    }
    p.ws();
    if p.i != p.s.len() {
        return Err(format!("Extra data at char {}", p.i));
    }
    Ok(true)
}

struct Parser<'a> {
    s: &'a [u8],
    i: usize,
}

impl Parser<'_> {
    fn ws(&mut self) {
        while self.i < self.s.len() && matches!(self.s[self.i], b' ' | b'\t' | b'\n' | b'\r') {
            self.i += 1;
        }
    }
    fn eat(&mut self, lit: &str) -> bool {
        if self.s[self.i..].starts_with(lit.as_bytes()) {
            self.i += lit.len();
            true
        } else {
            false
        }
    }
    fn value(&mut self) -> Result<Value, String> {
        let c = *self.s.get(self.i).ok_or("unexpected end")?;
        match c {
            b'{' => {
                self.i += 1;
                let mut o: Vec<(String, Value)> = Vec::new();
                self.ws();
                if self.eat("}") {
                    return Ok(Value::Obj(o));
                }
                loop {
                    self.ws();
                    let k = self.string()?;
                    self.ws();
                    if !self.eat(":") {
                        return Err(format!("expected ':' at {}", self.i));
                    }
                    self.ws();
                    let v = self.value()?;
                    match o.iter_mut().find(|(kk, _)| *kk == k) {
                        Some(slot) => slot.1 = v,
                        None => o.push((k, v)),
                    }
                    self.ws();
                    if self.eat(",") {
                        continue;
                    }
                    if self.eat("}") {
                        o.shrink_to_fit();
                        return Ok(Value::Obj(o));
                    }
                    return Err(format!("expected ',' or '}}' at {}", self.i));
                }
            }
            b'[' => {
                self.i += 1;
                let mut l = Vec::new();
                self.ws();
                if self.eat("]") {
                    return Ok(Value::List(l));
                }
                loop {
                    self.ws();
                    l.push(self.value()?);
                    self.ws();
                    if self.eat(",") {
                        continue;
                    }
                    if self.eat("]") {
                        return Ok(Value::List(l));
                    }
                    return Err(format!("expected ',' or ']' at {}", self.i));
                }
            }
            b'"' => Ok(Value::Str(self.string()?)),
            _ if self.eat("null") => Ok(Value::Null),
            _ if self.eat("true") => Ok(Value::Bool(true)),
            _ if self.eat("false") => Ok(Value::Bool(false)),
            _ if self.eat("NaN") => Ok(Value::Float(f64::NAN)),
            _ if self.eat("Infinity") => Ok(Value::Float(f64::INFINITY)),
            _ if self.eat("-Infinity") => Ok(Value::Float(f64::NEG_INFINITY)),
            _ => self.number(),
        }
    }
    fn number(&mut self) -> Result<Value, String> {
        let start = self.i;
        let mut float = false;
        while self.i < self.s.len() {
            match self.s[self.i] {
                b'0'..=b'9' | b'-' | b'+' => {}
                b'.' | b'e' | b'E' => float = true,
                _ => break,
            }
            self.i += 1;
        }
        let t = std::str::from_utf8(&self.s[start..self.i]).unwrap();
        if t.is_empty() {
            return Err(format!("Expecting value at char {start}"));
        }
        if float {
            t.parse::<f64>().map(Value::Float).map_err(|e| format!("{t}: {e}"))
        } else {
            t.parse::<i128>().map(Value::Int).map_err(|e| format!("{t}: {e}"))
        }
    }
    fn hex4(&mut self) -> Result<u32, String> {
        let h = std::str::from_utf8(self.s.get(self.i..self.i + 4).ok_or("bad \\u")?).map_err(|e| e.to_string())?;
        self.i += 4;
        u32::from_str_radix(h, 16).map_err(|e| e.to_string())
    }
    fn string(&mut self) -> Result<String, String> {
        if !self.eat("\"") {
            return Err(format!("expected string at {}", self.i));
        }
        let mut out = Vec::new();
        loop {
            let c = *self.s.get(self.i).ok_or("unterminated string")?;
            self.i += 1;
            match c {
                b'"' => break,
                b'\\' => {
                    let e = self.s[self.i];
                    self.i += 1;
                    let ch = match e {
                        b'"' => '"',
                        b'\\' => '\\',
                        b'/' => '/',
                        b'b' => '\u{8}',
                        b'f' => '\u{c}',
                        b'n' => '\n',
                        b'r' => '\r',
                        b't' => '\t',
                        b'u' => {
                            let mut u = self.hex4()?;
                            if (0xD800..0xDC00).contains(&u) && self.s[self.i..].starts_with(b"\\u") {
                                let save = self.i;
                                self.i += 2;
                                let lo = self.hex4()?;
                                if (0xDC00..0xE000).contains(&lo) {
                                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                                } else {
                                    self.i = save;
                                }
                            }
                            char::from_u32(u).unwrap_or('\u{FFFD}')
                        }
                        _ => return Err(format!("bad escape at {}", self.i)),
                    };
                    let mut b = [0u8; 4];
                    out.extend_from_slice(ch.encode_utf8(&mut b).as_bytes());
                }
                _ => out.push(c),
            }
        }
        out.shrink_to_fit(); // push's doubling leaves up to half the bytes unused, per string
        String::from_utf8(out).map_err(|e| e.to_string())
    }
}

/// `repr(float)`: the shortest digits that read back, fixed for exponents -4..16, else
/// d.ddde+XX.
pub fn float_repr(f: f64) -> String {
    if f.is_nan() {
        return "NaN".into();
    }
    if f.is_infinite() {
        return if f > 0.0 { "Infinity".into() } else { "-Infinity".into() };
    }
    if f == 0.0 {
        return if f.is_sign_negative() { "-0.0".into() } else { "0.0".into() };
    }
    let e = format!("{:e}", f.abs());
    let (mant, exp) = e.split_once('e').unwrap();
    let exp: i32 = exp.parse().unwrap();
    let digits: String = mant.chars().filter(|c| *c != '.').collect();
    let sign = if f < 0.0 { "-" } else { "" };
    let decpt = exp + 1;
    let n = digits.len() as i32;
    if -4 < decpt && decpt <= 16 {
        if decpt <= 0 {
            format!("{sign}0.{}{digits}", "0".repeat((-decpt) as usize))
        } else if decpt >= n {
            format!("{sign}{digits}{}.0", "0".repeat((decpt - n) as usize))
        } else {
            format!("{sign}{}.{}", &digits[..decpt as usize], &digits[decpt as usize..])
        }
    } else {
        let m = if n > 1 { format!("{}.{}", &digits[..1], &digits[1..]) } else { digits.clone() };
        format!("{sign}{m}e{}{:02}", if exp < 0 { '-' } else { '+' }, exp.abs())
    }
}

fn escape(s: &str, ascii: bool, out: &mut String) {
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
            c if (c as u32) < 0x20 || (ascii && (c as u32) > 0x7E) => {
                let mut b = [0u16; 2];
                for u in c.encode_utf16(&mut b) {
                    write!(out, "\\u{:04x}", u).unwrap();
                }
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

/// json.dumps layouts: the default separators (", ", ": "), `separators=(",", ":")`, or
/// `indent=n` (",", ": " and newlines).
#[derive(Clone, Copy)]
enum Fmt {
    Default,
    Compact,
    Indent(usize),
}

/// `json.dumps(v, indent=indent, ensure_ascii=ascii)` with the default separators.
pub fn dumps(v: &Value, indent: Option<usize>, ascii: bool) -> String {
    let mut out = String::new();
    write_value(v, indent.map_or(Fmt::Default, Fmt::Indent), ascii, 0, &mut out);
    out
}

/// `json.dumps(v, ensure_ascii=ascii, separators=(",", ":"))`.
pub fn dumps_compact(v: &Value, ascii: bool) -> String {
    let mut out = String::new();
    write_value(v, Fmt::Compact, ascii, 0, &mut out);
    out
}

fn write_value(v: &Value, fmt: Fmt, ascii: bool, level: usize, out: &mut String) {
    match v {
        Value::Null => out.push_str("null"),
        Value::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
        Value::Int(i) => write!(out, "{i}").unwrap(),
        Value::Float(f) => out.push_str(&float_repr(*f)),
        Value::Str(s) => escape(s, ascii, out),
        Value::List(l) => {
            if l.is_empty() {
                return out.push_str("[]");
            }
            out.push('[');
            for (k, item) in l.iter().enumerate() {
                sep(k, fmt, level + 1, out);
                write_value(item, fmt, ascii, level + 1, out);
            }
            close(fmt, level, out);
            out.push(']');
        }
        Value::Obj(o) => {
            if o.is_empty() {
                return out.push_str("{}");
            }
            out.push('{');
            for (k, (key, item)) in o.iter().enumerate() {
                sep(k, fmt, level + 1, out);
                escape(key, ascii, out);
                out.push_str(if matches!(fmt, Fmt::Compact) { ":" } else { ": " });
                write_value(item, fmt, ascii, level + 1, out);
            }
            close(fmt, level, out);
            out.push('}');
        }
    }
}

fn sep(k: usize, fmt: Fmt, level: usize, out: &mut String) {
    match fmt {
        Fmt::Default if k > 0 => out.push_str(", "),
        Fmt::Compact if k > 0 => out.push(','),
        Fmt::Indent(n) => {
            if k > 0 {
                out.push(',');
            }
            out.push('\n');
            out.push_str(&" ".repeat(n * level));
        }
        _ => {}
    }
}

fn close(fmt: Fmt, level: usize, out: &mut String) {
    if let Fmt::Indent(n) = fmt {
        out.push('\n');
        out.push_str(&" ".repeat(n * level));
    }
}

/// Text as `Path.write_text` writes it: "\n" becomes "\r\n" on Windows and stays elsewhere.
pub fn text_mode(text: &str) -> Vec<u8> {
    if cfg!(windows) { text.replace('\n', "\r\n").into_bytes() } else { text.as_bytes().to_vec() }
}
