"""A GM Connected league template from a player's own roster save (a commissioner's custom roster).

The league service's template (tools/gmc_template.py + tools/gmc_template32.py) comes from an offline Be a GM
league: the game's own league set-up made its GM data, staff, scouts, draft class and picks. A roster save has
none of those, so a custom template is the official one with every league team's players taken from the roster:

- each team (NHL keys 0-31, AHL clubs 32-61, Coachella Valley / Henderson = roster slots 234 / 235) gets the
  players of its roster slot, with the roster's lines, dressed players and captains when they are whole (else
  made from positions and overalls, gmc_template32.roster_from_rows);
- a player the official league has keeps his league record (contract, waivers, ids) and takes the roster's
  looks and ratings; a player it lacks (made in Edit Players, or from a club outside the league) is added;
- an NHL player's rights go to the team he is on; a league team's player the roster left off every league
  team becomes a free agent;
- an NHL team over 23 sends the rest to its farm club (more stops the GM's games, gmc_template32.add_nhl_teams);
  a team over the roster's room of 40 releases the rest;
- the GM data's salaries are counted again.

Team identities (names, logos, arenas, divisions) stay the official ones: the roster decides who plays where.
"""
import collections
import copy
import pathlib
import sys
import zlib

HERE = pathlib.Path(__file__).resolve().parent
sys.path.append(str(HERE.parent))  # tools/ in the repository; the server package ships them next to this file
import gmc_template as gt  # noqa: E402
import gmc_template32 as g32  # noqa: E402
import roster_xbox  # noqa: E402

# The roster tables' descriptions (tools/gmc_template.py reads tables by name): the exhibition tables of the
# 32-team roster pack's _mods/db/nhlng-meta.xml (python gmc_roster.py meta <nhlng-meta.xml> <out>).
META = next((p for p in (HERE / "nhlng-roster-meta.xml", HERE.parent / "data" / "nhlng-roster-meta.xml") if p.exists()),
            HERE / "nhlng-roster-meta.xml")
MAX_ROSTER_FILE = 8 * 1024 * 1024
DB_OFFSET = 0x30  # the zlib-packed roster database, after the 0x2C-byte wrapper and its 4-byte size
FARM_SLOTS = {62: g32.FARM_SLOT[g32.COACHELLA], 63: g32.FARM_SLOT[g32.HENDERSON]}
LEAGUE_TEAMS = 64
# What a player's roster entry decides about him; the rest of his record is the league's.
LOOKS = ("firstname", "lastname", "birthplace", "birthCityState", "intlCountry", "birthYear", "birthMonth",
         "birthDay", "playerArtID", "playerHeadID", "playerAudioID", "playerHasPortrait", "handedness", "height",
         "weight", "position", "jersey", "jerseyorg", "skincolor", "eyecolorcode")
RATINGS = ("attributesSkater", "attributesGoalie", "equipmentSkater", "equipmentGoalie")


class RosterError(ValueError):
    """A roster that cannot make a league (the text is shown to the player)."""


def read_roster(raw, meta=META):
    """The tables of a roster save (this build's "RosterFile" or the PS3's "PS3RosterFile", roster_xbox.py)."""
    if len(raw) > MAX_ROSTER_FILE:
        raise RosterError("the file is too big for a roster save")
    try:
        roster_xbox.check(raw)
    except SystemExit as e:  # roster_xbox is a command line tool
        raise RosterError(str(e)) from None
    try:
        db = zlib.decompressobj().decompress(raw[DB_OFFSET:])
        tables = gt.load(None, meta, db)
    except (zlib.error, SystemExit, ValueError, IndexError, KeyError) as e:
        raise RosterError(f"the roster save could not be read ({e})") from None
    missing = [t for t in ("exhibitionplayers", "exhibitionplayerbiotable", "exhibitionrostertable",
                           "exhibitionskaterai", "exhibitiongoalieai") if t not in tables]
    if missing:
        raise RosterError("the roster save has no " + ", ".join(missing))
    return tables


def slot_of(key):
    return FARM_SLOTS.get(key, key)


def overlay(tpl, E):
    """A copy of the 32-team template `tpl` with every league team's players from the roster tables `E`.
    Returns (template, summary); raises RosterError when a team cannot dress a lineup."""
    tpl = copy.deepcopy(tpl)
    X = g32.exhibition(E)
    world = lambda r: X["players"][r["playerindex"]]["playerid"] if r["playerindex"] in X["players"] else None  # noqa: E731
    rows_of = collections.defaultdict(list)
    for r in sorted(E["exhibitionrostertable"], key=lambda r: r["key"]):
        rows_of[r["team"]].append(r)
    teams = {t["teamId"]: t for t in tpl["teams"]}
    by_world = {}
    for p in tpl["players"]:
        by_world.setdefault(p["bio"]["worldPlayerID"], p)
    next_id = max(p["bio"]["playerId"] for p in tpl["players"]) + 1
    placed, members, added = set(), collections.defaultdict(list), 0
    for key in range(LEAGUE_TEAMS):
        for r in rows_of.get(slot_of(key), []):
            w = world(r)
            if w is None or w in placed:
                continue  # on two teams' rosters: the first (NHL clubs come first)
            p = by_world.get(w)
            rec = g32.player_record(X, r, p["bio"]["playerId"] if p else next_id)
            if rec is None:
                continue  # no bio or ratings
            if p is None:
                p, added, next_id = rec, added + 1, next_id + 1
                tpl["players"].append(p)
                by_world[w] = p
            else:
                p["bio"].update({k: rec["bio"][k] for k in LOOKS})
                for k in RATINGS:
                    p.pop(k, None)
                p.update({k: rec[k] for k in RATINGS if k in rec})
            b = X["bio"][w]
            p["bio"]["teamID"] = key
            p["bio"]["proTeamID"] = key if key < g32.NHL else b["proteam"] if 0 <= b["proteam"] < g32.NHL else -1
            p["bio"]["contStatus"] = max(p["bio"]["contStatus"], 0)
            placed.add(w)
            members[key].append((p, r))

    # A league team's player the roster put on no league team: a free agent when the roster released him (its
    # free agents) or has him no more; else (a junior or European club, no roster row) he stays where the
    # official league has him, as its set-up placed him (Seattle's and Vegas's prospects on their farm clubs).
    free = {X["players"][f["playerindex"]]["playerid"] for f in E.get("exhibitionfreeagents", [])
            if f["playerindex"] in X["players"]}
    released = 0
    for p in tpl["players"]:
        key, w = p["bio"]["teamID"], p["bio"]["worldPlayerID"]
        if 0 <= key < LEAGUE_TEAMS and w not in placed:
            if w in free or w not in X["bio"]:
                free_agent(p)
                released += 1
            else:
                members[key].append((p, None))

    for key in range(g32.NHL):  # 23 on an NHL roster: the rest to the farm club, the weakest first
        if len(members[key]) > g32.NHL_ROSTER:
            keep = keep_best(members[key], g32.NHL_ROSTER)
            kept = {id(p) for p, _ in keep}
            farm = teams[key].get("ahlAffiliate", -1)
            for p, r in members[key]:
                if id(p) not in kept:
                    if 0 <= farm < LEAGUE_TEAMS:
                        p["bio"]["teamID"] = farm
                        members[farm].append((p, r))
                    else:
                        free_agent(p)
            members[key] = keep

    problems = []
    for key in range(LEAGUE_TEAMS):
        if len(members[key]) > gt.ROSTER_SIZE:
            keep = keep_best(members[key], gt.ROSTER_SIZE)
            kept = {id(p) for p, _ in keep}
            for p, _ in members[key]:
                if id(p) not in kept:
                    free_agent(p)
                    released += 1
            members[key] = keep
        players = [p for p, _ in members[key]]
        goalies = sum(g32.position(p) == "G" for p in players)
        if goalies < 2 or len(players) - goalies < 18:
            name = teams[key].get("fullname", str(key)).strip("™® ").title()
            problems.append(f"{name} has {goalies} goalies and {len(players) - goalies} skaters (needs 2 and 18)")
            continue
        rows = [r for _, r in members[key] if r is not None]
        try:
            teams[key]["roster"] = g32.roster_from_rows(key, rows, players, X)
        except IndexError:  # made-up lines (the roster's were not whole) need 6 defencemen and 12 forwards
            teams[key]["roster"] = g32.roster_of(key, relabelled(players))
    if problems:
        raise RosterError("; ".join(problems))

    for g in tpl["gmdata"]:
        g["salary"] = g32.team_salary(tpl, g["teamId"])
        g["salarySpace"] = gt.GAME_SALARY_CAP - g["salary"]
    problems = g32.check(tpl)
    if problems:
        raise RosterError("the league could not be made: " + "; ".join(problems[:3]))
    return tpl, {"players": len(placed), "added": added, "released": released}


def kind(p):
    return "G" if g32.position(p) == "G" else "D" if g32.position(p) == "D" else "F"


def relabelled(players):
    """Copies of a team's players with forwards as defencemen (or the reverse) until made-up lines have 6 and 12,
    the weakest of the position with players to spare first. Only the lines see it: records keep their position."""
    out = [dict(p, bio=dict(p["bio"])) for p in players]
    for want, spare, pos in (("D", "F", 3), ("F", "D", 1)):
        need = {"D": 6, "F": 12}[want] - sum(kind(p) == want for p in out)
        extra = sorted((p for p in out if kind(p) == spare), key=g32.overall)
        for p in extra[:max(0, need)]:
            p["bio"]["position"] = pos
    return out


def keep_best(entries, n):
    """`n` of a team's (player, row) entries: three goalies at most, then the best overalls."""
    best = sorted(entries, key=lambda e: g32.overall(e[0]), reverse=True)
    goalies = [e for e in best if g32.position(e[0]) == "G"][:3]
    skaters = [e for e in best if g32.position(e[0]) != "G"]
    return goalies + skaters[:n - len(goalies)]


def free_agent(p):
    """No team and no deal, as the roster's own free agents (gmc_template.build)."""
    p["bio"].update(teamID=-1, proTeamID=-1, contStatus=0)
    for k in ("contCurrVal", "contCurrLen", "contCurr2Way", "contExVal", "contExLen", "contEx2Way"):
        p["bio"][k] = 0


def write_meta(meta_in, out):
    """The roster tables' part of the game's nhlng-meta.xml (a few KB instead of 450)."""
    import xml.etree.ElementTree as ET
    root = ET.parse(meta_in).getroot()
    keep = ET.Element(root.tag, root.attrib)
    for tb in root.iter("table"):
        if (tb.get("name") or "").startswith("exhibition"):
            t = ET.SubElement(keep, "table", {"name": tb.get("name"), "shortname": tb.get("shortname")})
            for f in tb.iter("field"):
                ET.SubElement(t, "field", {k: f.get(k) for k in ("name", "shortname", "rangelow") if f.get(k) is not None})
    ET.indent(keep)
    ET.ElementTree(keep).write(out, encoding="utf-8", xml_declaration=True)


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "meta":
        write_meta(sys.argv[2], sys.argv[3])
    else:
        raise SystemExit("python gmc_roster.py meta <_mods/db/nhlng-meta.xml> <out.xml>")
