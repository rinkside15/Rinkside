//! What the database needs to know of a TDF struct beyond blaze-proto's `Schema`: each member's C#
//! field name and integer width. The C# server stores two things by reflection over its structs:
//! report members as columns (`Database.CollectColumns`, the column type from the C# field type) and
//! club settings as System.Text.Json of the struct (`Clubs.SettingsJson`, keyed by field name).
//! Read from blaze-proto's `fixtures/schema.json` the first time the database needs it.

use std::collections::HashMap;
use std::sync::OnceLock;

use blaze_proto::tdf::{tag, List, Map, Tag, Value, T_INT, T_STRING, T_STRUCT};
use blaze_proto::Struct;
use serde_json::{Map as JsonMap, Value as Json};

pub enum Kind {
    /// C# width: "bool", "u8", "i16", "u32", "u64", ...; enums are skipped by the report walk.
    Int { w: String, enumerated: bool },
    Float,
    Str,
    Struct(String),
    Var,
    Map { key: Box<Kind>, val: Box<Kind> },
    List(Box<Kind>),
    /// Blobs, unions, object ids: neither reports nor club settings have them.
    Other,
}

pub struct Field {
    pub tag: Tag,
    /// The C# field name (`mTeamId`).
    pub name: String,
    pub kind: Kind,
}

pub struct Info {
    structs: HashMap<String, Vec<Field>>,
    tdf_ids: HashMap<u32, String>,
}

fn kind(t: &Json) -> Kind {
    match t["k"].as_str().unwrap_or("") {
        "int" => Kind::Int { w: t["w"].as_str().unwrap_or("i32").to_string(), enumerated: t.get("enum").is_some() },
        "float" => Kind::Float,
        "string" => Kind::Str,
        "struct" => Kind::Struct(t["n"].as_str().unwrap_or("").to_string()),
        "var" => Kind::Var,
        "map" => Kind::Map { key: Box::new(kind(&t["key"])), val: Box::new(kind(&t["val"])) },
        "list" => Kind::List(Box::new(kind(&t["e"]))),
        _ => Kind::Other,
    }
}

pub fn info() -> &'static Info {
    static I: OnceLock<Info> = OnceLock::new();
    I.get_or_init(|| {
        let s: Json = serde_json::from_str(include_str!("../../../blaze-proto/fixtures/schema.json")).expect("schema.json");
        let structs = s["structs"].as_object().unwrap().iter().map(|(name, def)| {
            let fields = def["fields"].as_array().unwrap().iter().map(|f| Field {
                tag: tag(f["tag"].as_str().unwrap()),
                name: f["name"].as_str().unwrap().to_string(),
                kind: kind(&f["ty"]),
            }).collect();
            (name.clone(), fields)
        }).collect();
        let tdf_ids = s["tdf_ids"].as_object().unwrap().iter()
            .filter_map(|(id, n)| Some((id.parse().ok()?, n.as_str()?.to_string()))).collect();
        Info { structs, tdf_ids }
    })
}

impl Info {
    pub fn fields(&self, strukt: &str) -> &[Field] {
        self.structs.get(strukt).map(Vec::as_slice).unwrap_or(&[])
    }

    pub fn by_tdf_id(&self, id: u32) -> Option<&str> {
        self.tdf_ids.get(&id).map(String::as_str)
    }
}

fn member<'a>(s: &'a Struct, t: Tag) -> Option<&'a Value> {
    s.fields.iter().find(|(f, _)| *f == t).map(|(_, v)| v)
}

// ---- System.Text.Json of a struct (IncludeFields; enums as numbers; null strings) ----

/// A struct as C# serializes it: every field, by name in name order (the order BlazeSDK declares
/// them), absent members as their C# defaults (0, false, null, a default struct).
pub fn to_json(strukt: &str, s: &Struct) -> Json {
    let mut fields: Vec<&Field> = info().fields(strukt).iter().collect();
    fields.sort_by(|a, b| a.name.cmp(&b.name));
    let mut out = JsonMap::new();
    for f in fields {
        out.insert(f.name.clone(), value_json(&f.kind, member(s, f.tag)));
    }
    Json::Object(out)
}

fn value_json(k: &Kind, v: Option<&Value>) -> Json {
    match (k, v) {
        (Kind::Int { w, .. }, v) => {
            let n = v.and_then(Value::as_int).unwrap_or(0);
            if w == "bool" {
                Json::Bool(n != 0)
            } else if n < 0 {
                Json::from(n as i64)
            } else {
                Json::from(n as u64)
            }
        }
        (Kind::Float, Some(Value::Float(f))) => Json::from(*f as f64),
        (Kind::Float, _) => Json::from(0.0),
        (Kind::Str, Some(Value::Str(s))) => Json::String(s.clone()),
        (Kind::Struct(n), Some(Value::Struct(s))) => to_json(n, s),
        (Kind::Struct(n), _) => to_json(n, &Struct::new()),
        (Kind::List(e), Some(Value::List(l))) => Json::Array(l.items.iter().map(|x| value_json(e, Some(x))).collect()),
        (Kind::Map { key, val }, Some(Value::Map(m))) => Json::Object(m.items.iter().map(|(a, b)| {
            let k = match (key.as_ref(), a) {
                (_, Value::Str(s)) => s.clone(),
                (_, x) => x.as_int().unwrap_or(0).to_string(),
            };
            (k, value_json(val, Some(b)))
        }).collect()),
        _ => Json::Null,
    }
}

/// The struct C# would read back from its JSON: unknown keys ignored, missing or null ones left
/// at their defaults. Err for JSON that is not an object (C# throws, the request fails).
pub fn from_json(strukt: &str, j: &Json) -> Result<Struct, String> {
    let obj = j.as_object().ok_or("not a JSON object")?;
    let mut s = Struct::new();
    for f in info().fields(strukt) {
        if let Some(v) = obj.get(&f.name).and_then(|x| json_value(&f.kind, x)) {
            let at = s.fields.partition_point(|(t, _)| *t < f.tag);
            s.fields.insert(at, (f.tag, v));
        }
    }
    Ok(s)
}

fn json_value(k: &Kind, j: &Json) -> Option<Value> {
    Some(match (k, j) {
        (_, Json::Null) => return None,
        (Kind::Int { .. }, Json::Bool(b)) => Value::Int(*b as i128),
        (Kind::Int { .. }, Json::Number(n)) => Value::Int(n.as_i64().map(i128::from).or(n.as_u64().map(i128::from))?),
        (Kind::Float, Json::Number(n)) => Value::Float(n.as_f64()? as f32),
        (Kind::Str, Json::String(s)) => Value::Str(s.clone()),
        (Kind::Struct(n), Json::Object(_)) => Value::Struct(from_json(n, j).ok()?),
        (Kind::List(e), Json::Array(a)) => Value::List(List { elem: wire(e), items: a.iter().filter_map(|x| json_value(e, x)).collect() }),
        (Kind::Map { key, val }, Json::Object(o)) => Value::Map(Map {
            key: wire(key),
            val: wire(val),
            items: o.iter().filter_map(|(a, b)| {
                let k = match key.as_ref() {
                    Kind::Str => Value::Str(a.clone()),
                    _ => Value::Int(a.parse().ok()?),
                };
                Some((k, json_value(val, b)?))
            }).collect(),
        }),
        _ => return None,
    })
}

fn wire(k: &Kind) -> u8 {
    match k {
        Kind::Int { .. } => T_INT,
        Kind::Str => T_STRING,
        _ => T_STRUCT,
    }
}
