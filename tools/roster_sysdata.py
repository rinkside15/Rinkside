"""Give the roster pack the players of a community roster save (tools/data/player_gear.SYS-DATA).

The roster Puck Peak builds (tools/roster_default.py) has the current NHL rosters, but it keeps
the disc's potential, growth and traits for players it knew and gives the editor's defaults to
new ones, and it leaves the AHL as the disc had it (players long gone from the league stay there).
The community roster carries all of it as its makers set it: every team's players and lines,
ratings, potential and growth (the "star potential" of Be a GM and GM Connected), contracts,
draft picks and free agents.

This keeps the Puck Peak roster for everything else and takes the community roster's player
tables in full:

  * players, their links, the team rosters and lines, free agents, draft picks, ratings, equipment
    and the Create Player looks come from the community roster;
  * the teams (names, colours, jerseys, arenas, strategies, logos...), the schedules and every
    other table stay the Puck Peak roster's, so the team slots, menu names and pictures are as before;
  * a player both rosters have keeps the Puck Peak roster's game id (Hockey Ultimate Team cards,
    GM Connected leagues and the photo numbers know him by it) and his face, menu photo and name
    audio (the community roster numbers those for its own picture and audio files, which the game
    here does not have); a player only the community roster has gets a free id, and a photo or name
    audio number the game does not have is switched off;
  * every overall is worked out from the player's ratings (overalls), since the community roster's
    stored ones are stale.

A player the community roster lacks is gone, unless a HUT Legacy card names him (he stays on no team,
as the Puck Peak roster keeps its retired players); the HUT card set is made again from the new roster
(tools/hut_cards.py) and the Blaze server gives a club's card of a gone player another player of
his position (UltimateTeamHost.cs).

  python tools/roster_sysdata.py --puckpeak <repo> --roster <Puck Peak SYS-DATA> --players <community SYS-DATA>
      --out <SYS-DATA>
"""
import argparse
import collections
import pathlib
import sys

PLAYERS = pathlib.Path(__file__).resolve().parent / "data" / "player_gear.SYS-DATA"  # also the gear source

# The tables that hold players (everything else is the teams', the calendars' or the game's own).
PLAYER_TABLES = ("cPbu", "caBZ", "ulGe", "QEoV", "vaHq", "yvSd", "yuHm", "ajmx", "lVMf", "Vzjq")
# A player's game id, per table (the link table names the player in qFky; its own number is qEfv).
ID_FIELDS = {"cPbu": "zIBw", "yvSd": "zIBw", "yuHm": "zIBw", "ajmx": "zIBw", "lVMf": "zIBw", "caBZ": "qFky"}
# What a player looks like in this game: kept from the Puck Peak roster for a player both have.
LOOK = ("headid", "skincolor", "eyecolorcode", "artid", "hasportrait", "audioid")
CREATE_PLAYER = range(16000, 16180)  # the game's Create Player records (faces.RESERVED): never renumbered
LINK_LIMIT = 16000                   # links from here up are the game's own (Puck Peak's builder.LINK_LIMIT)


def load(repo):
    sys.path.insert(0, str(repo))
    from legacy_roster import tdb  # noqa: F401
    return tdb


def overalls(new, base, log):
    """Every player's overall worked out from his ratings. The community roster's stored overalls are
    stale (its ratings were edited, its overalls mostly not: Hutson rated as a 90 is stored as a 63).
    The Puck Peak roster's follow the game's formula closely, so its overalls are fitted to its ratings
    (least squares per position and player style; per position where a group is small) and the fit
    gives the community players theirs."""
    import numpy as np
    for tag in ("yvSd", "yuHm"):
        T, S = new[tag], base[tag]
        names = [k for k in S.alias if k.startswith("c_") and k not in ("c_overall", "c_potential")]
        pos_of = lambda R: {R["cPbu"].get(i, "game_id"): R["cPbu"].get(i, "position")  # noqa: E731
                            for i in range(R["cPbu"].cur_rec)}
        bpos, npos = pos_of(base), pos_of(new)

        def vec(X, i):
            return [X.get(i, X.alias[n]) for n in names] + [1]

        groups = collections.defaultdict(list)
        for i in range(S.cur_rec):
            if S.get(i, "c_overall") > 0:
                p = bpos.get(S.get(i, "game_id"))
                groups[(p, S.get(i, "playerstyle"))].append(i)
                groups[(p, None)].append(i)
                groups[(None, None)].append(i)
        fits, err = {}, []
        for key, rows in groups.items():
            if len(rows) < 3 * len(names):
                continue
            X = np.array([vec(S, i) for i in rows], float)
            y = np.array([S.get(i, "c_overall") for i in rows], float)
            w, *_ = np.linalg.lstsq(X, y, rcond=None)
            fits[key] = w
            if key[1] is not None or (key[0], None) == key:
                err.append(float(np.abs(X @ w - y).mean()))
        changed = 0
        for i in range(T.cur_rec):
            if not any(T.get(i, T.alias[n]) for n in names):
                continue  # a spare record
            p = npos.get(T.get(i, "game_id"))
            w = next(fits[k] for k in ((p, T.get(i, "playerstyle")), (p, None), (None, None)) if k in fits)
            v = int(min(max(round(float(np.array(vec(T, i), float) @ w)), 0), 63))
            if v != T.get(i, "c_overall"):
                T.set(i, "c_overall", v)
                changed += 1
        log(f"{tag}: {changed} overalls worked out from the ratings (the fit is off by {min(err):.1f}-"
            f"{max(err):.1f} on the Puck Peak roster)")


def hut_card_players():
    """The players HUT's Legacy and legend cards name (a card over 2^24 is a variant of the player its low 24
    bits name, tools/roster_default.py link_card_players): retired players a community roster drops."""
    import roster_default
    import hut_cards
    return {card & 0xFFFFFF for card in hut_cards.read_dump(roster_default.HUT_CARDS) if card >= 1 << 24}


def keep_players(new, base, keep, log):
    """The Puck Peak roster's players `keep` (game ids) added to `new` on no team and with a link, as the
    Puck Peak roster has its retired players: a HUT card of theirs then still finds them."""
    rows = {tag: {base[tag].get(i, ID_FIELDS[tag]): i for i in range(base[tag].cur_rec)}
            for tag in ("cPbu", "yvSd", "yuHm", "ajmx", "lVMf")}
    links = new["caBZ"]
    used_links = {links.get(i, "qEfv") for i in range(links.cur_rec)}
    free_links = (n for n in range(LINK_LIMIT) if n not in used_links)
    for g in keep:
        for tag, by_id in rows.items():
            r = by_id.get(g)
            if r is None:
                continue
            T = new[tag]
            if T.cur_rec >= T.max_rec:
                raise SystemExit(f"{tag}: no room for the players HUT cards name")
            i = T.add_record()
            T.records[i * T.rec_len:(i + 1) * T.rec_len] = base[tag].record_bytes(r)
            if tag == "cPbu":
                T.set(i, "team", 0)      # stored value - 1: no team
                T.set(i, "proteam", 0)   # no team's rights
        if links.cur_rec >= links.max_rec:
            raise SystemExit("caBZ: no room for the links of the players HUT cards name")
        links.add_record({"BERR": 0, "qEfv": next(free_links), "qFky": g})
    log(f"{len(keep)} retired players kept on no team (HUT Legacy cards name them)")


def merge(tdb, base_bytes, players_bytes, log=print, disc=None, keep_ids=None):
    """The Puck Peak roster `base_bytes` with the player tables of `players_bytes` (see the module text).
    `keep_ids`: game ids to keep from the Puck Peak roster when the community roster lacks them (default the
    players HUT's Legacy and legend cards name, hut_card_players). `disc`: the game's
    own roster (RosterFile) for the photo and audio numbers the game has. Returns the new SYS-DATA bytes."""
    import roster_gear
    base, new = tdb.RosterFile(data=base_bytes), tdb.RosterFile(data=players_bytes)
    for tag in base.order:
        if tag in new.tables and base[tag].field_defs != new[tag].field_defs:
            raise SystemExit(f"table {tag}: the two rosters' fields differ")

    P, B = new["cPbu"], base["cPbu"]
    gid = P.alias["game_id"]
    # who is who: community player (stored id) -> Puck Peak player (stored id)
    theirs, mine = roster_gear.people(new), roster_gear.people(base)
    pairs = roster_gear.match(theirs, mine)
    seen, same = {}, {}
    for a, b in sorted(pairs.items()):
        if a in CREATE_PLAYER or b in seen:
            continue
        seen[b] = a
        same[a] = b
    log(f"{len(same)} players are in both rosters ({len(theirs)} community, {len(mine)} Puck Peak)")

    # the ids: a player both have keeps the Puck Peak id; the others theirs, unless taken
    base_rows = {B.get(i, gid): i for i in range(B.cur_rec)}
    remap = {}
    for i in range(P.cur_rec):
        old = P.get(i, gid)
        if old in same:
            remap[old] = same[old]
    if keep_ids is None:
        keep_ids = hut_card_players()
    keep = sorted(g for g in keep_ids if g in base_rows and g not in seen)
    used = set(remap.values()) | set(keep)
    all_ids = [P.get(i, gid) for i in range(P.cur_rec)]
    # an id a Puck Peak player keeps, or another community player's, is not free
    busy = used | set(all_ids) | set(base_rows)
    free = (n for n in range(1, LINK_LIMIT) if n not in busy)
    for old in all_ids:
        if old in remap:
            continue
        if old in CREATE_PLAYER or (old not in used and old not in base_rows):
            remap[old] = old
        else:
            remap[old] = next(free)
        used.add(remap[old])
    moved = sum(1 for a, b in remap.items() if a != b)
    log(f"{moved} community players renumbered ({len(remap) - moved} keep their id)")

    for tag, field in ID_FIELDS.items():
        T = new[tag]
        for i in range(T.cur_rec):
            v = T.get(i, field)
            if v in remap:
                T.set(i, field, remap[v])
    # looks: kept from the Puck Peak roster; numbers the game has no file for switched off
    art_ok = audio_ok = None
    if disc is not None:
        D = disc["cPbu"]
        art_ok = {D.get(i, "artid") for i in range(D.cur_rec)} | {B.get(i, "artid") for i in range(B.cur_rec)}
        audio_ok = {D.get(i, "audioid") for i in range(D.cur_rec)} | {B.get(i, "audioid") for i in range(B.cur_rec)}
    heads = {base["vuqu"].get(i, "headid") for i in range(base["vuqu"].cur_rec)} if "vuqu" in base.tables else None
    kept = off = 0
    for i in range(P.cur_rec):
        g = P.get(i, gid)
        row = base_rows.get(g) if g in seen else None
        if row is not None:
            for f in LOOK:
                P.set(i, f, B.get(row, f))
            kept += 1
            continue
        if art_ok is not None and P.get(i, "artid") not in art_ok:
            P.set(i, "hasportrait", 0)
            off += 1
        if audio_ok is not None and P.get(i, "audioid") not in audio_ok:
            P.set(i, "audioid", 0)
        if heads and P.get(i, "headid") not in heads:
            P.set(i, "headid", 60000)
    log(f"{kept} players keep their face, photo and name audio; {off} new players' photo numbers switched off")

    if keep:
        keep_players(new, base, keep, log)
    overalls(new, base, log)

    # everything that is not a player table stays the Puck Peak roster's
    for tag in base.order:
        if tag in PLAYER_TABLES:
            continue
        S = base[tag]
        if tag not in new.tables:
            continue
        T = new[tag]
        if S.cur_rec > T.max_rec:
            T.grow(S.max_rec)
        used_bytes = S.cur_rec * S.rec_len
        T.records[:] = S.records[:used_bytes] + bytes(len(T.records) - used_bytes)
        T.cur_rec = S.cur_rec

    out = new.build()
    tdb.RosterFile(data=out)  # re-read: every CRC must hold
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--puckpeak", required=True)
    ap.add_argument("--roster", required=True, help="the Puck Peak roster (SYS-DATA)")
    ap.add_argument("--players", default=str(PLAYERS), help="the community roster whose players to take")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    tdb = load(args.puckpeak)
    out = merge(tdb, pathlib.Path(args.roster).read_bytes(), pathlib.Path(args.players).read_bytes())
    pathlib.Path(args.out).write_bytes(out)


if __name__ == "__main__":
    main()
