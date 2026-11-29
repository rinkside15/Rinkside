"""Deleting GM Connected leagues: by their commissioner (launcher, /api/gmc/leagues) and when unused."""
import gzip
import json
import os
import sqlite3
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gmconnected  # noqa: E402
import matchserver  # noqa: E402
from test_gmconnected import API, template  # noqa: E402

LEAGUE_TABLES = ("gmc_leagues", "gmc_members", "gmc_states", "gmc_docs", "gmc_tick_docs", "gmc_tick_states",
                 "gmc_tick_info", "gmc_fixes", "gmc_invites")
DAY = 86400


class DeleteTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "tpl.json.gz")
        with gzip.open(self.path, "wt", encoding="utf-8") as f:
            json.dump(template(), f)
        self.db = os.path.join(self.tmp.name, "gmc.db")
        self.svc = self.service()

    def service(self):
        return gmconnected.GmConnected(self.db, self.path, lambda h, ip: int(h.get("X-Who") or 0) or None)

    def tearDown(self):
        self.svc.store.close()
        self.tmp.cleanup()

    def call(self, method, path, body=None, who=7):
        data = json.dumps(body).encode() if body is not None else b""
        return self.svc.handle(method, "/nhl16_hm/2016/" + path, {"X-Who": str(who)}, data, "127.0.0.1")

    def create(self, who=7, name="L"):
        return self.call("POST", "protected/global/competition/add", {"name": name, "teamid": 0}, who)[1]["competitionId"]

    def rows(self, league):
        db = self.svc.store.db
        return {t: db.execute(f"SELECT COUNT(*) FROM {t} WHERE {'id' if t == 'gmc_leagues' else 'league'} = ?",
                              (league,)).fetchone()[0] for t in LEAGUE_TABLES}

    def advance(self, league, who=7):
        self.call("POST", API.format(league) + "tickprocessing/start", {}, who)

    def test_the_commissioner_deletes_every_record_of_his_league_only(self):
        mine, other = self.create(), self.create(name="Other")
        self.call("POST", API.format(mine) + "member/1/join", {}, who=8)  # a GM
        self.advance(mine)  # an advance that never ended: its snapshot too
        self.svc.store.db.execute("INSERT OR REPLACE INTO gmc_invites VALUES (?, 9, 7, 0)", (mine,))
        self.call("GET", API.format(mine) + "team/info")  # parsed records cached
        self.assertTrue(all(self.rows(mine)[t] for t in ("gmc_leagues", "gmc_members", "gmc_docs", "gmc_tick_docs",
                                                          "gmc_invites")))
        before_other = self.rows(other)

        self.assertEqual(self.svc.delete_league(mine, 8), "commissioner only")  # a GM may not
        self.assertEqual(self.svc.delete_league(mine, 9), "commissioner only")  # nor a stranger
        self.assertEqual(self.svc.delete_league(999, 7), "no such league")
        self.assertEqual(self.rows(mine)["gmc_leagues"], 1)

        self.assertIsNone(self.svc.delete_league(mine, 7))
        self.assertEqual(self.rows(mine), dict.fromkeys(LEAGUE_TABLES, 0))
        self.assertEqual(self.rows(other), before_other)
        self.assertFalse([k for k in self.svc.store.cache if k[0] == mine])
        self.assertNotIn(mine, self.svc.store.recent)
        self.assertEqual(self.call("GET", API.format(mine) + "info")[0], 404)
        listed = self.call("GET", "global/competition/list?memberOnly=true", who=8)[1]["competition"]
        self.assertEqual(listed, [])

    def test_a_deleted_league_frees_its_commissioners_place(self):
        leagues = [self.create(name=str(i)) for i in range(gmconnected.MAX_LEAGUES_EACH)]
        self.assertEqual(self.call("POST", "protected/global/competition/add", {"name": "x"})[0], 403)
        self.svc.delete_league(leagues[0], 7)
        self.assertEqual(self.call("POST", "protected/global/competition/add", {"name": "x"})[0], 200)

    def test_a_commissioner_sees_his_leagues_and_when_they_go(self):
        mine = self.create(name="Mine")
        self.create(who=8, name="Not mine")
        self.call("POST", API.format(mine) + "member/1/join", {}, who=8)
        listed = self.svc.commissioner_leagues(7)
        self.assertEqual([(x["id"], x["name"], x["members"]) for x in listed], [(mine, "Mine", 2)])
        self.assertAlmostEqual(listed[0]["deletes_at"] - listed[0]["advanced"], gmconnected.UNUSED_DAYS * DAY)
        self.assertEqual([x["name"] for x in self.svc.commissioner_leagues(8)], ["Not mine"])

    def test_an_unused_league_goes_after_unused_days(self):
        old, advanced, new = self.create(name="old"), self.create(name="advanced"), self.create(name="new")
        now = time.time()
        later = now + gmconnected.UNUSED_DAYS * DAY + 60
        db = self.svc.store.db
        db.execute("UPDATE gmc_leagues SET created = ?, advanced = ? WHERE id IN (?, ?)",
                   (now - 200 * DAY, now - 200 * DAY, old, advanced))
        self.advance(advanced)  # its advance counts, not when it was made
        db.execute("UPDATE gmc_leagues SET advanced = advanced + ? WHERE id = ?", (later - now - DAY, advanced))
        db.execute("UPDATE gmc_leagues SET created = ?, advanced = ? WHERE id = ?", (later - DAY, later - DAY, new))
        self.assertEqual(self.svc.drop_unused(later), [old])
        self.assertEqual(self.rows(old), dict.fromkeys(LEAGUE_TABLES, 0))
        self.assertEqual(self.rows(advanced)["gmc_leagues"], 1)
        self.assertEqual(self.rows(new)["gmc_leagues"], 1)

    def test_leagues_from_before_get_the_whole_time_from_now(self):
        league = self.create()
        self.svc.store.close()
        # A database from before this change: no "advanced" column, a league made long ago.
        raw = sqlite3.connect(self.db)
        raw.execute("ALTER TABLE gmc_leagues DROP COLUMN advanced")
        raw.execute("UPDATE gmc_leagues SET created = ?", (time.time() - 400 * DAY,))
        raw.commit()
        raw.close()
        self.svc = self.service()  # its start drops unused leagues: not this one
        self.assertEqual(self.rows(league)["gmc_leagues"], 1)
        self.assertEqual(self.svc.drop_unused(time.time() + (gmconnected.UNUSED_DAYS - 1) * DAY), [])
        self.assertEqual(self.svc.drop_unused(time.time() + (gmconnected.UNUSED_DAYS + 1) * DAY), [league])

    def test_the_check_runs_again_while_the_server_runs(self):
        calls = []
        self.svc.drop_unused = lambda now=None: calls.append(now) or []
        self.svc._check_unused_later(0.05)
        time.sleep(0.3)
        self.assertGreaterEqual(len(calls), 1)


class LeaguesApiTest(unittest.TestCase):
    def test_list_and_delete_through_the_launchers_api(self):
        tmp = tempfile.TemporaryDirectory()
        path = os.path.join(tmp.name, "tpl.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(template(), f)
        server = matchserver.MatchServer(os.path.join(tmp.name, "t.db"), "127.0.0.1", 0, tunnel_port=0,
                                         gmc_template=path)
        server.start()
        try:
            tokens = {}
            for name in ("user_1", "user_3"):
                server.accounts.register(name, "correct horse", "127.0.0.1")
                tokens[name], _ = server.accounts.login(name, "correct horse")
            # A renamed commissioner: the league service knows him by his sign-up name (Accounts.xuid).
            uid = server.accounts._db.execute("SELECT id FROM users WHERE username = 'user_1'").fetchone()[0]
            server.accounts.rename(uid, "user_2")
            persona = matchserver.xuid_for("user_1")
            league = server.gmc.create({"name": "Mine", "teamid": 0}, persona)

            def call(method, rest="", who="user_1"):
                req = urllib.request.Request(f"http://127.0.0.1:{server.http_port}/api/gmc/leagues{rest}",
                                             method=method, headers={"Authorization": f"Bearer {tokens[who]}"})
                try:
                    with urllib.request.urlopen(req, timeout=10) as r:
                        return r.status, json.loads(r.read())
                except urllib.error.HTTPError as e:
                    return e.code, json.loads(e.read())

            status, body = call("GET")
            self.assertEqual(status, 200)
            self.assertEqual([x["name"] for x in body["leagues"]], ["Mine"])
            self.assertEqual(body["unused_days"], gmconnected.UNUSED_DAYS)
            self.assertEqual(call("GET", who="user_3")[1]["leagues"], [])
            self.assertEqual(call("DELETE", f"/{league}", who="user_3")[0], 403)
            self.assertEqual(call("DELETE", "/abc")[0], 404)
            self.assertEqual(call("DELETE", f"/{league}"), (200, {}))
            self.assertEqual(call("DELETE", f"/{league}")[0], 404)
            self.assertEqual(call("GET")[1]["leagues"], [])
        finally:
            server.stop()
            server.accounts._db.close()
            server.gmc.store.close()
            tmp.cleanup()


if __name__ == "__main__":
    unittest.main()
