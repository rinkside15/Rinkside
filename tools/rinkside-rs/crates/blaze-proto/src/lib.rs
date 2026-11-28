//! EA Blaze 3 on the wire, for the Rust port of RinkSide's Blaze server
//! (documentation/servers/blaze-rust-port.md): TDF values (`tdf`), the declared types the wire
//! leaves out (`schema`) and the Fire frame header (`frame`). Checked byte for byte against
//! BlazeSDK by `blaze-proto-check` and the fixtures `golden-gen` writes.

pub mod frame;
pub mod schema;
pub mod tdf;

pub use frame::{read_frame, Header};
pub use schema::Schema;
pub use tdf::{decode, encode, tag, tag_name, DecodeError, Limits, Struct, Value};
