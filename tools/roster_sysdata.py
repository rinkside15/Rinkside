"""Give the roster pack the players of a community roster save (tools/data/player_gear.SYS-DATA).

The roster Puck Peak builds (tools/roster_default.py) has the current NHL rosters, but it keeps
the disc's potential, growth and traits for players it knew and gives the editor's defaults to
new ones, and it leaves the AHL as the disc had it (players long gone from the league stay there).
The community roster carries the NHL and the AHL as its makers keep them up: every club's players
and lines, ratings, potential and growth (the "star potential" of Be a GM and GM Connected),
contracts, draft picks and free agents. It is made for those leagues only: it uses the European
clubs' slots for its own prospect pools ("2026 Prospects 1", "Canadiens System"...) and leaves most
European clubs and national teams empty.

So this keeps the Puck Peak roster and takes from the community roster:

  * the NHL and AHL clubs' rosters and lines (slots 0-61), the free agents and the draft picks;
  * every player it has on a roster or as a free agent: his bio, contract, ratings, potential,
    growth and traits. One who is not on an NHL / AHL club there stays where the Puck Peak roster
    has him (European club, juniors, national team); one on a club there whose deal it left empty
    keeps the Puck Peak deal;
  * a player of those it has that the game did not: added (a free id; photo and name audio numbers
    the game has no file for are switched off).

A player both rosters have keeps the Puck Peak game id (Hockey Ultimate Team cards, GM Connected
leagues and the photo numbers know him by it), face, menu photo and name audio (the community
roster numbers those for its own picture and audio files). The teams (names, colours, jerseys,
arenas, logos), every other league's rosters and every other table stay the Puck Peak roster's.
Puck Peak's NHL / AHL players the community roster does not have there leave those clubs (no team,
no rights). Overalls of the players taken are worked out from their ratings (overalls): the
community roster's stored ones are stale. The HUT card set is made again from the new roster
(tools/hut_cards.py); the Blaze server gives a club's card of a player no longer carded another
player of his position (UltimateTeamHost.cs).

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
CLUB_SLOTS = 62                      # roster slots 0-61: the NHL (Utah in Arizona's, Seattle, Vegas) and the AHL
AI_TABLES = ("yvSd", "yuHm")         # ratings, potential, growth, traits
GEAR_TABLES = ("ajmx", "lVMf")
PLACE = ("team", "juniorteam", "juniorleague")  # where a player plays (bio): kept for one off the NHL / AHL
CONTRACT = ("contractdollars", "contractis2way", "contractismultiyear", "contractlength", "contractneedsentrylevel",
            "contractstatus", "extensiondollars", "extensionis2way", "extensionlength", "yearufa")


def load(repo):
    sys.path.insert(0, str(repo))
    from legacy_roster import tdb  # noqa: F401
    return tdb


def overalls(new, base, log, only=None):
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
            if only is not None and T.get(i, "game_id") not in only:
                continue
            p = npos.get(T.get(i, "game_id"))
            w = next(fits[k] for k in ((p, T.get(i, "playerstyle")), (p, None), (None, None)) if k in fits)
            v = int(min(max(round(float(np.array(vec(T, i), float) @ w)), 0), 63))
            if v != T.get(i, "c_overall"):
                T.set(i, "c_overall", v)
                changed += 1
        log(f"{tag}: {changed} overalls worked out from the ratings (the fit is off by {min(err):.1f}-"
            f"{max(err):.1f} on the Puck Peak roster)")


def _copy(T, i, S, j):
    """Record `j` of table `S` into record `i` of `T` (same fields)."""
    T.records[i * T.rec_len:(i + 1) * T.rec_len] = S.record_bytes(j)


def _append(T, S, j):
    """Record `j` of `S` added to `T`; its index."""
    if T.cur_rec >= T.max_rec:
        raise SystemExit(f"{T.name}: table full ({T.max_rec})")
    i = T.add_record()
    _copy(T, i, S, j)
    return i


def OC_pid(C):
    """link -> player id of a links table."""
    return {C.get(i, "qEfv"): C.get(i, "qFky") for i in range(C.cur_rec)}


def _keep_rows(T, keep):
    """`T` left with only the records `keep(i)` says to keep, in order."""
    rows = [T.record_bytes(i) for i in range(T.cur_rec) if keep(i)]
    T.records[:] = b"".join(rows) + bytes(len(T.records) - len(rows) * T.rec_len)
    T.cur_rec = len(rows)


def merge(tdb, base_bytes, players_bytes, log=print, disc=None):
    """The Puck Peak roster `base_bytes` with the NHL, AHL and free agents of the community roster
    `players_bytes` (see the module text). `disc`: the game's own roster (RosterFile) for the photo and
    audio numbers the game has. Returns the new SYS-DATA bytes."""
    import roster_gear
    out, com = tdb.RosterFile(data=base_bytes), tdb.RosterFile(data=players_bytes)
    ref = tdb.RosterFile(data=base_bytes)  # the Puck Peak roster as it was: the overall fit learns from it
    for tag in PLAYER_TABLES:
        if out[tag].field_defs != com[tag].field_defs:
            raise SystemExit(f"table {tag}: the two rosters' fields differ")
    OP, CP = out["cPbu"], com["cPbu"]
    OU, CU, OC, CC, OQ, CQ = out["ulGe"], com["ulGe"], out["caBZ"], com["caBZ"], out["QEoV"], com["QEoV"]

    # who is who: community player (stored id) -> Puck Peak player (stored id), one to one
    pairs = roster_gear.match(roster_gear.people(com), roster_gear.people(out))
    same, taken = {}, set()
    for a, b in sorted(pairs.items()):
        if a not in CREATE_PLAYER and b not in taken:
            same[a] = b
            taken.add(b)

    c_link = {CC.get(i, "qEfv"): CC.get(i, "qFky") for i in range(CC.cur_rec)}
    c_link_row = {CC.get(i, "qEfv"): i for i in range(CC.cur_rec)}
    on_club = {c_link[CU.get(i, "TWSX")] for i in range(CU.cur_rec)
               if CU.get(i, "BSXd") < CLUB_SLOTS and CU.get(i, "TWSX") in c_link}
    free_agents = {c_link[CQ.get(i, "TWSX")] for i in range(CQ.cur_rec) if CQ.get(i, "TWSX") in c_link}
    wanted = on_club | free_agents
    # the players the community roster keeps up: on any of its rosters (its prospect pools, juniors and
    # national teams too) or a free agent; the others are left over from older rosters
    placed = {c_link[CU.get(i, "TWSX")] for i in range(CU.cur_rec) if CU.get(i, "TWSX") in c_link} | free_agents
    same = {a: b for a, b in same.items() if a in placed}
    log(f"community roster: {len(on_club)} NHL and AHL players, {len(free_agents)} free agents; "
        f"{len(same)} of its players on a roster are in both rosters")

    # ids: a player both have keeps the Puck Peak id; a new one gets the lowest free id
    o_row = {OP.get(i, "game_id"): i for i in range(OP.cur_rec)}
    c_row = {CP.get(i, "game_id"): i for i in range(CP.cur_rec)}
    busy = set(o_row)
    free_ids = (n for n in range(1, LINK_LIMIT) if n not in busy)
    final = dict(same)
    for g in sorted(wanted - set(same)):
        final[g] = next(free_ids)

    # looks the game has files for (a new player's other numbers are switched off)
    art_ok = audio_ok = None
    if disc is not None:
        D = disc["cPbu"]
        art_ok = {D.get(i, "artid") for i in range(D.cur_rec)} | {OP.get(i, "artid") for i in range(OP.cur_rec)}
        audio_ok = {D.get(i, "audioid") for i in range(D.cur_rec)} | {OP.get(i, "audioid") for i in range(OP.cur_rec)}
    heads = {out["vuqu"].get(i, "headid") for i in range(out["vuqu"].cur_rec)} if "vuqu" in out.tables else None

    # bio and ratings: every player both have, and every new NHL / AHL player and free agent
    ai_rows = {tag: ({com[tag].get(i, "game_id"): i for i in range(com[tag].cur_rec)},
                     {out[tag].get(i, "game_id"): i for i in range(out[tag].cur_rec)}) for tag in AI_TABLES}
    updated, added = set(), 0
    for cg, og in final.items():
        cr = c_row.get(cg)
        if cr is None:
            continue
        new_player = og not in o_row
        if new_player:
            orow = _append(OP, CP, cr)
            o_row[og] = orow
            added += 1
        else:
            orow = o_row[og]
            look = {f: OP.get(orow, f) for f in LOOK + PLACE + CONTRACT}
            _copy(OP, orow, CP, cr)
            for f in LOOK:
                OP.set(orow, f, look[f])
            # an NHL / AHL player the community roster left without a deal keeps the Puck Peak one
            # (an unsigned player on a club breaks a league's salary cap)
            if cg in on_club and not (OP.get(orow, "contractdollars") and OP.get(orow, "contractlength")) \
                    and look["contractdollars"] and look["contractlength"]:
                for f in CONTRACT:
                    OP.set(orow, f, look[f])
            if cg not in on_club:  # not on an NHL / AHL club there: he stays where the Puck Peak roster has him
                for f in PLACE:
                    OP.set(orow, f, look[f])
        OP.set(orow, "game_id", og)
        if new_player:
            if art_ok is not None and OP.get(orow, "artid") not in art_ok:
                OP.set(orow, "hasportrait", 0)
            if audio_ok is not None and OP.get(orow, "audioid") not in audio_ok:
                OP.set(orow, "audioid", 0)
            if heads and OP.get(orow, "headid") not in heads:
                OP.set(orow, "headid", 60000)
        for tag in AI_TABLES:
            by_c, by_o = ai_rows[tag]
            if cg not in by_c:
                continue
            T = out[tag]
            if og in by_o:
                _copy(T, by_o[og], com[tag], by_c[cg])
                T.set(by_o[og], "game_id", og)
            else:
                i = _append(T, com[tag], by_c[cg])
                T.set(i, "game_id", og)
                by_o[og] = i
        if new_player:  # a new player's gear (the gear pass gives the others theirs)
            for tag in GEAR_TABLES:
                S = com[tag]
                for j in range(S.cur_rec):
                    if S.get(j, "game_id") == cg:
                        out[tag].set(_append(out[tag], S, j), "game_id", og)
        updated.add(og)
    log(f"{len(updated)} players take the community roster's ratings, potential, growth and contract "
        f"({added} new to the game)")

    # links: every community NHL / AHL player and free agent needs one
    o_links = {}
    for i in range(OC.cur_rec):
        o_links.setdefault(OC.get(i, "qFky"), OC.get(i, "qEfv"))
    used_links = {OC.get(i, "qEfv") for i in range(OC.cur_rec)}
    free_links = (n for n in range(LINK_LIMIT) if n not in used_links)

    def link_of(c_link_id):
        og = final.get(c_link.get(c_link_id))
        if og is None:
            return None
        if og not in o_links:
            n = next(free_links)
            i = _append(OC, CC, c_link_row[c_link_id])
            OC.set(i, "qEfv", n)
            OC.set(i, "qFky", og)
            o_links[og] = n
        return o_links[og]

    # the NHL and AHL clubs' rosters and lines: the community roster's
    before = {OU.get(i, "TWSX") for i in range(OU.cur_rec) if OU.get(i, "BSXd") < CLUB_SLOTS}
    _keep_rows(OU, lambda i: OU.get(i, "BSXd") >= CLUB_SLOTS)
    entries = 0  # an entry keeps its key (team * 40 + its place on the team: verify.structure)
    for j in range(CU.cur_rec):
        if CU.get(j, "BSXd") >= CLUB_SLOTS:
            continue
        lk = link_of(CU.get(j, "TWSX"))
        if lk is None:
            continue
        i = _append(OU, CU, j)
        OU.set(i, "TWSX", lk)
        entries += 1
    # an NHL / AHL player's club (bio team, stored + 1) is the one he is on: the community roster has a few
    # on their national team there (Suzuki: Canada), which HUT took as his card's team
    club, pid_of = {}, OC_pid(OC)
    for i in range(OU.cur_rec):
        t = OU.get(i, "BSXd")
        if t < CLUB_SLOTS:
            pid = pid_of.get(OU.get(i, "TWSX"))
            club[pid] = min(club.get(pid, t), t)
    for pid, t in club.items():
        if pid in o_row:
            OP.set(o_row[pid], "team", t + 1)
    # free agents: the community roster's
    _keep_rows(OQ, lambda i: False)
    for j in range(CQ.cur_rec):
        lk = link_of(CQ.get(j, "TWSX"))
        if lk is not None:
            OQ.set(_append(OQ, CQ, j), "TWSX", lk)
    # draft picks: the community roster's (none names a player)
    VO, VC = out["vaHq"], com["vaHq"]
    if VC.cur_rec > VO.max_rec:
        VO.grow(VC.max_rec)
    _keep_rows(VO, lambda i: False)
    for j in range(VC.cur_rec):
        _append(VO, VC, j)

    # Puck Peak's NHL / AHL players the community roster does not have there: off those clubs
    link_pid = {OC.get(i, "qEfv"): OC.get(i, "qFky") for i in range(OC.cur_rec)}
    now = {OU.get(i, "TWSX") for i in range(OU.cur_rec) if OU.get(i, "BSXd") < CLUB_SLOTS}
    off = 0
    for lk in before - now:
        og = link_pid.get(lk)
        r = o_row.get(og)
        if r is None or og in updated:
            continue
        if 0 < OP.get(r, "team") <= CLUB_SLOTS:
            OP.set(r, "team", 0)       # stored value - 1: no team
        if 0 < OP.get(r, "proteam") <= CLUB_SLOTS:
            OP.set(r, "proteam", 0)    # nobody's rights
        off += 1
    # NHL rights (bio proteam) are the community roster's: a player it does not carry keeps none. The
    # Puck Peak roster kept the disc's 2014 rights of players now in Europe (Hudon and De La Rose held
    # Montreal's), and Be a GM / GM Connected put such a player in that club's organisation.
    rights = 0
    for r in range(OP.cur_rec):
        if OP.get(r, "game_id") not in updated and 0 < OP.get(r, "proteam") <= CLUB_SLOTS:
            OP.set(r, "proteam", 0)
            rights += 1
    log(f"NHL and AHL: {entries} roster entries from the community roster; {off} players who are no longer "
        f"on those clubs left them; {rights} others' old NHL rights dropped")

    overalls(out, ref, log, only=updated)
    data = out.build()
    tdb.RosterFile(data=data)  # re-read: every CRC must hold
    return data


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
