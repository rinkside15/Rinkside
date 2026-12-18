//! Generates the typed messages (`$OUT_DIR/types.rs`) from `fixtures/schema.json` and the command
//! table (`$OUT_DIR/inventory.rs`) from `fixtures/inventory.json`, both written by golden-gen from
//! the C# server. Nothing generated is committed.
//!
//! Each TDF struct becomes a Rust struct with `to_struct` / `from_struct` (through blaze-proto's
//! `Value` tree, so the codec stays the one golden-checked implementation), each union an enum,
//! each C# enum a newtype over its integer with the named values as constants (any integer the wire
//! carries stays representable). Members C# can leave null (strings, blobs, lists, maps, unions,
//! variables) are `Option`s: null is not written, as BlazeSDK's encoder skips it.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::fmt::Write as _;
use std::path::PathBuf;

use serde_json::Value as Json;

fn main() {
    let dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    for f in ["fixtures/schema.json", "fixtures/inventory.json", "build.rs"] {
        println!("cargo:rerun-if-changed={f}");
    }
    let read = |f: &str| -> Json { serde_json::from_str(&std::fs::read_to_string(dir.join(f)).unwrap()).unwrap() };
    let schema = read("fixtures/schema.json");
    let inventory = read("fixtures/inventory.json");
    std::fs::write(out.join("types.rs"), Gen::new(&schema).types()).unwrap();
    std::fs::write(out.join("inventory.rs"), inventory_rs(&inventory)).unwrap();
}

/// The tag bytes of a 1-4 character name (as `tdf::tag`).
fn tag(name: &str) -> [u8; 3] {
    let mut v: u32 = 0;
    for (i, c) in name.bytes().take(4).enumerate() {
        v |= ((c.to_ascii_uppercase().wrapping_sub(32) as u32) & 0x3F) << (26 - 6 * i as u32);
    }
    [(v >> 24) as u8, (v >> 16) as u8, (v >> 8) as u8]
}

const KEYWORDS: &[&str] = &[
    "as", "break", "const", "continue", "crate", "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in",
    "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "static", "struct", "super",
    "trait", "true", "type", "unsafe", "use", "where", "while", "async", "await", "dyn", "abstract", "become", "box",
    "do", "final", "macro", "override", "priv", "typeof", "unsized", "virtual", "yield", "try", "gen",
];

/// `mBlazeUserId` -> `blaze_user_id`, `mEEFA` -> `eefa`, `mXnAddr` -> `xn_addr`.
fn snake(name: &str) -> String {
    let n = name.strip_prefix('m').filter(|r| r.starts_with(|c: char| c.is_ascii_uppercase() || c.is_ascii_digit())).unwrap_or(name);
    let c: Vec<char> = n.chars().collect();
    let mut s = String::new();
    for (i, &ch) in c.iter().enumerate() {
        if ch.is_ascii_uppercase() && i > 0 {
            let prev = c[i - 1];
            let next_lower = c.get(i + 1).is_some_and(|x| x.is_ascii_lowercase());
            if prev.is_ascii_lowercase() || prev.is_ascii_digit() || (prev.is_ascii_uppercase() && next_lower) {
                s.push('_');
            }
        }
        s.push(ch.to_ascii_lowercase());
    }
    let s = s.replace("__", "_");
    if matches!(s.as_str(), "self" | "super" | "crate") {
        format!("{s}_")
    } else if KEYWORDS.contains(&s.as_str()) {
        format!("r#{s}")
    } else {
        s
    }
}

/// `mXboxClientAddress` -> `XboxClientAddress`.
fn pascal(name: &str) -> String {
    let n = name.strip_prefix('m').filter(|r| r.starts_with(|c: char| c.is_ascii_uppercase())).unwrap_or(name);
    let mut c = n.chars();
    c.next().map(|f| f.to_ascii_uppercase().to_string() + c.as_str()).unwrap_or_default()
}

struct Gen<'a> {
    structs: &'a serde_json::Map<String, Json>,
    unions: &'a serde_json::Map<String, Json>,
    enums: &'a serde_json::Map<String, Json>,
    /// Schema name -> Rust name: the last segment, or the last two run together where two collide.
    names: HashMap<String, String>,
}

impl<'a> Gen<'a> {
    fn new(schema: &'a Json) -> Gen<'a> {
        let structs = schema["structs"].as_object().unwrap();
        let unions = schema["unions"].as_object().unwrap();
        let enums = schema["enums"].as_object().unwrap();
        let all: Vec<&String> = structs.keys().chain(unions.keys()).chain(enums.keys()).collect();
        let last = |n: &str| n.rsplit('.').next().unwrap().to_string();
        let mut count: HashMap<String, usize> = HashMap::new();
        for n in &all {
            *count.entry(last(n)).or_default() += 1;
        }
        let mut names = HashMap::new();
        let mut taken = HashSet::new();
        for n in &all {
            let mut r = last(n);
            if count[&r] > 1 {
                let parts: Vec<&str> = n.split('.').collect();
                r = format!("{}{}", parts[parts.len() - 2], r);
            }
            assert!(taken.insert(r.clone()), "two schema types map to the Rust name {r}");
            names.insert(n.to_string(), r);
        }
        Gen { structs, unions, enums, names }
    }

    fn name(&self, n: &str) -> &str {
        &self.names[n]
    }

    fn int_ty(&self, t: &Json) -> String {
        match t.get("enum").and_then(Json::as_str) {
            Some(e) => self.name(e).to_string(),
            None => t["w"].as_str().unwrap().to_string(),
        }
    }

    fn rust_ty(&self, t: &Json) -> String {
        match t["k"].as_str().unwrap() {
            "int" => self.int_ty(t),
            "string" => "::std::string::String".into(),
            "blob" => "::std::vec::Vec<u8>".into(),
            "float" => "f32".into(),
            "otype" => "crate::tdf::ObjectType".into(),
            "oid" => "crate::tdf::ObjectId".into(),
            "var" => "::std::option::Option<::std::boxed::Box<crate::tdf::Variable>>".into(),
            "struct" | "union" => self.name(t["n"].as_str().unwrap()).to_string(),
            "list" => format!("::std::vec::Vec<{}>", self.rust_ty(&t["e"])),
            "map" => format!("::std::vec::Vec<({}, {})>", self.rust_ty(&t["key"]), self.rust_ty(&t["val"])),
            k => panic!("type kind {k}"),
        }
    }

    /// The wire type byte of a value of `t` (map keys and values).
    fn wire(t: &Json) -> u8 {
        match t["k"].as_str().unwrap() {
            "int" => 0, "string" => 1, "blob" => 2, "struct" => 3, "list" => 4, "map" => 5, "union" => 6,
            "var" => 7, "otype" => 8, "oid" => 9, "float" => 10, k => panic!("type kind {k}"),
        }
    }

    /// A list's element type byte: heat1 writes STRUCT for unions, lists and maps.
    fn list_wire(t: &Json) -> u8 {
        match Self::wire(t) {
            4 | 5 | 6 => 3,
            w => w,
        }
    }

    /// An expression turning `e` (a reference to a value of `t`) into a `Value`.
    fn to_value(&self, t: &Json, e: &str) -> String {
        match t["k"].as_str().unwrap() {
            "int" if t.get("enum").is_some() => format!("crate::tdf::Value::Int({e}.0 as i128)"),
            "int" => format!("crate::tdf::Value::Int(*{e} as i128)"),
            "string" => format!("crate::tdf::Value::Str({e}.clone())"),
            "blob" => format!("crate::tdf::Value::Blob({e}.clone())"),
            "float" => format!("crate::tdf::Value::Float(*{e})"),
            "otype" => format!("crate::tdf::Value::ObjectType(*{e})"),
            "oid" => format!("crate::tdf::Value::ObjectId(*{e})"),
            "var" => format!("crate::tdf::Value::Variable({e}.clone())"),
            "struct" => format!("crate::tdf::Value::Struct({e}.to_struct())"),
            "union" => format!("{e}.to_value()"),
            "list" => format!(
                "crate::tdf::Value::List(crate::tdf::List {{ elem: {}, items: {e}.iter().map(|x| {}).collect() }})",
                Self::list_wire(&t["e"]), self.to_value(&t["e"], "x")),
            "map" => format!(
                "crate::tdf::Value::Map(crate::tdf::Map {{ key: {}, val: {}, items: {e}.iter().map(|(k, v)| ({}, {})).collect() }})",
                Self::wire(&t["key"]), Self::wire(&t["val"]), self.to_value(&t["key"], "k"), self.to_value(&t["val"], "v")),
            k => panic!("type kind {k}"),
        }
    }

    /// An expression (using `?` for `TypeError`) reading a value of `t` from `e: &Value`.
    /// Integers convert unchecked, as BlazeSDK's decoder does (it keeps the low bytes).
    fn from_value(&self, t: &Json, e: &str) -> String {
        match t["k"].as_str().unwrap() {
            "int" => {
                let w = t["w"].as_str().unwrap();
                let raw = if w == "bool" { format!("(crate::typed::int({e})? != 0)") } else { format!("(crate::typed::int({e})? as {w})") };
                match t.get("enum").and_then(Json::as_str) {
                    Some(n) => format!("{}{raw}", self.name(n)),
                    None => raw,
                }
            }
            "string" => format!("crate::typed::string({e})?.to_owned()"),
            "blob" => format!("crate::typed::blob({e})?.to_vec()"),
            "float" => format!("crate::typed::float({e})?"),
            "otype" => format!("crate::typed::object_type({e})?"),
            "oid" => format!("crate::typed::object_id({e})?"),
            "var" => format!("crate::typed::variable({e})?"),
            "struct" => format!("{}::from_struct(crate::typed::strukt({e})?)?", self.name(t["n"].as_str().unwrap())),
            "union" => format!("{}::from_value({e})?", self.name(t["n"].as_str().unwrap())),
            "list" => format!(
                "crate::typed::list({e})?.iter().map(|x| -> ::std::result::Result<_, crate::typed::TypeError> {{ Ok({}) }}).collect::<::std::result::Result<::std::vec::Vec<_>, _>>()?",
                self.from_value(&t["e"], "x")),
            "map" => format!(
                "crate::typed::map({e})?.iter().map(|(k, v)| -> ::std::result::Result<_, crate::typed::TypeError> {{ Ok(({}, {})) }}).collect::<::std::result::Result<::std::vec::Vec<_>, _>>()?",
                self.from_value(&t["key"], "k"), self.from_value(&t["val"], "v")),
            k => panic!("type kind {k}"),
        }
    }

    /// C# leaves these out when null.
    fn nullable(t: &Json) -> bool {
        matches!(t["k"].as_str().unwrap(), "string" | "blob" | "list" | "map" | "union")
    }

    fn types(&self) -> String {
        let mut o = String::from("// Generated by blaze-proto's build.rs from fixtures/schema.json. Do not edit.\n\n");
        let sorted = |m: &serde_json::Map<String, Json>| m.iter().map(|(k, v)| (k.clone(), v.clone())).collect::<BTreeMap<_, _>>();
        for (n, e) in sorted(self.enums) {
            self.enum_rs(&mut o, &n, &e);
        }
        for (n, u) in sorted(self.unions) {
            self.union_rs(&mut o, &n, &u);
        }
        for (n, s) in sorted(self.structs) {
            self.struct_rs(&mut o, &n, &s);
        }
        // For blaze-proto-check: the typed round trip and default of a schema type, by name.
        o.push_str("/// `T::from_struct(s)?.to_struct()` for the schema type `name` (None: not a struct in the schema).\n");
        o.push_str("pub fn roundtrip(name: &str, s: &crate::tdf::Struct) -> ::std::option::Option<::std::result::Result<crate::tdf::Struct, crate::typed::TypeError>> {\n    use crate::typed::Message;\n    Some(match name {\n");
        for n in sorted(self.structs).keys() {
            let _ = writeln!(o, "        {n:?} => {}::from_struct(s).map(|v| v.to_struct()),", self.name(n));
        }
        o.push_str("        _ => return None,\n    })\n}\n\n");
        o.push_str("/// `T::default().to_struct()` for the schema type `name`.\npub fn default_struct(name: &str) -> ::std::option::Option<crate::tdf::Struct> {\n    use crate::typed::Message;\n    Some(match name {\n");
        for n in sorted(self.structs).keys() {
            let _ = writeln!(o, "        {n:?} => {}::default().to_struct(),", self.name(n));
        }
        o.push_str("        _ => return None,\n    })\n}\n");
        o
    }

    fn enum_rs(&self, o: &mut String, n: &str, e: &Json) {
        let r = self.name(n);
        let w = e["w"].as_str().unwrap();
        let _ = writeln!(o, "/// `{n}`\n#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]\npub struct {r}(pub {w});\n");
        let _ = writeln!(o, "#[allow(non_upper_case_globals)]\nimpl {r} {{");
        for (k, v) in e["values"].as_object().unwrap() {
            let _ = writeln!(o, "    pub const {}: Self = Self({});", if KEYWORDS.contains(&k.as_str()) || k == "Self" { format!("{k}_") } else { k.clone() },
                v.as_str().unwrap());
        }
        o.push_str("}\n\n");
    }

    fn union_rs(&self, o: &mut String, n: &str, u: &Json) {
        let r = self.name(n);
        let members = u["members"].as_array().unwrap();
        let _ = writeln!(o, "/// `{n}` (a TDF union; `Unset` is written as member 0x7F)\n#[derive(Debug, Clone, Default, PartialEq)]\npub enum {r} {{\n    #[default]\n    Unset,");
        for m in members {
            let _ = writeln!(o, "    {}(::std::boxed::Box<{}>),", pascal(m["name"].as_str().unwrap()), self.name(m["struct"].as_str().unwrap()));
        }
        let _ = writeln!(o, "}}\n\nimpl {r} {{\n    pub fn to_value(&self) -> crate::tdf::Value {{\n        use crate::typed::Message;\n        let (member, value) = match self {{\n            Self::Unset => (crate::tdf::UNION_NONE, None),");
        for m in members {
            let _ = writeln!(o, "            Self::{}(s) => ({}, Some(::std::boxed::Box::new(s.to_struct()))),", pascal(m["name"].as_str().unwrap()), m["id"]);
        }
        o.push_str("        };\n        crate::tdf::Value::Union(crate::tdf::Union { member, value })\n    }\n\n");
        o.push_str("    /// An unknown member reads as unset, as BlazeSDK reads it (it skips the member's struct).\n");
        o.push_str("    pub fn from_value(v: &crate::tdf::Value) -> ::std::result::Result<Self, crate::typed::TypeError> {\n        use crate::typed::Message;\n        let u = crate::typed::union(v)?;\n        Ok(match (u.member, u.value.as_deref()) {\n");
        for m in members {
            let _ = writeln!(o, "            ({}, Some(s)) => Self::{}(::std::boxed::Box::new({}::from_struct(s)?)),", m["id"], pascal(m["name"].as_str().unwrap()),
                self.name(m["struct"].as_str().unwrap()));
        }
        o.push_str("            _ => Self::Unset,\n        })\n    }\n}\n\n");
    }

    fn struct_rs(&self, o: &mut String, n: &str, s: &Json) {
        let r = self.name(n);
        let fields: Vec<&Json> = s["fields"].as_array().unwrap().iter().filter(|f| f["ty"]["k"] != "skip").collect();
        let mut seen = HashSet::new();
        let names: Vec<String> = fields.iter().map(|f| {
            let mut x = snake(f["name"].as_str().unwrap());
            if !seen.insert(x.clone()) {
                x = format!("{x}_{}", f["tag"].as_str().unwrap().to_ascii_lowercase());
                seen.insert(x.clone());
            }
            x
        }).collect();
        let _ = writeln!(o, "/// `{n}`\n#[derive(Debug, Clone, Default, PartialEq)]\npub struct {r} {{");
        for (f, x) in fields.iter().zip(&names) {
            let ty = self.rust_ty(&f["ty"]);
            let ty = if Self::nullable(&f["ty"]) { format!("::std::option::Option<{ty}>") } else { ty };
            let _ = writeln!(o, "    /// `{}`\n    pub {x}: {ty},", f["tag"].as_str().unwrap());
        }
        o.push_str("}\n\n");
        let _ = writeln!(o, "impl crate::typed::Message for {r} {{\n    const NAME: &'static str = {n:?};\n");
        let _ = writeln!(o, "    fn to_struct(&self) -> crate::tdf::Struct {{\n        #[allow(unused_mut)]\n        let mut fields = ::std::vec::Vec::with_capacity({});", fields.len());
        for (f, x) in fields.iter().zip(&names) {
            let t = tag(f["tag"].as_str().unwrap());
            let ty = &f["ty"];
            if Self::nullable(ty) {
                let _ = writeln!(o, "        if let Some(v) = &self.{x} {{ fields.push(({t:?}, {})); }}", self.to_value(ty, "v"));
            } else if ty["k"] == "var" {
                let _ = writeln!(o, "        if self.{x}.is_some() {{ fields.push(({t:?}, {})); }}", self.to_value(ty, &format!("self.{x}")));
            } else {
                let _ = writeln!(o, "        fields.push(({t:?}, {}));", self.to_value(ty, &format!("(&self.{x})")));
            }
        }
        o.push_str("        crate::tdf::Struct { fields }\n    }\n\n");
        o.push_str("    fn set_member(&mut self, t: crate::tdf::Tag, v: &crate::tdf::Value) -> ::std::result::Result<(), crate::typed::TypeError> {\n");
        if fields.is_empty() {
            o.push_str("        let _ = (t, v);\n");
        } else {
            o.push_str("        match t {\n");
            for (f, x) in fields.iter().zip(&names) {
                let t = tag(f["tag"].as_str().unwrap());
                let ty = &f["ty"];
                let val = self.from_value(ty, "v");
                let val = if Self::nullable(ty) { format!("Some({val})") } else { val };
                let _ = writeln!(o, "            {t:?} => self.{x} = {val},");
            }
            o.push_str("            _ => {}\n        }\n");
        }
        o.push_str("        Ok(())\n    }\n}\n\n");
    }
}

fn inventory_rs(inv: &Json) -> String {
    let mut o = String::from("// Generated by blaze-proto's build.rs from fixtures/inventory.json. Do not edit.\n\n");
    o.push_str("pub static COMMANDS: &[Command] = &[\n");
    for c in inv["components"].as_array().unwrap() {
        for cmd in c["commands"].as_array().unwrap() {
            let _ = writeln!(o, "    Command {{ component: {}, id: {}, component_name: {:?}, name: {:?}, answered: {}, request: {:?}, response: {:?} }},",
                c["id"], cmd["id"], c["name"].as_str().unwrap(), cmd["name"].as_str().unwrap_or(""), cmd["answered"],
                cmd["decode_as"].as_str().unwrap(), cmd["response"].as_str().unwrap());
        }
    }
    o.push_str("];\n\npub static NOTIFICATIONS: &[Notification] = &[\n");
    for c in inv["components"].as_array().unwrap() {
        for n in c["notifications"].as_array().unwrap() {
            let _ = writeln!(o, "    Notification {{ component: {}, id: {}, name: {:?}, ty: {:?} }},", c["id"], n["id"], n["name"].as_str().unwrap(),
                n["type"].as_str().unwrap());
        }
    }
    o.push_str("];\n");
    o
}
