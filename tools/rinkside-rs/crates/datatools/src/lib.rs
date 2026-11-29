//! The data tools' modules other crates use: the match server reads a player's roster save
//! (GM Connected custom rosters) with `roster_xbox::check` and `gmc_template`'s table reader
//! and record builders.
pub mod args;
pub mod gmc_template;
pub mod pyjson;
pub mod roster_xbox;
