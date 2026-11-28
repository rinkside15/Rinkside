//! The league records as Python's `json` module holds them, in a compact form.
//!
//! A league's players are ~15 MB of JSON; serde_json's `Value` (an IndexMap per object) held
//! them in several times that. `J` is 16 bytes, an object a list of (key, value) pairs whose keys
//! are shared by every record of one parse (Python's one-parse trick in `doc_map`). Lookups are a
//! linear scan: the game's records have tens of fields.
//!
//! Semantics follow Python: `json.loads` (NaN/Infinity, big ints, the last of a duplicated key
//! at the first one's place), `json.dumps` (separators, `ensure_ascii`, float repr), `==` and `<`
//! across int/float/bool, `str()`, and hashing (1 == 1.0 == True).

use crate::py;
use std::cmp::Ordering;
use std::collections::HashMap;
use std::sync::Arc;

pub type Key = Arc<str>;
pub type Obj = Vec<(Key, J)>;

#[derive(Clone, Debug)]
pub enum J {
    Null,
    Bool(bool),
    Int(i64),
    /// an int past i64, as its digits
    Big(Box<String>),
    Float(f64),
    Str(Box<String>),
    Arr(Box<Vec<J>>),
    Obj(Box<Obj>),
}

/// A Python exception inside a league request (it is answered 500 "server").
#[derive(Debug)]
pub struct Fail(pub String);

pub type R<T> = Result<T, Fail>;

pub fn fail<T>(what: impl Into<String>) -> R<T> {
    Err(Fail(what.into()))
}

impl From<rusqlite::Error> for Fail {
    fn from(e: rusqlite::Error) -> Self {
        Fail(format!("sqlite: {e}"))
    }
}

pub static NULL: J = J::Null;

impl J {
    pub fn s(s: impl Into<String>) -> J {
        J::Str(Box::new(s.into()))
    }
    pub fn arr(v: Vec<J>) -> J {
        J::Arr(Box::new(v))
    }
    pub fn obj(v: Obj) -> J {
        J::Obj(Box::new(v))
    }
    pub fn empty() -> J {
        J::obj(Vec::new())
    }

    pub fn as_obj(&self) -> Option<&Obj> {
        match self {
            J::Obj(o) => Some(o),
            _ => None,
        }
    }
    pub fn as_arr(&self) -> Option<&Vec<J>> {
        match self {
            J::Arr(a) => Some(a),
            _ => None,
        }
    }
    pub fn as_str(&self) -> Option<&str> {
        match self {
            J::Str(s) => Some(s),
            _ => None,
        }
    }
    pub fn is_null(&self) -> bool {
        matches!(self, J::Null)
    }

    /// `d.get(k)` (None for a missing key or a non-dict)
    pub fn get(&self, k: &str) -> Option<&J> {
        match self {
            J::Obj(o) => o.iter().find(|(x, _)| &**x == k).map(|(_, v)| v),
            _ => None,
        }
    }
    /// `d.get(k)` with None as a value
    pub fn g(&self, k: &str) -> &J {
        self.get(k).unwrap_or(&NULL)
    }
    /// `d.get(k, default)`
    pub fn gd<'a>(&'a self, k: &str, default: &'a J) -> &'a J {
        self.get(k).unwrap_or(default)
    }
    /// `d[k]`: a KeyError (or TypeError for a non-dict) fails the request.
    pub fn at(&self, k: &str) -> R<&J> {
        match self {
            J::Obj(_) => self.get(k).ok_or_else(|| Fail(format!("KeyError: {k}"))),
            _ => fail(format!("TypeError: not a dict ({k})")),
        }
    }
    /// `d.get(k)` that fails for a non-dict (AttributeError)
    pub fn dget(&self, k: &str) -> R<&J> {
        match self {
            J::Obj(_) => Ok(self.g(k)),
            _ => fail(format!("AttributeError: get ({k})")),
        }
    }
    pub fn has(&self, k: &str) -> bool {
        self.get(k).is_some()
    }

    /// `d[k] = v` (a new key goes last, an old one keeps its place). A non-dict is left alone.
    pub fn set(&mut self, k: &str, v: J) {
        if let J::Obj(o) = self {
            set(o, k, v)
        }
    }
    /// `dict(self, k=v)`
    pub fn with(&self, k: &str, v: J) -> J {
        let mut c = self.clone();
        c.set(k, v);
        c
    }
    pub fn remove(&mut self, k: &str) {
        if let J::Obj(o) = self {
            o.retain(|(x, _)| &**x != k);
        }
    }

    pub fn truthy(&self) -> bool {
        match self {
            J::Null => false,
            J::Bool(b) => *b,
            J::Int(i) => *i != 0,
            J::Big(_) => true,
            J::Float(f) => *f != 0.0,
            J::Str(s) => !s.is_empty(),
            J::Arr(a) => !a.is_empty(),
            J::Obj(o) => !o.is_empty(),
        }
    }

    /// `isinstance(v, int)` (bool included), as an i64
    pub fn int_like(&self) -> Option<i64> {
        match self {
            J::Int(i) => Some(*i),
            J::Bool(b) => Some(*b as i64),
            _ => None,
        }
    }

    /// An int-valued number (1, 1.0, True) as an i64: what an int-keyed dict or set finds it as.
    pub fn as_id(&self) -> Option<i64> {
        match self {
            J::Int(i) => Some(*i),
            J::Bool(b) => Some(*b as i64),
            J::Float(f) if f.fract() == 0.0 && f.abs() < 9.0e18 => Some(*f as i64),
            _ => None,
        }
    }

    fn num(&self) -> Option<f64> {
        match self {
            J::Int(i) => Some(*i as f64),
            J::Bool(b) => Some(*b as i64 as f64),
            J::Float(f) => Some(*f),
            J::Big(s) => s.parse().ok(),
            _ => None,
        }
    }
}

pub fn set(o: &mut Obj, k: &str, v: J) {
    match o.iter_mut().find(|(x, _)| &**x == k) {
        Some(e) => e.1 = v,
        None => o.push((Key::from(k), v)),
    }
}

/// `dict(a, **b)`
pub fn merged(a: &J, b: &Obj) -> R<J> {
    let mut out = match a {
        J::Obj(o) => (**o).clone(),
        J::Null => Vec::new(),
        _ => return fail("TypeError: dict() of a non-dict"),
    };
    for (k, v) in b {
        set(&mut out, k, v.clone());
    }
    Ok(J::obj(out))
}

macro_rules! from_int {
    ($($t:ty),*) => {$(impl From<$t> for J { fn from(v: $t) -> J { J::Int(v as i64) } })*};
}
from_int!(i64, i32, u32, usize);
impl From<bool> for J {
    fn from(v: bool) -> J {
        J::Bool(v)
    }
}
impl From<&str> for J {
    fn from(v: &str) -> J {
        J::s(v)
    }
}
impl From<String> for J {
    fn from(v: String) -> J {
        J::s(v)
    }
}
impl From<f64> for J {
    fn from(v: f64) -> J {
        J::Float(v)
    }
}

/// An object from literal pairs.
#[macro_export]
macro_rules! jobj {
    ($($k:expr => $v:expr),* $(,)?) => {
        $crate::gmconnected::json::J::obj(vec![$(($crate::gmconnected::json::Key::from($k), $crate::gmconnected::json::J::from($v))),*])
    };
}

// ---------------------------------------------------------------------------------------------
// Python's ==, <, hash, str(), and int/float arithmetic
// ---------------------------------------------------------------------------------------------

/// `a == b`
pub fn eq(a: &J, b: &J) -> bool {
    match (a, b) {
        (J::Null, J::Null) => true,
        (J::Str(x), J::Str(y)) => x == y,
        (J::Big(x), J::Big(y)) => x == y,
        (J::Big(_), _) | (_, J::Big(_)) => false,
        (J::Arr(x), J::Arr(y)) => x.len() == y.len() && x.iter().zip(y.iter()).all(|(p, q)| eq(p, q)),
        (J::Obj(x), J::Obj(y)) => {
            x.len() == y.len() && x.iter().all(|(k, v)| b.get(k).is_some_and(|w| eq(v, w)))
        }
        _ => match (a.num(), b.num()) {
            (Some(x), Some(y)) => match (a, b) {
                (J::Int(i), J::Int(j)) => i == j,
                _ => x == y,
            },
            _ => false,
        },
    }
}

pub fn eq_i(a: &J, i: i64) -> bool {
    eq(a, &J::Int(i))
}
pub fn eq_s(a: &J, s: &str) -> bool {
    a.as_str() == Some(s)
}

/// `a < b` and friends: an Ordering, or the TypeError of incomparable values.
pub fn cmp(a: &J, b: &J) -> R<Ordering> {
    match (a, b) {
        (J::Str(x), J::Str(y)) => Ok(x.as_str().cmp(y.as_str())),
        (J::Int(x), J::Int(y)) => Ok(x.cmp(y)),
        (J::Arr(x), J::Arr(y)) => cmp_seq(x, y),
        _ => match (a.num(), b.num()) {
            (Some(x), Some(y)) => Ok(x.partial_cmp(&y).unwrap_or(Ordering::Equal)),
            _ => fail("TypeError: '<' not supported"),
        },
    }
}

/// Tuples and lists: the first unequal pair decides.
pub fn cmp_seq(a: &[J], b: &[J]) -> R<Ordering> {
    for (x, y) in a.iter().zip(b) {
        if !eq(x, y) {
            return cmp(x, y);
        }
    }
    Ok(a.len().cmp(&b.len()))
}

pub fn lt(a: &J, b: &J) -> R<bool> {
    Ok(cmp(a, b)? == Ordering::Less)
}

/// A dict / set key: equal for the values Python hashes alike (1, 1.0, True).
#[derive(Clone, PartialEq, Eq, Hash, Debug)]
pub enum HK {
    N,
    I(i64),
    F(u64),
    S(String),
    B(String),
    T(Vec<HK>),
}

pub fn hk(v: &J) -> R<HK> {
    Ok(match v {
        J::Null => HK::N,
        J::Str(s) => HK::S((**s).clone()),
        J::Big(s) => HK::B((**s).clone()),
        J::Float(f) => match v.as_id() {
            Some(i) => HK::I(i),
            None => HK::F(f.to_bits()),
        },
        J::Int(_) | J::Bool(_) => HK::I(v.as_id().unwrap_or(0)),
        J::Arr(_) | J::Obj(_) => return fail("TypeError: unhashable type"),
    })
}

/// `str(v)`
pub fn str_of(v: &J) -> String {
    match v {
        J::Str(s) => (**s).clone(),
        _ => repr(v),
    }
}

pub fn repr(v: &J) -> String {
    match v {
        J::Null => "None".into(),
        J::Bool(b) => (if *b { "True" } else { "False" }).into(),
        J::Int(i) => i.to_string(),
        J::Big(s) => (**s).clone(),
        J::Float(f) => py::float_repr(*f),
        J::Str(s) => py::repr_str(s),
        J::Arr(a) => format!("[{}]", a.iter().map(repr).collect::<Vec<_>>().join(", ")),
        J::Obj(o) => format!("{{{}}}", o.iter().map(|(k, v)| format!("{}: {}", py::repr_str(k), repr(v))).collect::<Vec<_>>().join(", ")),
    }
}

/// `a + b` of numbers (bool as int)
pub fn add(a: &J, b: &J) -> R<J> {
    match (a.int_like(), b.int_like()) {
        (Some(x), Some(y)) => Ok(x.checked_add(y).map(J::Int).unwrap_or_else(|| J::Float(x as f64 + y as f64))),
        _ => match (a, b) {
            (J::Float(_) | J::Int(_) | J::Bool(_), J::Float(_) | J::Int(_) | J::Bool(_)) => {
                Ok(J::Float(a.num().unwrap_or(0.0) + b.num().unwrap_or(0.0)))
            }
            _ => fail("TypeError: unsupported operand for +"),
        },
    }
}
pub fn addi(a: &J, i: i64) -> R<J> {
    add(a, &J::Int(i))
}
pub fn sub(a: &J, b: &J) -> R<J> {
    let neg = match b {
        J::Int(i) => J::Int(i.checked_neg().ok_or_else(|| Fail("overflow".into()))?),
        J::Bool(x) => J::Int(-(*x as i64)),
        J::Float(f) => J::Float(-f),
        _ => return fail("TypeError: unsupported operand for -"),
    };
    add(a, &neg)
}
pub fn mul_i(a: &J, i: i64) -> R<J> {
    match a.int_like() {
        Some(x) => Ok(x.checked_mul(i).map(J::Int).unwrap_or(J::Float(x as f64 * i as f64))),
        None => match a {
            J::Float(f) => Ok(J::Float(f * i as f64)),
            _ => fail("TypeError: unsupported operand for *"),
        },
    }
}
/// a number as f64 for a mean (TypeError otherwise)
pub fn f64_of(a: &J) -> R<f64> {
    match a {
        J::Int(_) | J::Bool(_) | J::Float(_) => Ok(a.num().unwrap_or(0.0)),
        _ => fail("TypeError: not a number"),
    }
}

/// `max(a, b)`: the first unless the second is greater
pub fn max2<'a>(a: &'a J, b: &'a J) -> R<&'a J> {
    Ok(if lt(a, b)? { b } else { a })
}

/// `max(values, default=d)` (the first of equal maxima)
pub fn max_of<'a>(values: impl Iterator<Item = &'a J>, default: J) -> R<J> {
    let mut best: Option<&J> = None;
    for v in values {
        best = Some(match best {
            None => v,
            Some(b) => max2(b, v)?,
        });
    }
    Ok(best.cloned().unwrap_or(default))
}

/// `sorted(items, key=..., reverse=...)`: stable, and a key that can't be compared fails it (TypeError).
pub fn sort_by_key<T>(items: Vec<T>, key: impl Fn(&T) -> R<Vec<J>>, reverse: bool) -> R<Vec<T>> {
    let mut keyed: Vec<(Vec<J>, T)> = Vec::with_capacity(items.len());
    for x in items {
        keyed.push((key(&x)?, x));
    }
    let mut err = None;
    keyed.sort_by(|a, b| match cmp_seq(&a.0, &b.0) {
        Ok(o) if reverse => o.reverse(),
        Ok(o) => o,
        Err(e) => {
            err.get_or_insert(e);
            Ordering::Equal
        }
    });
    match err {
        Some(e) => Err(e),
        None => Ok(keyed.into_iter().map(|(_, x)| x).collect()),
    }
}
/// `s[a:b]` bounds of a Python slice of a list of `len`
pub fn slice(len: usize, start: i64, stop: Option<i64>) -> (usize, usize) {
    let n = len as i64;
    let fix = |x: i64| if x < 0 { (x + n).max(0) } else { x.min(n) };
    let a = fix(start);
    let b = stop.map(fix).unwrap_or(n);
    (a as usize, (b.max(a)) as usize)
}

/// `str.casefold()`: lower case plus the full folds that differ from it.
pub fn casefold(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            'ß' | 'ẞ' => out.push_str("ss"),
            'ς' => out.push('σ'),
            'ſ' => out.push('s'),
            'µ' => out.push('μ'),
            'ﬀ' => out.push_str("ff"),
            'ﬁ' => out.push_str("fi"),
            'ﬂ' => out.push_str("fl"),
            'ﬃ' => out.push_str("ffi"),
            'ﬄ' => out.push_str("ffl"),
            'ﬅ' | 'ﬆ' => out.push_str("st"),
            'ŉ' => out.push_str("ʼn"),
            '\u{345}' | 'ι' => out.push('ι'),
            c => out.extend(c.to_lowercase()),
        }
    }
    out
}

// ---------------------------------------------------------------------------------------------
// json.loads
// ---------------------------------------------------------------------------------------------

/// Nesting past this is Python's RecursionError (a 500), not a stack overflow here.
const MAX_DEPTH: usize = 900;

pub enum LoadErr {
    /// ValueError (JSONDecodeError, UnicodeDecodeError): a body reads as {}
    Value,
    /// RecursionError
    Deep,
}

/// Keys of one parse, shared by every record it reads.
#[derive(Default)]
pub struct Interner {
    keys: HashMap<Box<str>, (Key, u32)>,
    objects: u32,
}

impl Interner {
    fn key(&mut self, s: &str, obj: u32) -> (Key, bool) {
        if let Some((k, last)) = self.keys.get_mut(s) {
            let maybe_dup = *last >= obj;
            *last = obj;
            return (k.clone(), maybe_dup);
        }
        let k: Key = Key::from(s);
        self.keys.insert(s.into(), (k.clone(), obj));
        (k, false)
    }
}

/// `json.loads(bytes)`
pub fn loads(raw: &[u8]) -> Result<J, LoadErr> {
    loads_with(raw, &mut Interner::default())
}

pub fn loads_with(raw: &[u8], keys: &mut Interner) -> Result<J, LoadErr> {
    let raw = raw.strip_prefix(b"\xef\xbb\xbf").unwrap_or(raw);
    let text = std::str::from_utf8(raw).map_err(|_| LoadErr::Value)?;
    let mut p = Parser { b: text.as_bytes(), i: 0, keys };
    p.ws();
    let v = p.value(0)?;
    p.ws();
    if p.i != p.b.len() {
        return Err(LoadErr::Value);
    }
    Ok(v)
}

struct Parser<'a, 'k> {
    b: &'a [u8],
    i: usize,
    keys: &'k mut Interner,
}

impl Parser<'_, '_> {
    fn ws(&mut self) {
        while let Some(c) = self.b.get(self.i) {
            if matches!(c, b' ' | b'\t' | b'\n' | b'\r') {
                self.i += 1;
            } else {
                break;
            }
        }
    }

    fn lit(&mut self, word: &[u8]) -> bool {
        if self.b[self.i..].starts_with(word) {
            self.i += word.len();
            true
        } else {
            false
        }
    }

    fn value(&mut self, depth: usize) -> Result<J, LoadErr> {
        if depth > MAX_DEPTH {
            return Err(LoadErr::Deep);
        }
        let Some(&c) = self.b.get(self.i) else { return Err(LoadErr::Value) };
        match c {
            b'{' => self.object(depth),
            b'[' => {
                self.i += 1;
                let mut out = Vec::new();
                self.ws();
                if self.b.get(self.i) == Some(&b']') {
                    self.i += 1;
                    return Ok(J::arr(out));
                }
                loop {
                    self.ws();
                    out.push(self.value(depth + 1)?);
                    self.ws();
                    match self.b.get(self.i) {
                        Some(b',') => self.i += 1,
                        Some(b']') => {
                            self.i += 1;
                            out.shrink_to_fit();
                            return Ok(J::arr(out));
                        }
                        _ => return Err(LoadErr::Value),
                    }
                }
            }
            b'"' => Ok(J::Str(Box::new(self.string()?))),
            b'n' if self.lit(b"null") => Ok(J::Null),
            b't' if self.lit(b"true") => Ok(J::Bool(true)),
            b'f' if self.lit(b"false") => Ok(J::Bool(false)),
            b'N' if self.lit(b"NaN") => Ok(J::Float(f64::NAN)),
            b'I' if self.lit(b"Infinity") => Ok(J::Float(f64::INFINITY)),
            b'-' if self.b[self.i..].starts_with(b"-Infinity") => {
                self.i += 9;
                Ok(J::Float(f64::NEG_INFINITY))
            }
            b'-' | b'0'..=b'9' => self.number(),
            _ => Err(LoadErr::Value),
        }
    }

    fn object(&mut self, depth: usize) -> Result<J, LoadErr> {
        self.i += 1;
        self.keys.objects += 1;
        let me = self.keys.objects;
        let mut out: Obj = Vec::new();
        self.ws();
        if self.b.get(self.i) == Some(&b'}') {
            self.i += 1;
            return Ok(J::obj(out));
        }
        loop {
            self.ws();
            if self.b.get(self.i) != Some(&b'"') {
                return Err(LoadErr::Value);
            }
            let name = self.string()?;
            self.ws();
            if self.b.get(self.i) != Some(&b':') {
                return Err(LoadErr::Value);
            }
            self.i += 1;
            self.ws();
            let (key, maybe_dup) = self.keys.key(&name, me);
            let v = self.value(depth + 1)?;
            // the key's last sighting was in this object (or one inside it): look
            match maybe_dup.then(|| out.iter_mut().find(|(k, _)| Arc::ptr_eq(k, &key))).flatten() {
                Some(e) => e.1 = v,
                None => out.push((key, v)),
            }
            // a nested object may have marked the key since: this object is still the latest
            if let Some((_, last)) = self.keys.keys.get_mut(&*name) {
                *last = (*last).max(me);
            }
            self.ws();
            match self.b.get(self.i) {
                Some(b',') => self.i += 1,
                Some(b'}') => {
                    self.i += 1;
                    out.shrink_to_fit();
                    return Ok(J::obj(out));
                }
                _ => return Err(LoadErr::Value),
            }
        }
    }

    fn hex4(&mut self) -> Result<u32, LoadErr> {
        let h = self.b.get(self.i..self.i + 4).ok_or(LoadErr::Value)?;
        let s = std::str::from_utf8(h).map_err(|_| LoadErr::Value)?;
        if !s.bytes().all(|c| c.is_ascii_hexdigit()) {
            return Err(LoadErr::Value);
        }
        self.i += 4;
        u32::from_str_radix(s, 16).map_err(|_| LoadErr::Value)
    }

    fn string(&mut self) -> Result<String, LoadErr> {
        self.i += 1;
        let start = self.i;
        // fast path: no escapes
        while let Some(&c) = self.b.get(self.i) {
            match c {
                b'"' => {
                    let s = std::str::from_utf8(&self.b[start..self.i]).map_err(|_| LoadErr::Value)?.to_string();
                    self.i += 1;
                    return Ok(s);
                }
                b'\\' => break,
                0..=0x1f => return Err(LoadErr::Value),
                _ => self.i += 1,
            }
        }
        let mut out: Vec<u8> = self.b[start..self.i].to_vec();
        loop {
            let Some(&c) = self.b.get(self.i) else { return Err(LoadErr::Value) };
            self.i += 1;
            match c {
                b'"' => return String::from_utf8(out).map_err(|_| LoadErr::Value),
                0..=0x1f => return Err(LoadErr::Value),
                b'\\' => {
                    let Some(&e) = self.b.get(self.i) else { return Err(LoadErr::Value) };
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
                            if (0xd800..0xdc00).contains(&u) && self.b[self.i..].starts_with(b"\\u") {
                                let save = self.i;
                                self.i += 2;
                                let lo = self.hex4()?;
                                if (0xdc00..0xe000).contains(&lo) {
                                    u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
                                } else {
                                    self.i = save;
                                }
                            }
                            // a lone surrogate: Python keeps it, a Rust string can't
                            char::from_u32(u).ok_or(LoadErr::Value)?
                        }
                        _ => return Err(LoadErr::Value),
                    };
                    let mut buf = [0u8; 4];
                    out.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                }
                c => out.push(c),
            }
        }
    }

    fn number(&mut self) -> Result<J, LoadErr> {
        let start = self.i;
        if self.b[self.i] == b'-' {
            self.i += 1;
        }
        let digits = |p: &mut Self| {
            let s = p.i;
            while p.b.get(p.i).is_some_and(u8::is_ascii_digit) {
                p.i += 1;
            }
            p.i - s
        };
        match self.b.get(self.i) {
            Some(b'0') => self.i += 1,
            Some(b'1'..=b'9') => {
                digits(self);
            }
            _ => return Err(LoadErr::Value),
        }
        let mut float = false;
        if self.b.get(self.i) == Some(&b'.') && self.b.get(self.i + 1).is_some_and(u8::is_ascii_digit) {
            self.i += 1;
            digits(self);
            float = true;
        }
        if matches!(self.b.get(self.i), Some(b'e' | b'E')) {
            let save = self.i;
            self.i += 1;
            if matches!(self.b.get(self.i), Some(b'+' | b'-')) {
                self.i += 1;
            }
            if digits(self) == 0 {
                self.i = save; // "1e" is the number 1 followed by junk
            } else {
                float = true;
            }
        }
        let s = std::str::from_utf8(&self.b[start..self.i]).map_err(|_| LoadErr::Value)?;
        if float {
            return s.parse::<f64>().map(J::Float).map_err(|_| LoadErr::Value);
        }
        Ok(match s.parse::<i64>() {
            Ok(i) => J::Int(i),
            Err(_) => {
                let t = s.strip_prefix("-0").filter(|r| r.is_empty()).map(|_| "0").unwrap_or(s);
                J::Big(Box::new(t.to_string()))
            }
        })
    }
}

// ---------------------------------------------------------------------------------------------
// json.dumps
// ---------------------------------------------------------------------------------------------

#[derive(Clone, Copy)]
pub struct Style {
    /// separators (",", ":") instead of (", ", ": ")
    pub compact: bool,
    pub ascii: bool,
}

/// `json.dumps(v)`
pub const DEFAULT: Style = Style { compact: false, ascii: true };
/// `json.dumps(v, ensure_ascii=False)`
pub const STORED: Style = Style { compact: false, ascii: false };
/// the answers: `separators=(",", ":"), ensure_ascii=False`
pub const ANSWER: Style = Style { compact: true, ascii: false };

pub fn dumps(v: &J, st: Style) -> String {
    let mut out = Vec::with_capacity(128);
    write(&mut out, v, st);
    // only valid UTF-8 was written
    String::from_utf8(out).unwrap_or_default()
}

pub fn write(out: &mut Vec<u8>, v: &J, st: Style) {
    match v {
        J::Null => out.extend_from_slice(b"null"),
        J::Bool(true) => out.extend_from_slice(b"true"),
        J::Bool(false) => out.extend_from_slice(b"false"),
        J::Int(i) => {
            let mut buf = itoa_buf(*i);
            out.append(&mut buf);
        }
        J::Big(s) => out.extend_from_slice(s.as_bytes()),
        J::Float(f) => {
            let r = py::float_repr(*f);
            out.extend_from_slice(match r.as_str() {
                "nan" => b"NaN".as_slice(),
                "inf" => b"Infinity",
                "-inf" => b"-Infinity",
                s => s.as_bytes(),
            });
        }
        J::Str(s) => write_str(out, s, st.ascii),
        J::Arr(a) => {
            out.push(b'[');
            for (i, x) in a.iter().enumerate() {
                if i > 0 {
                    out.extend_from_slice(if st.compact { b"," } else { b", " });
                }
                write(out, x, st);
            }
            out.push(b']');
        }
        J::Obj(o) => {
            out.push(b'{');
            for (i, (k, x)) in o.iter().enumerate() {
                if i > 0 {
                    out.extend_from_slice(if st.compact { b"," } else { b", " });
                }
                write_str(out, k, st.ascii);
                out.extend_from_slice(if st.compact { b":" } else { b": " });
                write(out, x, st);
            }
            out.push(b'}');
        }
    }
}

fn itoa_buf(i: i64) -> Vec<u8> {
    i.to_string().into_bytes()
}

pub fn write_str(out: &mut Vec<u8>, s: &str, ascii: bool) {
    out.push(b'"');
    let b = s.as_bytes();
    let mut run = 0;
    for (i, c) in s.char_indices() {
        let plain = if ascii { (' '..='~').contains(&c) && c != '"' && c != '\\' } else { c >= ' ' && c != '"' && c != '\\' };
        if plain {
            continue;
        }
        out.extend_from_slice(&b[run..i]);
        run = i + c.len_utf8();
        match c {
            '"' => out.extend_from_slice(b"\\\""),
            '\\' => out.extend_from_slice(b"\\\\"),
            '\n' => out.extend_from_slice(b"\\n"),
            '\r' => out.extend_from_slice(b"\\r"),
            '\t' => out.extend_from_slice(b"\\t"),
            '\u{8}' => out.extend_from_slice(b"\\b"),
            '\u{c}' => out.extend_from_slice(b"\\f"),
            c => {
                let mut buf = [0u16; 2];
                for unit in c.encode_utf16(&mut buf) {
                    out.extend_from_slice(format!("\\u{unit:04x}").as_bytes());
                }
            }
        }
    }
    out.extend_from_slice(&b[run..]);
    out.push(b'"');
}

/// An answer: built under the store's lock from shared records, written after it is let go.
pub enum Out {
    J(J),
    Rec(Arc<J>),
    Obj(Vec<(&'static str, Out)>),
    Arr(Vec<Out>),
}

impl From<J> for Out {
    fn from(v: J) -> Out {
        Out::J(v)
    }
}

impl Out {
    pub fn empty() -> Out {
        Out::J(J::empty())
    }
    /// `{key: value}`
    pub fn one(key: &'static str, v: impl Into<Out>) -> Out {
        Out::Obj(vec![(key, v.into())])
    }
    pub fn recs(v: Vec<Arc<J>>) -> Out {
        Out::Arr(v.into_iter().map(Out::Rec).collect())
    }
    pub fn write(&self, out: &mut Vec<u8>, st: Style) {
        match self {
            Out::J(v) => write(out, v, st),
            Out::Rec(v) => write(out, v, st),
            Out::Arr(a) => {
                out.push(b'[');
                for (i, x) in a.iter().enumerate() {
                    if i > 0 {
                        out.extend_from_slice(if st.compact { b"," } else { b", " });
                    }
                    x.write(out, st);
                }
                out.push(b']');
            }
            Out::Obj(o) => {
                out.push(b'{');
                for (i, (k, x)) in o.iter().enumerate() {
                    if i > 0 {
                        out.extend_from_slice(if st.compact { b"," } else { b", " });
                    }
                    write_str(out, k, st.ascii);
                    out.extend_from_slice(if st.compact { b":" } else { b": " });
                    x.write(out, st);
                }
                out.push(b'}');
            }
        }
    }
}
