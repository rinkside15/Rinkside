//! TDF, Blaze 3's tagged binary encoding, as BlazeSDK's `TdfEncoder`/`TdfDecoder` (heat1Bug on)
//! write and read it. A message body is a struct: members `tag(3) type(1) value`, ordered by tag,
//! without the terminator a nested struct ends with (0x00).
//!
//! The decoder is the trust boundary: it never panics, never allocates more than the input can
//! justify (every count is checked against the bytes left before anything is reserved), and stops
//! at `Limits` (nesting depth, value count). Where BlazeSDK is lenient it is strict (see
//! `DecodeError`), except where the game is known to depend on the leniency.

use std::fmt;

use crate::schema::{Schema, Ty};

pub type Tag = [u8; 3];

pub const T_INT: u8 = 0;
pub const T_STRING: u8 = 1;
pub const T_BLOB: u8 = 2;
pub const T_STRUCT: u8 = 3;
pub const T_LIST: u8 = 4;
pub const T_MAP: u8 = 5;
pub const T_UNION: u8 = 6;
pub const T_VARIABLE: u8 = 7;
pub const T_OBJECT_TYPE: u8 = 8;
pub const T_OBJECT_ID: u8 = 9;
pub const T_FLOAT: u8 = 10;

/// Unset union member.
pub const UNION_NONE: u8 = 0x7F;
/// "VALU" tag + STRUCT: written before a union member's struct (not in lists).
const VALU: [u8; 4] = [0xDA, 0x1B, 0x35, T_STRUCT];
/// 6 + 9 * 7 = 69 bits: every 64-bit magnitude. BlazeSDK reads varints of any length.
const MAX_VARINT_BYTES: usize = 10;

/// A tag from its 1-4 character name (`TdfMember`): six bits per character, minus 32.
pub const fn tag(name: &str) -> Tag {
    let b = name.as_bytes();
    let mut v: u32 = 0;
    let mut i = 0;
    while i < b.len() && i < 4 {
        let c = b[i].to_ascii_uppercase();
        v |= ((c.wrapping_sub(32) as u32) & 0x3F) << (26 - 6 * i as u32);
        i += 1;
    }
    [(v >> 24) as u8, (v >> 16) as u8, (v >> 8) as u8]
}

/// A tag's name: characters until the first empty six-bit group.
pub fn tag_name(t: Tag) -> String {
    let v = (t[0] as u32) << 24 | (t[1] as u32) << 16 | (t[2] as u32) << 8;
    let mut s = String::new();
    for i in 0..4 {
        let c = (v >> (26 - 6 * i)) & 0x3F;
        if c == 0 {
            break;
        }
        s.push((c as u8 + 32) as char);
    }
    s
}

#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    /// Every integer width, bools and enums. i128 holds any 64-bit magnitude with its sign.
    Int(i128),
    Str(String),
    Blob(Vec<u8>),
    Struct(Struct),
    List(List),
    Map(Map),
    Union(Union),
    Variable(Option<Box<Variable>>),
    ObjectType(ObjectType),
    ObjectId(ObjectId),
    Float(f32),
}

#[derive(Debug, Clone, PartialEq, Default)]
pub struct Struct {
    pub fields: Vec<(Tag, Value)>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct List {
    /// The element type byte as written (STRUCT for unions, lists and maps: heat1).
    pub elem: u8,
    pub items: Vec<Value>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Map {
    pub key: u8,
    pub val: u8,
    pub items: Vec<(Value, Value)>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Union {
    pub member: u8,
    pub value: Option<Box<Struct>>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Variable {
    pub tdf_id: u32,
    /// The member's tag, written again inside the variable.
    pub tag: Tag,
    pub value: Value,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ObjectType {
    pub component: u16,
    pub ty: u16,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ObjectId {
    pub ty: ObjectType,
    pub id: i64,
}

impl Value {
    pub fn wire_type(&self) -> u8 {
        match self {
            Value::Int(_) => T_INT,
            Value::Str(_) => T_STRING,
            Value::Blob(_) => T_BLOB,
            Value::Struct(_) => T_STRUCT,
            Value::List(_) => T_LIST,
            Value::Map(_) => T_MAP,
            Value::Union(_) => T_UNION,
            Value::Variable(_) => T_VARIABLE,
            Value::ObjectType(_) => T_OBJECT_TYPE,
            Value::ObjectId(_) => T_OBJECT_ID,
            Value::Float(_) => T_FLOAT,
        }
    }

    pub fn as_int(&self) -> Option<i128> {
        match self {
            Value::Int(v) => Some(*v),
            _ => None,
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Value::Str(s) => Some(s),
            _ => None,
        }
    }

    pub fn as_struct(&self) -> Option<&Struct> {
        match self {
            Value::Struct(s) => Some(s),
            Value::Union(Union { value: Some(s), .. }) => Some(s),
            _ => None,
        }
    }
}

macro_rules! int_into_value {
    ($($t:ty),*) => {$(impl From<$t> for Value { fn from(v: $t) -> Value { Value::Int(v as i128) } })*};
}
int_into_value!(i8, u8, i16, u16, i32, u32, i64, u64, i128);
impl From<bool> for Value {
    fn from(v: bool) -> Value {
        Value::Int(v as i128)
    }
}
impl From<&str> for Value {
    fn from(v: &str) -> Value {
        Value::Str(v.to_string())
    }
}
impl From<String> for Value {
    fn from(v: String) -> Value {
        Value::Str(v)
    }
}
impl From<Struct> for Value {
    fn from(v: Struct) -> Value {
        Value::Struct(v)
    }
}

impl Struct {
    pub fn new() -> Struct {
        Struct::default()
    }

    /// Adds a member, keeping members in tag order as the SDK writes them.
    pub fn with(mut self, name: &str, v: impl Into<Value>) -> Struct {
        let t = tag(name);
        let at = self.fields.partition_point(|(f, _)| *f < t);
        self.fields.insert(at, (t, v.into()));
        self
    }

    pub fn get(&self, name: &str) -> Option<&Value> {
        let t = tag(name);
        self.fields.iter().find(|(f, _)| *f == t).map(|(_, v)| v)
    }

    pub fn int(&self, name: &str) -> Option<i128> {
        self.get(name)?.as_int()
    }

    pub fn str(&self, name: &str) -> Option<&str> {
        self.get(name)?.as_str()
    }

    pub fn strukt(&self, name: &str) -> Option<&Struct> {
        self.get(name)?.as_struct()
    }

    pub fn list(&self, name: &str) -> Option<&[Value]> {
        match self.get(name)? {
            Value::List(l) => Some(&l.items),
            _ => None,
        }
    }

    pub fn map(&self, name: &str) -> Option<&[(Value, Value)]> {
        match self.get(name)? {
            Value::Map(m) => Some(&m.items),
            _ => None,
        }
    }
}

// ---------------------------------------------------------------- decoding

#[derive(Debug, Clone, Copy)]
pub struct Limits {
    /// Nested structs, lists, maps, unions and variables. BlazeSDK recurses without a limit
    /// (a deep enough message overflows the .NET stack, which ends the process).
    pub max_depth: usize,
    /// Values in one message. Each takes at least one input byte, so this bounds memory at
    /// roughly `max_nodes * size_of::<Value>()` whatever the counts in the message say.
    pub max_nodes: usize,
}

impl Default for Limits {
    fn default() -> Limits {
        Limits { max_depth: 32, max_nodes: 200_000 }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DecodeError {
    /// Input ended inside a value.
    Eof { at: usize },
    /// A type byte that is not a TDF type (TIMEVALUE, 11, is never written; BlazeSDK refuses it too).
    BadType { at: usize, ty: u8 },
    /// More than 10 varint bytes (BlazeSDK reads any number into a BigInteger).
    VarintTooLong { at: usize },
    /// An integer outside its slot: a negative length or count, an object type above u16, an
    /// object id above i64, a TDF id above u32 (BlazeSDK throws on these casts).
    OutOfRange { at: usize, what: &'static str },
    /// A count or length larger than the bytes left (BlazeSDK allocates a blob of any length first).
    TooLong { at: usize, len: i128 },
    TooDeep { at: usize },
    TooManyValues { at: usize },
    /// A variable not closed by 0x00.
    BadTerminator { at: usize },
}

impl fmt::Display for DecodeError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "{self:?}")
    }
}

impl std::error::Error for DecodeError {}

/// Decodes a message body. `ty` names the body's struct in `schema`; without a schema (or for
/// members it does not know) lists with element type STRUCT are read as lists of structs.
pub fn decode(bytes: &[u8], schema: Option<&Schema>, ty: Option<&str>, limits: &Limits) -> Result<Struct, DecodeError> {
    let mut r = Reader { buf: bytes, pos: 0, depth: 0, nodes: 0, limits, schema };
    let mut s = Struct::new();
    while r.pos < r.buf.len() {
        s.fields.push(r.field(ty)?);
    }
    Ok(s)
}

struct Reader<'a> {
    buf: &'a [u8],
    pos: usize,
    depth: usize,
    nodes: usize,
    limits: &'a Limits,
    schema: Option<&'a Schema>,
}

impl<'a> Reader<'a> {
    fn left(&self) -> usize {
        self.buf.len() - self.pos
    }

    fn byte(&mut self) -> Result<u8, DecodeError> {
        let b = *self.buf.get(self.pos).ok_or(DecodeError::Eof { at: self.pos })?;
        self.pos += 1;
        Ok(b)
    }

    fn take(&mut self, n: usize) -> Result<&'a [u8], DecodeError> {
        if n > self.left() {
            return Err(DecodeError::Eof { at: self.pos });
        }
        let s = &self.buf[self.pos..self.pos + n];
        self.pos += n;
        Ok(s)
    }

    fn varint(&mut self) -> Result<i128, DecodeError> {
        let start = self.pos;
        let b = self.byte()?;
        let negative = b & 0x40 != 0;
        let mut more = b & 0x80 != 0;
        let mut v = (b & 0x3F) as i128;
        let mut shift = 6;
        let mut count = 1;
        while more {
            if count == MAX_VARINT_BYTES {
                return Err(DecodeError::VarintTooLong { at: start });
            }
            let b = self.byte()?;
            v |= ((b & 0x7F) as i128) << shift;
            shift += 7;
            more = b & 0x80 != 0;
            count += 1;
        }
        // BlazeSDK reads a negative zero as i64::MIN.
        Ok(if negative { if v == 0 { i64::MIN as i128 } else { -v } } else { v })
    }

    /// A count or length that the remaining input must be able to hold, at `min_each` bytes apiece.
    fn count(&mut self, min_each: usize) -> Result<usize, DecodeError> {
        let at = self.pos;
        let n = self.varint()?;
        if n < 0 {
            return Err(DecodeError::OutOfRange { at, what: "count" });
        }
        if n > (self.left() / min_each.max(1)) as i128 {
            return Err(DecodeError::TooLong { at, len: n });
        }
        Ok(n as usize)
    }

    fn ranged(&mut self, lo: i128, hi: i128, what: &'static str) -> Result<i128, DecodeError> {
        let at = self.pos;
        let v = self.varint()?;
        if v < lo || v > hi {
            return Err(DecodeError::OutOfRange { at, what });
        }
        Ok(v)
    }

    fn enter(&mut self) -> Result<(), DecodeError> {
        self.depth += 1;
        if self.depth > self.limits.max_depth {
            return Err(DecodeError::TooDeep { at: self.pos });
        }
        Ok(())
    }

    fn field(&mut self, strukt: Option<&str>) -> Result<(Tag, Value), DecodeError> {
        let t: Tag = self.take(3)?.try_into().unwrap();
        let ty = self.byte()?;
        let expected = match (self.schema, strukt) {
            (Some(s), Some(n)) => s.field(n, t),
            _ => None,
        };
        Ok((t, self.value(ty, expected)?))
    }

    /// Members until the 0x00 that ends a nested struct.
    fn struct_body(&mut self, strukt: Option<&str>) -> Result<Struct, DecodeError> {
        self.enter()?;
        let mut s = Struct::new();
        loop {
            match self.buf.get(self.pos) {
                None => return Err(DecodeError::Eof { at: self.pos }),
                Some(0) => {
                    self.pos += 1;
                    break;
                }
                Some(_) => s.fields.push(self.field(strukt)?),
            }
        }
        self.depth -= 1;
        Ok(s)
    }

    fn value(&mut self, ty: u8, expected: Option<&Ty>) -> Result<Value, DecodeError> {
        self.nodes += 1;
        if self.nodes > self.limits.max_nodes {
            return Err(DecodeError::TooManyValues { at: self.pos });
        }
        let at = self.pos;
        Ok(match ty {
            T_INT => Value::Int(self.varint()?),
            T_STRING => {
                let n = self.count(1)?;
                let mut b = self.take(n)?;
                // BlazeSDK drops one trailing NUL if there is one.
                if let [rest @ .., 0] = b {
                    b = rest;
                }
                Value::Str(String::from_utf8_lossy(b).into_owned())
            }
            T_BLOB => {
                let n = self.count(1)?;
                Value::Blob(self.take(n)?.to_vec())
            }
            T_STRUCT => {
                let name = match expected {
                    Some(Ty::Struct { n }) => Some(n.as_str()),
                    _ => None,
                };
                Value::Struct(self.struct_body(name)?)
            }
            T_LIST => self.list(expected)?,
            T_MAP => self.map(expected)?,
            T_UNION => self.union(expected)?,
            T_VARIABLE => self.variable()?,
            T_OBJECT_TYPE => Value::ObjectType(self.object_type()?),
            T_OBJECT_ID => {
                let ty = self.object_type()?;
                let id = self.ranged(i64::MIN as i128, i64::MAX as i128, "object id")? as i64;
                Value::ObjectId(ObjectId { ty, id })
            }
            T_FLOAT => Value::Float(f32::from_bits(u32::from_be_bytes(self.take(4)?.try_into().unwrap()))),
            _ => return Err(DecodeError::BadType { at, ty }),
        })
    }

    fn object_type(&mut self) -> Result<ObjectType, DecodeError> {
        let component = self.ranged(0, u16::MAX as i128, "object type")? as u16;
        let ty = self.ranged(0, u16::MAX as i128, "object type")? as u16;
        Ok(ObjectType { component, ty })
    }

    fn list(&mut self, expected: Option<&Ty>) -> Result<Value, DecodeError> {
        self.enter()?;
        let elem = self.byte()?;
        let n = self.count(1)?;
        let elem_ty = match expected {
            Some(Ty::List { e }) => Some(&**e),
            _ => None,
        };
        // heat1: STRUCT stands for whatever the declared element type is.
        let read_as = match (elem, elem_ty) {
            (T_STRUCT, Some(Ty::Union { .. })) => T_UNION,
            (T_STRUCT, Some(Ty::List { .. })) => T_LIST,
            (T_STRUCT, Some(Ty::Map { .. })) => T_MAP,
            _ => elem,
        };
        let mut items = Vec::with_capacity(n.min(self.left()));
        for _ in 0..n {
            items.push(self.value(read_as, elem_ty)?);
        }
        self.depth -= 1;
        Ok(Value::List(List { elem, items }))
    }

    fn map(&mut self, expected: Option<&Ty>) -> Result<Value, DecodeError> {
        self.enter()?;
        let key = self.byte()?;
        let val = self.byte()?;
        let n = self.count(2)?;
        let (kt, vt) = match expected {
            Some(Ty::Map { key, val }) => (Some(&**key), Some(&**val)),
            _ => (None, None),
        };
        let mut items = Vec::with_capacity(n.min(self.left() / 2));
        for _ in 0..n {
            let k = self.value(key, kt)?;
            items.push((k, self.value(val, vt)?));
        }
        self.depth -= 1;
        Ok(Value::Map(Map { key, val, items }))
    }

    fn union(&mut self, expected: Option<&Ty>) -> Result<Value, DecodeError> {
        self.enter()?;
        let member = self.byte()?;
        // As BlazeSDK: skip a VALU tag if one follows (members outside lists have it, list
        // elements do not), even after an unset member.
        if self.buf[self.pos..].starts_with(&VALU) {
            self.pos += VALU.len();
        }
        let value = if member == UNION_NONE {
            None
        } else {
            let name = match (self.schema, expected) {
                (Some(s), Some(Ty::Union { n })) => s.union_member(n, member),
                _ => None,
            };
            Some(Box::new(self.struct_body(name)?))
        };
        self.depth -= 1;
        Ok(Value::Union(Union { member, value }))
    }

    fn variable(&mut self) -> Result<Value, DecodeError> {
        if self.byte()? == 0 {
            return Ok(Value::Variable(None));
        }
        self.enter()?;
        let tdf_id = self.ranged(0, u32::MAX as i128, "tdf id")? as u32;
        let tag: Tag = self.take(3)?.try_into().unwrap();
        let ty = self.byte()?;
        let expected = self.schema.and_then(|s| s.by_tdf_id(tdf_id)).map(|n| Ty::Struct { n: n.to_string() });
        let value = self.value(ty, expected.as_ref())?;
        if self.byte()? != 0 {
            return Err(DecodeError::BadTerminator { at: self.pos - 1 });
        }
        self.depth -= 1;
        Ok(Value::Variable(Some(Box::new(Variable { tdf_id, tag, value }))))
    }
}

// ---------------------------------------------------------------- encoding

/// Encodes a message body (no terminator), byte for byte as BlazeSDK's encoder.
pub fn encode(s: &Struct) -> Vec<u8> {
    let mut out = Vec::new();
    write_fields(s, &mut out);
    out
}

fn write_fields(s: &Struct, out: &mut Vec<u8>) {
    for (t, v) in &s.fields {
        out.extend_from_slice(t);
        out.push(v.wire_type());
        write_value(v, out, false);
    }
}

pub fn write_varint(v: i128, out: &mut Vec<u8>) {
    if v == 0 {
        out.push(0);
        return;
    }
    let (mut cur, m) = if v > 0 { ((v & 0x3F) as u8 | 0x80, v) } else { ((-v & 0x3F) as u8 | 0xC0, -v) };
    let mut i = m >> 6;
    while i > 0 {
        out.push(cur);
        cur = (i & 0x7F) as u8 | 0x80;
        i >>= 7;
    }
    out.push(cur & 0x7F);
}

fn write_value(v: &Value, out: &mut Vec<u8>, in_list: bool) {
    match v {
        Value::Int(i) => write_varint(*i, out),
        Value::Str(s) => {
            write_varint(s.len() as i128 + 1, out);
            out.extend_from_slice(s.as_bytes());
            out.push(0);
        }
        Value::Blob(b) => {
            write_varint(b.len() as i128, out);
            out.extend_from_slice(b);
        }
        Value::Struct(s) => {
            write_fields(s, out);
            out.push(0);
        }
        Value::List(l) => {
            out.push(l.elem);
            write_varint(l.items.len() as i128, out);
            for item in &l.items {
                write_value(item, out, true);
            }
        }
        Value::Map(m) => {
            out.push(m.key);
            out.push(m.val);
            write_varint(m.items.len() as i128, out);
            for (k, v) in &m.items {
                write_value(k, out, false);
                write_value(v, out, false);
            }
        }
        Value::Union(u) => match &u.value {
            Some(s) => {
                out.push(u.member);
                if !in_list {
                    out.extend_from_slice(&VALU);
                }
                write_fields(s, out);
                out.push(0);
            }
            None => out.push(UNION_NONE),
        },
        Value::Variable(None) => out.push(0),
        Value::Variable(Some(var)) => {
            out.push(1);
            write_varint(var.tdf_id as i128, out);
            out.extend_from_slice(&var.tag);
            out.push(var.value.wire_type());
            write_value(&var.value, out, false);
            out.push(0);
        }
        Value::ObjectType(t) => {
            write_varint(t.component as i128, out);
            write_varint(t.ty as i128, out);
        }
        Value::ObjectId(o) => {
            write_varint(o.ty.component as i128, out);
            write_varint(o.ty.ty as i128, out);
            write_varint(o.id as i128, out);
        }
        Value::Float(f) => out.extend_from_slice(&f.to_bits().to_be_bytes()),
    }
}
