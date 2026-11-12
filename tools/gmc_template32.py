"""GM Connected's league template with 32 NHL teams and the real 2026-27 schedule.

The template (tools/gmc_template.py) comes from an offline Be a GM league, which the game makes with 30 NHL
teams: Seattle and Vegas are not in it, Utah plays in the Pacific, and the schedule is the 2026-27 one without
Seattle's and Vegas's games. A game with the 32-team code (src/online/gmc32.h, docs/gmc-32-teams.md) runs leagues
of 32 NHL and 32 AHL teams, numbered (keys):
    0-31   NHL: the roster's slots 0-31 (Utah in Arizona's slot 22, Seattle 30, Vegas 31)
    32-63  AHL: the roster's slots 32-61 (keys 30-59 before), 62 Coachella Valley (Seattle's), 63 Henderson (Vegas's)
    64-    the All-Star teams and the other leagues' clubs (keys 60- before, 4 more)
This turns a 30-team template into that:
- every team key moves (AHL +2, the others +4);
- Seattle and Vegas join with their roster's players, lines, contracts, strategies, GM data and draft picks;
- Coachella Valley and Henderson get a farm roster of free agents (Seattle's / Vegas's rights);
- the 2026-27 divisions (Seattle and Vegas in the Pacific, Utah in the Central);
- the real 2026-27 schedule, 84 games for every team (tools/data/nhl_schedule_2026_27.json);
- the draft picks numbered for 32 teams a year (224 picks a year).

    python tools/gmc_template32.py --template out/gmc-template.json.gz --db "<game>/_mods/db/nhlng.db" \\
        --meta "<game>/_compiled/db/nhlng-meta.xml" --out out/gmc-template32.json.gz
"""
import argparse
import collections
import datetime
import gzip
import json
import pathlib

import gmc_template as gt

HERE = pathlib.Path(__file__).resolve().parent
SCHEDULE = HERE / "data" / "nhl_schedule_2026_27.json"
OLD_NHL, NHL = 30, 32
SEATTLE, VEGAS = 30, 31
COACHELLA, HENDERSON = 62, 63
FARM_OF = {SEATTLE: COACHELLA, VEGAS: HENDERSON}
PACIFIC, CENTRAL, WEST = 3, 4, 1
UTAH = 22
# NHL.com team codes -> roster slots (= NHL keys)
SLOT = {"ANA": 0, "WPG": 1, "BOS": 2, "BUF": 3, "CGY": 4, "CAR": 5, "CHI": 6, "COL": 7, "CBJ": 8, "DAL": 9,
        "DET": 10, "EDM": 11, "FLA": 12, "LAK": 13, "MIN": 14, "MTL": 15, "NSH": 16, "NJD": 17, "NYI": 18,
        "NYR": 19, "OTT": 20, "PHI": 21, "UTA": 22, "PIT": 23, "STL": 24, "SJS": 25, "TBL": 26, "TOR": 27,
        "VAN": 28, "WSH": 29, "SEA": 30, "VGK": 31}
PICKS_PER_ROUND = NHL
NHL_ROSTER = 23
FARM_SIZE = {"G": 3, "D": 8, "C": 5, "LW": 5, "RW": 5}  # Coachella Valley's / Henderson's free-agent rosters
POSITION = {0: "C", 1: "LW", 2: "RW", 3: "D", 4: "G"}
FARM_NAMES = {COACHELLA: ("COACHELLA VALLEY FIREBIRDS", "COACHELLA VALLEY", "CVF"),
              HENDERSON: ("HENDERSON SILVER KNIGHTS", "HENDERSON", "HSK")}


def key32(k):
    """A 30-team league's team key in the 32-team league."""
    if k is None or k < OLD_NHL:
        return k
    return k + 2 if k < 60 else k + 4


def remap_template(tpl):
    for t in tpl["teams"]:
        for f in ("teamId", "worldTeamID", "ahlAffiliate", "rivalTeamWorldID"):
            t[f] = key32(t[f])
        t["roster"]["teamId"] = key32(t["roster"]["teamId"])
    for p in tpl["players"]:
        b = p["bio"]
        for f in ("teamID", "proTeamID", "draftTeam"):
            b[f] = key32(b[f])
    for d in tpl["draftpicks"]:
        d["origTeamId"], d["owner"] = key32(d["origTeamId"]), key32(d["owner"])
    for r in tpl.get("rookies", []):
        r["draftTeam"] = key32(r["draftTeam"])
    for v in tpl.get("scoutvisit", []):
        v["teamid"] = key32(v["teamid"])
    for coll in ("gmdata", "staff", "strategies"):
        for r in tpl.get(coll, []):
            r["teamId"] = key32(r["teamId"])


def overall(p):
    a = p.get("attributesSkater") or p.get("attributesGoalie") or {}
    return a.get("p_overall", a.get("g_overall", 0))


def position(p):
    return POSITION.get(p["bio"]["position"], "C")


def dress(players):
    """The 20 a team dresses: 2 goalies, 6 defencemen and 12 forwards, the best of each (a position short is
    filled by the best of the rest)."""
    by = collections.defaultdict(list)
    for p in sorted(players, key=overall, reverse=True):
        by["G" if position(p) == "G" else "D" if position(p) == "D" else "F"].append(p)
    out = by["G"][:2] + by["D"][:6] + by["F"][:12]
    rest = [p for p in sorted(players, key=overall, reverse=True) if p not in out and position(p) != "G"]
    return out + rest[:20 - len(out)]


def roster_of(team_key, players, lines=None, dressed=None):
    """A team's roster record: `players` (player records) all on it, `dressed` (or dress()) dressed; `lines`
    {slot name: playerId} or a lineup made from the dressed players' positions and overalls."""
    ROSTER = gt.ROSTER_SIZE
    goalies = sorted((p for p in players if position(p) == "G"), key=overall, reverse=True)
    skaters = sorted((p for p in players if position(p) != "G"), key=overall, reverse=True)
    order = goalies + skaters
    dressed_players = dressed if dressed is not None else dress(players)
    ids = {p["bio"]["playerId"] for p in dressed_players}
    pad = lambda vals, fill=0: vals + [fill] * (ROSTER - len(vals))  # noqa: E731
    roster = {"numPlayers": len(order), "teamId": team_key,
              "playerID": pad([p["bio"]["playerId"] for p in order], -1),
              "rosterStatus": pad([1 if p["bio"]["playerId"] in ids else 0 for p in order]),
              "jerseys": pad([p["bio"]["jersey"] for p in order]),
              "playerStyles": pad([(p.get("attributesSkater") or {}).get("p_style",
                                   (p.get("attributesGoalie") or {}).get("g_style", 0)) for p in order]),
              "isCaptain": pad([0] * len(order)), "isAssistant": pad([0] * len(order))}
    if lines is None:
        lines = lineup(dressed_players)
    for slot in gt.LINE_SLOTS:
        roster[slot] = lines.get(slot, -1)
    return roster


def lineup(dressed):
    """Line slots for 18 skaters + 2 goalies: four lines and three pairs without a player twice (a centre
    short is played by another forward), the special teams and shootout from them."""
    pid = lambda p: p["bio"]["playerId"]  # noqa: E731
    best = sorted(dressed, key=overall, reverse=True)
    goalies = [p for p in best if position(p) == "G"]
    defence = [p for p in best if position(p) == "D"]
    forwards = [p for p in best if position(p) not in ("G", "D")]
    left = list(forwards)

    def pick(pos):
        for p in left:
            if position(p) == pos:
                left.remove(p)
                return p
        return left.pop(0)
    centres = [pick("C") for _ in range(4)]
    wings_l = [pick("LW") for _ in range(4)]
    wings_r = [pick("RW") for _ in range(4)]
    out = {"g1": pid(goalies[0]), "g2": pid(goalies[1])}
    for n in range(4):
        out[f"l{n + 1}c"], out[f"l{n + 1}lw"], out[f"l{n + 1}rw"] = pid(centres[n]), pid(wings_l[n]), pid(wings_r[n])
    for n in range(3):
        out[f"l{n + 1}ld"], out[f"l{n + 1}rd"] = pid(defence[2 * n]), pid(defence[2 * n + 1])
    c, lw, rw, d = ([pid(p) for p in x] for x in (centres, wings_l, wings_r, defence))
    for n, u in enumerate(("pp1", "pp2")):
        out[f"{u}c"], out[f"{u}lw"], out[f"{u}rw"], out[f"{u}ld"], out[f"{u}rd"] = c[n], lw[n], rw[n], d[2 * n], d[2 * n + 1]
    for n, u in enumerate(("pp4_1", "pp4_2")):
        out[f"{u}c"], out[f"{u}lw"], out[f"{u}ld"], out[f"{u}rd"] = c[n], lw[n], d[2 * n], d[2 * n + 1]
    for n, u in enumerate(("pk3_1", "pk3_2")):
        out[f"{u}c"], out[f"{u}ld"], out[f"{u}rd"] = c[n + 1], d[2 * n], d[2 * n + 1]
    for n, u in enumerate(("pk4_1", "pk4_2")):
        out[f"{u}c"], out[f"{u}lw"], out[f"{u}ld"], out[f"{u}rd"] = c[n + 1], rw[n + 1], d[2 * n], d[2 * n + 1]
    for n, u in enumerate(("ot_1", "ot_2", "ot_3")):
        out[f"{u}c"], out[f"{u}lw"], out[f"{u}ld"], out[f"{u}rd"] = c[n], lw[n], d[2 * n], d[2 * n + 1]
    for n, p in enumerate((c[0], lw[0], rw[0], c[1], lw[1])):
        out[f"s{n + 1}"] = p
    out["x1"], out["x2"] = c[0], lw[0]
    return out


REGULAR = [f"l{n}{s}" for n in range(1, 5) for s in ("c", "lw", "rw")] + \
    [f"l{n}{s}" for n in range(1, 4) for s in ("ld", "rd")] + ["g1", "g2"]


def lines_ok(lines, dressed, positions):
    """Lines a GM's game takes: 20 dressed (2 goalies), every slot one of them, the four lines, three pairs and
    two goalies 20 different players, the goalies in goal."""
    if len(dressed) != 20 or sum(positions.get(i) == "G" for i in dressed) != 2:
        return False
    if any(lines.get(s, -1) not in dressed for s in gt.LINE_SLOTS):
        return False
    regular = [lines[s] for s in REGULAR]
    return len(set(regular)) == 20 and positions[lines["g1"]] == positions[lines["g2"]] == "G"


def add_nhl_teams(tpl, E):
    """Seattle and Vegas from the roster database's exhibition tables (E): their teams, players and lines."""
    players_tab = {p["index"]: p for p in E["exhibitionplayers"]}
    bio = {b["game_id"]: b for b in E["exhibitionplayerbiotable"]}
    skaters = {a["game_id"]: a for a in E["exhibitionskaterai"]}
    goalies = {a["game_id"]: a for a in E["exhibitiongoalieai"]}
    sgear = {a["game_id"]: a for a in E["exhibitionskaterequipment"]}
    ggear = {a["game_id"]: a for a in E["exhibitiongoalieequipment"]}
    teams = {t["index"]: t for t in E["exhibitionteams"]}
    strategies = {s["index"]: s for s in E["exhibitionteamstrategies"]}
    next_id = max(p["bio"]["playerId"] for p in tpl["players"]) + 1
    for slot in (SEATTLE, VEGAS):
        rows = sorted((r for r in E["exhibitionrostertable"] if r["team"] == slot), key=lambda r: r["key"])
        new_id, players = {}, []
        all_new = players
        for r in rows:
            p = players_tab[r["playerindex"]]
            b = bio.get(p["playerid"])
            if b is None:
                continue
            rec = {"bio": gt.bio_of(b, next_id, None)}
            # under contract (the roster's Seattle / Vegas players are unsigned, -1: the league's first day
            # took them all off the team and called the farm club up in their place)
            rec["bio"].update(teamID=slot, proTeamID=slot, contStatus=max(rec["bio"]["contStatus"], 0),
                              draftTeam=b["draftteam"] if 0 <= b["draftteam"] < 62 else -1)
            if (b["position"] == gt.GOALIE_POSITION or p["table"] == gt.GOALIE) and p["playerid"] in goalies:
                rec["attributesGoalie"] = gt.goalie_of(goalies[p["playerid"]])
                rec["equipmentGoalie"] = {k: ggear.get(p["playerid"], {}).get(k, 0) for k in gt.GOALIE_GEAR}
            elif p["playerid"] in skaters:
                rec["attributesSkater"] = gt.skater_of(skaters[p["playerid"]])
                rec["equipmentSkater"] = {k: sgear.get(p["playerid"], {}).get(k, 0) for k in gt.SKATER_GEAR}
            else:
                continue
            new_id[r["playerindex"]] = next_id
            next_id += 1
            players.append(rec)
        # an NHL roster holds 23 (more and the game's roster check stops the GM's games): the rest play for the
        # farm club (Seattle's 25 on the roster: 2 to Coachella Valley)
        if len(players) > NHL_ROSTER:
            keep_g = sorted((p for p in players if position(p) == "G"), key=overall, reverse=True)[:3]
            rest = sorted((p for p in players if position(p) != "G"), key=overall, reverse=True)
            keep = keep_g + rest[:NHL_ROSTER - len(keep_g)]
            for p in players:
                if p not in keep:
                    p["bio"]["teamID"] = FARM_OF[slot]
            players = [p for p in players if p in keep]
            tpl["players"] += [p for p in all_new if p not in players]
        tpl["players"] += players
        # the roster's own lines (rows mark their slot with 1), else made up
        lines = {s: next((new_id[r["playerindex"]] for r in rows if r.get(s) and r["playerindex"] in new_id), -1)
                 for s in gt.LINE_SLOTS}
        dressed_ids = {new_id[r["playerindex"]] for r in rows if r["rosterstatus"] == 1 and r["playerindex"] in new_id}
        kept = {p["bio"]["playerId"] for p in players}
        own = dressed_ids <= kept and lines_ok(lines, dressed_ids, {p["bio"]["playerId"]: position(p) for p in players})
        # the roster's own lines when they are whole, else made from the players' positions
        roster = roster_of(slot, players, lines if own else None,
                           [p for p in players if p["bio"]["playerId"] in dressed_ids] if own else None)
        for r in rows:  # captains
            if r["playerindex"] in new_id and new_id[r["playerindex"]] in kept and r["captain"] in (1, 2):
                k = roster["playerID"].index(new_id[r["playerindex"]])
                roster["isCaptain" if r["captain"] == 1 else "isAssistant"][k] = 1
        team = gt.team_of(teams[slot], roster)
        name = teams[slot]["fullname"]
        team.update(teamId=slot, worldTeamID=slot, fullname=name.upper(), cityname=teams[slot]["shortname"].upper(),
                    league=0, leagueGroup=0, conferenceGroup=WEST, divisionGroup=PACIFIC,
                    ahlAffiliate=FARM_OF[slot], rivalTeamWorldID=VEGAS if slot == SEATTLE else SEATTLE)
        tpl["teams"].append(team)
        st = strategies.get(slot) or strategies[0]
        tpl["strategies"].append(dict({k: v for k, v in st.items() if k != "index"}, teamId=slot))


def add_farm_teams(tpl):
    """Coachella Valley and Henderson: an AHL club's record with their names, and free agents on Seattle's /
    Vegas's rights (two-way deals like the other farm clubs' players)."""
    base = next(t for t in tpl["teams"] if t["teamId"] == key32(30 + 14))  # an AHL club (Ontario's place)
    farm_contract = collections.Counter()
    for p in tpl["players"]:
        b = p["bio"]
        if 32 <= b["teamID"] < 62 and 0 <= b["proTeamID"] < NHL and b["contCurr2Way"]:
            farm_contract[(b["contCurrVal"], b["contCurrLen"], b["contStatus"])] += 1
    val, length, status = farm_contract.most_common(1)[0][0] if farm_contract else (150, 1, 0)
    free = sorted((p for p in tpl["players"] if p["bio"]["teamID"] == -1 and p["bio"]["proTeamID"] == -1
                   and overall(p) > 0), key=overall, reverse=True)
    free = free[20:]  # the best free agents stay free (for the GMs)
    used = set()
    for farm, parent in ((COACHELLA, SEATTLE), (HENDERSON, VEGAS)):
        team_players = [p for p in tpl["players"] if p["bio"]["teamID"] == farm]  # sent down from the NHL roster
        for pos, n in FARM_SIZE.items():
            pick = [p for p in free if position(p) == pos and id(p) not in used][:n]
            for p in pick:
                used.add(id(p))
                p["bio"].update(teamID=farm, proTeamID=parent, contCurrVal=val, contCurrLen=length, contCurr2Way=1,
                                contStatus=status)
            team_players += pick
        team = json.loads(json.dumps(base))
        full, city, abbr = FARM_NAMES[farm]
        # no Coachella Valley / Henderson art in the game: the parent club's logo and colours, not another club's
        parent_team = next(t for t in tpl["teams"] if t["teamId"] == parent)
        team.update({k: parent_team[k] for k in ("artID", "priClrR", "priClrG", "priClrB", "secClrR", "secClrG",
                                                 "secClrB")})
        team.update(teamId=farm, worldTeamID=farm, fullname=full, cityname=city, artabbr=abbr, ahlAffiliate=-1,
                    rivalTeamWorldID=-1, roster=roster_of(farm, team_players))
        tpl["teams"].append(team)


def team_salary(tpl, key):
    return sum(p["bio"]["contCurrVal"] for p in tpl["players"] if p["bio"]["teamID"] == key) * gt.MONEY_UNIT


def add_team_records(tpl):
    """GM data, staff and draft picks for Seattle and Vegas; every pick numbered for 32 teams a year."""
    by_team = {g["teamId"]: g for g in tpl["gmdata"]}
    staff = {s["teamId"]: s for s in tpl["staff"]}
    for slot in (SEATTLE, VEGAS):
        g = dict(by_team[UTAH], teamId=slot)
        g["salary"] = team_salary(tpl, slot)
        g["salarySpace"] = gt.GAME_SALARY_CAP - g["salary"]
        tpl["gmdata"].append(g)
        tpl["staff"].append(dict(staff[UTAH], teamId=slot))
    years = sorted({d["year"] for d in tpl["draftpicks"]})
    for year in years:
        for rnd in range(1, 8):
            for slot in (SEATTLE, VEGAS):
                tpl["draftpicks"].append({"competitionId": 0, "consoleKey": 0, "playerIndex": -1, "origTeamId": slot,
                                          "year": year, "round": rnd, "pickOverAll": 0, "owner": slot})
    for d in tpl["draftpicks"]:  # (year mod 6) x 224 + pick number, as the 32-team game numbers a new year's picks
        d["pickOverAll"] = (d["round"] - 1) * PICKS_PER_ROUND + d["origTeamId"]
        d["consoleKey"] = (d["year"] % 6) * 7 * PICKS_PER_ROUND + d["pickOverAll"]
    tpl["gmdata"].sort(key=lambda g: g["teamId"])
    tpl["staff"].sort(key=lambda s: s["teamId"])
    tpl["strategies"].sort(key=lambda s: s["teamId"])
    tpl["teams"].sort(key=lambda t: t["teamId"])


def divisions(tpl):
    for t in tpl["teams"]:
        if t["teamId"] == UTAH:
            t["divisionGroup"] = CENTRAL


def schedule(path=SCHEDULE):
    """The real 2026-27 regular season: [{league, homeTeamId, awayTeamId, month (0-11), day (0-30), round}]."""
    out = []
    for date, home, away in json.loads(pathlib.Path(path).read_text(encoding="utf-8"))["games"]:
        d = datetime.date.fromisoformat(date)
        out.append({"league": 0, "homeTeamId": SLOT[home], "awayTeamId": SLOT[away], "month": d.month - 1,
                    "day": d.day - 1, "round": 0})
    return out


def convert(tpl, E, sched=SCHEDULE):
    if tpl.get("nhlTeams") == NHL:
        raise SystemExit("this template has 32 NHL teams already")
    remap_template(tpl)
    add_nhl_teams(tpl, E)
    add_farm_teams(tpl)
    add_team_records(tpl)
    divisions(tpl)
    tpl["schedule"] = schedule(sched)
    tpl["nhlTeams"] = NHL
    return tpl


def check(tpl):
    """Problems of a 32-team template (texts; empty when right)."""
    problems = []
    keys = sorted(t["teamId"] for t in tpl["teams"])
    if keys != list(range(64)):
        problems.append(f"teams are not keys 0-63: {keys}")
    games = collections.Counter()
    for g in tpl["schedule"]:
        games[g["homeTeamId"]] += 1
        games[g["awayTeamId"]] += 1
    if set(games) != set(range(NHL)) or set(games.values()) != {84}:
        problems.append(f"the schedule is not 84 games for 32 teams: {dict(games)}")
    on = collections.Counter(p["bio"]["teamID"] for p in tpl["players"])
    for t in tpl["teams"]:
        r = t["roster"]
        ids = [i for i in r["playerID"] if i >= 0]
        if len(ids) != r["numPlayers"] or on[t["teamId"]] != len(ids):
            problems.append(f"team {t['teamId']}: roster {len(ids)} / {r['numPlayers']}, players on it {on[t['teamId']]}")
        if sum(r["rosterStatus"]) != 20:
            problems.append(f"team {t['teamId']}: {sum(r['rosterStatus'])} dressed")
        if any(r[s] < 0 for s in ("g1", "g2", "l1c", "l1lw", "l1rw", "l1ld", "l1rd")):
            problems.append(f"team {t['teamId']}: empty first line")
    for coll in ("gmdata", "staff", "strategies"):
        if sorted(r["teamId"] for r in tpl[coll]) != list(range(NHL)):
            problems.append(f"{coll} is not 32 NHL teams")
    pk = collections.Counter(d["consoleKey"] for d in tpl["draftpicks"])
    if any(n > 1 for n in pk.values()) or len(tpl["draftpicks"]) > NHL * 42:
        problems.append("draft picks: keys doubled or too many")
    ids = collections.Counter(p["bio"]["playerId"] for p in tpl["players"])
    if any(n > 1 for n in ids.values()):
        problems.append("player ids doubled")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--template", required=True, help="a 30-team template (tools/gmc_template.py)")
    ap.add_argument("--db", required=True, help="the roster database (<game>/_mods/db/nhlng.db)")
    ap.add_argument("--meta", required=True, help="<game>/_compiled/db/nhlng-meta.xml")
    ap.add_argument("--schedule", default=str(SCHEDULE))
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    opener = gzip.open if args.template.endswith(".gz") else open
    with opener(args.template, "rt", encoding="utf-8") as f:
        tpl = json.load(f)
    tpl = convert(tpl, gt.load(args.db, args.meta), args.schedule)
    problems = check(tpl)
    if problems:
        raise SystemExit("the 32-team template is not right:\n  " + "\n  ".join(problems))
    text = json.dumps(tpl, ensure_ascii=False, separators=(",", ":"))
    if args.out.endswith(".gz"):
        with gzip.open(args.out, "wt", encoding="utf-8") as f:
            f.write(text)
    else:
        pathlib.Path(args.out).write_text(text, encoding="utf-8")
    print(f"{len(tpl['teams'])} teams, {len(tpl['players'])} players, {len(tpl['schedule'])} games -> {args.out}")


if __name__ == "__main__":
    main()
