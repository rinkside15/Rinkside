"""GM Connected's league template, from the roster the game ships (the 2026-27 roster pack).

A new GM Connected league is a copy of the server's template (the game asks for
competition/add?usetemplate=1 and then downloads every team and player). EA's template is
gone; this builds one from the roster database every player has (<game>/_mods/db/nhlng.db,
tools/roster_default.py), so a league's players are the ones the game itself plays with:

    python tools/gmc_template.py --db "<game>/_mods/db/nhlng.db" --meta "<game>/_compiled/db/nhlng-meta.xml" \\
        --out out/gmc-template.json

The JSON field names are the game's own (its GM Connected serializers, read from the code:
LeaguePlayerInfoReader / LeagueTeamInfoReader); the values are the roster's, decoded with the
database description (a stored value is value - rangelow; years are years since 1900).
"""
import argparse
import json
import pathlib
import struct
import xml.etree.ElementTree as ET


# --- the roster database (the game's t3db; same layout as tools/roster_xbox.py's saves) ----------
class Table:
    def __init__(self, raw, meta):
        self.rec_len = struct.unpack_from(">I", raw, 8)[0]
        self.max_rec, self.cur_rec = struct.unpack_from(">HH", raw, 0x14)
        nf = raw[0x1C]
        self.fields = {}
        for k in range(nf):
            t, off, nm, bits = struct.unpack_from(">II4sI", raw, 0x28 + k * 16)
            self.fields[nm.decode("latin1")] = (t, off, bits)
        start = 0x28 + nf * 16
        self.records = raw[start:start + self.max_rec * self.rec_len]
        self.meta = meta  # shortname -> (name, rangelow)

    def get(self, i, short):
        t, off, bits = self.fields[short]
        a = i * self.rec_len
        if t == 0:
            raw = self.records[a + off // 8:a + (off + bits) // 8]
            raw = raw.split(b"\0", 1)[0]
            try:
                return raw.decode("utf-8")
            except UnicodeDecodeError:  # team names carry cp1252 marks (Ducks™, Kings®)
                return raw.decode("cp1252", "replace")
        b0, b1 = off // 8, (off + bits + 7) // 8
        v = (int.from_bytes(self.records[a + b0:a + b1], "big") >> (b1 * 8 - off - bits)) & ((1 << bits) - 1)
        return v + self.meta.get(short, ("", 0))[1]

    def rows(self):
        names = {s: self.meta[s][0] for s in self.fields if s in self.meta}
        return [{names[s]: self.get(i, s) for s in names} for i in range(self.cur_rec)]


def load(db_path, meta_path):
    root = ET.parse(meta_path).getroot()
    tables_meta = {}
    for tb in root.iter("table"):
        fields = {f.get("shortname"): (f.get("name"), int(f.get("rangelow") or 0)) for f in tb.iter("field")}
        tables_meta[tb.get("shortname")] = (tb.get("name"), fields)
    db = pathlib.Path(db_path).read_bytes()
    if db[:2] != b"DB":
        raise SystemExit("not a game database")
    size, n = struct.unpack_from(">I", db, 8)[0], struct.unpack_from(">I", db, 0x10)[0]
    start = 0x18 + n * 8
    index = [(db[0x18 + i * 8:0x1C + i * 8].decode("latin1"), struct.unpack_from(">I", db, 0x1C + i * 8)[0])
             for i in range(n)]
    out = {}
    for i, (short, off) in enumerate(index):
        end = start + (index[i + 1][1] if i + 1 < n else size - start)
        name, fmeta = tables_meta.get(short, (short, {}))
        out[name] = Table(db[start + off:end], fmeta).rows()
    return out


# --- the game's GM Connected records -----------------------------------------------------------------
NHL_TEAMS = 30           # an unpatched game's league: teams 0-29 (Utah in Arizona's slot)
SKATER, GOALIE = 0, 1    # exhibitionplayers.table
GOALIE_POSITION = 4      # bio position: 0 C, 1 LW, 2 RW, 3 D, 4 G
RATING_BASE = 36         # the tables keep a rating as value - 36 (6 bits)
MONEY_UNIT = 5000        # contract fields count $5,000 units (on the game's $71.4M cap scale)

SKATER_RATINGS = ("acceleration aggression agility balance bodychecking defawareness deking discipline durability "
                  "endurance faceoffs fightingskill handeye offawareness passing poise puckcontrol shotblocking "
                  "slapaccuracy slapshotpower speed stickchecking strength wristaccuracy wristshotpower").split()
GOALIE_RATINGS = ("aggression agility positioning breakaway durability endurance 5hole gsh gsl passing poise "
                  "pokecheck puckplayfrequency reboundcontrol shotrecover speed ssh ssl vision").split()
SKATER_GEAR = ("helmetbrand visortype visorcolor shoulderpads gloves skatebrand skatesocktuck stickflex stickcurve "
               "skaterocker pantstypecode stick sticktapecolor jerseytuck").split()
GOALIE_GEAR = (["maskid", "masktype", "neckprotector", "pads"]
               + [f"padszone{z}color_{c}" for z in range(1, 10) for c in "rgb"] + ["blocker"]
               + [f"blockerzone{z}color_{c}" for z in range(1, 10) for c in "rgb"] + ["trapper"]
               + [f"trapperzone{z}color_{c}" for z in range(1, 10) for c in "rgb"]
               + [f"stickzone{z}color_{c}" for z in range(1, 4) for c in "rgb"]
               + ["keepcustomiftraded", "keepcustomstickiftraded", "showcustomcolors", "showcustomstick",
                  "stick", "sticktapecolor", "jerseytuck"])
LINE_SLOTS = ("g1 g2 l1c l1ld l1lw l1rd l1rw l2c l2ld l2lw l2rd l2rw l3c l3ld l3lw l3rd l3rw l4c l4lw l4rw "
              "pk3_1c pk3_1ld pk3_1rd pk3_2c pk3_2ld pk3_2rd pk4_1c pk4_1ld pk4_1lw pk4_1rd pk4_2c pk4_2ld pk4_2lw "
              "pk4_2rd pp1c pp1ld pp1lw pp1rd pp1rw pp2c pp2ld pp2lw pp2rd pp2rw pp4_1c pp4_1ld pp4_1lw pp4_1rd "
              "pp4_2c pp4_2ld pp4_2lw pp4_2rd s1 s2 s3 s4 s5 x1 ot_1c ot_1ld ot_1lw ot_1rd ot_2c ot_2ld ot_2lw "
              "ot_2rd ot_3c ot_3ld ot_3lw ot_3rd").split()
ROSTER_SIZE = 40


def year(v):
    return 1900 + v if 0 < v < 1000 else v


def bio_of(b, index, ai):
    return {
        "firstname": b["firstname"], "lastname": b["lastname"], "birthplace": b["birthplace"],
        "birthCityState": b["state"], "intlCountry": b["intlcountry"], "birthYear": year(b["year"]),
        "birthMonth": b["month"], "birthDay": b["day"], "playerId": index, "worldPlayerID": b["game_id"],
        "playerArtID": b["artid"], "playerHeadID": b["headid"], "playerAudioID": b["audioid"],
        "playerHasPortrait": b["hasportrait"], "handedness": b["handedness"], "height": b["height"],
        "weight": b["weight"], "position": b["position"], "custom": 0, "teamID": b["team"],
        "proTeamID": b["proteam"], "ufaYear": year(b["yearufa"]), "draftTeam": b["draftteam"],
        "draftYear": year(b["draftyear"]), "draftRound": b["draftround"], "draftPosition": b["draftposition"],
        "juniorLeague": b["juniorleague"], "juniorTeam": b["juniorteam"], "isDraftable": b["isdraftable"],
        "leadership": 0, "tradeValue": 0, "potentialAccuracy": 0, "rookie": b["rookie"], "jersey": b["jersey"],
        "jerseyorg": b["jersey"], "skincolor": b["skincolor"], "eyecolorcode": b["eyecolorcode"],
        "imsInjuryStatus": 0, "injurySeverity": 0, "imsInjuryStatusEndDate": 0, "injuryDate": 0,
        "injuryOrigDays": 0, "injurylongterm": 0, "isInjuryPlayable": 0, "injuryDaysLeft": 0,
        "injuryDailyMinutes": 0, "injuryEyeLeftEndDate": 0, "injuryEyeRightEndDate": 0, "injuryScarEndDate": 0,
        "injuryScarType": 0, "contCurrVal": b["contractdollars"], "contCurrLen": b["contractlength"],
        "contCurr2Way": b["contractis2way"], "contExVal": b["extensiondollars"], "contExLen": b["extensionlength"],
        "contEx2Way": b["extensionis2way"], "contNeedsEntryLevel": b["contractneedsentrylevel"],
        "contMultiYear": b["contractismultiyear"], "contStatus": b["contractstatus"],
        "wiYearFirstSigned": year(b["yearfirstsigned"]) if b["yearfirstsigned"] >= 0 else -1,
        "wiYearProDebut": year(b["yearprodebut"]) if b["yearprodebut"] >= 0 else -1,
        "wiYearWaiverEligible": year(b["yearwaivereligible"]) if b["yearwaivereligible"] >= 0 else -1,
        "wiNhlGamesPlayedCareer": b["nhlgamesplayedcareer"], "nhlGamesPlayedRegularSeason": 0,
        "nhlGamesPlayedPlayoffs": 0, "ahlGamesPlayedRegularSeason": 0, "ahlGamesPlayedPlayoffs": 0,
        "wiDateLastChangedLeaguesCurrentSeason": 0, "wiDateLastClearedCurrentSeason": 0,
        "wiNhlDaysOnRosterSinceLastClearedWaivers": 0, "wiNhlGamesPlayedSinceLastClearedWaivers": 0,
        "wiNeedReEntryWaivers": False, "wiProGamesPlayedCareer": b["progamesplayedcareer"],
        "wiNhlGamesPlayedLastSeason": b["nhlgamesplayedlastseason"],
        "wiNhlGamesMissedToInjuryCurrentSeason": 0,
        "wiNhlGamesMissedToInjuryLastSeason": b["nhlgamesmissedinjurylastseason"],
        "nhlGamesPlayedTwoSeasonsAgo": b["nhlgamesplayedtwoseasonsago"],
        "nhlGamesPlayedThreeSeasonsAgo": b["nhlgamesplayedthreeseasonsago"],
        "numRetndSlryTrds": b["retainedsalarytrades"],
    }


def traits(a):
    return sum(1 << n for n in range(32) if a.get(f"trait{n}"))


def skater_of(a):
    d = {f"delta_p_{r}": 0 for r in SKATER_RATINGS}
    d.update(shoot_passbias=a["shoot_passbias"], pass_carrybias=a["pass_carrybias"], off_defbias=a["off_defbias"],
             p_fighting=a["c_fighting"], p_style=a["playerstyle"])
    d.update({f"p_{r}": a[f"c_{r}"] for r in SKATER_RATINGS})
    d.update(p_overall=a["c_overall"], traits=traits(a), growthtier=a["growthtier"], growthletter=a["growthletter"],
             growthspeed=a["growthspeed"], growthmod=a["growthmod"], growthage=a["growthage"])
    return d


def goalie_of(a):
    d = {f"delta_g_{r}": 0 for r in GOALIE_RATINGS}
    d.update(g_paddledown=a["c_paddledown"], delta_g_consistency=0, g_style=a["playerstyle"])
    d.update({f"g_{r}": a[f"c_{r}"] for r in GOALIE_RATINGS})
    d.update(g_consistency=a["c_consistency"], g_overall=a["c_overall"], traits=traits(a),
             growthtier=a["growthtier"], growthletter=a["growthletter"], growthspeed=a["growthspeed"],
             growthmod=a["growthmod"], growthage=a["growthage"])
    return d


def team_of(t, roster):
    masks = []
    for n in range(7):
        masks += [t[f"goaliemask{n}_starter"], t[f"goaliemask{n}_backup"]]
    return {
        "artID": t["artid"], "homeJerBase": t["jerseybackhome"], "awayJerBase": t["jerseybackaway"],
        "jerStyle": t["jerseystyle"], "font": t["font"], "pantsStyle": t["pantsstyle"], "sockStyle": t["sockstyle"],
        "teamId": t["index"], "arenaID": t["arenaid"], "worldTeamID": t["index"], "audioID": t["audioid"],
        "cityAudioID": t["audioid2"], "coachHeadID": t["coachheadid"], "fullname": t["fullname"],
        "artabbr": t["artabbr"], "cityname": t["shortname"], "gloves": t["gloves"], "helmet": t["helmetbrand"],
        "itechVisorColor": t["itechvisorcolor"], "spotlight": t["spotlight"], "tunnel": t["tunnel"],
        "priClrR": t["primarycolor_r"], "priClrG": t["primarycolor_g"], "priClrB": t["primarycolor_b"],
        "secClrR": t["secondarycolor_r"], "secClrG": t["secondarycolor_g"], "secClrB": t["secondarycolor_b"],
        "league": t["league"], "leagueGroup": t["leaguegroup"], "conferenceGroup": t["conferencegroup"],
        "divisionGroup": t["divisiongroup"], "customTeam": 0, "teamStateCountry": t["state"],
        "ahlAffiliate": t["ahlaffiliate"], "rivalTeamWorldID": t["rivalteam"], "playoff": 0, "masks": masks,
        "roster": roster,
    }


# League keys (the game's leagueteams): 0-29 the NHL (roster slots 0-29, Utah in Arizona's), 30-59 the AHL
# (roster slots 32-61). Roster slots 30 / 31 hold Seattle and Vegas, which an unpatched game's league does not
# have: their players start as free agents, so a league can still sign them.
NHL_SLOTS, AHL_FIRST_SLOT, AHL_TEAMS = 30, 32, 30
SEATTLE_VEGAS = (30, 31)


def league_key(slot):
    if 0 <= slot < NHL_SLOTS:
        return slot
    if AHL_FIRST_SLOT <= slot < AHL_FIRST_SLOT + AHL_TEAMS:
        return slot - AHL_FIRST_SLOT + NHL_SLOTS
    return None


def build(tables):
    players_tab = {p["index"]: p for p in tables["exhibitionplayers"]}
    bio = {b["game_id"]: b for b in tables["exhibitionplayerbiotable"]}
    skaters = {a["game_id"]: a for a in tables["exhibitionskaterai"]}
    goalies = {a["game_id"]: a for a in tables["exhibitiongoalieai"]}
    sgear = {a["game_id"]: a for a in tables["exhibitionskaterequipment"]}
    ggear = {a["game_id"]: a for a in tables["exhibitiongoalieequipment"]}
    free = {f["playerindex"] for f in tables["exhibitionfreeagents"]}

    by_team = {}
    for r in tables["exhibitionrostertable"]:
        by_team.setdefault(r["team"], []).append(r)
    slot_of = {}  # player index -> the roster slot he is on
    for slot, rows in by_team.items():
        for r in rows:
            slot_of.setdefault(r["playerindex"], slot)

    players = []
    for index, p in sorted(players_tab.items()):
        b = bio.get(p["playerid"])
        if b is None:
            continue
        slot = slot_of.get(index)
        key = league_key(slot) if slot is not None else None
        if key is None and not (index in free or slot in SEATTLE_VEGAS):
            continue  # Europe, the juniors: not in the league
        rec = {"bio": bio_of(b, index, None)}
        rec["bio"]["teamID"] = -1 if key is None else key
        rec["bio"]["proTeamID"] = league_key(b["proteam"]) if b["proteam"] >= 0 and league_key(b["proteam"]) is not None else -1
        rec["bio"]["draftTeam"] = league_key(b["draftteam"]) if b["draftteam"] >= 0 and league_key(b["draftteam"]) is not None else -1
        if key is None:  # a free agent has no deal
            for k in ("contCurrVal", "contCurrLen", "contCurr2Way", "contExVal", "contExLen", "contEx2Way"):
                rec["bio"][k] = 0
        # A goalie is position 4 (C, LW, RW, D, G); the roster pack keeps most of them in the skater
        # half of exhibitionplayers, so the player's own ratings table decides.
        if (b["position"] == GOALIE_POSITION or p["table"] == GOALIE) and p["playerid"] in goalies:
            rec["attributesGoalie"] = goalie_of(goalies[p["playerid"]])
            rec["equipmentGoalie"] = {k: ggear.get(p["playerid"], {}).get(k, 0) for k in GOALIE_GEAR}
        elif p["playerid"] in skaters:
            rec["attributesSkater"] = skater_of(skaters[p["playerid"]])
            rec["equipmentSkater"] = {k: sgear.get(p["playerid"], {}).get(k, 0) for k in SKATER_GEAR}
        else:
            continue
        players.append(rec)
    in_league = {r["bio"]["playerId"] for r in players}

    teams = []
    for t in tables["exhibitionteams"]:
        key = league_key(t["index"])
        if key is None:
            continue
        rows = sorted((r for r in by_team.get(t["index"], []) if r["playerindex"] in in_league),
                      key=lambda r: r["key"])[:ROSTER_SIZE]
        pad = lambda vals, fill=0: vals + [fill] * (ROSTER_SIZE - len(vals))
        roster = {"numPlayers": len(rows), "teamId": key,
                  "playerID": pad([r["playerindex"] for r in rows], -1),
                  "rosterStatus": pad([r["rosterstatus"] for r in rows]),
                  "jerseys": pad([r["jersey"] for r in rows]),
                  "playerStyles": pad([r["playerstyle"] for r in rows]),
                  "isCaptain": pad([1 if r["captain"] == 1 else 0 for r in rows]),
                  "isAssistant": pad([1 if r["captain"] == 2 else 0 for r in rows])}
        for slot in LINE_SLOTS:  # the player at each line slot (rows mark their slot with 1)
            roster[slot] = next((r["playerindex"] for r in rows if r.get(slot)), -1)
        rec = team_of(t, roster)
        rec["teamId"] = rec["worldTeamID"] = key
        aff = league_key(t["ahlaffiliate"]) if t["ahlaffiliate"] >= 0 else None
        rec["ahlAffiliate"] = -1 if aff is None else aff
        riv = league_key(t["rivalteam"]) if t["rivalteam"] >= 0 else None
        rec["rivalTeamWorldID"] = -1 if riv is None else riv
        teams.append(rec)
    teams.sort(key=lambda t: t["teamId"])

    draft = [{"consoleKey": d["key"], "playerIndex": d["playerindex"],
              "origTeamId": league_key(d["origteamid"]) if d["origteamid"] >= 0 else -1,
              "year": year(d["year"]), "round": d["round"],
              "owner": league_key(d["owner"]) if d["owner"] >= 0 else -1, "pickOverall": d["pickoverall"]}
             for d in tables["exhibitiondraftpick"]]
    return {"teams": teams, "players": players, "draftpicks": draft, "nhlTeams": NHL_TEAMS}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--db", required=True)
    ap.add_argument("--meta", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    template = build(load(args.db, args.meta))
    pathlib.Path(args.out).write_text(json.dumps(template, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    print(f"{len(template['teams'])} teams, {len(template['players'])} players -> {args.out}")


if __name__ == "__main__":
    main()
