"""Put a community roster update (an in-game roster save made on the shipped roster) into the shipped roster.

A roster save made in RinkSide on top of the roster pack (Customize > Save > Rosters after editing lines,
trades, contracts and ratings, e.g. "2627 NHL Legacy Roster") has the same player records under the same
game ids as <game>/_mods/db/nhlng.db, so its roster tables can replace the shipped ones. Before they do:

  * birth and draft years stay the shipped roster's for every player both have. The save keeps them on
    another clock (birth year - 1911, draft year - 1911) for about half its players; the shipped roster
    keeps birth year - 1910 and the real draft year - 1900 (tools/content/roster_sysdata.py, the portrait ids in
    tools/content/data/portrait_ids.json and Be a GM's draft classes count on that);
  * a person new to the roster is moved to a free game id below LINK_LIMIT with a link of his own, as
    tools/content/roster_sysdata.py adds new players. The save had them in the game's Create Player records
    (16000-16179), which belong to the players' own created players, or over another player's record
    (Vlasic's id held Cayden Lindstrom): that record and every Create Player record go back to the shipped
    roster's (a player taken off that way is on no team and holds no rights). His years are put on the
    shipped clock (birth + 1, draft + 11, UFA year + 1) and a name audio number that was the old
    record's is switched off. With --ids-from <nhlng.db> (the roster now shipped, when the save was made on
    the one before it, e.g. a revised version of the same update) a person that roster already has keeps
    its game id there, so HUT cards and players' saves keep naming the same person. A record the save added
    (an editor's new person, ids 14000-14165 in the 2026-12-07 revision) is a new person too, left in place
    on that id or on the one --ids-from gives him;
  * --revises <earlier save>: the save is a revision made on the same roster as the earlier save the shipped
    roster was made from (with --ids-from defaulting to the shipped roster). The roster it was made on is
    the shipped one less the people the earlier update added (the game ids the earlier save lacks); the
    earlier save replayed this way gives the shipped db byte for byte (with --keep-ratings);
  * --keep-ratings: every person the shipped roster has (same game id and name) keeps its ratings rows
    (yvSd skaters, yuHm goalies: attributes, overall, potential, growth, style, traits); new people take
    the save's. Lines, trades, contracts and bio still come from the save;
  * everything else of the save's roster tables is taken as it is: rosters and lines (ulGe), free agents
    (QEoV), draft picks (vaHq), bio, contracts, ratings, potential, growth (cPbu, yvSd, yuHm), gear.

The other tables of nhlng.db (league tables widened by tools/content/gmc32_db.py, calendars of
tools/content/bagm32_roster.py) stay. Run tools/content/bagm32_roster.py afterwards (Seattle's and Vegas's deals and their
farm clubs), then tools/content/hut_cards.py and the GM Connected template (documentation/tools/python-tools.md).

    python tools/content/roster_update.py --game "<...>/game" --puckpeak <puckpeak-nhl-legacy-rosters repo> --save <RosterFile>

reads and writes <game>/_mods/db/nhlng.db.
"""
import argparse
import hashlib
import pathlib

import roster_default
import roster_gear
import roster_sysdata
import roster_xbox
from roster_sysdata import CREATE_PLAYER, LINK_LIMIT, _append, _copy

AI_TABLES = ("yvSd", "yuHm", "ajmx", "lVMf")    # rows by game id: ratings, goalie ratings, skater / goalie gear
RATINGS = AI_TABLES[:2]
SAVE_CLOCK = {"year": 1, "yearufa": 1}           # a new person's years: save clock -> shipped clock
DRAFT_SHIFT, UNDRAFTED = 11, 255


def person(P, i):
    return roster_gear.plain(P.get(i, "firstname")), roster_gear.plain(P.get(i, "lastname"))


def _shipped_clock(P, k):
    """A new person's years: the save's clock -> the shipped roster's."""
    for f, d in SAVE_CLOCK.items():
        P.set(k, f, min(P.get(k, f) + d, P.field(f).mask))
    if P.get(k, "draftyear") != UNDRAFTED:
        P.set(k, "draftyear", P.get(k, "draftyear") + DRAFT_SHIFT)


def update(tdb, live_db, save_bytes, log=print, ids_from=None, base_ids=None, keep_ratings=None):
    """The save's roster tables made fit for the shipped roster `live_db` (module text); the save's bytes.
    `ids_from`: a later roster (db bytes) whose game ids people new to `live_db` keep where they are free.
    `base_ids`: the game ids of the roster the save was made on, when `live_db` holds more (see --revises).
    `keep_ratings`: a roster (db bytes) whose ratings rows the people it has keep (see --keep-ratings)."""
    S = tdb.RosterFile(data=save_bytes)
    D = roster_default.parse_db(tdb, live_db)
    for tag in S.order:
        if (S[tag].field_defs, S[tag].rec_len) != (D.tables[tag].field_defs, D.tables[tag].rec_len):
            raise SystemExit(f"table {tag}: the save's fields differ from the shipped roster's")
    P, L = S["cPbu"], D.tables["cPbu"]
    shipped_ids = {L.get(i, "game_id") for i in range(L.cur_rec)}   # never handed to another person
    if base_ids is not None:   # the roster the save was made on: the shipped one less the people added since
        roster_sysdata._keep_rows(L, lambda i: L.get(i, "game_id") in base_ids)
    live_row = {L.get(i, "game_id"): i for i in range(L.cur_rec)}
    save_ids = {P.get(i, "game_id") for i in range(P.cur_rec)}
    if not save_ids >= set(live_row):
        raise SystemExit("the save's players are not the shipped roster's records (was it saved on another roster?)")
    # records the save added (an editor appends a new person, e.g. ids 14000-14165 of the 2026-12-07 update)
    added = sorted(save_ids - set(live_row))
    bad = [g for g in added if not 0 < g < LINK_LIMIT]
    if bad:
        raise SystemExit(f"the save added player records at {bad[:10]} (not real game ids)")

    kept_years, new = 0, []
    for i in range(P.cur_rec):
        if P.get(i, "game_id") not in live_row:
            if not P.get(i, "lastname"):
                raise SystemExit(f"the save added an empty player record {P.get(i, 'game_id')}")
            new.append(i)
            continue
        j = live_row[P.get(i, "game_id")]
        if person(P, i) == person(L, j):
            for f in ("year", "draftyear"):
                if P.get(i, f) != L.get(j, f):
                    P.set(i, f, L.get(j, f))
                    kept_years += 1
        elif P.get(i, "lastname"):
            new.append(i)
        elif L.get(j, "lastname"):
            raise SystemExit(f"the save empties player record {P.get(i, 'game_id')}")
    log(f"{kept_years} birth / draft years kept on the shipped clock; {len(new)} people new to the roster "
        f"({len(added)} in records the save added)")

    C = S["caBZ"]
    busy = set(live_row) | {C.get(i, "qFky") for i in range(C.cur_rec)} \
        | {S[tag].get(i, "game_id") for tag in AI_TABLES for i in range(S[tag].cur_rec)}
    keep_id = {}
    if ids_from:
        K = roster_default.parse_db(tdb, ids_from).tables["cPbu"]
        names = {}
        for i in range(K.cur_rec):
            names.setdefault(person(K, i), []).append(K.get(i, "game_id"))
        wanted = [person(P, i) for i in new]
        for who in set(wanted):
            ids = names.get(who, [])
            if wanted.count(who) == 1 and len(ids) == 1 and ids[0] not in busy and ids[0] < LINK_LIMIT:
                keep_id[who] = ids[0]
        busy |= set(keep_id.values())
        log(f"{len(keep_id)} of {len(new)} new people keep the game id of --ids-from")
    free_ids = (n for n in range(1, LINK_LIMIT) if n not in busy | shipped_ids)
    used_links = {C.get(i, "qEfv") for i in range(C.cur_rec)}
    free_links = (n for n in range(LINK_LIMIT) if n not in used_links)
    rows = {tag: {S[tag].get(i, "game_id"): i for i in range(S[tag].cur_rec)} for tag in AI_TABLES}
    live_rows = {tag: {D.tables[tag].get(i, "game_id"): i for i in range(D.tables[tag].cur_rec)} for tag in AI_TABLES}
    relink = {}   # Create Player link -> the new person's link
    moved = []
    for i in new:
        old = P.get(i, "game_id")
        if old not in live_row:   # a record the save added: the person stays in it, on a kept id or its own
            gid = keep_id.get(person(P, i)) or old
            P.set(i, "game_id", gid)
            _shipped_clock(P, i)
            for tag in AI_TABLES:
                r = rows[tag].get(old)
                if r is not None:
                    S[tag].set(r, "game_id", gid)
            for c in range(C.cur_rec):
                if C.get(c, "qFky") == old:
                    C.set(c, "qFky", gid)
            if gid != old:
                moved.append(f"{P.get(i, 'firstname')} {P.get(i, 'lastname')} {old}->{gid}")
            continue
        j = live_row[old]
        gid = keep_id.get(person(P, i)) or next(free_ids)
        k = _append(P, P, i)
        P.set(k, "game_id", gid)
        _shipped_clock(P, k)
        if P.get(k, "audioid") and P.get(k, "audioid") == L.get(j, "audioid"):
            P.set(k, "audioid", 0)
        P.records[i * P.rec_len:(i + 1) * P.rec_len] = L.record_bytes(j)
        if old not in CREATE_PLAYER:   # the old player: off every team, nobody's rights
            P.set(i, "team", 0)
            P.set(i, "proteam", 0)
        for tag in AI_TABLES:
            T, r = S[tag], rows[tag].get(old)
            if r is None:
                continue
            T.set(_append(T, T, r), "game_id", gid)
            lr = live_rows[tag].get(old)
            if lr is None:
                raise SystemExit(f"{tag}: the save has a row for {old} that the shipped roster lacks")
            _copy(T, r, D.tables[tag], lr)
        for c in range(C.cur_rec):
            if C.get(c, "qFky") != old:
                continue
            if old in CREATE_PLAYER:   # the game's own link stays the Create Player record's
                n = next(free_links)
                C.set(_append(C, C, c), "qEfv", n)
                C.set(C.cur_rec - 1, "qFky", gid)
                relink[C.get(c, "qEfv")] = n
            else:
                C.set(c, "qFky", gid)
        moved.append(f"{P.get(k, 'firstname')} {P.get(k, 'lastname')} {old}->{gid}")
    for tag in ("ulGe", "QEoV"):
        T = S[tag]
        for r in range(T.cur_rec):
            lk = T.get(r, "TWSX")
            if lk in relink:
                T.set(r, "TWSX", relink[lk])
    log(f"moved: {', '.join(moved)}")

    # The free-agent list: the game leaves a signed free agent's entry behind as a small number (0-9, another
    # player's link) or 16383, so his entry (and some other entries) name a player on a team, or nobody, and
    # often more than once. Kept: an entry naming a player, once, who is on no roster or was a free agent before.
    links = roster_sysdata.OC_pid(C)
    U, Q = S["ulGe"], S["QEoV"]
    players = {P.get(i, "game_id") for i in range(P.cur_rec)}
    on_roster = {links.get(U.get(r, "TWSX")) for r in range(U.cur_rec)}
    LQ = D.tables["QEoV"]
    was_free = {LQ.get(r, "TWSX") for r in range(LQ.cur_rec)}
    seen = set()

    def free_agent(r):
        lk = Q.get(r, "TWSX")
        pid = links.get(lk)
        keep = pid in players and pid not in seen and (pid not in on_roster or lk in was_free)
        seen.add(pid)
        return keep
    before = Q.cur_rec
    roster_sysdata._keep_rows(Q, free_agent)
    log(f"free agents: {Q.cur_rec} of the save's {before} entries kept")

    # roster entry ids are team * 40 + place, places 0..n-1 (the game finds a team's players through them): a
    # team the save left with a gap (a player traded off it) is numbered again, its entries in their order
    by_team = {}
    for r in range(U.cur_rec):
        by_team.setdefault(U.get(r, "team"), []).append(r)
    for team, ents in by_team.items():
        ents.sort(key=lambda r: U.get(r, "key"))
        if [U.get(r, "key") for r in ents] != [team * 40 + k for k in range(len(ents))]:
            if len(ents) > 40:
                raise SystemExit(f"team {team} has {len(ents)} players (the game allows 40)")
            for k, r in enumerate(ents):
                U.set(r, "key", team * 40 + k)
            log(f"team {team}: roster entry ids numbered again")

    # every Create Player record is the shipped roster's again
    for i in range(P.cur_rec):
        g = P.get(i, "game_id")
        if g in CREATE_PLAYER and P.record_bytes(i) != L.record_bytes(live_row[g]):
            raise SystemExit(f"Create Player record {g} still differs")
    for tag in ("ulGe", "QEoV"):
        T = S[tag]
        bad = [T.get(r, "TWSX") for r in range(T.cur_rec) if links.get(T.get(r, "TWSX")) in CREATE_PLAYER]
        if bad:
            raise SystemExit(f"{tag}: {len(bad)} entries still name Create Player records")
    if keep_ratings:
        _keep_ratings(tdb, S, keep_ratings, log)
    data = S.build()
    tdb.RosterFile(data=data)  # re-read: every CRC must hold
    return data


def _keep_ratings(tdb, S, db, log):
    """Every person the roster `db` has (same game id and name) keeps its ratings rows (skater yvSd /
    goalie yuHm: ratings, overall, potential, growth, style, traits); new people keep the save's."""
    R = roster_default.parse_db(tdb, db).tables
    RP, P = R["cPbu"], S["cPbu"]
    who = {RP.get(i, "game_id"): person(RP, i) for i in range(RP.cur_rec)}
    have = {tag: {R[tag].get(i, "game_id"): i for i in range(R[tag].cur_rec)} for tag in RATINGS}
    rows = {tag: {S[tag].get(i, "game_id"): i for i in range(S[tag].cur_rec)} for tag in RATINGS}
    kept, same, other = 0, 0, []
    for i in range(P.cur_rec):
        g = P.get(i, "game_id")
        if g in CREATE_PLAYER or who.get(g) != person(P, i) or not P.get(i, "lastname"):
            continue
        tags = [t for t in RATINGS if g in have[t]]
        if not tags or not all(g in rows[t] for t in tags):
            other.append(f"{' '.join(person(P, i))} {g}")
            continue
        for t in tags:
            T, r = S[t], rows[t][g]
            if T.record_bytes(r) == R[t].record_bytes(have[t][g]):
                same += 1
            else:
                _copy(T, r, R[t], have[t][g])
                kept += 1
    log(f"ratings kept: {kept} rows put back to the shipped roster's, {same} already were")
    if other:
        log(f"{len(other)} people kept the save's ratings (skater <-> goalie, or no ratings row): {', '.join(other)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the game folder (its _mods holds the shipped roster)")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo (table code)")
    ap.add_argument("--save", required=True, help="the community roster save (Xbox RosterFile or SYS-DATA)")
    ap.add_argument("--ids-from", help="a later shipped nhlng.db whose game ids new people keep (see above)")
    ap.add_argument("--revises", help="the earlier community save the shipped roster was made from, when this save "
                                      "is a revision made on the same roster as that one (see above)")
    ap.add_argument("--keep-ratings", action="store_true",
                    help="every player the shipped roster has keeps its ratings and overall (see above)")
    args = ap.parse_args()
    target = pathlib.Path(args.game) / "_mods" / "db" / "nhlng.db"
    tdb = roster_default.load_puckpeak(args.puckpeak)[3]
    raw = pathlib.Path(args.save).read_bytes()
    roster_xbox.check(raw)
    live = target.read_bytes()
    ids_from = args.ids_from and pathlib.Path(args.ids_from).read_bytes()
    base_ids = None
    if args.revises:
        E = tdb.RosterFile(data=pathlib.Path(args.revises).read_bytes())["cPbu"]
        base_ids = {E.get(i, "game_id") for i in range(E.cur_rec)}
        ids_from = ids_from or live
    data = update(tdb, live, raw, ids_from=ids_from, base_ids=base_ids, keep_ratings=args.keep_ratings and live)
    out = roster_default.link_card_players(tdb, roster_default.merge(tdb, live, data))
    target.unlink(missing_ok=True)  # a hard link into another game folder stays as it was
    target.write_bytes(out)
    print(f"wrote {target} ({len(out)} bytes, sha256 {hashlib.sha256(out).hexdigest()[:16]})")


if __name__ == "__main__":
    main()
