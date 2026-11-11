"""Tests for telemetry.py and its endpoints in matchserver.py.

    python -m unittest discover -s tools/matchserver -v
"""

import http.client
import json
import os
import pathlib
import socket
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import matchserver  # noqa: E402
import telemetry  # noqa: E402

PLAYER = {"v": 1, "src": "relay", "game": 42, "ts": 1_700_000_000_000, "kind": "player", "slot": 0,
          "interval_s": 10, "rtt_ms": 60, "jitter_ms": 4, "resend_requests": 0, "arrival_offset_ms_p50": -3}
BOARD = {"away": "NOWL", "home": "DOGS", "away_score": 0, "home_score": 0, "period": "1", "clock": "20:00"}


class TelemetryTest(unittest.TestCase):
    def test_valid(self):
        self.assertTrue(telemetry.valid(PLAYER))
        self.assertTrue(telemetry.valid({"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event",
                                         "event": "join", "slot": 3, "detail": {"team": "home"}}))
        self.assertTrue(telemetry.valid({"v": 1, "src": "relay", "game": 42, "ts": 1, "kind": "ticks",
                                         "ticks": 300, "interval_ms_p99": 34.1}))
        for bad in (dict(PLAYER, v=2), dict(PLAYER, v=True), dict(PLAYER, src="client"), dict(PLAYER, game="42"),
                    dict(PLAYER, game=0), dict(PLAYER, kind="other"), dict(PLAYER, rtt_ms=-1),
                    dict(PLAYER, rtt_ms=float("nan")), dict(PLAYER, rtt_ms="60"), dict(PLAYER, ip="192.0.2.1"),
                    dict(PLAYER, slot=None), {k: v for k, v in PLAYER.items() if k != "ts"}, [], "x",
                    {"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "dance"},
                    {"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "kick",
                     "reason": "from 192.0.2.1"},
                    {"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "join",
                     "detail": {"peer": "2001:db8::1"}}):
            self.assertFalse(telemetry.valid(bad), bad)

    def test_grade(self):
        self.assertEqual(telemetry.grade(79, 9, 0.9), "good")
        self.assertEqual(telemetry.grade(80, 9, 0.9), "fair")
        self.assertEqual(telemetry.grade(149, 24, 2.9), "fair")
        self.assertEqual(telemetry.grade(60, 4, 3), "poor")
        # 30 resend requests in 10 s of 30 Hz ticks: 10%.
        self.assertEqual(telemetry.loss_pct({"interval_s": 10, "resend_requests": 30}), 10.0)
        self.assertEqual(telemetry.loss_pct({"interval_s": 10}), 0.0)

    def test_robust_summary(self):
        # One account uploading a lot of huge values moves nothing.
        s = telemetry.robust_summary({1: [50, 52], 2: [60], 3: [55], 4: [58], 5: [9999] * 100})
        self.assertEqual((s["accounts"], s["dropped"], s["p50"]), (4, 1, 56.5))
        self.assertEqual(telemetry.robust_summary({}), {"accounts": 0, "dropped": 0, "p50": None, "mean": None})

    def test_robust_summary_mostly_equal(self):
        # Most accounts at 0 makes the IQR 0: the few with resends must still count.
        s = telemetry.robust_summary({i: [0] for i in range(20)} | {30: [1], 31: [3], 32: [5]})
        self.assertEqual((s["accounts"], s["dropped"]), (23, 0))
        self.assertGreater(s["mean"], 0)

    def test_valid_strict(self):
        ev = {"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "join"}
        self.assertFalse(telemetry.valid(dict(ev, detail={"port": 3659})))
        self.assertFalse(telemetry.valid(dict(ev, detail={"Host": "relay.example.invalid"})))
        with tempfile.TemporaryDirectory() as tmp:
            t = telemetry.Telemetry(pathlib.Path(tmp))
            body = json.dumps(dict(ev, detail={"x": 1})).replace('"x": 1', '"x": NaN').encode()
            self.assertEqual(t.ingest(body), (0, 1))

    def test_netstats_past_a_day_are_dropped_from_memory(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = telemetry.Telemetry(pathlib.Path(tmp))
            now = 1_700_000_000.0
            t.netstats(1, {"rtt_ms": 90}, now - telemetry.NETSTATS_TTL - 1)
            t.netstats(1, {"rtt_ms": 50}, now - 60)
            t.netstats(2, {"rtt_ms": 40}, now)
            self.assertEqual([line["stats"]["rtt_ms"] for line in t._netstats], [50, 40])

    def test_retention_only_own_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            other = pathlib.Path(tmp, "backup-2000-01-01.jsonl")
            other.write_text("x")
            telemetry.Telemetry(pathlib.Path(tmp), days=1).ingest(json.dumps(PLAYER).encode(), 1_700_000_000.0)
            self.assertTrue(other.exists())

    def test_ingest_and_retention(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = telemetry.Telemetry(pathlib.Path(tmp), days=2)
            old = pathlib.Path(tmp, "telemetry-2000-01-01.jsonl")
            old.write_text("{}\n")
            body = (json.dumps(PLAYER) + "\n\nnot json\n" + json.dumps(dict(PLAYER, ip="192.0.2.1")) + "\n").encode()
            now = 1_700_000_000.0
            self.assertEqual(t.ingest(body, now), (1, 2))
            self.assertFalse(old.exists())
            day = pathlib.Path(tmp, "telemetry-2023-11-14.jsonl")
            self.assertEqual([json.loads(x) for x in day.read_text().splitlines()], [PLAYER])
            q = t.quality(42, now + 1)
            self.assertEqual(q["players"], [{"slot": 0, "team": None, "grade": "good", "rtt_ms": 60, "jitter_ms": 4,
                                             "loss_pct": 0.0}])
            # A Blaze event naming the slot's side maps it.
            t.ingest(json.dumps({"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "join",
                                 "slot": 0, "detail": {"team": "away"}}).encode(), now)
            self.assertEqual(t.quality(42, now + 1)["players"][0]["team"], "away")
            # Blaze's report event (TelemetryForwarder.Reported): the reporter's slot and own side;
            # a report without the reporter's line sends a null team, which maps nothing.
            report = {"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "end", "slot": 0,
                      "reason": "report", "detail": {"status": "FINISHED", "team": "home"}}
            self.assertEqual(t.ingest(json.dumps(report).encode(), now), (1, 0))
            self.assertEqual(t.quality(42, now + 1)["players"][0]["team"], "home")
            self.assertEqual(t.ingest(json.dumps(dict(report, detail={"status": "FINISHED", "team": None})).encode(),
                                      now), (1, 0))
            self.assertEqual(t.quality(42, now + 1)["players"][0]["team"], "home")
            self.assertIsNone(t.quality(42, now + telemetry.QUALITY_TTL + 1))
            self.assertIsNone(t.quality(7, now))

    def test_line_without_rtt_keeps_player(self):
        # The relay's short final flush has no rtt_ms: the player keeps the last measured RTT and
        # jitter (loss is the new line's), not dropping out of the list for an interval.
        t = telemetry.Telemetry(pathlib.Path(tempfile.gettempdir()))
        now = 1000.0
        t.ingest(json.dumps(PLAYER).encode(), now)
        flush = {k: v for k, v in PLAYER.items() if k not in ("rtt_ms", "jitter_ms")}
        t.ingest(json.dumps(dict(flush, interval_s=1, resend_requests=3)).encode(), now + 10)
        self.assertEqual(t.quality(42, now + 11)["players"], [{"slot": 0, "team": None, "grade": "poor", "rtt_ms": 60,
                                                              "jitter_ms": 4, "loss_pct": 10.0}])
        self.assertNotIn("rtt_ms", t.admin(now + 11)["games"][0]["players"][0]["last"])
        # Never measured: still not listed.
        t.ingest(json.dumps(dict(flush, slot=1)).encode(), now + 10)
        self.assertEqual([p["slot"] for p in t.quality(42, now + 11)["players"]], [0])
        # A slot reused by a new player (after a leave) does not inherit the old RTT.
        t.ingest(json.dumps({"v": 1, "src": "blaze", "game": 42, "ts": 1, "kind": "event", "event": "leave",
                             "slot": 0}).encode(), now + 12)
        t.ingest(json.dumps(dict(flush, slot=0)).encode(), now + 13)
        self.assertIsNone(t.quality(42, now + 14))

    def test_goals(self):
        t = telemetry.Telemetry(pathlib.Path(tempfile.gettempdir()))
        now = 1000.0

        def push(name, home, away, at, **kw):
            t.board(name, dict(BOARD, home_score=home, away_score=away, **kw), at)

        push("user_1", 0, 0, now)
        push("user_1", 1, 0, now + 10, period="2", clock="5:00")   # home scores
        push("user_2", 0, 0, now + 11)                                # user_2's first board: no goal
        push("user_2", 1, 0, now + 12)                                # the same goal, reported later
        push("user_1", 2, 1, now + 20)                              # both rose (a push missed): no goal
        push("user_1", 2, 2, now + 30, period="OT")                 # away scores
        push("user_2", 0, 0, now + 31)                                # a reset: a new baseline, nothing counted
        push("user_2", 1, 0, now + 40)                                # ...so this counts again only for user_2
        events = t.events(["User_1", "User_2"], 60, now + 41)
        self.assertEqual([(e["team"], e["home_score"], e["away_score"], e["period"]) for e in events],
                         [("home", 1, 0, 2), ("away", 2, 2, "OT")])
        self.assertEqual(events[0], {"t_ms": int((now + 10) * 1000), "type": "goal", "team": "home",
                                     "home_score": 1, "away_score": 0, "period": 2, "clock": "5:00"})
        # Other teams on the board: another game.
        t.board("user_1", dict(BOARD, home="(H)", away="(A)", home_score=3), now + 50)
        self.assertEqual(t.events(["user_1"], 60, now + 51), [])


class TelemetryServerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0,
                                              server_key="blaze-key", tunnel_port=0)
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"

    def tearDown(self):
        self.server.stop()
        self.server.accounts._db.close()
        self.tmp.cleanup()

    def call(self, method, path, data=None, headers=None):
        if isinstance(data, (dict, list)):
            data = json.dumps(data).encode()
        req = urllib.request.Request(self.base + path, method=method, data=data, headers=headers or {})
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def register(self, name):
        return self.call("POST", "/api/register", {"username": name, "password": "correct horse"})[1]["token"]

    def test_intake_and_live_view(self):
        key = {"X-Server-Key": "blaze-key", "Content-Type": "application/x-ndjson"}
        lines = "\n".join(json.dumps(x) for x in (
            PLAYER, dict(PLAYER, slot=1, rtt_ms=200, jitter_ms=30),
            {"v": 1, "src": "relay", "game": 42, "ts": 1, "kind": "ticks", "ticks": 300, "interval_ms_p99": 34},
            {"bad": 1})).encode()
        self.assertEqual(self.call("POST", "/api/server/telemetry", lines, {"X-Server-Key": "wrong"})[0], 403)
        self.assertEqual(self.call("POST", "/api/server/telemetry", lines, key), (200, {"accepted": 3, "rejected": 1}))
        # The game on the website: Blaze game 42, being played, with a scoreboard.
        token = self.register("User_1")
        self.call("POST", "/api/server/presence", {"players": {"User_1": "Playing"}, "games": [
            {"id": "42", "mode": "Versus", "playing": True, "minutes": 3, "players": ["User_1", "user_2"]}]},
            {"X-Server-Key": "blaze-key"})
        auth = {"Authorization": f"Bearer {token}"}
        self.assertEqual(self.call("POST", "/api/live", BOARD, auth)[0], 200)
        self.assertEqual(self.call("POST", "/api/live", dict(BOARD, away_score=1), auth)[0], 200)
        game = self.call("GET", "/api/lobbies")[1]["games"][0]
        self.assertEqual([(p["slot"], p["grade"]) for p in game["quality"]["players"]], [(0, "good"), (1, "poor")])
        self.assertEqual([(e["team"], e["away_score"]) for e in game["events"]], [("away", 1)])
        # The admin view.
        self.assertEqual(self.call("GET", "/api/server/telemetry")[0], 403)
        admin = self.call("GET", "/api/server/telemetry", headers={"X-Server-Key": "blaze-key"})[1]
        self.assertEqual(admin["games"][0]["game"], 42)
        self.assertEqual(admin["games"][0]["ticks"]["interval_ms_p99"], 34)
        self.assertEqual(admin["games"][0]["players"][1]["last"]["rtt_ms"], 200)

    def test_oversized_body_gets_413(self):
        # A real body past the limit, sent whole: answering before reading it and closing with it
        # unread resets the connection while the client is still sending. The server reads (up
        # to a bound) and drops it first. Both with a Content-Length and chunked.
        body = b"x" * (telemetry.MAX_BODY + 512 * 1024)
        for chunked in (False, True):
            conn = http.client.HTTPConnection("127.0.0.1", self.server.http_port, timeout=5)
            data = (body[i:i + 65536] for i in range(0, len(body), 65536)) if chunked else body
            conn.request("POST", "/api/server/telemetry", data, {"X-Server-Key": "blaze-key"}, encode_chunked=chunked)
            response = conn.getresponse()
            self.assertEqual((response.status, json.loads(response.read())), (413, {"error": "request too large"}))
            conn.close()

    def test_negative_length_gets_400(self):
        # read(-1) would read until the client closes: a negative length must not bypass the limit.
        for headers, body in (({"Content-Length": "-1"}, b"x" * 4096),
                              ({"Transfer-Encoding": "chunked"}, b"-1\r\n" + b"x" * 4096)):
            with socket.create_connection(("127.0.0.1", self.server.http_port), timeout=5) as sock:
                head = "".join(f"{k}: {v}\r\n" for k, v in {"X-Server-Key": "blaze-key", **headers}.items())
                sock.sendall(f"POST /api/server/telemetry HTTP/1.1\r\nHost: x\r\n{head}\r\n".encode() + body)
                self.assertIn(b" 400 ", sock.recv(4096).split(b"\r\n")[0])

    def test_telemetry_rate_limit(self):
        self.server.stop()
        self.server.accounts._db.close()
        with mock.patch.object(matchserver, "TELEMETRY_POSTS_PER_MIN", 2):
            self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "r.db"), "127.0.0.1", 0, 0,
                                                  server_key="blaze-key", tunnel_port=0)
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"
        key = {"X-Server-Key": "blaze-key"}
        statuses = [self.call("POST", "/api/server/telemetry", json.dumps(PLAYER).encode(), key)[0] for _ in range(3)]
        self.assertEqual(statuses, [200, 200, 429])

    def test_uploads_limited_per_account(self):
        token = self.register("Tracer1")
        auth = {"Authorization": f"Bearer {token}"}
        n = matchserver.UPLOADS_PER_HOUR["desync"]
        statuses = [self.call("POST", "/api/desync", b"NHLDSY1\0data", auth)[0] for _ in range(n + 1)]
        self.assertEqual(statuses, [200] * n + [429])
        statuses = [self.call("POST", "/api/reports", b"log", auth)[0]
                    for _ in range(matchserver.UPLOADS_PER_HOUR["reports"] + 1)]
        self.assertEqual(statuses[-2:], [200, 429])
        # The game ticket the launcher hands the game works too; a made-up one doesn't.
        other = self.register("Tracer2")
        ticket = self.call("POST", "/api/game-ticket", {}, {"Authorization": f"Bearer {other}"})[1]["ticket"]
        self.assertEqual(self.call("POST", "/api/desync", b"NHLDSY1\0x", {"X-RinkSide-Ticket": ticket})[0], 200)
        self.assertEqual(self.call("POST", "/api/desync", b"NHLDSY1\0x", {"X-RinkSide-Ticket": "nope"})[0], 401)

    def test_netstats_limited_without_guard(self):
        self.server.stop()
        self.server.accounts._db.close()
        self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "g.db"), "127.0.0.1", 0, 0,
                                              server_key="blaze-key", tunnel_port=0, upload_guard=False)
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"
        auth = {"Authorization": f"Bearer {self.register('Netter2')}"}
        n = matchserver.UPLOADS_PER_HOUR["netstats"]
        statuses = [self.call("POST", "/api/netstats", {"rtt_ms": 50}, auth)[0] for _ in range(n + 1)]
        self.assertEqual(statuses, [200] * n + [429])

    def test_netstats(self):
        token = self.register("Netter1")
        auth = {"Authorization": f"Bearer {token}"}
        self.assertEqual(self.call("POST", "/api/netstats", {"rtt_ms": 50})[0], 401)
        self.assertEqual(self.call("POST", "/api/netstats", {"name": "x"}, auth)[0], 400)
        self.assertEqual(self.call("POST", "/api/netstats", {"rtt_ms": 50, "game": 42, "junk": 1}, auth)[0], 200)
        self.assertEqual(self.call("POST", "/api/netstats", {"junk": 1}, auth)[0], 400)
        admin = self.call("GET", "/api/server/telemetry", headers={"X-Server-Key": "blaze-key"})[1]
        self.assertEqual(admin["netstats"]["rtt_ms"]["p50"], 50)
        self.assertNotIn("junk", admin["netstats"])

    def test_netstats_probe_keys(self):
        # The keys the probe build's FinishMatch (src/online/probe.cpp) uploads.
        auth = {"Authorization": f"Bearer {self.register('Prober1')}"}
        body = {"interval_s": 90.0, "ticks": 2700, "l1b_sampled_ms_mean": 1.5, "l1b_presented_ms_ci95": 0.2,
                "l1b_presses": 12, "l1b_dropped": 0, "r3_a_ms_p99": 4.1, "r3_frames_per_pass_max": 3,
                "r3_idle_passes": 7, "digest_ticks": 2700, "digest_last_index": 2701, "digest_chain48": 2**48 - 1,
                "l1b_other": 1, "r3_a_ms_p95": "fast", "digest_chain": 5}
        self.assertEqual(self.call("POST", "/api/netstats", body, auth)[0], 200)
        admin = self.call("GET", "/api/server/telemetry", headers={"X-Server-Key": "blaze-key"})[1]
        stats = admin["netstats"]
        for key in ("l1b_sampled_ms_mean", "l1b_presented_ms_ci95", "l1b_presses", "l1b_dropped", "r3_a_ms_p99",
                    "r3_frames_per_pass_max", "r3_idle_passes"):
            self.assertIn(key, stats)
        # The digest chain is listed per upload, never folded into percentiles.
        for key in ("l1b_other", "r3_a_ms_p95", "digest_chain", "digest_ticks", "digest_last_index", "digest_chain48"):
            self.assertNotIn(key, stats)
        [d] = admin["digests"]
        self.assertEqual((d["digest_ticks"], d["digest_last_index"], d["digest_chain48"]), (2700, 2701, 2**48 - 1))
        self.assertNotIn("account", d)


if __name__ == "__main__":
    unittest.main()
