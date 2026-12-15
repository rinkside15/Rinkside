//! Every conformance check, by area. Each module gives `checks()` and `NOT_BLACK_BOX`: the
//! Python tests it leaves out because they only test internals, with the reason.

use crate::check::Check;

#[cfg(feature = "c_accounts")]
pub mod accounts;
#[cfg(feature = "c_discord")]
pub mod discord;
#[cfg(feature = "c_gmc")]
pub mod gmc;
#[cfg(feature = "c_gmc")]
pub mod gmc_custom;
#[cfg(feature = "c_gmc")]
pub mod gmc_delete;
#[cfg(feature = "c_gmc")]
pub mod gmc_leaders;
#[cfg(feature = "c_gmc")]
pub mod gmc_strategy;
pub mod gmc_trades;
#[cfg(feature = "c_accounts")]
pub mod moderation;
#[cfg(feature = "c_records")]
pub mod records;
#[cfg(feature = "c_spectate")]
pub mod spectate;
#[cfg(feature = "c_tunnel")]
pub mod tunnel;

pub fn all() -> Vec<Check> {
    #[allow(unused_mut)]
    let mut v: Vec<Check> = Vec::new();
    #[cfg(feature = "c_accounts")]
    v.extend(accounts::checks());
    #[cfg(feature = "c_accounts")]
    v.extend(moderation::checks());
    #[cfg(feature = "c_records")]
    v.extend(records::checks());
    #[cfg(feature = "c_tunnel")]
    v.extend(tunnel::checks());
    #[cfg(feature = "c_discord")]
    v.extend(discord::checks());
    #[cfg(feature = "c_spectate")]
    v.extend(spectate::checks());
    #[cfg(feature = "c_gmc")]
    v.extend(gmc::checks());
    #[cfg(feature = "c_gmc")]
    v.extend(gmc_custom::checks());
    #[cfg(feature = "c_gmc")]
    v.extend(gmc_delete::checks());
    #[cfg(feature = "c_gmc")]
    v.extend(gmc_leaders::checks());
    #[cfg(feature = "c_gmc")]
    v.extend(gmc_strategy::checks());
    v.extend(gmc_trades::checks());
    v
}

pub fn not_black_box() -> Vec<(&'static str, &'static str)> {
    #[allow(unused_mut)]
    let mut v: Vec<(&'static str, &'static str)> = Vec::new();
    #[cfg(feature = "c_accounts")]
    v.extend_from_slice(accounts::NOT_BLACK_BOX);
    #[cfg(feature = "c_accounts")]
    v.extend_from_slice(moderation::NOT_BLACK_BOX);
    #[cfg(feature = "c_records")]
    v.extend_from_slice(records::NOT_BLACK_BOX);
    #[cfg(feature = "c_tunnel")]
    v.extend_from_slice(tunnel::NOT_BLACK_BOX);
    #[cfg(feature = "c_discord")]
    v.extend_from_slice(discord::NOT_BLACK_BOX);
    #[cfg(feature = "c_spectate")]
    v.extend_from_slice(spectate::NOT_BLACK_BOX);
    #[cfg(feature = "c_gmc")]
    v.extend_from_slice(gmc::NOT_BLACK_BOX);
    #[cfg(feature = "c_gmc")]
    v.extend_from_slice(gmc_delete::NOT_BLACK_BOX);
    #[cfg(feature = "c_gmc")]
    v.extend_from_slice(gmc_leaders::NOT_BLACK_BOX);
    #[cfg(feature = "c_gmc")]
    v.extend_from_slice(gmc_strategy::NOT_BLACK_BOX);
    v.extend_from_slice(gmc_trades::NOT_BLACK_BOX);
    v
}
