"""Give a roster's players the equipment of another roster (the gear roster).

The roster Puck Peak makes from the game's own roster keeps the disc's 2014 gear,
and its new players get the editor's defaults. A community roster save
(tools/content/data/player_gear.SYS-DATA) carries every player's real gear: stick, tape,
helmet, visor, gloves, skates, tucks (table ajmx) and a goalie's mask, pads,
blocker, trapper and their colours (table lVMf). This copies those rows onto the
same players of the roster being built; nothing else of the roster changes.

The two rosters number players differently, so a player is found by (in order):
the same game id and last name; first name, last name and birthday; last name,
birthday and position; first name and last name; first name, birthday and a
last name spelt nearly the same. Names are compared without
accents and case ("Dvorský" is "Dvorsky"); a key two players share is not used
(unless both are copies of one player with the same gear).
Models the game cannot draw are swapped for ones it can (equipment.fix_models).

  python tools/content/roster_gear.py --puckpeak <repo> --roster in/SYS-DATA --out out/SYS-DATA
"""
import argparse
import collections
import difflib
import pathlib
import types
import unicodedata

GEAR = pathlib.Path(__file__).resolve().parent / "data" / "player_gear.SYS-DATA"
TABLES = {"skater": "ajmx", "goalie": "lVMf"}
GOALIE = 4  # cPbu position


def plain(s):
    s = unicodedata.normalize("NFKD", s or "")
    return "".join(c for c in s if not unicodedata.combining(c)).strip().lower()


def people(R):
    """game id -> (first, last, day, month, goalie)"""
    P = R["cPbu"]
    return {P.get(i, "game_id"): (plain(P.get(i, "firstname")), plain(P.get(i, "lastname")),
                                  P.get(i, "day"), P.get(i, "month"), P.get(i, "position") == GOALIE)
            for i in range(P.cur_rec)}


KEYS = (
    lambda v: (v[0], v[1], v[2], v[3]),
    lambda v: (v[1], v[2], v[3], v[4]),
    lambda v: (v[0], v[1], v[4]),
)
FUZZY = lambda v: (v[0], v[2], v[3], v[4])  # noqa: E731


def match(mine, theirs, same=lambda a, b: False):
    """game id in `mine` -> game id in `theirs`. `same(a, b)`: two of `theirs` are copies of one player
    (same gear), so a key both carry still finds him."""
    index = []
    for key in KEYS + (FUZZY,):
        found = collections.defaultdict(list)
        for gid, v in theirs.items():
            found[key(v)].append(gid)
        index.append(found)
    out = {}
    for gid, v in mine.items():
        if not v[1] or v[1].startswith("zz"):   # spare records
            continue
        if gid in theirs and theirs[gid][1] == v[1] and theirs[gid][4] == v[4]:
            out[gid] = gid
            continue
        for key, found in zip(KEYS, index):
            hits = found.get(key(v), [])
            if hits and all(h == hits[0] or same(hits[0], h) for h in hits):
                out[gid] = hits[0]
                break
        else:   # a last name spelt differently ("Sandin-Pellika"): same first name and birthday, close last name
            hits = [h for h in index[-1].get(FUZZY(v), [])
                    if difflib.SequenceMatcher(None, v[1], theirs[h][1]).ratio() >= 0.85]
            if len(hits) == 1:
                out[gid] = hits[0]
    return out


def apply(roster, gear, log=print):
    """Write `gear`'s (a RosterFile) equipment onto `roster`'s (a RosterFile) players, in place.
    Returns {kind: rows changed}."""
    from legacy_roster import equipment
    for kind, tag in TABLES.items():
        if roster[tag].field_defs != gear[tag].field_defs:
            raise SystemExit(f"table {tag}: the gear roster's fields differ from the roster's")
    gear_rows = {kind: equipment.row_of(gear[tag], kind) for kind, tag in TABLES.items()}

    def same(a, b):
        def body(kind, gid):
            T = gear[TABLES[kind]]
            r = gear_rows[kind].get(gid)
            return None if r is None else {f: T.get(r, f) for f in T.fields if f != equipment.KINDS[kind][1]["game_id"]}
        return all(body(k, a) == body(k, b) for k in TABLES)

    pairs = match(people(roster), people(gear), same)
    changed = {}
    for kind, tag in TABLES.items():
        T, G = roster[tag], gear[tag]
        rows, theirs = equipment.row_of(T, kind), equipment.row_of(G, kind)
        fields = [f for f in T.fields if f != equipment.KINDS[kind][1]["game_id"]]
        n = 0
        for gid, row in rows.items():
            src = theirs.get(pairs.get(gid))
            if src is None:
                continue
            before = T.record_bytes(row)
            for f in fields:
                T.set(row, f, G.get(src, f))
            n += T.record_bytes(row) != before
        changed[kind] = n
        log(f"{kind} gear: {n} rows changed, {sum(1 for g in rows if pairs.get(g) in theirs)} of {len(rows)} players found")
    swapped = equipment.fix_models(types.SimpleNamespace(f=roster))
    if swapped:
        log(f"{len(swapped)} models the game cannot draw swapped for ones it can")
    return changed


def apply_bytes(tdb, roster_bytes, gear_path=GEAR, log=print):
    roster = tdb.RosterFile(data=roster_bytes)
    apply(roster, tdb.RosterFile(str(gear_path)), log)
    out = roster.build()
    tdb.RosterFile(data=out)  # re-read: every CRC must hold
    return out


def main():
    import sys
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo")
    ap.add_argument("--roster", required=True, help="the roster save to give gear to")
    ap.add_argument("--gear", default=str(GEAR), help="the roster save whose gear to use")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    sys.path.insert(0, args.puckpeak)
    from legacy_roster import tdb
    out = apply_bytes(tdb, pathlib.Path(args.roster).read_bytes(), args.gear)
    pathlib.Path(args.out).write_bytes(out)


if __name__ == "__main__":
    main()
