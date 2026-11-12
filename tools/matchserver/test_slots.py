"""Blaze slots (blue/green deploys): presence per slot, watcher lists per slot, the update notice.

    python -B -m unittest discover -s tools/matchserver
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import matchserver  # noqa: E402
import test_matchserver  # noqa: E402

GAME = {"id": "501", "mode": "Versus", "players": ["Ann_1", "Ben_1"], "playing": True}


class PresenceSlotsTest(unittest.TestCase):
    def test_slots_merge(self):
        p = matchserver.Presence()
        p.update({"Ann_1": "Playing Versus", "Ben_1": "Playing Versus"},
                 [{"name": "Old room", "members": ["Ann_1"]}], [GAME], slot="a", draining=True)
        p.update({"Cal_1": "Queue: Ranked", "Ann_1": "In menus"},
                 [{"name": "New room", "members": ["Cal_1", "Ben_1"]}],
                 [dict(GAME, id="502", players=["Cal_1"], playing=False)], slot="b")
        self.assertEqual(p.get("cal_1"), "Queue: Ranked")
        self.assertEqual(p.get("ann_1"), "In menus")  # the newer report wins a player both list
        self.assertEqual(p.get("ben_1"), "Playing Versus")
        self.assertEqual(sorted(g["id"] for g in p.games()), ["501", "502"])
        self.assertEqual(sorted(r["name"] for r in p.rooms()), ["New room", "Old room"])
        self.assertEqual(p.game_players(501), frozenset({"ann_1", "ben_1"}))
        self.assertEqual(p.game_of("Cal_1"), 502)
        self.assertTrue(p.game_playing(501))
        self.assertFalse(p.game_playing(502))
        self.assertTrue(p.room_mates("Cal_1", "Ben_1"))
        self.assertEqual(p.queues(), {"Ranked": 1})
        self.assertTrue(p.any_games("a") and p.any_games("b") and p.any_games())
        self.assertFalse(p.any_games("c"))
        # Draining: the slot that reports the player last.
        self.assertTrue(p.draining("BEN_1"))
        self.assertFalse(p.draining("Ann_1"))  # moved to slot b
        self.assertFalse(p.draining("Cal_1"))
        self.assertFalse(p.draining("nobody"))

    def test_a_quiet_slot_expires(self):
        p = matchserver.Presence()
        p.update({"Ann_1": "Playing Versus"}, [], [GAME], slot="a", draining=True)
        p.update({"Cal_1": "In menus"}, [], [], slot="b")
        p._slots["a"]["at"] -= matchserver.PRESENCE_TTL + 1  # slot a exited
        self.assertIsNone(p.get("Ann_1"))
        self.assertEqual(p.games(), [])
        self.assertIsNone(p.game_players(501))
        self.assertFalse(p.draining("Ann_1"))
        self.assertFalse(p.any_games())
        self.assertEqual(p.get("Cal_1"), "In menus")

    def test_rooms_and_games_kept_per_slot(self):
        # A report without rooms or games keeps that slot's last ones, not another slot's.
        p = matchserver.Presence()
        p.update({}, [{"name": "A room", "members": []}], [GAME], slot="a")
        p.update({}, [{"name": "B room", "members": []}], [], slot="b")
        p.update({"Ann_1": "In menus"}, slot="a")
        self.assertEqual(sorted(r["name"] for r in p.rooms()), ["A room", "B room"])
        self.assertEqual([g["id"] for g in p.games()], ["501"])

    def test_snapshot_round_trip(self):
        p = matchserver.Presence()
        p.update({"Ann_1": "Playing Versus"}, [{"name": "R", "members": ["Ann_1", "Ben_1"]}], [GAME],
                 slot="a", draining=True)
        q = matchserver.Presence()
        import json
        q.load(json.loads(json.dumps(p.snapshot())))
        self.assertEqual(q.game_players(501), frozenset({"ann_1", "ben_1"}))
        self.assertTrue(q.game_playing(501) and q.draining("Ann_1") and q.room_mates("ann_1", "BEN_1"))
        self.assertEqual(q.games(), p.games())
        snap = p.snapshot()
        snap["a"]["age"] = matchserver.PRESENCE_TTL + 1  # as old on the tunnel as in the api
        q.load(snap)
        self.assertIsNone(q.game_players(501))


class ServerTest(unittest.TestCase):
    """A match server on loopback, as test_matchserver's (its tests not run again here)."""
    setUp = test_matchserver.MatchServerTest.setUp
    tearDown = test_matchserver.MatchServerTest.tearDown
    call = test_matchserver.MatchServerTest.call
    register = test_matchserver.MatchServerTest.register


class PresenceRouteSlotsTest(ServerTest):
    def post(self, body, slot=None):
        headers = {"X-Server-Key": "blaze-key"}
        if slot:
            headers["X-Blaze-Slot"] = slot
        status, out = self.call("POST", "/api/server/presence", body, headers=headers)
        self.assertEqual(status, 200, out)
        return out

    def test_slot_from_header_or_body(self):
        self.register("Ann_1")
        self.register("Cal_1")
        self.post({"players": {"Ann_1": "Playing Versus"}, "games": [GAME], "draining": True}, slot="a")
        self.post({"players": {"Cal_1": "In menus"}, "games": [], "slot": "b", "draining": False})
        statuses = {p["username"]: p["status"] for p in self.call("GET", "/api/players")[1]["players"]}
        self.assertEqual(statuses, {"Ann_1": "Playing Versus", "Cal_1": "In menus"})
        self.assertEqual(sorted(self.server.presence._slots), ["a", "b"])
        self.assertTrue(self.server.presence.draining("Ann_1"))
        # Slot b's next report leaves slot a's game alone.
        self.post({"players": {}, "games": []}, slot="b")
        self.assertEqual([g["id"] for g in self.call("GET", "/api/lobbies")[1]["games"]], ["501"])

    def test_no_slot_is_todays_behaviour(self):
        self.register("Ann_1")
        self.post({"players": {"Ann_1": "Playing Versus"}, "games": [GAME]})
        self.post({"players": {}, "games": []})
        self.assertEqual(self.server.presence.get("Ann_1"), None)
        self.assertEqual(self.call("GET", "/api/lobbies")[1]["games"], [])
        self.assertEqual(list(self.server.presence._slots), [""])

    def test_outdated_in_the_answer(self):
        self.server.tunnel.outdated_users = lambda: ["Ben_1", "cal_1"]
        self.assertEqual(self.post({"players": {}}, slot="a")["outdated"], ["ben_1", "cal_1"])


class UpdateNoticeTest(ServerTest):
    def notice(self, token=None):
        status, out = self.call("GET", "/api/release?version=0.1.0&platform=windows", token=token)
        self.assertEqual(status, 200, out)
        return out["title"], out["notice"]

    def test_draining_and_outdated_players(self):
        ann, ben, cal = self.register("Ann_1"), self.register("Ben_1"), self.register("Cal_1")
        self.call("POST", "/api/server/presence", {"players": {"Ann_1": "Playing Versus"}, "draining": True},
                  headers={"X-Server-Key": "blaze-key", "X-Blaze-Slot": "a"})
        self.call("POST", "/api/server/presence", {"players": {"Ben_1": "In menus", "Cal_1": "In menus"}},
                  headers={"X-Server-Key": "blaze-key", "X-Blaze-Slot": "b"})
        self.server.tunnel.outdated_users = lambda: ["Cal_1"]
        ready = ("Update ready", "Finish your match, then restart RinkSide.")
        self.assertEqual(self.notice(ann), ready)   # on the draining slot
        self.assertEqual(self.notice(cal), ready)   # outdated game
        self.assertEqual(self.notice(ben), ("", ""))
        self.assertEqual(self.notice(), ("", ""))    # no sign-in: today's answer
        self.assertEqual(self.notice("not-a-token"), ("", ""))
        # Slot a exits: Ann is no longer on a draining slot.
        self.server.presence._slots["a"]["at"] -= matchserver.PRESENCE_TTL + 1
        self.assertEqual(self.notice(ann), ("", ""))
        # A restart warning still adds its sentence.
        self.server.restart.set(10)
        title, text = self.notice(cal)
        self.assertEqual((title, text), ("Update ready", "Finish your match, then restart RinkSide. "
                                                         "The servers restart in 10 minutes."))


class ObserverSlotsTest(unittest.TestCase):
    def test_blaze_apis(self):
        from spectate import blaze_apis
        self.assertEqual(blaze_apis("http://192.0.2.1:8082/nhl14"), {"": "http://192.0.2.1:8082/nhl14"})
        self.assertEqual(blaze_apis("a=http://192.0.2.1:8082/nhl14, b=http://192.0.2.1:8083/nhl14"),
                         {"a": "http://192.0.2.1:8082/nhl14", "b": "http://192.0.2.1:8083/nhl14"})
        self.assertEqual(blaze_apis(None), {})

    def test_polled_and_routed_per_slot(self):
        import tempfile
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        server = matchserver.MatchServer(os.path.join(tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                         blaze_api="a=http://192.0.2.1:8082/nhl14,b=http://192.0.2.1:8083/nhl14",
                                         observer_key="YOUR_OBSERVER_KEY_HERE")
        self.addCleanup(server.accounts._db.close)
        self.addCleanup(server.http.server_close)
        asked = []
        lists = {"http://192.0.2.1:8082/nhl14": {"501": {"delay": 30, "mode": "versus", "watchers": ["@O1"]}},
                 "http://192.0.2.1:8083/nhl14": {"502": {"delay": 0, "mode": "teamplay", "watchers": []}}}
        for slot, o in server.observers.slots.items():
            o._call = lambda path, o=o: asked.append(o.base) or (200, lists[o.base])
        # Only slot a lists a game: only slot a is asked.
        server.presence.update({}, games=[GAME], slot="a")
        server.presence.update({}, games=[], slot="b")
        for o in server.observers.slots.values():
            if o.active():
                o.poll()
        self.assertEqual(asked, ["http://192.0.2.1:8082/nhl14"])
        server.presence.update({}, games=[dict(GAME, id="502")], slot="b")
        for o in server.observers.slots.values():
            if o.active():
                o.poll()
        self.assertEqual(server.observers.slot_of("501"), "a")
        self.assertEqual(server.observers.slot_of("502"), "b")
        self.assertEqual(server.observers.delay("501"), 30)
        self.assertEqual(server.observers.watchable("502")["mode"], "teamplay")
        self.assertEqual(server.observers.watchers("501"), ["@O1"])
        self.assertIsNone(server.observers.watchable("503"))
        # Slot a drains: its game is no longer offered (watchers sign in to slot b), slot b's is.
        self.assertTrue(server.observers.can_watch("501"))
        server.presence.update({}, games=[GAME], slot="a", draining=True)
        self.assertFalse(server.observers.can_watch("501"))
        self.assertTrue(server.observers.can_watch("502"))
        self.assertEqual(server.observers.delay("501"), 30)   # the rink keeps its delay
        self.assertFalse(server.observers.can_watch("503"))

    def test_one_url_is_todays_observers(self):
        import tempfile
        from spectate import Observers
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        server = matchserver.MatchServer(os.path.join(tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                         blaze_api="http://192.0.2.1:8082/nhl14", observer_key="YOUR_OBSERVER_KEY_HERE")
        self.addCleanup(server.accounts._db.close)
        self.addCleanup(server.http.server_close)
        self.assertIs(type(server.observers), Observers)
        server.presence.update({}, games=[GAME], slot="a")  # a slot's game still turns the poll on
        self.assertTrue(server.observers.active())


class WatchDrainingSlotTest(ServerTest):
    """The Watch button and POST /api/spectate leave a draining slot's games out."""

    def setUp(self):
        import tempfile
        self.tmp = tempfile.TemporaryDirectory()
        self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0,
                                              server_key="blaze-key", tunnel_port=0,
                                              blaze_api="a=http://192.0.2.1:8082/nhl14,b=http://192.0.2.1:8083/nhl14",
                                              observer_key="YOUR_OBSERVER_KEY_HERE")
        lists = {"a": {"501": {"delay": 0, "mode": "teamplay", "watchers": []}},
                 "b": {"502": {"delay": 0, "mode": "teamplay", "watchers": []}}}
        for slot, o in self.server.observers.slots.items():
            o._call = lambda path, slot=slot: (200, lists[slot])
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"

    def report(self, slot, game, draining):
        self.call("POST", "/api/server/presence", {"players": {}, "games": [game], "draining": draining},
                  headers={"X-Server-Key": "blaze-key", "X-Blaze-Slot": slot})
        self.server.observers.slots[slot].poll()

    def test_draining_slot_not_offered(self):
        viewer = self.register("Dee_1")
        self.report("a", GAME, False)
        self.report("b", dict(GAME, id="502", players=["Cal_1", "Eve_1"]), False)
        watchable = lambda: {g["id"]: g["watchable"] for g in self.call("GET", "/api/lobbies")[1]["games"]}
        self.assertEqual(watchable(), {"501": True, "502": True})
        self.report("a", GAME, True)
        self.assertEqual(watchable(), {"501": False, "502": True})
        status, out = self.call("POST", "/api/spectate", {"gameId": "501"}, token=viewer)
        self.assertEqual(status, 404, out)
        status, out = self.call("POST", "/api/spectate", {"gameId": "502"}, token=viewer)
        self.assertEqual(status, 200, out)


if __name__ == "__main__":
    unittest.main()
