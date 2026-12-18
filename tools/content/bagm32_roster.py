"""Offline Season, Be a GM and Be a Pro with 32 NHL teams: the roster side (documentation/game/bagm-32-teams.md).

The game's offline leagues are made from the roster in db/nhlng.db (tools/content/roster_default.py). For 32 NHL
teams (the game side is online/client/gm-connected/gmc32.cpp with the offline stages of tools/codegen/gmc32_sites.py) the roster
needs, as the Puck Peak Legacy Updater's PS3 game patch does (legacy_roster/gamepatch.py, MIT):

- nhlschedule (ihmS) and favoriteteamschedule (Iwiq): the real 2026-27 calendar of all 32 teams, 84 games each
  (1,344 rows; the game gives them a room of 1,345 with the 32-team code, stage S);
- nhlfutureschedule (byED): every later season's calendar, the same games a week later (FUTURE_DAYS: the
  game's new year comes on 11 September and the preseason must start after it);
- Utah in the Central, Seattle and Vegas in the Pacific;
- Seattle's and Vegas's players under contract and with their team's rights (the roster had them unsigned:
  a league's first day took them all off their teams). Vegas is 32 as a right (team + 1): the bio's proteam
  gets six bits, here and in db/nhlng-meta.xml;
- Seattle's and Vegas's farm clubs, Coachella Valley (slot 234) and Henderson (235): in the AHL's Pacific,
  switched on, the parent club's look, about 21 players each (free agents, then the deepest AHL clubs'
  spare players), under the parent's rights on two-way deals;
- the AHL's clubs in their 2026-27 divisions and the AHL's real 2026-27 calendar of 32 clubs (ahlschedule,
  AJKN, teams by farm place: slot - 32, Coachella Valley 30, Henderson 31);
- in db/nhlng-meta.xml: the proteam's six bits and the calendar tables' room. The league tables stay as they
  are: saved leagues are read with them. Vegas's human-team bit, which a league's 31-bit state cannot hold, is
  rebuilt by the game (offline/franchise/bagm32.cpp).

The All-Star game is left out (no team-against-itself row): its teams would come from Seattle's and
Vegas's slots.

    python tools/content/bagm32_roster.py --game "<...>/game" --puckpeak <puckpeak-nhl-legacy-rosters repo>

reads and writes <game>/_mods/db/nhlng.db and nhlng-meta.xml (run tools/content/gmc32_db.py first: it widens the
league tables). Running it again on its own output changes nothing.
"""
import argparse
import collections
import datetime
import pathlib
import re
import sys

NHL = 32
SEATTLE, VEGAS = 30, 31
FARM = {SEATTLE: 234, VEGAS: 235}                    # Coachella Valley, Henderson
FARM_SLOTS = tuple(range(32, 62)) + (234, 235)       # farm place = index (the game's farm list, stage L)
PER_TEAM = 84
CALENDAR_ROOM = 32 * PER_TEAM // 2 + 1               # the room the game's 32-team code gives (stage S)
FUTURE_DAYS = 7
TEAMS_2026 = {22: (4, 1), SEATTLE: (3, 1), VEGAS: (3, 1)}   # slot: (division group, conference group)
FARM_LOOK = {234: ("Coachella Valley Firebirds", "Coachella Valley", "CV"),
             235: ("Henderson Silver Knights", "Henderson", "HSK")}
AHL_PACIFIC = {"jjMx": 1, "lBIi": 7, "uTwO": 8, "KMGC": 13}   # league, league group, conference, division
FARM_WANT = {"G": 2, "D": 7, "F": 11}                # a farm club's players by kind
KEEP_AT_LEAST = 22                                    # an AHL club gives none of its players below this
RIGHTS_BITS = 6
SCHEDULE_ROW = ("XpWK", "fdgg", "iwsK", "pLKJ", "qEfv", "qkhY", "rOMv")   # round status day month index home away
# the team's look a farm club takes from its parent (the game has no Coachella Valley / Henderson art)
LOOK_FIELDS = ("rnOl", "aDub", "XZtS", "QmTT", "Nzao", "ylSM", "RPbr", "AmXZ", "jeqM", "QWUE", "dfLX", "mHCi",
               "FvEq", "sgrR", "ucaK", "ztft", "wzfn", "tjNg", "spwD", "pZUY", "RUmN", "iHzu", "UUTA")
# Only the roster's own table changes: a league table's layout is how existing Season / Be a GM saves are read (their
# leaguestates.value stays 31 bits; Vegas's human-team bit is rebuilt in offline/franchise/bagm32.cpp)
META_BITS = {("exhibitionplayerbiotable", "proteam"): (0, 32)}
# extra rows on top of the game's own 1,231 (Puck Peak's META_ROWS): the room stage S gives
META_ROWS = {"nhlschedule": CALENDAR_ROOM - 1231, "nhlfutureschedule": CALENDAR_ROOM - 1231}


def kind(P, prow):
    pos = P.get(prow, "aljv")
    return "G" if pos == 4 else "D" if pos == 3 else "F"


def calendar_rows(games, codes):
    """[(date, home slot, away slot)] of the 2026-27 calendar, 84 games for every one of the 32 teams, by date."""
    from legacy_roster import schedule
    rows = [g for g in schedule.rows_for(games, schedule.ALL_PATCH) if g[1] != g[2]]   # no All-Star row
    count = collections.Counter(t for _d, h, a in rows for t in (h, a))
    if sorted(count) != list(range(NHL)) or set(count.values()) != {PER_TEAM}:
        raise SystemExit(f"the calendar is not {PER_TEAM} games for each of 32 teams: {dict(count)}")
    return rows


def write_rows(T, rows):
    """`rows` [(month, day, home, away)] (from 0) into calendar table T, numbered in order."""
    if T.max_rec < len(rows):
        T.grow(max(len(rows), CALENDAR_ROOM if T.max_rec < CALENDAR_ROOM else T.max_rec))
    for i in range(T.cur_rec):
        for f in T.fields:
            T.set(i, f, 0)
    T.cur_rec = 0
    for i, (month, day, home, away) in enumerate(rows):
        T.add_record({"XpWK": 0, "fdgg": 0, "iwsK": day, "pLKJ": month, "qEfv": i, "qkhY": home, "rOMv": away})


def dated(rows, later=0):
    out = []
    for date, home, away in rows:
        d = datetime.date.fromisoformat(date) + datetime.timedelta(days=later)
        out.append((d.month - 1, d.day - 1, home, away))
    return out


def fit_calendars(f, games):
    rows = calendar_rows(games, None)
    for tag in ("ihmS", "Iwiq"):
        write_rows(f[tag], dated(rows))
    write_rows(f["byED"], dated(rows, FUTURE_DAYS))
    return len(rows)


def fit_divisions(T):
    for slot, (division, conference) in TEAMS_2026.items():
        T.set(slot, "KMGC", division)
        T.set(slot, "uTwO", conference)


def fit_farm_league(R, pack):
    """The AHL's 2026-27 divisions and calendar, Coachella Valley and Henderson in it."""
    from legacy_roster import gamepatch
    T, A = R.T, R.f["AJKN"]
    for division, conference, _name, slots in gamepatch.FARM_DIVISIONS:
        for slot in slots:
            if slot < 62:
                T.set(slot, "uTwO", conference)
                T.set(slot, "KMGC", division)
    for nhl, farm in FARM.items():
        T.set(nhl, "TxsC", 0)                        # the roster names no farm club: the game's list gives it
        full, short, abbr = FARM_LOOK[farm]
        T.set(farm, "JkmY", full)
        T.set(farm, "ITNQ", short)
        T.set(farm, "nnsx", abbr)
        T.set(farm, "NYKk", 1)
        T.set(farm, "BERR", 0)                       # a club, not a created team
        for field, value in AHL_PACIFIC.items():
            T.set(farm, field, value)
        for field in LOOK_FIELDS:
            T.set(farm, field, T.get(nhl, field))
        T.set(farm, "LSre", farm)                    # its own rival, not its parent
    place = {slot: i for i, slot in enumerate(FARM_SLOTS)}
    games = sorted(pack["ahl_schedule"], key=lambda g: g[0])
    if any(h not in place or a not in place for _d, h, a in games):
        raise SystemExit("the AHL calendar names a club outside the farm league")
    count = collections.Counter(t for _d, h, a in games for t in (h, a))
    if len(count) != 32:
        raise SystemExit(f"the AHL calendar has {len(count)} clubs, not 32")
    if A.max_rec < len(games):
        A.grow(len(games))
    for i in range(A.cur_rec):
        for fld in A.fields:
            A.set(i, fld, 0)
    A.cur_rec = 0
    for i, (date, home, away) in enumerate(games):
        d = datetime.date.fromisoformat(date)
        A.add_record({"XpWK": 0, "fdgg": 0, "iwsK": d.day - 1, "pLKJ": d.month - 1, "qEfv": i,
                      "qkhY": place[home], "rOMv": place[away]})
    return len(games)


def overall(f):
    """{game id: overall} from the skater and goalie AI tables."""
    out = {}
    for tag in ("yvSd", "yuHm"):
        T = f[tag]
        for i in range(T.cur_rec):
            out[T.get(i, "zIBw")] = T.get(i, "FUWe")
    return out


def sign(P, prow, nhl, two_way, dollars):
    """Under contract with NHL team `nhl`'s rights."""
    P.set(prow, "WBbd", nhl + 1)
    P.set(prow, "QwoG", 1)                           # stored as status + 1: 0 under contract
    if not P.get(prow, "GDhI"):
        P.set(prow, "GDhI", 1)
    if not P.get(prow, "dhKk"):
        P.set(prow, "dhKk", dollars)
    if two_way:
        P.set(prow, "DVoL", 1)


def fit_players(R, log):
    """Seattle's and Vegas's players signed with their rights; their farm clubs filled."""
    from legacy_roster import layout as L
    f, P, U, T = R.f, R.P, R.U, R.T
    if P.field("WBbd").bits < RIGHTS_BITS:
        P.widen("WBbd", RIGHTS_BITS)
    for nhl in FARM:
        for _e, prow, *_ in R.team_roster(nhl):
            if prow is not None:
                sign(P, prow, nhl, False, 0)
    farm_dollars = sorted(P.get(p, "dhKk") for s in range(32, 62) for _e, p, *_ in R.team_roster(s)
                          if p is not None and P.get(p, "DVoL") and P.get(p, "dhKk"))
    dollars = farm_dollars[len(farm_dollars) // 4] if farm_dollars else 1
    ovr = overall(f)
    q = lambda prow: ovr.get(P.get(prow, "zIBw"), 0)
    # free agents
    fa_links = [R.Q.get(i, "TWSX") for i in range(R.Q.cur_rec)]
    pool = {k: [] for k in FARM_WANT}
    for link in fa_links:
        prow = R.p_by_id.get(R.link_to_pid.get(link))
        if prow is not None:
            pool[kind(P, prow)].append(("fa", link, prow))
    # the deepest AHL clubs' spare players (those who hold no NHL rights, then the weakest)
    for slot in range(32, 62):
        ents = [(e, p) for e, p, *_ in R.team_roster(slot) if p is not None]
        spare = len(ents) - KEEP_AT_LEAST
        if spare <= 0:
            continue
        ents.sort(key=lambda ep: (P.get(ep[1], "WBbd") != 0, q(ep[1])))
        for e, prow in ents[:spare]:
            pool[kind(P, prow)].append(("club", e, prow))
    for k in pool:
        pool[k].sort(key=lambda x: (x[0] == "fa", -q(x[2])))   # the clubs' spare players before free agents
    need = U.cur_rec + sum(FARM_WANT.values()) * len(FARM)
    if U.max_rec < need:                             # room for the farm clubs' new roster entries
        U.grow(need)
    used_fa = set()
    taken = collections.Counter()
    for nhl, farm in FARM.items():
        if R.team_roster(farm):
            continue                                 # filled already (a second run)
        dealt = 0
        for k, n in FARM_WANT.items():
            for _ in range(n):
                if not pool[k]:
                    break
                how, ref, prow = pool[k].pop(0)
                if how == "fa":
                    e = U.add_record()
                    for fld in U.fields:
                        U.set(e, fld, 0)
                    U.set(e, "TWSX", ref)
                    U.set(e, "tRVs", P.get(prow, "tRVs"))
                    U.set(e, "sFgQ", 0)
                    used_fa.add(ref)
                else:
                    e = ref
                    taken[U.get(e, "BSXd")] += 1
                    for fld in U.fields:
                        if fld not in ("TWSX", "tRVs", "sFgQ"):
                            U.set(e, fld, 0)
                U.set(e, "BSXd", farm)
                P.set(prow, "BSXd", farm + 1)
                sign(P, prow, nhl, True, dollars)
                dealt += 1
        log(f"{T.get(farm, 'JkmY')}: {dealt} players")
    if used_fa:
        keep = [R.Q.record_bytes(i) for i in range(R.Q.cur_rec) if R.Q.get(i, "TWSX") not in used_fa]
        R.Q.records[:] = b"".join(keep) + bytes(len(R.Q.records) - sum(map(len, keep)))
        R.Q.cur_rec = len(keep)
    if taken:
        log("from AHL clubs: " + ", ".join(f"{T.get(s, 'nnsx')} {n}" for s, n in sorted(taken.items())))
    lines(R, L)


def lines(R, L):
    """Coachella Valley's and Henderson's line places, as a full team's (the NHL's Anaheim) by rank."""
    U, P = R.U, R.P
    flags = [k for k in U.fields if k not in ("BSXd", "TWSX", "XWot", "tRVs", "sFgQ", "jZSh", "lcCm")]
    ovr = overall(R.f)
    R.reindex()

    def cls(e):
        prow = R.p_by_id.get(R.link_to_pid.get(U.get(e, "TWSX")))
        pos = P.get(prow, "aljv") if prow is not None else 0
        return {4: "G", 3: "D", 0: "C"}.get(pos, "W"), ovr.get(P.get(prow, "zIBw"), 0) if prow is not None else 0

    template = [e for e, *_ in R.team_roster(0)]
    sets = collections.defaultdict(list)
    for e in template:
        held = [k for k in flags if U.get(e, k)]
        if held:
            sets[cls(e)[0]].append((len(held), held, U.get(e, "lcCm")))
    for c in sets:
        sets[c].sort(key=lambda s: -s[0])
    for farm in FARM.values():
        ents = [e for e, *_ in R.team_roster(farm)]
        pools = {c: sorted((e for e in ents if cls(e)[0] == c), key=lambda e: -cls(e)[1]) for c in "GDCW"}
        stand_in = {"G": "G", "D": "DWC", "C": "CWD", "W": "WCD"}
        for c in "GDCW":
            for _n, held, letter in sets[c]:
                pool = next((pools[k] for k in stand_in[c] if pools[k]), None)
                if not pool:
                    continue
                e = pool.pop(0)
                for k in held:
                    U.set(e, k, 1)
                U.set(e, "jZSh", 1)
                U.set(e, "lcCm", letter)
        renumber(U, farm, L)


def renumber(U, team, L):
    ents = [i for i in range(U.cur_rec) if U.get(i, "BSXd") == team]
    if len(ents) > L.MAX_PER_TEAM:
        raise SystemExit(f"team {team} has {len(ents)} players")
    for k, i in enumerate(ents):
        U.set(i, "XWot", team * L.MAX_PER_TEAM + k)


def fit_meta(text):
    """db/nhlng-meta.xml: META_BITS fields' range and bits, META_ROWS tables' room."""
    for (table, field), (low, high) in META_BITS.items():
        m = re.search(rf'<table name="{table}"[^>]*>.*?</table>', text, re.S)
        fm = re.search(rf'<field name="{field}" [^>]*/>', m.group(0))
        tag = fm.group(0)
        old_low = int(re.search(r'rangelow="(-?\d+)"', tag).group(1))
        new = re.sub(r'rangehigh="-?\d+"', f'rangehigh="{high}"', tag)
        new = re.sub(r'depth="\d+"', f'depth="{max(1, (high - old_low).bit_length())}"', new)
        start = m.start() + fm.start()
        text = text[:start] + new + text[start + len(tag):]
    for table, rows in META_ROWS.items():
        m = re.search(rf'<table name="{table}"[^>]*>', text)
        tag = m.group(0)
        new = re.sub(r'maxinsert="\d+"', f'maxinsert="{rows}"', tag) if "maxinsert=" in tag else tag
        text = text[:m.start()] + new + text[m.end():]
    return text


def fit_league_states(tdb, data, meta):
    """nhlng.db's league tables as wide as `meta` says (tools/content/gmc32_db.py fit_db)."""
    import gmc32_db
    return gmc32_db.fit_db(tdb, data, meta.encode("utf-8"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, help="the game folder (holds _mods/db)")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo (its tables, data pack)")
    args = ap.parse_args()
    sys.path.insert(0, args.puckpeak)
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    from legacy_roster import datasource, tdb
    from legacy_roster.roster import Roster

    db_path = pathlib.Path(args.game) / "_mods" / "db" / "nhlng.db"
    meta_path = db_path.with_name("nhlng-meta.xml")
    pack = datasource.load_pack(None, True)
    f = tdb.RosterFile.__new__(tdb.RosterFile)
    f._parse_db(db_path.read_bytes())
    R = Roster(f)
    print(f"NHL calendar: {fit_calendars(f, pack['schedule'])} games, the next seasons' {FUTURE_DAYS} days later")
    fit_divisions(R.T)
    print(f"AHL calendar: {fit_farm_league(R, pack)} games")
    fit_players(R, print)
    meta = fit_meta(meta_path.read_bytes().decode("utf-8"))
    out = fit_league_states(tdb, f.build_db(), meta)
    check = tdb.RosterFile.__new__(tdb.RosterFile)
    check._parse_db(out)
    marker = db_path.with_name("teams32.txt")      # the game reads it: offline leagues get 32 teams
    for path, data in ((db_path, out), (meta_path, meta.encode("utf-8")),
                       (marker, b"32 NHL teams: tools/content/bagm32_roster.py\n")):
        path.unlink(missing_ok=True)                 # a hard link into another game folder stays as it was
        path.write_bytes(data)
        print(f"wrote {path} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
