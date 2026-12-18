//! What the wire leaves out: the declared types of struct members. TDF is self-describing except
//! for one thing, Blaze 3's "heat1" bug: a list of unions, lists or maps is written with element
//! type STRUCT, so only the declared element type says how to read it. The schema is written by
//! `golden-gen` from BlazeSDK (`fixtures/schema.json`).

use std::collections::HashMap;

use serde::Deserialize;

use crate::tdf::{tag, Tag};

#[derive(Debug, Deserialize)]
pub struct Schema {
    pub structs: HashMap<String, StructDef>,
    pub unions: HashMap<String, UnionDef>,
    /// TDF id (decimal string) -> struct name, for variables.
    pub tdf_ids: HashMap<String, String>,
}

#[derive(Debug, Deserialize)]
pub struct StructDef {
    pub tdf_id: u32,
    pub fields: Vec<FieldDef>,
}

#[derive(Debug, Deserialize)]
pub struct FieldDef {
    pub tag: String,
    pub name: String,
    pub ty: Ty,
    #[serde(skip)]
    pub wire: Tag,
}

#[derive(Debug, Deserialize)]
pub struct UnionDef {
    pub members: Vec<MemberDef>,
}

#[derive(Debug, Deserialize)]
pub struct MemberDef {
    pub id: u8,
    pub name: String,
    #[serde(rename = "struct")]
    pub strukt: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(tag = "k", rename_all = "lowercase")]
pub enum Ty {
    Int,
    String,
    Blob,
    Float,
    Otype,
    Oid,
    Var,
    /// A member BlazeSDK's encoder never writes (TimeValue fields).
    Skip,
    Struct { n: String },
    Union { n: String },
    List { e: Box<Ty> },
    Map { key: Box<Ty>, val: Box<Ty> },
}

impl Schema {
    pub fn from_json(text: &str) -> serde_json::Result<Schema> {
        let mut schema: Schema = serde_json::from_str(text)?;
        for def in schema.structs.values_mut() {
            for f in &mut def.fields {
                f.wire = tag(&f.tag);
            }
        }
        Ok(schema)
    }

    pub fn field(&self, strukt: &str, wire: Tag) -> Option<&Ty> {
        self.structs.get(strukt)?.fields.iter().find(|f| f.wire == wire).map(|f| &f.ty)
    }

    pub fn union_member(&self, union: &str, id: u8) -> Option<&str> {
        self.unions.get(union)?.members.iter().find(|m| m.id == id).map(|m| m.strukt.as_str())
    }

    pub fn by_tdf_id(&self, id: u32) -> Option<&str> {
        self.tdf_ids.get(&id.to_string()).map(String::as_str)
    }
}
