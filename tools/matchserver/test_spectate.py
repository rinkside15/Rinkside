"""Checks for spectate.py: python -m unittest test_spectate (from tools/matchserver)."""

import json
import unittest

import spectate
from spectate import Observers, RemoteSpectate, RinkFeed, SpectateError, clean_batch


def sample(**over):
    s = {"puck": [1.0, 0.1, -2.0], "players": [[0, 3, 4.5, -1.25], [1, 19, -10, 6]],
         "score": [1, 2], "period": 2, "clock": 754}
    s.update(over)
    return s


class FakeObservers(Observers):
    def __init__(self, answers):
        super().__init__("http://192.0.2.1:8082/nhl14", "YOUR_OBSERVER_KEY_HERE")
        self.answers = answers

    def _call(self, path):
        assert path == "/spectatable"
        return self.answers.pop(0)


GAME_42 = {"delay": 0, "mode": "teamplay", "watchers": ["@Observer1", "@Observer2"]}


class WatchableTest(unittest.TestCase):
    def test_spectatable(self):
        o = FakeObservers([(200, {"42": GAME_42, "bad": GAME_42, "43": "x"})])
        o.poll()
        self.assertEqual(o.watchable("42"), GAME_42)
        self.assertEqual(o.watchers("42"), ["@Observer1", "@Observer2"])
        self.assertEqual(o.delay("42"), 0)
        self.assertIsNone(o.watchable("43"))
        self.assertEqual(o.watchers("7"), [])

    def test_delay_from_server(self):
        o = FakeObservers([(200, {"42": dict(GAME_42, delay=5)}), (200, {"42": dict(GAME_42, delay="x")})])
        o.poll()
        self.assertEqual(o.delay("42"), 5)
        o.poll()
        self.assertEqual(o.delay("42"), 0)
        self.assertEqual(o.delay("7"), 0)

    def test_failed_poll_keeps_the_last_list(self):
        o = FakeObservers([(200, {"42": GAME_42}), (0, None)])
        o.poll()
        o.poll()
        self.assertIsNotNone(o.watchable("42"))

    def test_off_without_key(self):
        self.assertFalse(Observers("http://192.0.2.1:8082/nhl14", None).enabled)


class RemoteSpectateTest(unittest.TestCase):
    def test_flow(self):
        r = RemoteSpectate()
        self.assertEqual(r.status(1)["state"], "none")
        sent = r.request(1, "42", "teamplay", now=100)
        self.assertEqual(sent["status"], "no_client")             # its game never polled
        self.assertEqual(r.status(1, now=101)["state"], "waiting")
        p = r.pending(1, now=105)                                  # the game opens and polls
        self.assertEqual(p, {"id": sent["id"], "gameId": "42", "mode": "teamplay"})
        self.assertIsNone(r.pending(1, now=106))                   # taken once
        self.assertEqual(r.status(1, now=107), {"id": sent["id"], "gameId": "42", "state": "joining", "client": True})
        self.assertFalse(r.ack(1, "other", "joined"))
        self.assertFalse(r.ack(1, sent["id"], "maybe"))
        self.assertTrue(r.ack(1, sent["id"], "joined"))
        self.assertEqual(r.status(1, now=108)["state"], "joined")

    def test_sent_when_client_open(self):
        r = RemoteSpectate()
        r.pending(1, now=100)
        self.assertEqual(r.request(1, "42", "versus", now=110)["status"], "sent")
        self.assertEqual(r.request(1, "42", "versus", now=200)["status"], "no_client")

    def test_expiry(self):
        r = RemoteSpectate()
        r.request(1, "42", "teamplay", now=100)
        self.assertEqual(r.status(1, now=100 + spectate.SPECTATE_TTL + 1)["state"], "expired")
        self.assertIsNone(r.pending(1, now=100 + spectate.SPECTATE_TTL + 1))

    def test_new_request_replaces_old(self):
        r = RemoteSpectate()
        first = r.request(1, "42", "teamplay", now=100)
        second = r.request(1, "43", "teamplay", now=101)
        self.assertNotEqual(first["id"], second["id"])
        self.assertEqual(r.pending(1, now=102)["gameId"], "43")
        self.assertFalse(r.ack(1, first["id"], "joined"))

    def test_accounts_apart(self):
        r = RemoteSpectate()
        r.request(1, "42", "teamplay", now=100)
        self.assertIsNone(r.pending(2, now=101))
        self.assertEqual(r.status(2, now=101)["state"], "none")


class SpectateRoutesTest(unittest.TestCase):
    """POST /api/spectate .. GET /api/spectate/status through the real HTTP server."""

    def setUp(self):
        import os
        import tempfile
        import matchserver
        self.tmp = tempfile.TemporaryDirectory()
        self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                              blaze_api="http://192.0.2.1:8082/nhl14",
                                              observer_key="YOUR_OBSERVER_KEY_HERE")
        self.server.observers.poll = lambda: None  # no Blaze server here: the list is set below
        self.server.observers._games = {"42": dict(GAME_42)}
        self.server.observers._games_at = 1e12
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"

    def tearDown(self):
        self.server.stop()
        self.server.accounts._db.close()
        self.tmp.cleanup()

    def call(self, method, path, body=None, token=None):
        import urllib.error
        import urllib.request
        req = urllib.request.Request(self.base + path, method=method,
                                     data=json.dumps(body).encode() if body is not None else None)
        req.add_header("Content-Type", "application/json")
        if token:
            req.add_header("Authorization", f"Bearer {token}")
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                raw = r.read()
                return r.status, json.loads(raw) if raw else None
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def test_watch_flow(self):
        status, b = self.call("POST", "/api/register", {"username": "user_1", "password": "correct horse"})
        token = b["token"]
        self.assertEqual(self.call("POST", "/api/spectate", {"gameId": "42"})[0], 401)
        self.assertEqual(self.call("POST", "/api/spectate", {"gameId": "7"}, token)[0], 404)
        status, sent = self.call("POST", "/api/spectate", {"gameId": "42"}, token)
        self.assertEqual((status, sent["status"]), (200, "no_client"))
        status, p = self.call("GET", "/api/spectate/pending", token=token)   # the game's poll
        self.assertEqual((status, p["gameId"], p["mode"]), (200, "42", "teamplay"))
        self.assertEqual(self.call("GET", "/api/spectate/pending", token=token), (204, None))
        self.assertEqual(self.call("POST", "/api/spectate/ack", {"id": p["id"], "result": "nope"}, token)[0], 400)
        self.assertEqual(self.call("POST", "/api/spectate/ack", {"id": p["id"], "result": "busy"}, token)[0], 200)
        status, s = self.call("GET", "/api/spectate/status", token=token)
        self.assertEqual((s["state"], s["client"]), ("busy", True))
        self.assertEqual(self.call("POST", "/api/spectate", {"gameId": "42"}, token)[1]["status"], "sent")

    def test_rate_limit(self):
        import matchserver
        _, b = self.call("POST", "/api/register", {"username": "user_2", "password": "correct horse"})
        for _ in range(matchserver.SPECTATES_PER_ACCOUNT):
            self.assertEqual(self.call("POST", "/api/spectate", {"gameId": "42"}, b["token"])[0], 200)
        self.assertEqual(self.call("POST", "/api/spectate", {"gameId": "42"}, b["token"])[0], 429)

    def test_lobbies_mark_watchable(self):
        # Presence knows no games here, so /api/lobbies lists none; the flag comes from Observers.
        self.assertTrue(self.server.observers.watchable("42"))
        self.assertIsNone(self.server.observers.watchable("7"))


class BatchTest(unittest.TestCase):
    def test_clean(self):
        b = clean_batch({"t": 100, "hz": 10, "samples": [sample()], "extra": 1})
        self.assertEqual(b, {"t": 100, "hz": 10, "samples": [sample()]})

    def test_unknowns_become_null(self):
        b = clean_batch({"t": 1, "hz": 10, "samples": [sample(score=None, period=None, clock=None)]})
        self.assertEqual(b["samples"][0]["score"], None)
        b = clean_batch({"t": 1, "hz": 10, "samples": [sample(puck=[1, 2, 1e9])]})
        self.assertIsNone(b["samples"][0]["puck"])

    def test_refused(self):
        for bad in ({}, {"t": -1, "hz": 10, "samples": [sample()]}, {"t": 1, "hz": 0, "samples": [sample()]},
                    {"t": 1, "hz": 10, "samples": []}, {"t": 1, "hz": 10, "samples": [sample(players=[[2, 1, 0, 0]])]},
                    {"t": 1, "hz": 10, "samples": [sample(players=[[0, 1, 0, 0]] * 41)]}):
            self.assertIsNone(clean_batch(bad), bad)


class FeedTest(unittest.TestCase):
    def test_delay_and_ingest(self):
        f = RinkFeed("YOUR_RINK_KEY_HERE")
        self.assertTrue(f.check_key("YOUR_RINK_KEY_HERE"))
        self.assertFalse(f.check_key("wrong"))
        raw = json.dumps({"t": 5, "hz": 10, "samples": [sample()]}).encode()
        self.assertEqual(f.ingest("42", raw), 1)
        self.assertTrue(f.live("42"))
        self.assertEqual(f.due("42", 0, 30), [])  # a game with a delay: held back
        self.assertEqual(len(f.due("42", 0, 0)), 1)
        with self.assertRaises(SpectateError):
            f.ingest("42", b"{}")
        with self.assertRaises(SpectateError):
            f.ingest("../x", raw)

    def test_stream_ends_when_quiet(self):
        f = RinkFeed("k")
        f.ingest("42", json.dumps({"t": 5, "hz": 10, "samples": [sample()]}).encode())
        f._last["42"] -= spectate.RINK_IDLE + 1  # gone quiet
        out = []
        f.stream("42", 0, out.append)
        text = b"".join(out).decode()
        self.assertIn("data: {", text)
        self.assertTrue(text.endswith("event: end\ndata: {}\n\n"))


if __name__ == "__main__":
    unittest.main()
