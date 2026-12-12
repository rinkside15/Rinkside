//! Whose mail is whose. The game lists the league's one mailbox with only `mailBoxItemType` and `status`
//! filters (sub_83139248, sub_83139FB0) and never matches the recipient itself, so the service filters each list
//! and refuses a trade action from anyone the trade is not for (gmconnected.py `own_mail`, `trade_recipients`).

use super::json::{eq_i, eq_s, J, R};
use super::routes::{members, JOIN_MAIL};
use super::store::Inner;
use std::collections::HashSet;

pub(crate) const TRADE_REQUEST: &str = "trade_request";
pub(crate) const TRADE_ACCEPTED: &str = "trade_gm_accept";
pub(crate) const TRADE_DONE: &str = "trade_accept";
/// The game's own type for a trade its commissioner turned down (TXT_TRADE_COMMISH_REJECT).
pub(crate) const TRADE_COMMISH_REJECT: &str = "trade_commish_reject";
pub(crate) const WAIVER_REQUEST: &str = "waiver_request";
/// A GM's trade offer waiting for the other GM: only he sees it and accepts it.
pub(crate) const GM_OFFERS: [&str; 2] = [TRADE_REQUEST, "trade_request_mobile"];

pub(crate) fn is_offer(item: &J) -> bool {
    GM_OFFERS.iter().any(|k| eq_s(item.g("mailBoxItemType"), k))
}

/// The members a mail names: `recipientId` is a member id (a persona is taken too).
fn named(members: &[J], item: &J) -> HashSet<i64> {
    let to = item.g("recipientId");
    if to.as_id().is_none_or(|t| t == -1) {
        return HashSet::new();
    }
    members
        .iter()
        .filter(|x| !eq_s(x.g("role"), "pending") && (super::json::eq(x.g("id"), to) || super::json::eq(x.g("personaid"), to)))
        .filter_map(|x| x.g("personaid").as_id())
        .collect()
}

/// The personas a GM-to-GM trade went to: the member the game named, else the GMs of the other teams in its
/// `metaData` (the teams giving something, the sender's aside).
pub(crate) fn trade_recipients(members: &[J], item: &J) -> R<HashSet<i64>> {
    let to = named(members, item);
    if !to.is_empty() {
        return Ok(to);
    }
    let sender = item.g("senderId");
    let active: Vec<&J> = members.iter().filter(|x| !eq_s(x.g("role"), "pending")).collect();
    let mine: HashSet<i64> = active.iter().filter(|x| super::json::eq(x.g("personaid"), sender)).filter_map(|x| x.g("teamid").as_id()).collect();
    let parts = match item.g("metaData").as_str() {
        Some(s) => Inner::parse(s).unwrap_or(J::Null),
        None => J::Null,
    };
    let teams: HashSet<i64> = parts
        .as_arr()
        .map(|a| a.iter().filter_map(|p| p.g("teamid").as_id()).filter(|t| *t != -1 && !mine.contains(t)).collect())
        .unwrap_or_default();
    Ok(active
        .iter()
        .filter(|x| x.g("teamid").as_id().is_some_and(|t| teams.contains(&t)) && !super::json::eq(x.g("personaid"), sender))
        .filter_map(|x| x.g("personaid").as_id())
        .collect())
}

/// The trade's two sides: its sender and its recipients.
fn parties(members: &[J], item: &J, me: i64) -> R<bool> {
    Ok(eq_i(item.g("senderId"), me) || trade_recipients(members, item)?.contains(&me))
}

/// Whether `me` sees `item` in his mailbox: a join request is the commissioner's; a trade offer only its
/// recipients' (it showed in every GM's mailbox, and its sender accepted it for the other GM); an accepted or
/// processed trade its two GMs' and the commissioner's (who may turn it down before the advance carries it out);
/// one the commissioner turned down, its two GMs'; a waiver the member it names and the commissioner. Everything
/// else is everyone's.
pub(crate) fn sees(members: &[J], item: &J, me: i64, commish: bool) -> R<bool> {
    let kind = item.g("mailBoxItemType");
    Ok(if eq_s(kind, JOIN_MAIL) {
        commish
    } else if is_offer(item) {
        trade_recipients(members, item)?.contains(&me)
    } else if eq_s(kind, TRADE_ACCEPTED) || eq_s(kind, TRADE_DONE) {
        commish || parties(members, item, me)?
    } else if eq_s(kind, TRADE_COMMISH_REJECT) {
        parties(members, item, me)?
    } else if eq_s(kind, WAIVER_REQUEST) {
        commish || named(members, item).contains(&me)
    } else {
        true
    })
}

pub(crate) fn own_mail(db: &Inner, league: i64, records: Vec<std::sync::Arc<J>>, me: i64, commish: bool) -> R<Vec<std::sync::Arc<J>>> {
    let members = members(db, league)?;
    let mut out = Vec::with_capacity(records.len());
    for d in records {
        if sees(&members, &d, me, commish)? {
            out.push(d);
        }
    }
    Ok(out)
}

/// What a `mailboxitem/<id>/delete` of a trade does. An offer: its two GMs withdraw or decline it. An accepted
/// trade: only the commissioner turns it down (the GMs' delete leaves it, so reading the notice never undoes a
/// trade both GMs agreed to).
pub(crate) enum TradeDelete {
    Refuse,
    Keep,
    Delete,
    CommishReject,
}

pub(crate) fn trade_delete(db: &Inner, league: i64, item: &J, me: i64, commish: bool) -> R<Option<TradeDelete>> {
    let members = members(db, league)?;
    let kind = item.g("mailBoxItemType");
    Ok(Some(if is_offer(item) {
        if commish || parties(&members, item, me)? { TradeDelete::Delete } else { TradeDelete::Refuse }
    } else if eq_s(kind, TRADE_ACCEPTED) {
        if commish {
            TradeDelete::CommishReject
        } else if parties(&members, item, me)? {
            TradeDelete::Keep
        } else {
            TradeDelete::Refuse
        }
    } else {
        return Ok(None);
    }))
}

/// Whether `me` may accept this trade: an offer only by a GM it went to.
pub(crate) fn may_accept(db: &Inner, league: i64, item: &J, me: i64) -> R<bool> {
    Ok(!is_offer(item) || trade_recipients(&members(db, league)?, item)?.contains(&me))
}
