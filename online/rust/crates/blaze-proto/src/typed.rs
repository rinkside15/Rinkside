//! Typed messages: the structs, unions and enums `build.rs` generates from `fixtures/schema.json`
//! (module `types`) go through the `Value` tree, so `tdf` stays the one codec the golden fixtures
//! check. A member of the wrong wire type fails the message (BlazeSDK's decoder throws there too);
//! unknown members are skipped, as BlazeSDK skips them.

use std::fmt;
use std::sync::OnceLock;

use crate::schema::Schema;
use crate::tdf::{self, tag_name, DecodeError, Limits, ObjectId, ObjectType, Struct, Tag, Union, Value, Variable};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TypeError {
    /// The member whose value had another wire type (empty until the struct reading it says).
    pub tag: String,
    pub expected: &'static str,
}

impl TypeError {
    pub fn at(mut self, t: Tag) -> TypeError {
        if self.tag.is_empty() {
            self.tag = tag_name(t);
        } else {
            self.tag = format!("{}.{}", tag_name(t), self.tag);
        }
        self
    }
}

impl fmt::Display for TypeError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "member {} is not {}", self.tag, self.expected)
    }
}

impl std::error::Error for TypeError {}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Error {
    Decode(DecodeError),
    Type(TypeError),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Error::Decode(e) => write!(f, "{e}"),
            Error::Type(e) => write!(f, "{e}"),
        }
    }
}

impl std::error::Error for Error {}

impl From<DecodeError> for Error {
    fn from(e: DecodeError) -> Error {
        Error::Decode(e)
    }
}

impl From<TypeError> for Error {
    fn from(e: TypeError) -> Error {
        Error::Type(e)
    }
}

/// The schema built into the crate (heat1 lists need the declared types to decode).
pub fn schema() -> &'static Schema {
    static S: OnceLock<Schema> = OnceLock::new();
    S.get_or_init(|| Schema::from_json(include_str!("../fixtures/schema.json")).expect("fixtures/schema.json"))
}

pub trait Message: Sized + Default {
    /// The type's name in the schema (the C# full name).
    const NAME: &'static str;

    fn to_struct(&self) -> Struct;

    /// Sets the member with tag `t` (unknown tags are ignored).
    fn set_member(&mut self, t: Tag, v: &Value) -> Result<(), TypeError>;

    fn from_struct(s: &Struct) -> Result<Self, TypeError> {
        let mut out = Self::default();
        for (t, v) in &s.fields {
            out.set_member(*t, v).map_err(|e| e.at(*t))?;
        }
        Ok(out)
    }

    /// A message body, as BlazeSDK's encoder writes it.
    fn encode(&self) -> Vec<u8> {
        tdf::encode(&self.to_struct())
    }

    fn decode(bytes: &[u8], limits: &Limits) -> Result<Self, Error> {
        let s = tdf::decode(bytes, Some(schema()), Some(Self::NAME), limits)?;
        Ok(Self::from_struct(&s)?)
    }
}

fn wrong<T>(expected: &'static str) -> Result<T, TypeError> {
    Err(TypeError { tag: String::new(), expected })
}

// Readers the generated code uses.

pub fn int(v: &Value) -> Result<i128, TypeError> {
    match v {
        Value::Int(i) => Ok(*i),
        _ => wrong("an integer"),
    }
}

pub fn string(v: &Value) -> Result<&str, TypeError> {
    match v {
        Value::Str(s) => Ok(s),
        _ => wrong("a string"),
    }
}

pub fn blob(v: &Value) -> Result<&[u8], TypeError> {
    match v {
        Value::Blob(b) => Ok(b),
        _ => wrong("a blob"),
    }
}

pub fn float(v: &Value) -> Result<f32, TypeError> {
    match v {
        Value::Float(f) => Ok(*f),
        _ => wrong("a float"),
    }
}

pub fn object_type(v: &Value) -> Result<ObjectType, TypeError> {
    match v {
        Value::ObjectType(o) => Ok(*o),
        _ => wrong("an object type"),
    }
}

pub fn object_id(v: &Value) -> Result<ObjectId, TypeError> {
    match v {
        Value::ObjectId(o) => Ok(*o),
        _ => wrong("an object id"),
    }
}

pub fn variable(v: &Value) -> Result<Option<Box<Variable>>, TypeError> {
    match v {
        Value::Variable(x) => Ok(x.clone()),
        _ => wrong("a variable"),
    }
}

pub fn strukt(v: &Value) -> Result<&Struct, TypeError> {
    match v {
        Value::Struct(s) => Ok(s),
        _ => wrong("a struct"),
    }
}

pub fn union(v: &Value) -> Result<&Union, TypeError> {
    match v {
        Value::Union(u) => Ok(u),
        _ => wrong("a union"),
    }
}

pub fn list(v: &Value) -> Result<&[Value], TypeError> {
    match v {
        Value::List(l) => Ok(&l.items),
        _ => wrong("a list"),
    }
}

pub fn map(v: &Value) -> Result<&[(Value, Value)], TypeError> {
    match v {
        Value::Map(m) => Ok(&m.items),
        _ => wrong("a map"),
    }
}
