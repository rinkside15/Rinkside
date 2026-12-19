"""Tests for gmconnected.py (GM Connected's league service) and its place in matchserver.py.

    python -m unittest discover -s tools/matchserver -v
"""

import gzip
import json
import os
import sqlite3
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gmc_repair  # noqa: E402
import gmconnected  # noqa: E402
import matchserver  # noqa: E402

API = "protected/competition/{}/"


def player(pid, team, org, pos=0, contract=200, status=0):
    bio = {"playerId": pid, "teamID": team, "proTeamID": org, "position": pos, "firstname": "P",
           "lastname": f"N{pid}", "birthYear": 1990, "contCurrVal": contract, "contCurr2Way": 0,
           "contStatus": status}
    rec = {"bio": bio}
    if pos == 4:
        rec["attributesGoalie"] = {"g_overall": 40}
    else:
        rec["attributesSkater"] = {"p_overall": 40}
    return rec


def template():
    """Two NHL teams with an AHL affiliate each, five free agents."""
    teams = []
    for t in range(4):
        roster = {"numPlayers": 2, "teamId": t, "playerID": [t * 10, t * 10 + 1] + [-1] * 38}
        teams.append({"teamId": t, "fullname": f"Team {t}", "cityname": f"City {t}", "artabbr": f"T{t}",
                      "artID": t, "league": 0 if t < 2 else 1, "ahlAffiliate": t + 2 if t < 2 else -1,
                      "roster": roster})
    players = [player(t * 10 + k, t, t % 2, 4 if k == 1 else 0) for t in range(4) for k in range(2)]
    players += [player(100 + k, -1, -1, status=-1) for k in range(5)]
    return {"teams": teams, "players": players, "nhlTeams": 2,
            "schedule": [{"league": 0, "homeTeamId": 0, "awayTeamId": 1, "month": 9, "day": 9, "round": 0},
                         {"league": 0, "homeTeamId": 1, "awayTeamId": 0, "month": 1, "day": 4, "round": 0}],
            "gmdata": [{"competitionId": 0, "teamId": 0, "salary": 5}, {"competitionId": 0, "teamId": 1, "salary": 6}],
            "draftpicks": [{"competitionId": 0, "consoleKey": k, "owner": k % 2, "year": 2016, "round": 1}
                           for k in range(4)],
            "rookies": [{"playerId": 100, "posType": 0, "isFranchise": 0}],
            "strategies": [{"teamId": 0, "defense": 1}, {"teamId": 1, "defense": 2}],
            "arenas": [{"arenaid": 0, "arenaName": "A"}, {"arenaid": 1, "arenaName": "B"}]}


class GmConnectedTest(unittest.TestCase):
    def setUp(self):
        # this fixture's player 0 is an ordinary player; gmc_repair would renumber him
        for name in ("template", "league"):
            real = getattr(gmc_repair, name)
            setattr(gmc_repair, name, lambda *a: None)
            self.addCleanup(setattr, gmc_repair, name, real)
        self.tmp = tempfile.TemporaryDirectory()
        path = os.path.join(self.tmp.name, "tpl.json.gz")
        with gzip.open(path, "wt", encoding="utf-8") as f:
            json.dump(template(), f)
        self.svc = gmconnected.GmConnected(os.path.join(self.tmp.name, "gmc.db"), path,
                                           lambda h, ip: int(h.get("X-Who") or 0) or None)
        self.league = self.call("POST", "protected/global/competition/add",
                                {"name": "L", "teamid": 0, "settings": {"gametimeticklength": 2}})[1]["competitionId"]

    def tearDown(self):
        self.svc.store.close()
        self.tmp.cleanup()

    def call(self, method, path, body=None, who=7, raw=False, ip="127.0.0.1", conn=None):
        data = json.dumps(body).encode() if body is not None else b""
        headers = {"X-Who": str(who)}
        if raw:  # as the game sends it
            data, headers["Content-Encoding"] = zlib.compress(data), "deflate"
        return self.svc.handle(method, "/nhl16_hm/2016/" + path, headers, data, ip, conn)

    def league_call(self, method, rest, body=None, **kw):
        return self.call(method, API.format(self.league) + rest, body, **kw)

    def join(self, who, team):
        """`who` asks to join as `team`'s GM and the commissioner (7) accepts his request."""
        self.league_call("GET", f"member/{team}/join", who=who)
        mail = self.league_call("GET", "mailboxitem/list?mailBoxItemType=join")[1]["mailBoxItem"]
        request = next(m for m in mail if m["senderId"] == who)
        self.league_call("GET", f"member/{request['mailBoxItemId']}/approve")
        return next(m for m in self.league_call("GET", "member/list")[1]["member"] if m["personaid"] == who)

    def test_body_is_inflated_only_for_a_player_and_within_the_cap(self):
        # not inflated before the sender is known: garbage from nobody is refused, not parsed
        headers = {"X-Who": "0", "Content-Encoding": "deflate"}
        self.assertEqual(self.svc.handle("POST", "/nhl16_hm/2016/global/competition/list", headers,
                                         b"not deflate", "10.0.0.9")[0], 401)
        bomb = zlib.compress(b"[" + b" " * (gmconnected.MAX_BODY + 1) + b"]")
        self.assertLess(len(bomb), 64 << 10)
        headers["X-Who"] = "7"
        self.assertEqual(self.svc.handle("POST", "/nhl16_hm/2016/" + API.format(self.league) + "team/info",
                                         headers, bomb, "10.0.0.9")[0], 413)
        raw_deflate = zlib.compressobj(wbits=-15)
        body = raw_deflate.compress(json.dumps({"listTeamId": [1]}).encode()) + raw_deflate.flush()
        teams = self.svc.handle("POST", "/nhl16_hm/2016/" + API.format(self.league) + "team/info",
                                headers, body, "10.0.0.9")[1]["teams"]
        self.assertEqual([t["teamId"] for t in teams], [1])

    def test_ticketless_request_is_its_connections_player(self):
        # behind one address, a ticketless request is the player whose ticket came on its connection
        self.call("GET", "global/competition/list", who=8, ip="10.0.0.5", conn="10.0.0.5:4001")
        self.call("GET", "global/competition/list", who=9, ip="10.0.0.5", conn="10.0.0.5:4002")
        self.call("POST", "protected/global/competition/add", {"name": "Eight", "teamid": 1}, who=0,
                  ip="10.0.0.5", conn="10.0.0.5:4001")
        mine = self.call("GET", "global/competition/list?memberOnly=true", who=8)[1]["competition"]
        self.assertEqual([c["name"] for c in mine], ["Eight"])
        self.assertEqual(self.call("GET", "global/competition/list", who=0, ip="10.0.0.5",
                                   conn="10.0.0.5:4003")[0], 401)

    def test_ticketless_request_without_a_connection_is_nobody(self):
        # by address alone, everyone behind it was the last player whose ticket came from there
        self.call("GET", "global/competition/list", who=8, ip="10.0.0.5")
        self.assertEqual(self.call("POST", "protected/global/competition/add", {"name": "Mine", "teamid": 1}, who=0,
                                   ip="10.0.0.5")[0], 401)
        mine = self.call("GET", "global/competition/list?memberOnly=true", who=8, ip="10.0.0.6")[1]["competition"]
        self.assertEqual([c["name"] for c in mine], [])

    def test_years_as_the_game_reads_them(self):
        # a record's years count from 1900 (the game adds it); the template's full years are served so
        players = self.league_call("GET", "team/0/players")[1]["players"]
        self.assertTrue(players and all(p["bio"]["birthYear"] < 1000 for p in players))
        picks = self.league_call("POST", "draftpick/list", {})[1]
        picks = next(iter(picks.values())) if isinstance(picks, dict) else picks
        self.assertTrue(picks and all(d["year"] < 1000 for d in picks))

    def test_teams_without_rosters_and_rosters_apart(self):
        teams = self.league_call("POST", "team/info", {"listTeamId": [0, 3]}, raw=True)[1]["teams"]
        self.assertEqual([t["teamId"] for t in teams], [0, 3])
        self.assertNotIn("roster", teams[0])
        rosters = self.league_call("POST", "team/roster", {"listTeamId": [1]})[1]["rosters"]
        self.assertEqual(rosters[0]["playerID"][:2], [10, 11])
        self.assertEqual(self.league_call("GET", "team/2/roster")[1]["teamId"], 2)
        self.league_call("POST", "team/roster/update", {"teamIds": [1], "rosters": [{"numPlayers": 1, "playerID": [11]}]})
        self.assertEqual(self.league_call("GET", "team/1/roster")[1]["playerID"], [11])

    def test_players_by_organisation_in_pages(self):
        page = self.league_call("GET", "team/-1/players?firstResult=0&maxResults=3")[1]["players"]
        self.assertEqual([p["bio"]["playerId"] for p in page], [100, 101, 102])
        page = self.league_call("GET", "team/-1/players?firstResult=3&maxResults=3")[1]["players"]
        self.assertEqual([p["bio"]["playerId"] for p in page], [103, 104])
        org = self.league_call("GET", "team/0/players?firstResult=0&maxResults=100")[1]["players"]
        self.assertEqual(sorted(p["bio"]["playerId"] for p in org), [0, 1, 20, 21])  # the AHL affiliate too

    def test_player_updates_merge(self):
        self.league_call("POST", "player/0/update", {"bio": {"playerId": 0, "teamID": -1}})
        self.league_call("POST", "player/update/skaters", {"players": [{"bio": {"playerId": 20, "jersey": 9}}]})
        rec = self.league_call("GET", "player/0/info")[1]
        self.assertEqual((rec["bio"]["teamID"], rec["bio"]["lastname"]), (-1, "N0"))
        self.assertEqual(self.league_call("GET", "player/20/info")[1]["bio"]["jersey"], 9)
        self.league_call("POST", "player/update/skaters", {"players": [{"bio": {"playerId": 0}, "attributesSkater": {"p_overall": 0}}]})
        self.assertEqual(self.league_call("GET", "player/0/info")[1]["attributesSkater"]["p_overall"], 40)

    def test_schedule(self):
        games = self.league_call("GET", "schedule/list?startDay=0&startMonth=7&startYear=2015&endDay=30"
                                        "&endMonth=6&endYear=2016")[1]["schedule"]
        self.assertEqual([(g["year"], g["month"]) for g in games], [(2015, 9), (2016, 1)])
        self.league_call("GET", f"schedule/update/game/{games[0]['gameId']}/status/2")
        games = self.league_call("GET", "schedule/list")[1]["schedule"]
        self.assertEqual(games[0]["status"], 2)
        # the game sends the season again (gameId 0): no game twice
        for g in games:
            self.league_call("POST", "schedule/add/game", dict(g, gameId=0))
        again = self.league_call("GET", "schedule/list")[1]["schedule"]
        self.assertEqual(sorted(g["gameId"] for g in again), sorted(g["gameId"] for g in games))

    def test_records_are_the_leagues(self):
        gm = self.league_call("GET", "gmdata/list")[1]["gmdata"]
        self.assertEqual({g["competitionId"] for g in gm}, {self.league})
        self.league_call("POST", "gmdata/update", {"gmdata": [{"teamId": 1, "salary": 9}]})
        gm = {g["teamId"]: g for g in self.league_call("GET", "gmdata/list")[1]["gmdata"]}
        self.assertEqual((gm[1]["salary"], gm[0]["salary"], len(gm)), (9, 5, 2))
        picks = self.league_call("GET", "draftpick/list?owner=1")[1]["draftPick"]
        self.assertEqual(sorted(p["consoleKey"] for p in picks), [1, 3])
        self.assertEqual(self.league_call("GET", "mailboxitem/list?status=unread&count=true")[1], {"number": 0})
        self.league_call("POST", "freeagent/update", {"freeagent": [{"playerId": 100, "salary": 1}, {"playerId": 101}]})
        self.league_call("POST", "freeagent/delete", {"listPlayerId": [100]})
        pool = {f["playerId"]: f for f in self.league_call("GET", "freeagent/list")[1]["freeagent"]}
        self.assertNotIn(100, pool)
        self.assertEqual(sorted(pool), [101, 102, 103, 104])

    def test_advance_keeps_the_games_period_and_restore_undoes_it(self):
        self.league_call("POST", "update", {"tickStartDay": 8, "tickStartMonth": 8, "tickStartYear": 2015,
                                            "tickEndDay": 21, "tickEndMonth": 8, "tickEndYear": 2015})
        today = lambda: self.league_call("POST", "states/list", {"states": [{"type": 0, "tier": 0}]})[1]["states"][0]["value"]
        period = lambda: (lambda c: (c["tickStartDay"], c["tickStartMonth"], c["tickEndDay"], c["tickEndMonth"]))(
            self.league_call("GET", "info")[1]["competition"])
        self.assertEqual(today(), 42254)  # 2015-09-09
        self.league_call("GET", "tickprocessing/start")
        self.assertEqual(period(), (8, 8, 21, 8))  # the service leaves the period alone
        self.league_call("POST", "player/0/update", {"bio": {"playerId": 0, "jersey": 99}})
        self.league_call("POST", "update", {"tickStartDay": 22, "tickStartMonth": 8, "tickStartYear": 2015,
                                            "tickEndDay": 5, "tickEndMonth": 9, "tickEndYear": 2015})
        self.league_call("GET", "tickprocessing/restore")
        self.assertEqual((period(), today()), ((8, 8, 21, 8), 42254))
        self.assertNotIn("jersey", self.league_call("GET", "player/0/info")[1]["bio"])
        # The game plays 9-22 Sep, posts the next period and its date; the end moves nothing more
        # (it once rolled on another period, and every advance skipped one).
        self.league_call("GET", "tickprocessing/start")
        self.league_call("POST", "update", {"tickStartDay": 22, "tickStartMonth": 8, "tickStartYear": 2015,
                                            "tickEndDay": 5, "tickEndMonth": 9, "tickEndYear": 2015})
        self.league_call("POST", "states/update", {"states": [{"type": 0, "tier": 0, "value": 42268}]})
        self.league_call("GET", "tickprocessing/end")
        self.assertEqual((period(), today()), ((22, 8, 5, 9), 42268))

    def test_ahl_rights(self):
        """Failure modes: wrong world-id match, moves away from the roster club (including shared affiliates/loans), changed status/current/extension
        contract, free-agent history (even signed), unsigned rights, later seasons, duplicate world ids,
        missing template fields, repeat migration, shared-template mutation and snapshot restore undoing repair.
        Missing players must not be resurrected in a league that may have deliberately removed them.
        """
        fields = ("contCurrVal", "contCurrLen", "contCurr2Way", "contExVal", "contExLen", "contEx2Way",
                  "contNeedsEntryLevel", "contMultiYear", "contStatus")
        tpl = self.svc.template()
        tpl["ahlRights"] = 1
        originals, records = [], []
        clubs = [2, 0, 80, -1, 1, 3] + [2] * (len(fields) + 6)
        for n, club in enumerate(clubs):
            p = player(200 + n, club, 0)
            p["bio"].update(dict.fromkeys(fields, 0))
            p["bio"].update(worldPlayerID=9000 + n, contCurrVal=150, contCurrLen=2)
            originals.append(p)
            records.append(dict(p, bio=dict(p["bio"], playerId=400 + n, proTeamID=-1)))
        # Clubs 1 and 3 are moves away from the source; a loan on club 3 itself must keep rights.
        originals[4]["bio"]["teamID"] = 2
        originals[5]["bio"]["teamID"] = 2
        loan = player(299, 3, 0)
        loan["bio"].update(originals[0]["bio"], playerId=299, worldPlayerID=9099, teamID=3)
        originals.append(loan)
        records.append(dict(loan, bio=dict(loan["bio"], playerId=499, proTeamID=-1)))
        for n, field in enumerate(fields, 6):
            records[n]["bio"][field] += 1
        pool_n = 6 + len(fields)
        records[pool_n + 1]["bio"]["proTeamID"] = 1
        originals[pool_n + 2]["bio"]["contStatus"] = -1
        records[pool_n + 2]["bio"]["contStatus"] = -1
        del originals[pool_n + 3]["bio"]["contExVal"]
        del records[pool_n + 3]["bio"]["contExVal"]
        originals.append(dict(originals[pool_n + 4], bio=dict(originals[pool_n + 4]["bio"])))
        records[pool_n + 5]["bio"]["worldPlayerID"] = -1
        tpl["players"] += originals
        untouched = json.dumps(tpl, sort_keys=True)
        with self.svc.store.tx() as db:
            self.svc.put(db, self.league, "players", records)
            self.svc.put(db, self.league, "freeagent", [{"playerId": records[pool_n]["bio"]["playerId"],
                                                        "availableStatus": 0, "signedTeamId": 1}])
            db.execute("DELETE FROM gmc_fixes WHERE league = ? AND name = 'ahlrights'", (self.league,))
        # A pending snapshot must not be repaired and then restored over a permanent marker.
        with self.svc.store.tx() as db:
            self.svc.tick_route(db, self.league, "start", {"season": 0}, {})
        self.league_call("GET", "info")
        with self.svc.store.tx() as db:
            self.assertIsNone(db.execute("SELECT 1 FROM gmc_fixes WHERE league=? AND name='ahlrights'",
                                         (self.league,)).fetchone())
        self.league_call("GET", "tickprocessing/restore")
        self.league_call("GET", "info")
        with self.svc.store.tx() as db:
            saved = self.svc.doc_map(db, self.league, "players")
            for n, p in enumerate(records):
                b = saved[str(p["bio"]["playerId"])]["bio"]
                self.assertEqual(b["proTeamID"], 0 if n < 4 or p["bio"]["playerId"] == 499 else p["bio"]["proTeamID"], n)
                for field in fields:
                    self.assertEqual(b.get(field), p["bio"].get(field), (n, field))
            self.assertNotIn("200", saved)
            self.assertIsNotNone(db.execute("SELECT 1 FROM gmc_fixes WHERE league=? AND name='ahlrights'",
                                            (self.league,)).fetchone())
        self.assertEqual(json.dumps(tpl, sort_keys=True), untouched)
        self.league_call("POST", "player/update/skaters", {"players": [{"bio": {"playerId": 400, "proTeamID": -1}}]})
        self.league_call("GET", "info")
        with self.svc.store.tx() as db:
            self.assertEqual(self.svc.doc_map(db, self.league, "players")["400"]["bio"]["proTeamID"], -1)
        self.league_call("POST", "update", {"season": 1})
        with self.svc.store.tx() as db:
            db.execute("DELETE FROM gmc_fixes WHERE league=? AND name='ahlrights'", (self.league,))
        self.league_call("GET", "info")
        with self.svc.store.tx() as db:
            self.assertEqual(self.svc.doc_map(db, self.league, "players")["400"]["bio"]["proTeamID"], -1)

    def test_free_agents(self):
        # fa/list: the unsigned players (contStatus -1 or 2), paged
        page = self.league_call("GET", "fa/list?ufa=-1&rfa=2&firstResult=0&maxResults=3")[1]["players"]
        self.assertEqual([p["bio"]["playerId"] for p in page], [100, 101, 102])
        page = self.league_call("GET", "fa/list?ufa=-1&rfa=2&firstResult=3&maxResults=3")[1]["players"]
        self.assertEqual([p["bio"]["playerId"] for p in page], [103, 104])
        # the pool Free Agents lists: every one available (availableStatus 1), signed by nobody
        pool = self.league_call("GET", "freeagent/list?firstresult=0&numrecords=150")[1]["freeagent"]
        self.assertEqual(sorted(f["playerId"] for f in pool), [100, 101, 102, 103, 104])
        self.assertTrue(all(f["availableStatus"] == 1 and f["signedTeamId"] == -1 for f in pool))
        self.assertEqual(pool[0]["salary"], 200)
        # made once: what the game does to it stays
        self.league_call("POST", "freeagent/delete", {"listPlayerId": [100, 101, 102, 103, 104]})
        self.assertEqual(self.league_call("GET", "freeagent/list")[1], {})

    def remake_pool(self, old=None):
        """The league's free agent pool made again from its players (as a new league's), or `old` records
        stored as a pool made before free_agent_kind (fixed at the next request)."""
        with self.svc.store.tx() as db:
            db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = 'freeagent'", (self.league,))
            db.execute("DELETE FROM gmc_fixes WHERE league = ? AND name IN ('freeagents', 'freeagentkinds')",
                       (self.league,))
            self.svc.store.cache.pop((self.league, "freeagent"), None)
            if old is not None:
                self.svc.put(db, self.league, "freeagent", old)
                db.execute("INSERT INTO gmc_fixes VALUES (?, 'freeagents')", (self.league,))
        return {f["playerId"]: f for f in self.league_call("GET", "freeagent/list")[1]["freeagent"]}

    def test_free_agents_position_and_status(self):
        # 100 C, 101 LW, 102 RW, 103 D, 104 G (unsigned: UFAs); 105 an RFA (his team keeps his rights);
        # 106 a prospect Montreal holds the rights to and 107 one the draft can still pick (both unsigned)
        self.league_call("POST", "player/update/skaters", {"players": [
            {"bio": {"playerId": 100 + n, "position": n}} for n in range(5)]})
        ids = self.league_call("POST", "player/skater/add", {"players": [
            {"bio": dict(player(0, -1, 1, status=2)["bio"], playerId=0, position=3)},
            {"bio": dict(player(0, -1, 1, status=-1)["bio"], playerId=0)},
            {"bio": dict(player(0, -1, -1, status=-1)["bio"], playerId=0, isDraftable=1)}]})[1]["playerIds"]
        self.assertEqual(ids, [105, 106, 107])
        # fa/list: the RFA and the UFAs; not the prospects (every team's unsigned prospects were listed)
        page = self.league_call("GET", "fa/list?ufa=-1&rfa=2&firstResult=0&maxResults=100")[1]["players"]
        self.assertEqual([p["bio"]["playerId"] for p in page], [100, 101, 102, 103, 104, 105])
        # posType 0 C / 1 wing / 2 D / 3 G, rightSideFlag the right wing; restrictedStatus the contract status
        want = {100: (0, 0, -1), 101: (1, 0, -1), 102: (1, 1, -1), 103: (2, 0, -1), 104: (3, 0, -1)}
        kind = lambda f: tuple(f.get(k, 0) for k in ("posType", "rightSideFlag", "restrictedStatus"))  # noqa: E731
        # (the list leaves zero fields out: freeagent is COMPACT)
        pool = self.remake_pool()
        self.assertEqual({k: kind(f) for k, f in pool.items()}, want)  # an RFA is not in a new pool
        # a pool made before: fixed once; a status the game gave is kept
        before = {0: 0, 1: 0, 2: 0, 3: 1, 4: 2}  # forward / defence / goalie
        old = [dict(f, posType=before[k - 100], rightSideFlag=0, restrictedStatus=0) for k, f in pool.items()]
        old[0]["restrictedStatus"] = 2
        old.append(dict(old[1], playerId=105, posType=1, restrictedStatus=2))
        old.append(dict(old[1], playerId=999))  # a player since deleted: left alone
        pool = self.remake_pool(old)
        self.assertEqual({k: kind(f) for k, f in pool.items()},
                         {**want, 100: (0, 0, 2), 105: (2, 0, 2), 999: (0, 0, 0)})
        self.league_call("POST", "freeagent/update", {"freeagent": [dict(pool[101], posType=0)]})
        self.assertEqual({f["playerId"]: f.get("posType", 0) for f in self.league_call(
            "GET", "freeagent/list")[1]["freeagent"]}.get(101, 0), 0)  # fixed once: what the game writes stays

    def test_released_players_become_free_agents(self):
        pool = lambda: {f["playerId"]: f for f in self.league_call(  # noqa: E731
            "GET", "freeagent/list")[1]["freeagent"]}
        self.assertEqual(sorted(pool()), [100, 101, 102, 103, 104])
        # the game releases player 10 as it advances (over the 50-contract limit): unsigned, his old deal kept;
        # player 11 only changes position
        self.league_call("POST", "player/update/skaters", {"players": [
            {"bio": {"playerId": 10, "teamID": -1, "proTeamID": -1, "contStatus": -1, "contCurrLen": 3}},
            {"bio": {"playerId": 11, "position": 3}}]})
        now = pool()
        self.assertEqual(sorted(now), [10, 100, 101, 102, 103, 104])
        self.assertEqual((now[10]["availableStatus"], now[10]["signedTeamId"], now[10]["sortPosition"]), (1, -1, 5))
        # players released before this: their records made once at the next request; a record the game
        # marked signed stays
        self.league_call("POST", "freeagent/update", {"freeagent": [dict(now[100], availableStatus=0)]})
        with self.svc.store.tx() as db:
            db.execute("DELETE FROM gmc_docs WHERE league = ? AND coll = 'freeagent' AND key = '10'", (self.league,))
            db.execute("DELETE FROM gmc_fixes WHERE league = ? AND name = 'releasedfreeagents'", (self.league,))
            self.svc.store.cache.pop((self.league, "freeagent"), None)
        now = pool()
        self.assertEqual(sorted(now), [10, 100, 101, 102, 103, 104])
        self.assertEqual(now[100].get("availableStatus", 0), 0)  # (zero fields are left out of the list)

    def test_upcoming_free_agents(self):
        # player/contract/remaining/<years>/list: signed players with that many seasons left
        self.league_call("POST", "player/update/skaters", {"players": [
            {"bio": {"playerId": 0, "contCurrLen": 1, "ufaYear": 116}},
            {"bio": {"playerId": 10, "contCurrLen": 2, "ufaYear": 2014}}]})
        one = self.league_call("GET", "player/contract/remaining/1/list")[1]["players"]
        self.assertEqual([(r["playerId"], r["ufaYear"], r["teamID"]) for r in one], [(0, 116, 0)])
        two = self.league_call("GET", "player/contract/remaining/2/list")[1]["players"]
        self.assertEqual([(r["playerId"], r["ufaYear"]) for r in two], [(10, 114)])  # years since 1900
        self.assertEqual(set(two[0]), {"playerId", "contStatus", "ufaYear", "teamID", "position"})

    def test_cpu_trade_goes_through_at_the_next_advance(self):
        items = [{"teamid": 0, "playerid": 0, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]
        offer = {"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_TRADE", "senderId": -1,
                 "competitionId": 0, "status": "", "metaData": json.dumps(items)}
        status, item = self.league_call("POST", "trades/cpu/add", offer)
        self.assertEqual((status, item["mailBoxItemId"], item["mailBoxItemType"], item["senderId"]),
                         (200, 1, "trade_gm_accept", 1))  # the commissioner's member id
        accepted = lambda: self.league_call("GET", "mailboxitem/list?mailBoxItemType=trade_accept")[1]
        self.league_call("POST", "mailboxitem/processtick?endoftick=true", {"listString": ["waiver_request"]})
        self.assertEqual(accepted(), {})
        # the advance's processtick makes it trade_accept; the advance lists those and moves the players
        self.league_call("POST", "mailboxitem/processtick?endoftick=true",
                         {"listString": ["fa_offer_accept", "trade_request", "trade_gm_accept"]})
        self.assertEqual([(m["mailBoxItemId"], json.loads(m["metaData"])) for m in accepted()["mailBoxItem"]],
                         [(1, items)])
        self.assertEqual(len(self.league_call("GET", "mailboxitem/list")[1]["mailBoxItem"]), 1)  # in its place

    def test_trade_reaches_the_recipients_mailbox(self):
        # a trade offer sent to another GM lands in that GM's mailbox: the recipient is the member id the
        # game sent, the asker is the sender, and the mail is unread (the hub only fetches status=unread)
        m9 = self.join(9, 1)
        items = [{"teamid": 0, "playerid": 0, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]
        offer = {"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_TRADE", "senderId": -1,
                 "recipientType": "", "recipientId": m9["id"], "status": "", "metaData": json.dumps(items)}
        item = self.league_call("POST", "trades/add", offer)[1]
        self.assertEqual((item["mailBoxItemType"], item["recipientId"], item["senderId"], item["status"]),
                         ("trade_request", m9["id"], 1, "unread"))  # the sender's member id
        ids = lambda method, who: [m["mailBoxItemId"]
                                   for m in self.league_call(method, "mailboxitem/list?status=unread", who=who)[1]["mailBoxItem"]]
        self.assertIn(item["mailBoxItemId"], ids("GET", 9))  # the recipient's unread mailbox
        self.assertIn(item["mailBoxItemId"],
                      [m["mailBoxItemId"] for m in self.league_call("GET", "mailboxitem/list", who=9)[1]["mailBoxItem"]])

    def test_trade_offer_is_only_its_recipients(self):
        # player report 2026-12-11: an offer fell in every GM's mailbox, and its sender could accept it for the
        # other GM. Sender 7 (commissioner, team 0) offers to 9 (team 1); 8 (team 2) is a third GM.
        m9 = self.join(9, 1)
        self.join(8, 2)
        items = [{"teamid": 0, "playerid": 0, "itemType": 1}, {"teamid": 1, "playerid": 10, "itemType": 1}]
        offer = {"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_TRADE", "senderId": -1,
                 "recipientType": "", "recipientId": m9["id"], "status": "", "metaData": json.dumps(items)}
        tid = self.league_call("POST", "trades/add", offer)[1]["mailBoxItemId"]
        unread = lambda who: self.league_call("GET", "mailboxitem/list?status=unread&count=true", who=who)[1]["number"]
        listed = lambda who, kind: [m["mailBoxItemId"] for m in self.league_call(
            "GET", f"mailboxitem/list?mailBoxItemType={kind}", who=who)[1].get("mailBoxItem", [])]
        self.assertEqual((unread(9), unread(7), unread(8)), (1, 0, 0))  # the hub's mail count
        self.assertEqual((listed(9, "trade_request"), listed(7, "trade_request"), listed(8, "trade_request")),
                         ([tid], [], []))
        # nobody but the recipient accepts it, nor deletes it but its two GMs (and the commissioner)
        self.assertEqual(self.league_call("GET", f"trades/{tid}/accept?personaId=7")[0], 403)
        self.assertEqual(self.league_call("GET", f"trades/{tid}/accept?personaId=8", who=8)[0], 403)
        self.assertEqual(self.league_call("GET", f"mailboxitem/{tid}/delete", who=8)[0], 403)
        self.assertEqual(listed(9, "trade_request"), [tid])
        self.assertEqual(self.league_call("GET", f"trades/{tid}/accept?personaId=9", who=9)[0], 200)
        # accepted: its two GMs and the commissioner see it, and the advance carries it out
        self.assertEqual((listed(9, "trade_gm_accept"), listed(7, "trade_gm_accept"), listed(8, "trade_gm_accept")),
                         ([tid], [tid], []))
        self.league_call("POST", "mailboxitem/processtick?endoftick=true", {"listString": ["trade_gm_accept"]})
        self.assertEqual(listed(7, "trade_accept"), [tid])
        # an offer naming no member goes to the GM of the other team in it (9 offers 8 a trade, team 1 <-> 2)
        items = [{"teamid": 1, "playerid": 10, "itemType": 1}, {"teamid": 2, "playerid": 20, "itemType": 1}]
        offer = dict(offer, recipientId=-1, metaData=json.dumps(items))
        tid = self.league_call("POST", "trades/add", offer, who=9)[1]["mailBoxItemId"]
        self.assertEqual((listed(8, "trade_request"), listed(9, "trade_request"), listed(7, "trade_request")),
                         ([tid], [], []))
        # the sender may still withdraw (delete) his own offer
        self.assertEqual(self.league_call("GET", f"mailboxitem/{tid}/delete", who=9)[0], 200)
        self.assertEqual(listed(8, "trade_request"), [])

    def test_build_your_ai_strategy(self):
        # "Build an AI File": the game loads the team's strategy from info and saves it from update
        info = self.league_call("GET", "team/0/teambyaisettings/info")[1]
        self.assertEqual((info["teamId"], info["defense"], info["competitionId"]), (0, 1, self.league))
        body = {"teamId": 0, "competitionId": 0, "name": "Mine", "defense": 5, "oz_forecheck": 2}
        self.assertEqual(self.league_call("POST", "team/0/teambyaisettings/update", body)[1], {})
        saved = self.league_call("GET", "team/0/teambyaisettings/info")[1]
        self.assertEqual((saved["name"], saved["defense"], saved["oz_forecheck"], saved["competitionId"]),
                         ("Mine", 5, 2, self.league))
        # teamstrategy/list serves the same record
        listed = self.league_call("POST", "teamstrategy/list", {"listTeamId": [0]})[1]["teamstrategy"]
        self.assertEqual([(s["teamId"], s["defense"]) for s in listed], [(0, 5)])
        self.assertEqual(self.league_call("GET", "team/2/teambyaisettings/info")[1], {})  # nobody saved it
        # only the team's GM (or the commissioner) may save it
        self.join(9, 1)
        self.assertEqual(self.league_call("POST", "team/0/teambyaisettings/update",
                                          {"teamId": 0, "defense": 9}, who=9)[0], 403)
        self.assertEqual(self.league_call("POST", "team/1/teambyaisettings/update",
                                          {"teamId": 1, "defense": 9}, who=9)[0], 200)

    def test_waiver_reaches_a_mailbox(self):
        # the game posts a waiver at the end of a tick (waiver/add): a mail item to the member it
        # names (the commissioner), of the type its own processtick lists (waiver_request). It was
        # unhandled, so no waiver ever reached a mailbox.
        commish = next(m for m in self.league_call("GET", "member/list")[1]["member"]
                       if m.get("role") == "commish")
        body = {"mailBoxItemId": -1, "mailBoxItemType": "", "locString": "TXT_UNICORN_WAIVER",
                "senderType": "", "senderId": -1, "recipientType": "", "recipientId": commish["id"],
                "status": "", "metaData": json.dumps([{"teamid": 0, "playerid": 0}])}
        item = self.league_call("POST", "waiver/add?endoftick=true", body)[1]
        self.assertEqual((item["mailBoxItemType"], item["recipientId"], item["senderId"], item["status"]),
                         ("waiver_request", commish["id"], commish["id"], "unread"))
        listed = self.league_call("GET", "mailboxitem/list?mailBoxItemType=waiver_request")[1]["mailBoxItem"]
        self.assertIn(item["mailBoxItemId"], [m["mailBoxItemId"] for m in listed])

    def test_mail_ids_and_deleting_one(self):
        # the game's own mail comes without an id
        self.league_call("POST", "mailboxitem/add", {"mailBoxItem": [{"mailBoxItemType": "fa_offer_accept"}]})
        self.league_call("POST", "mailboxitem/add", {"mailBoxItem": [{"mailBoxItemType": "member_mail"}]})
        mail = self.league_call("GET", "mailboxitem/list")[1]["mailBoxItem"]
        self.assertEqual(sorted(m["mailBoxItemId"] for m in mail), [1, 2])
        self.league_call("GET", "mailboxitem/1/delete")  # one item (it once emptied the whole mailbox)
        mail = self.league_call("GET", "mailboxitem/list")[1]["mailBoxItem"]
        self.assertEqual([m["mailBoxItemId"] for m in mail], [2])
        # ... and without the time it was sent (the mailbox showed -1073742226): now; a time it has stays
        self.assertTrue(all(gmconnected.sent_time_ok(m) and m["creationYear"] >= 2026 for m in mail))
        sent = dict(zip(gmconnected.SENT_FIELDS, (2025, 0, 30, 23, 59, 59)))
        self.league_call("POST", "mailboxitem/add", {"mailBoxItem": [dict(sent, mailBoxItemType="member_mail")]})
        self.league_call("POST", "mailboxitem/add", {"mailBoxItem": [dict(sent, mailBoxItemType="x", creationMonth=12)]})
        mail = self.league_call("GET", "mailboxitem/list")[1]["mailBoxItem"]
        self.assertEqual([m["mailBoxItemId"] for m in mail], [2, 3, 4])  # mail 2 kept (a new one replaced it)
        self.assertEqual(mail[1]["creationYear"], 2025)
        self.assertGreaterEqual(mail[2]["creationYear"], 2026)  # a month past December: replaced

    def test_writes_keep_the_parsed_records(self):
        self.league_call("GET", "team/0/players")  # parsed now
        self.league_call("POST", "player/update/skaters", {"players": [{"bio": {"playerId": 0, "jersey": 77}}]})
        org = {p["bio"]["playerId"]: p for p in self.league_call("GET", "team/0/players")[1]["players"]}
        self.assertEqual((org[0]["bio"]["jersey"], org[0]["bio"]["lastname"]), (77, "N0"))
        self.league_call("GET", "schedule/list?startYear=2015")  # made (and parsed)
        self.league_call("POST", "schedule/add/game", {"league": 0, "homeTeamId": 1, "awayTeamId": 0,
                                                       "year": 2016, "month": 2, "day": 1, "round": 0})
        self.assertEqual(len(self.league_call("GET", "schedule/list")[1]["schedule"]), 3)
        self.assertEqual(self.league_call("GET", "player/0/info")[1]["bio"]["jersey"], 77)

    def test_only_a_few_leagues_stay_parsed(self):
        leagues = [self.league] + [self.call("POST", "protected/global/competition/add", {"name": f"L{n}", "teamid": 0})[1]
                                   ["competitionId"] for n in range(gmconnected.Store.CACHED_LEAGUES + 1)]
        for league in leagues:
            self.call("GET", API.format(league) + "team/0/players")
        cached = {key[0] for key in self.svc.store.cache}
        self.assertEqual(cached, set(leagues[-gmconnected.Store.CACHED_LEAGUES:]))
        self.assertEqual(len(self.call("GET", API.format(leagues[0]) + "team/0/players")[1]["players"]), 4)

    def test_box_scores_feed_the_stats(self):
        box = {"hometeamstats": {"team_id": 0, "year": 0, "league": 0, "reg_w": 1},
               "awayteamstats": {"team_id": 1, "year": 0, "league": 0, "reg_l": 1},
               "homeplayerstats": [{"playerId": 0, "team": 0, "year": 0, "league": 0, "type": 1, "goals": 2}],
               "awayplayerstats": [{"playerId": 10, "team": 1, "year": 0, "league": 0, "type": 1, "goals": 0}]}
        self.league_call("POST", "periodType/season/game/0/boxscore/update", box)
        box["hometeamstats"]["reg_w"] = 2
        box["gameresult"] = {"gameid": 1, "id": 1, "scorehome": 3, "scoreaway": 1, "ppchanceshome": 2}
        self.league_call("POST", "periodType/season/game/1/boxscore/update", box)
        played = self.league_call("POST", "stats/game/list", {"gamestats": [{"gameId": 1}, {"gameId": 2}]})[1]
        self.assertEqual([(g["gameId"], g["scorehome"], g["pphome"]) for g in played["gamestats"]], [(1, 3, 2)])
        teams = self.league_call("POST", "stats/team/key/periodType/season", {"consoleKeys": [0, 150]})[1]["stats"]
        self.assertEqual(sorted((t["team_id"], t.get("reg_w", 0)) for t in teams), [(0, 2), (1, 0)])
        self.assertEqual(self.league_call("POST", "stats/team/key/periodType/playoffs", {"consoleKeys": [0]})[1], {})
        self.assertEqual(self.league_call("GET", "stats/team/key/150/periodType/season")[1]["team_id"], 1)
        # season 2 (year 1): keys + 6, and season 1's records are not in its reply
        box2 = {"hometeamstats": {"team_id": 0, "year": 1, "league": 0, "reg_w": 7},
                "awayteamstats": {"team_id": 1, "year": 1, "league": 0, "reg_l": 7}}
        self.league_call("POST", "periodType/season/game/2/boxscore/update", box2)
        teams = self.league_call("POST", "stats/team/key/periodType/season", {"consoleKeys": [6, 156]})[1]["stats"]
        self.assertEqual(sorted((t["team_id"], t["year"], t.get("reg_w", 0)) for t in teams), [(0, 1, 7), (1, 1, 0)])
        teams = self.league_call("POST", "stats/team/key/periodType/season", {"consoleKeys": [0, 150]})[1]["stats"]
        self.assertEqual(sorted((t["team_id"], t["year"]) for t in teams), [(0, 0), (1, 0)])
        players = self.league_call("POST", "stats/player/periodType/season/year/0/type/single?league=0", {})[1]["stats"]
        self.assertEqual(sorted(p["playerId"] for p in players), [0, 10])

    def test_a_played_game_counts_once(self):
        # Both copies of a played game send its box score; the second's lines count the game again.
        def box(wins, goals):
            return {"hometeamstats": {"team_id": 9, "year": 0, "league": 0, "reg_w": wins, "reg_gf": 3 * wins},
                    "awayteamstats": {"team_id": 24, "year": 0, "league": 0, "reg_l": wins},
                    "homeplayerstats": [{"playerId": 5, "team": 9, "year": 0, "league": 0, "type": 1, "goals": goals}],
                    "gameresult": {"gameid": 19, "id": 19, "scorehome": 3, "scoreaway": 0}}
        self.league_call("POST", "periodType/season/game/19/boxscore/update", box(1, 2))
        self.league_call("POST", "periodType/season/game/19/boxscore/update", box(2, 4))
        teams = self.league_call("POST", "stats/team/key/periodType/season", {"consoleKeys": [9 * 150, 24 * 150]})[1]
        self.assertEqual(sorted((t["team_id"], t.get("reg_w", 0), t.get("reg_l", 0), t.get("reg_gf", 0))
                                for t in teams["stats"]), [(9, 1, 0, 3), (24, 0, 1, 0)])
        players = self.league_call("POST", "stats/player/periodType/season/year/0/type/single?league=0", {})[1]
        self.assertEqual([(p["playerId"], p["goals"]) for p in players["stats"]], [(5, 2)])
        # the next game still counts
        nxt = box(2, 4)
        nxt["gameresult"] = {"gameid": 20, "id": 20, "scorehome": 2, "scoreaway": 1}
        self.league_call("POST", "periodType/season/game/20/boxscore/update", nxt)
        team = self.league_call("GET", "stats/team/key/1350/periodType/season")[1]
        self.assertEqual(team["reg_w"], 2)

    def test_traded_player_has_one_single_stats_line(self):
        # player 0 traded from team 0 to team 1: his next box score carries his season totals with his new team
        for game, team, goals in ((0, 0, 2), (1, 1, 3)):
            box = {"homeplayerstats": [{"playerId": 0, "team": team, "year": 0, "league": 0, "type": 1,
                                        "games": game + 1, "goals": goals}]}
            self.league_call("POST", f"periodType/season/game/{game}/boxscore/update", box)
        for kind in ("single", "aggregate"):
            one = self.league_call("POST", f"stats/player/periodType/season/year/0/type/{kind}?league=0",
                                   {"listPlayerId": [0]})[1]["stats"]
            self.assertEqual([(p["team"], p["goals"]) for p in one], [(1, 3)])
        split = self.league_call("POST", "stats/player/periodType/season/year/0/type/split?league=0",
                                 {"listPlayerId": [0]})[1]["stats"]
        self.assertEqual(sorted(p["team"] for p in split), [0, 1])

    def test_join_and_roles(self):
        # Not invited: a join request in the commissioner's mailbox; the asker is not yet a member.
        asked = self.league_call("GET", "member/2/join", who=8)[1]["member"][0]  # team 2
        self.assertEqual(asked["role"], "pending")
        self.assertNotIn(8, [m["personaid"] for m in self.league_call("GET", "member/list")[1]["member"]])
        self.assertEqual(self.call("GET", "global/competition/list?memberOnly=true", who=8)[1].get("competition", []), [])
        mail = self.league_call("GET", "mailboxitem/list?mailBoxItemType=join")[1]["mailBoxItem"]
        self.assertEqual([(m["senderId"], m["recipientType"], m["metaData"]) for m in mail], [(8, "commish", "2")])
        self.assertEqual(self.league_call("GET", "mailboxitem/list?mailBoxItemType=join", who=8)[1], {})
        self.assertEqual(self.league_call("GET", f"member/{mail[0]['mailBoxItemId']}/approve", who=8)[0], 403)
        # Declined (the mail deleted): he is gone; asking again and accepted: a GM.
        self.league_call("GET", "member/3/join", who=9)
        mail9 = self.league_call("GET", "mailboxitem/list?mailBoxItemType=join")[1]["mailBoxItem"]
        self.league_call("GET", f"mailboxitem/{next(m for m in mail9 if m['senderId'] == 9)['mailBoxItemId']}/delete")
        self.assertIsNone(self.svc.store.db.execute(
            "SELECT 1 FROM gmc_members WHERE league = ? AND persona = 9", (self.league,)).fetchone())
        self.league_call("GET", f"member/{mail[0]['mailBoxItemId']}/approve")
        self.assertEqual(self.league_call("GET", "mailboxitem/list?mailBoxItemType=join")[1], {})
        joined = self.league_call("GET", "member/2/join", who=8)[1]["member"][0]
        self.assertEqual((joined["personaid"], joined["role"], joined["teamid"]), (8, "gm", 2))
        # League Members asks for a team's one member with role=player (Kick and Leave need exactly one), from its
        # cache of the whole list when it has one: every team member is also listed as a "player".
        players = self.league_call("GET", "member/list?teamId=0&role=player")[1]["member"]
        self.assertEqual([(m["personaid"], m["role"]) for m in players], [(7, "player")])
        listed = self.league_call("GET", "member/list")[1]["member"]
        self.assertEqual(sorted((m["personaid"], m["role"]) for m in listed),
                         [(7, "commish"), (7, "gm"), (7, "player"), (8, "gm"), (8, "player")])
        creator = self.league_call("GET", "member/list?role=commish")[1]["member"][0]["personaid"]
        self.assertTrue(self.svc.league_mates(8, creator))
        self.assertFalse(self.svc.league_mates(8, 9))
        # The commissioner's own records: the GM's (team menus), then the commissioner's (Advance).
        self.assertEqual([m["role"] for m in self.league_call("GET", "member/info")[1]["member"]], ["gm", "commish"])
        self.league_call("GET", f"member/{joined['id']}/team/1/update/role/gm")
        gms = self.league_call("GET", "member/list?role=gm")[1]["member"]
        self.assertEqual(sorted(m["teamid"] for m in gms), [0, 1])  # moved to team 1
        self.assertEqual(self.league_call("GET", "info")[1]["competition"]["mbrs"], 2)
        self.assertEqual(len(self.call("GET", "global/competition/list?memberOnly=true", who=8)[1]["competition"]), 1)
        self.league_call("GET", "member/-1/team/1/isCpugame/true/gameStarted/update", who=8)
        self.league_call("GET", "member/-1/team/1/isCpugame/true/gameEnded/update", who=8)
        self.league_call("GET", f"member/{joined['id']}/team/1/isCpugame/false/gameStarted/update")
        me = self.league_call("GET", "member/info", who=8)[1]["member"][0]
        self.assertEqual((me["countcpugamestarted"], me["countcpugameended"], me["counthumangamestarted"]), (1, 1, 1))
        self.assertEqual(self.league_call("GET", f"member/{joined['id']}/delete", who=9)[0], 403)  # not a member
        self.league_call("GET", f"member/{joined['id']}/delete")  # kicked
        self.assertEqual(self.league_call("GET", "info")[1]["competition"]["mbrs"], 1)
        self.assertEqual(self.league_call("GET", "member/2/join", who=8)[1]["member"][0]["role"], "pending")

    def test_invited_friend_joins_a_league_that_takes_requests(self):
        self.svc.store.db.execute("UPDATE gmc_leagues SET settings = ? WHERE id = ?",
                                  (json.dumps({"ispublic": False}), self.league))
        other = self.call("POST", "protected/global/competition/add", {"name": "Other", "teamid": 1},
                          who=5)[1]["competitionId"]
        # Not invited: a join request (pending).
        self.assertEqual(self.league_call("GET", "member/2/join", who=8)[1]["member"][0]["role"], "pending")
        # The commissioner (7) invites 8 and 9 with the game's message, which names the league:
        # 8's waiting request is taken, 9 joins as a GM at once.
        text = "I would like to notify you to play NHL GM Connected with me by joining my new league L."
        self.assertEqual(self.svc.note_invite(7, 8, text), ["L"])
        self.assertEqual(self.svc.note_invite(7, 9, text), ["L"])
        roles = {m["personaid"]: m["role"] for m in self.league_call("GET", "member/list")[1]["member"]
                 if m["role"] != "player"}
        self.assertEqual(roles[8], "gm")
        self.assertEqual(self.league_call("GET", "member/3/join", who=9)[1]["member"][0]["role"], "gm")
        self.assertEqual(self.league_call("GET", "info")[1]["competition"]["mbrs"], 3)
        # Search Leagues lists the leagues a player was invited to first.
        self.assertEqual([c["competitionId"] for c in self.call("GET", "global/competition/list", who=9)[1]["competition"]],
                         [self.league, other])
        # A text that names none of the sender's leagues: the sender's only league.
        self.assertEqual(self.svc.note_invite(5, 10, text), ["Other"])
        self.assertEqual([c["competitionId"] for c in self.call("GET", "global/competition/list", who=10)[1]["competition"]][0],
                         other)
        # Someone who isn't a member invites nobody anywhere.
        self.assertEqual(self.svc.note_invite(11, 12, text), [])

    def test_tunnel_calls_never_wait_for_a_league_request(self):
        # the tunnel thread asks league_mates and note_invite: a long league request holding the
        # store must not freeze every tunneled game
        self.join(8, 2)
        held, release = threading.Event(), threading.Event()

        def long_request():
            with self.svc.store.tx():
                held.set()
                release.wait(10)
        t = threading.Thread(target=long_request)
        t.start()
        held.wait(5)
        try:
            answers = []
            caller = threading.Thread(target=lambda: answers.append(
                (self.svc.league_mates(8, 7), self.svc.note_invite(7, 9, "join my league L"))))
            caller.start()
            caller.join(2)
            self.assertEqual(answers, [(True, ["L"])])
        finally:
            release.set()
            t.join(5)
        def invites():
            with self.svc.store.lock:
                return self.svc.store.db.execute("SELECT sender FROM gmc_invites WHERE persona = 9").fetchall()
        for _ in range(50):  # recorded once the request is done
            if invites():
                break
            threading.Event().wait(0.05)
        self.assertEqual(invites(), [(7,)])

    def test_advance_snapshots_go_once_they_cannot_be_needed(self):
        def snapshot_rows(league):
            return self.svc.store.db.execute("SELECT COUNT(*) FROM gmc_tick_docs WHERE league = ?",
                                             (league,)).fetchone()[0]
        self.league_call("GET", "tickprocessing/start")
        self.assertGreater(snapshot_rows(self.league), 0)
        self.league_call("GET", "tickprocessing/end")  # done: nothing to restore
        self.assertEqual(snapshot_rows(self.league), 0)
        # An advance that never ended (the commissioner's game closed): its snapshot is kept for a
        # restore, until it is a week old at a start.
        other = self.call("POST", "protected/global/competition/add", {"name": "O", "teamid": 0})[1]["competitionId"]
        for league in (self.league, other):
            self.call("GET", API.format(league) + "tickprocessing/start")
        self.svc.store.db.execute("UPDATE gmc_tick_info SET at = ? WHERE league = ?",
                                  (time.time() - 8 * 86400, self.league))
        self.svc.store.close()
        self.svc = gmconnected.GmConnected(os.path.join(self.tmp.name, "gmc.db"), self.svc.template_path,
                                           self.svc.identify)
        self.assertEqual(snapshot_rows(self.league), 0)
        self.assertGreater(snapshot_rows(other), 0)
        self.assertEqual(self.svc.store.db.execute("SELECT league FROM gmc_tick_info").fetchall(), [(other,)])

    def test_posted_news_gets_id_sender_and_time(self):
        post = {"newsItemId": 0, "msgtype": 1, "msg": "hi", "senderId": -1, "recipientType": "gm",
                "competitionId": 1, "lifeSpan": 2, "creationYear": 0, "creationMonth": 0, "creationDay": 0}
        self.join(8, 2)  # only a league's members post to it
        self.league_call("POST", "newsitem/gm/add", {"newsItems": [post]}, who=8)
        self.league_call("POST", "newsitem/gm/add", {"newsItems": [dict(post, msg="again")]}, who=8)
        news = self.league_call("GET", "newsitem/list")[1]["newsItems"]
        self.assertEqual(sorted(n["newsItemId"] for n in news), [1, 2])
        self.assertTrue(all(n["senderId"] == 8 and n["creationYear"] >= 2026 for n in news))
        self.assertTrue(all(0 <= n["creationMonth"] <= 11 for n in news))


class MatchServerLeagueTest(unittest.TestCase):
    def test_league_requests_need_a_game_ticket(self):
        tmp = tempfile.TemporaryDirectory()
        path = os.path.join(tmp.name, "tpl.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(template(), f)
        server = matchserver.MatchServer(os.path.join(tmp.name, "t.db"), "127.0.0.1", 0, tunnel_port=0,
                                         gmc_template=path)
        server.start()
        try:
            base = f"http://127.0.0.1:{server.http_port}"
            server.accounts.register("Alice_1", "correct horse", "127.0.0.1")
            uid = server.accounts._db.execute("SELECT id FROM users WHERE username = 'Alice_1'").fetchone()[0]
            ticket = server.accounts.new_game_ticket(uid)

            def call(headers):
                req = urllib.request.Request(base + "/nhl16_hm/2016/global/competition/list?memberOnly=true",
                                             headers=headers)
                try:
                    with urllib.request.urlopen(req, timeout=5) as r:
                        return r.status, json.loads(r.read())
                except urllib.error.HTTPError as e:
                    return e.code, json.loads(e.read())

            self.assertEqual(call({})[0], 401)
            self.assertEqual(call({"X-RinkSide-Ticket": "nope"})[0], 401)
            self.assertEqual(call({"X-RinkSide-Ticket": ticket}), (200, {"competition": []}))
            # Through Caddy: the game's connection (X-RinkSide-Conn) names its ticketless requests'
            # player; another connection from the same address is nobody, and so is a header that
            # does not match the forwarded address.
            proxied = {"X-Forwarded-For": "192.0.2.5", "X-RinkSide-Conn": "192.0.2.5:4001"}
            self.assertEqual(call(dict(proxied, **{"X-RinkSide-Ticket": ticket}))[0], 200)
            self.assertEqual(call(proxied)[0], 200)
            self.assertEqual(call(dict(proxied, **{"X-RinkSide-Conn": "192.0.2.5:4002"}))[0], 401)
            self.assertEqual(call({"X-Forwarded-For": "192.0.2.6", "X-RinkSide-Conn": "192.0.2.5:4001"})[0], 401)
            # Without the header: nobody (an address is shared by everyone behind it).
            self.assertEqual(call({"X-Forwarded-For": "192.0.2.5"})[0], 401)
            # a player using GM Connected shows as playing it, not "In menus"
            self.assertTrue(server.gmc.in_league(server.accounts.xuid("Alice_1")))
            server.accounts._seen[uid] = ("Alice_1", __import__("time").time())  # signed in
            with urllib.request.urlopen(base + "/api/online", timeout=5) as r:
                online = {p["username"]: p["status"] for p in json.loads(r.read())["players"]}
            self.assertEqual(online["Alice_1"], "Playing GM Connected")
        finally:
            server.stop()
            server.accounts._db.close()
            server.gmc.store.close()
            tmp.cleanup()


class ThirtyTwoTeamTest(unittest.TestCase):
    """A 32-team template (tools/content/gmc_template32.py): only games that run 32 teams, its states, and the
    leagues made on a 30-team template starting again on it."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "tpl.json")
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(template(), f)
        self.db = os.path.join(self.tmp.name, "gmc.db")

    def tearDown(self):
        self.tmp.cleanup()

    def service(self):
        return gmconnected.GmConnected(self.db, self.path, lambda h, ip: int(h.get("X-Who") or 0) or None)

    def call(self, svc, path, body=None, gmc=None):
        headers = {"X-Who": "7"}
        if gmc:
            headers["X-RinkSide-Gmc"] = gmc
        data = json.dumps(body).encode() if body is not None else b""
        return svc.handle("POST" if body is not None else "GET", "/nhl16_hm/2016/" + path, headers, data, "127.0.0.1")

    def make_32(self):
        tpl = template()
        tpl["nhlTeams"] = 32
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(tpl, f)

    def test_old_games_are_kept_out_of_32_team_leagues(self):
        self.make_32()
        svc = self.service()
        try:
            self.assertEqual(self.call(svc, "global/competition/list")[0], 426)
            self.assertEqual(self.call(svc, "global/competition/list", gmc="32")[0], 200)
        finally:
            svc.store.close()

    def test_leagues_of_30_teams_start_again_with_32(self):
        svc = self.service()  # a 30-team template
        league = self.call(svc, "protected/global/competition/add", {"name": "Old", "teamid": 1})[1]["competitionId"]
        svc.store.db.execute("UPDATE gmc_states SET value = 99999 WHERE league = ? AND type = 0", (league,))
        self.call(svc, f"protected/competition/{league}/update",
                  {"tickStartYear": 2015, "tickStartMonth": 9, "tickStartDay": 11})  # the game's posted period
        self.assertIn("tickStartDay", self.call(svc, f"protected/competition/{league}/info")[1]["competition"])
        svc.store.db.execute("INSERT INTO gmc_docs VALUES (?, 'newsItems', '1', '{\"id\": 1}')", (league,))
        svc.store.db.execute("INSERT INTO gmc_docs VALUES (?, 'tradeblock', '1', '{}')", (league,))
        svc.store.db.commit()
        svc.store.close()
        self.make_32()
        svc = self.service()
        try:
            self.assertEqual(svc.restart_for_template(), [league])
            self.assertEqual(svc.restart_for_template(), [])  # once
            db = svc.store.db
            info = json.loads(db.execute("SELECT info FROM gmc_leagues WHERE id = ?", (league,)).fetchone()[0])
            self.assertEqual((info["name"], info["teams"]), ("Old", 32))
            member = json.loads(db.execute("SELECT doc FROM gmc_members WHERE league = ?", (league,)).fetchone()[0])
            self.assertEqual(member["teamid"], 1)
            today = db.execute("SELECT value FROM gmc_states WHERE league = ? AND type = 0 AND tier = 0",
                               (league,)).fetchone()[0]
            self.assertEqual(today, 42271)  # 26 Sep 2015, as a new league's Create League screen sets it
            self.assertEqual((info["tickStartMonth"], info["tickStartDay"]), (8, 25))
            colls = {r[0] for r in db.execute("SELECT DISTINCT coll FROM gmc_docs WHERE league = ?", (league,))}
            self.assertIn("newsItems", colls)
            self.assertNotIn("tradeblock", colls)
            self.assertEqual(db.execute("SELECT value FROM gmc_states WHERE league = ? AND type = 20 AND tier = 0",
                                        (league,)).fetchone()[0], 32)
        finally:
            svc.store.close()


class EntryDraftTest(unittest.TestCase):
    """The Entry Draft: the class (player/draftable), the order the game posts (team/-1/draftpick/update),
    the draft made by the service at the season's end (promoterookies), each owner's own list first."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        tpl = template()
        tpl["players"] = [p for p in tpl["players"] if p["bio"]["teamID"] >= 0][:40]
        for i in range(6):  # prospects of the 2016 draft (year 116)
            p = json.loads(json.dumps(tpl["players"][0]))
            p["bio"].update(playerId=900 + i, teamID=-1, proTeamID=-1, draftTeam=-1, draftYear=116, isDraftable=1)
            (p.get("attributesSkater") or p.get("attributesGoalie"))["p_overall" if "attributesSkater" in p else "g_overall"] = 10 + i
            tpl["players"].append(p)
        tpl["draftpicks"] = [{"competitionId": 0, "consoleKey": 448 + n, "playerIndex": -1, "origTeamId": n,
                              "year": 116, "round": 1, "pickOverAll": n, "owner": n} for n in range(3)]
        self.path = os.path.join(self.tmp.name, "tpl.json")
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(tpl, f)
        self.svc = gmconnected.GmConnected(os.path.join(self.tmp.name, "gmc.db"), self.path,
                                           lambda h, ip: int(h.get("X-Who") or 0) or None)
        self.league = self.call("protected/global/competition/add", {"name": "D", "teamid": 1})[1]["competitionId"]

    def tearDown(self):
        self.svc.store.close()
        self.tmp.cleanup()

    def call(self, path, body=None):
        data = json.dumps(body).encode() if body is not None else b""
        return self.svc.handle("POST" if body is not None else "GET", "/nhl16_hm/2016/" + path, {"X-Who": "7"},
                               data, "127.0.0.1")

    def test_draft(self):
        base = f"protected/competition/{self.league}/"
        ids = self.call(base + "player/draftable/116")[1]["players"]
        self.assertEqual(ids, [905, 904, 903, 902, 901, 900])  # best first
        # the game's order: team 2 first (its own pick keys), team 1 wants 900
        self.call(base + "team/-1/draftpick/update", {"draftPick": [
            {"consoleKey": 9000 + n, "playerIndex": -1, "origTeamId": n, "year": 116, "round": 1,
             "pickOverAll": (n + 1) % 3, "owner": n} for n in range(3)]})
        self.call(base + "draftlist/add", {"draftList": [{"consoleKey": 900, "rank": 1, "teamId": 1}]})
        self.assertEqual(self.call(base + "draftlist/list?teamId=2")[1]["draftList"][0]["consoleKey"], 905)
        self.call(base + "player/rookies/2015/promoterookies")
        picks = {d["origTeamId"]: d for d in self.svc.docs(self.svc.store.db, self.league, "draftPick")}
        self.assertEqual(len(picks), 3)
        self.assertEqual((picks[2]["playerIndex"], picks[0]["playerIndex"], picks[1]["playerIndex"]), (905, 904, 900))
        bio = next(p["bio"] for p in self.svc.docs(self.svc.store.db, self.league, "players") if p["bio"]["playerId"] == 900)
        self.assertEqual((bio["proTeamID"], bio["draftTeam"], bio["draftPosition"], bio["isDraftable"]), (1, 1, 3, 0))
        self.call(base + "player/rookies/2015/promoterookies")  # once
        self.assertEqual(picks[1]["playerIndex"], next(d for d in self.svc.docs(self.svc.store.db, self.league,
                                                                                "draftPick") if d["origTeamId"] == 1)["playerIndex"])


class DraftOrderTest(EntryDraftTest):
    def test_draft(self):  # (the parent's, run there)
        pass

    def test_standings_order_without_the_games_order(self):
        """Nobody opened View Draft Order: the draft goes by the standings, worst team first."""
        base = f"protected/competition/{self.league}/"
        stats = [{"team_id": t, "year": 0, "league": 0, "periodType": "season", "homewins": w, "awaywins": 0}
                 for t, w in ((0, 30), (1, 5), (2, 20))]
        self.svc.put(self.svc.store.db, self.league, "teamstats", stats)
        self.call(base + "player/rookies/2015/promoterookies")
        picks = {d["origTeamId"]: d for d in self.svc.docs(self.svc.store.db, self.league, "draftPick")}
        self.assertEqual((picks[1]["pickOverAll"], picks[2]["pickOverAll"], picks[0]["pickOverAll"]), (0, 1, 2))
        self.assertEqual((picks[1]["playerIndex"], picks[2]["playerIndex"], picks[0]["playerIndex"]), (905, 904, 903))


class NewPlayersTest(EntryDraftTest):
    def test_draft(self):  # (the parent's, run there)
        pass

    def test_new_players_get_ids(self):
        """A new season's prospects (player/skater/add, playerId 0) each get the next free id, read back
        in order; a player 0 already there stays."""
        base = f"protected/competition/{self.league}/"
        db = self.svc.store.db
        before = {p["bio"]["playerId"] for p in self.svc.docs(db, self.league, "players")}
        new = [{"bio": {"playerId": 0, "firstname": n, "lastname": "X"}} for n in ("A", "B")]
        ids = self.call(base + "player/skater/add", {"players": new})[1]["playerIds"]
        self.assertEqual(ids, [max(before) + 1, max(before) + 2])
        after = {p["bio"]["playerId"]: p["bio"] for p in self.svc.docs(db, self.league, "players")}
        self.assertEqual((after[ids[0]]["firstname"], after[ids[1]]["firstname"]), ("A", "B"))
        self.assertEqual(len(after), len(before) + 2)


class ServedRosterTest(unittest.TestCase):
    def test_slots_off_the_team_get_a_dressed_player(self):
        roster = {"numPlayers": 7, "teamId": 0, "playerID": [10, 11, 12, 13, 14, 15, 16],
                  "rosterStatus": [1, 1, 1, 1, 1, 0, 1], "g1": 10, "l1c": 11, "l1lw": 12, "l1rw": 15,
                  "l1ld": 13, "l1rd": 14, "l2c": 16, "pk4_2ld": 0, "pk4_2rd": 0, "pk4_2c": 11, "x1": 11, "x2": -1}
        served = gmconnected.served_roster(roster)
        self.assertEqual((served["pk4_2ld"], served["pk4_2rd"]), (13, 14))
        self.assertEqual(served["l1rw"], 16)  # the scratched player's slot, not the goalie
        self.assertEqual(served["x2"], 12)
        self.assertEqual(roster["pk4_2ld"], 0)  # the stored roster is left alone
        self.assertEqual(served["rosterStatus"], roster["rosterStatus"])  # 7 players: none dressed for them
        dressed = {10, 11, 12, 13, 14, 16}
        self.assertTrue(all(v in dressed for k, v in served.items() if isinstance(v, int)
                            and k not in ("numPlayers", "teamId")))

    def test_the_regular_lines_are_dressed_when_the_count_is_wrong(self):
        ids = list(range(100, 123))
        slots = [f"l{n}{s}" for n in (1, 2, 3, 4) for s in ("c", "lw", "rw")] +             [f"l{n}{s}" for n in (1, 2, 3) for s in ("ld", "rd")] + ["g1", "g2"]
        roster = {"numPlayers": 23, "teamId": 4, "playerID": ids + [-1] * 17,
                  "rosterStatus": [1 if i in (13, 15, 21) else 0 for i in range(23)] + [0] * 17,
                  **{slot: ids[i + 2] for i, slot in enumerate(slots)}}
        status = gmconnected.served_roster(roster)["rosterStatus"]
        self.assertEqual(status[:23], [0, 0] + [1] * 20 + [0])
        self.assertEqual(status[23:], [0] * 17)
        ok = dict(roster, rosterStatus=[1] * 20 + [0] * 20)  # 20 dressed: kept
        self.assertEqual(gmconnected.served_roster(ok)["rosterStatus"], ok["rosterStatus"])

    def test_player_zero_is_an_empty_slot_on_his_own_team(self):
        ids = list(range(0, 23))  # team 0 has player 0 (Anaheim)
        slots = [f"l{n}{s}" for n in (1, 2, 3, 4) for s in ("c", "lw", "rw")] +             [f"l{n}{s}" for n in (1, 2, 3) for s in ("ld", "rd")] + ["g1", "g2"]
        roster = {"numPlayers": 23, "teamId": 0, "playerID": ids + [-1] * 17,
                  "rosterStatus": [1] * 20 + [0] * 20, **{slot: ids[i] for i, slot in enumerate(slots)},
                  "pp1lw": 0, "pk4_2ld": 0}
        served = gmconnected.served_roster(roster)
        lines = [served[s] for s in slots]
        self.assertNotIn(0, lines)
        self.assertEqual(len(set(lines)), 20)
        self.assertNotIn(0, (served["pp1lw"], served["pk4_2ld"]))
        status = served["rosterStatus"]
        self.assertEqual(status[0], 0)
        self.assertEqual(sorted(p for p in ids if status[p] == 1), sorted(lines))
        hurt = gmconnected.served_roster(dict(roster, l1rw=0, rosterStatus=[1] * 3 + [0] + [1] * 17 + [0] * 19),
                                         injured={3})  # an injured player scratched: not put back
        self.assertNotIn(3, [hurt[s] for s in slots])
        self.assertEqual(hurt["rosterStatus"][3], 0)
        self.assertEqual(sum(hurt["rosterStatus"]), 20)


class ServedPlayerTest(unittest.TestCase):
    def test_ratings_fill_the_first_set_and_traits_are_flags(self):
        sk = {"bio": {"playerId": 1}, "attributesSkater": {"delta_p_speed": 0, "p_speed": 50, "p_overall": 40,
                                                          "traits": 5}}
        out = gmconnected.served_player(sk)["attributesSkater"]
        self.assertEqual(out["delta_p_speed"], 50)
        self.assertEqual(out["traits"][:4], [1, 0, 1, 0])
        self.assertEqual(len(out["traits"]), 32)
        self.assertEqual(sk["attributesSkater"]["delta_p_speed"], 0)  # the stored player is left alone
        g = {"bio": {"playerId": 2}, "attributesGoalie": {"delta_g_vision": 0, "g_vision": 44, "traits": [0] * 32}}
        self.assertEqual(gmconnected.served_player(g)["attributesGoalie"]["delta_g_vision"], 44)
        played = {"bio": {"playerId": 3}, "attributesSkater": {"delta_p_speed": 51, "p_speed": 50}}
        self.assertEqual(gmconnected.served_player(played)["attributesSkater"]["delta_p_speed"], 51)


if __name__ == "__main__":
    unittest.main()



class StoreLockTest(unittest.TestCase):
    """A league transaction that fails, in its body or at COMMIT, leaves the store's lock free (a
    failed COMMIT once kept it held and every league request waited until a server restart)."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.store = gmconnected.Store(os.path.join(self.dir.name, "g.db"))

    def tearDown(self):
        self.store.close()
        self.dir.cleanup()

    def in_thread(self, fn):
        """Runs fn on another thread (the lock is an RLock: a leak shows from a second thread)."""
        errors = []

        def go():
            try:
                fn()
            except Exception as e:  # noqa: BLE001
                errors.append(e)
        t = threading.Thread(target=go)
        t.start()
        t.join()
        return errors

    def assert_lock_free(self):
        self.assertTrue(self.store.lock.acquire(timeout=0.5))
        self.store.lock.release()

    def test_error_in_body_rolls_back_and_releases(self):
        def body():
            with self.store.tx() as db:
                db.execute("INSERT INTO gmc_states VALUES (1, 0, 0, 1)")
                raise ValueError("boom")
        self.assertEqual(len(self.in_thread(body)), 1)
        self.assert_lock_free()
        n = self.store.db.execute("SELECT COUNT(*) FROM gmc_states").fetchone()[0]
        self.assertEqual(n, 0)

    def test_failed_commit_releases(self):
        real = self.store.db

        class FailingCommit:
            def __getattr__(self, name):
                return getattr(real, name)

            def execute(self, sql, *args):
                if sql == "COMMIT":
                    raise sqlite3.OperationalError("database or disk is full")
                return real.execute(sql, *args)

        self.store.db = FailingCommit()

        def body():
            with self.store.tx() as db:
                db.execute("INSERT INTO gmc_states VALUES (1, 0, 0, 1)")
        errors = self.in_thread(body)
        self.store.db = real
        self.assertEqual([type(e) for e in errors], [sqlite3.OperationalError])
        self.assert_lock_free()
        self.assertFalse(real.in_transaction)
        with self.store.tx() as db:  # the next request works
            self.assertEqual(db.execute("SELECT COUNT(*) FROM gmc_states").fetchone()[0], 0)


class MemoryTest(unittest.TestCase):
    """What GM Connected hands back to the OS (release_memory): the idle template, evicted leagues,
    and big league requests. Failure mode: a previous test's template timer can call the next test's
    global release_memory spy, falsely reporting that an active template was released."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "tpl.json")
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(template(), f)
        self.svc = gmconnected.GmConnected(os.path.join(self.tmp.name, "gmc.db"), self.path,
                                           lambda h, ip: int(h.get("X-Who") or 0) or None)
        self.trims = 0
        self.real_release = gmconnected.release_memory
        self.real_idle = gmconnected.TEMPLATE_IDLE_SECONDS
        gmconnected.release_memory = self.count_trim

    def tearDown(self):
        with self.svc._template_lock:
            self.svc._template = None  # pending timers must not call the next test's release_memory spy
        gmconnected.release_memory = self.real_release
        gmconnected.TEMPLATE_IDLE_SECONDS = self.real_idle
        self.svc.store.close()
        self.tmp.cleanup()

    def count_trim(self):
        self.trims += 1

    def wait_for(self, done, seconds=5):
        deadline = time.time() + seconds
        while not done() and time.time() < deadline:
            time.sleep(0.02)
        return done()

    def test_release_memory_is_safe_anywhere(self):
        self.assertIsNone(self.real_release())  # malloc_trim on glibc, nothing elsewhere
        self.assertIsNone(self.real_release())

    def test_idle_template_is_dropped_and_its_team_count_kept(self):
        gmconnected.TEMPLATE_IDLE_SECONDS = 0.05
        self.assertEqual(self.svc.nhl_teams(), 2)
        self.assertTrue(self.wait_for(lambda: self.svc._template is None))
        self.assertEqual(self.trims, 1)
        self.assertEqual(self.svc.nhl_teams(), 2)
        self.assertIsNone(self.svc._template)  # every request checks the team count: no parse for it
        self.assertEqual(len(self.svc.template()["teams"]), 4)  # parsed again when it is needed

    def test_template_in_use_is_kept(self):
        gmconnected.TEMPLATE_IDLE_SECONDS = 0.3
        for _ in range(8):  # 0.8 s of use, more than twice the idle limit
            self.assertIsNotNone(self.svc.template())
            time.sleep(0.1)
        self.assertEqual(self.trims, 0)
        self.assertTrue(self.wait_for(lambda: self.svc._template is None))

    def test_evicting_a_league_hands_memory_back(self):
        store = self.svc.store
        store.CACHED_LEAGUES = 1
        store.used(1)
        store.used(1)
        self.assertEqual(self.trims, 0)
        store.used(2)
        self.assertEqual(self.trims, 1)

    def test_big_league_requests_hand_memory_back(self):
        server = matchserver.MatchServer(os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                         gmc_template=self.path)
        server.start()
        try:
            server.accounts.register("Alice_1", "correct horse", "127.0.0.1")
            uid = server.accounts._db.execute("SELECT id FROM users WHERE username = 'Alice_1'").fetchone()[0]
            ticket = server.accounts.new_game_ticket(uid)
            url = f"http://127.0.0.1:{server.http_port}/nhl16_hm/2016/global/competition/list"

            def post(size):
                body = json.dumps({"pad": "x" * size}).encode()
                req = urllib.request.Request(url, data=body, method="POST", headers={"X-RinkSide-Ticket": ticket})
                with urllib.request.urlopen(req, timeout=10) as r:
                    return r.status

            self.assertEqual(post(1000), 200)
            self.assertEqual(self.trims, 0)
            self.assertEqual(post(gmconnected.TRIM_AFTER_BYTES), 200)
            self.assertTrue(self.wait_for(lambda: self.trims == 1))  # trimmed after the answer is written
        finally:
            server.stop()
            server.accounts._db.close()
            server.gmc.store.close()
