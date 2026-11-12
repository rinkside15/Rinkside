"""End-to-end tests for matchserver.py (stdlib unittest; no network beyond localhost).

    python -m unittest discover -s tools/matchserver -v
"""

import json
import os
import re
import socket
import struct
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import matchserver  # noqa: E402

matchserver.HTTP_POLL = 0.02  # stop() waits for serve_forever's next poll
matchserver.PLAYERS_REBUILD_MIN = 0  # tests read /api/players right after their own writes
matchserver.ONLINE_CACHE_TTL = 0  # and /api/online
matchserver.PASSWORD_COST = 2**4  # scrypt's real cost takes ~70 ms a register or login
QUIET = 0.1  # how long a loopback socket waits to show that nothing arrives


def ed25519_sign(secret: bytes, message: bytes) -> tuple[bytes, bytes]:
    """(public key, signature): Discord's side of the signature, for the bot tests."""
    import hashlib
    h = hashlib.sha512(secret).digest()
    a = int.from_bytes(h[:32], "little") & ((1 << 254) - 8) | (1 << 254)
    public = matchserver._ed_bytes(matchserver._ed_mul(a, matchserver._ED_G))
    r = int.from_bytes(hashlib.sha512(h[32:] + message).digest(), "little") % matchserver._ED_L
    big_r = matchserver._ed_bytes(matchserver._ed_mul(r, matchserver._ED_G))
    k = int.from_bytes(hashlib.sha512(big_r + public + message).digest(), "little") % matchserver._ED_L
    return public, big_r + ((r + k * a) % matchserver._ED_L).to_bytes(32, "little")


class MatchServerTest(unittest.TestCase):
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

    def call(self, method, path, body=None, token=None, headers=None):
        req = urllib.request.Request(self.base + path, method=method,
                                     data=json.dumps(body).encode() if body is not None else None)
        req.add_header("Content-Type", "application/json")
        if token:
            req.add_header("Authorization", f"Bearer {token}")
        for k, v in (headers or {}).items():
            req.add_header(k, v)
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def register(self, name, pw="correct horse"):
        status, body = self.call("POST", "/api/register", {"username": name, "password": pw})
        self.assertEqual(status, 200, body)
        return body["token"]

    def test_settle_query_uses_the_status_index(self):
        db = self.server.records._db
        plan = " ".join(r[3] for r in db.execute(
            "EXPLAIN QUERY PLAN SELECT id FROM matches WHERE status='reported' AND reported_at < ?", (0,)))
        self.assertIn("USING INDEX matches_status", plan)
        self.assertNotIn("SCAN", plan)

    def test_players_list_is_cached(self):
        calls = []
        real = self.server.records.players
        self.server.records.players = lambda: calls.append(1) or real()
        self.call("GET", "/api/players")
        self.call("GET", "/api/players")
        self.assertEqual(len(calls), 1)
        self.register("newcomer")  # a registration shows at the next rebuild
        names = [p["username"] for p in self.call("GET", "/api/players")[1]["players"]]
        self.assertIn("newcomer", names)
        self.assertEqual(len(calls), 2)

    def test_players_cache_survives_junk_posts(self):
        # Any POST counts as a write, even one to no route: writes alone must not rebuild the
        # list on every request, or a loop of POST + GET defeats the cache.
        calls = []
        real = self.server.records.players
        self.server.records.players = lambda: calls.append(1) or real()
        matchserver.PLAYERS_REBUILD_MIN = 1.0
        try:
            for _ in range(3):
                self.call("POST", "/api/no-such-route", {})
                self.call("GET", "/api/players")
        finally:
            matchserver.PLAYERS_REBUILD_MIN = 0
        self.assertEqual(len(calls), 1)

    def test_stop_ends_the_threads(self):
        # A closed relay socket must end its thread, not fail every recvfrom at once forever.
        server = matchserver.MatchServer(os.path.join(self.tmp.name, "s.db"), "127.0.0.1", 0, 0, tunnel_port=0)
        server.start()
        server.stop()
        server.relay.join(2)
        server.sampler.join(2)
        alive = server.relay.is_alive() or server.sampler.is_alive()
        server.accounts._db.close()
        self.assertFalse(alive)

    def test_refusal_reads_the_body_first(self):
        # The body arrives after the headers, as a later segment: a server that answers and closes
        # without reading it gets it on a closed socket and resets the connection, losing its answer.
        for path, status in (("/api/live", b"401"), ("/api/no-such-route", b"404")):
            with socket.create_connection(("127.0.0.1", self.server.http_port), timeout=5) as s:
                s.sendall(f"POST {path} HTTP/1.0\r\nContent-Length: 2\r\n\r\n".encode())
                time.sleep(0.2)
                s.sendall(b"{}")
                time.sleep(0.2)
                self.assertEqual(s.makefile("rb").read().split(b" ")[1], status, path)

    def test_game_ticket_needs_newest_release(self):
        token = self.register("Alice_1")
        # No --updates folder: any launcher gets a ticket.
        self.assertEqual(self.call("POST", "/api/game-ticket", {}, token=token)[0], 200)
        updates = os.path.join(self.tmp.name, "updates")
        os.makedirs(os.path.join(updates, "linux"))

        stamp = [1_000_000]

        def publish(folder, version):
            # As publish_update.ps1 writes it (BOM included); a new time each publish.
            with open(os.path.join(folder, "manifest.json"), "w", encoding="utf-8-sig") as f:
                json.dump({"version": version, "files": []}, f)
            stamp[0] += 10
            os.utime(os.path.join(folder, "manifest.json"), (stamp[0], stamp[0]))

        gated = matchserver.MatchServer(os.path.join(self.tmp.name, "g.db"), "127.0.0.1", 0, 0,
                                        server_key="k", tunnel_port=0, updates=updates)
        gated.start()
        try:
            base, self.base = self.base, f"http://127.0.0.1:{gated.http_port}"
            token = self.register("Bob_1")

            def ticket(body):
                return self.call("POST", "/api/game-ticket", body, token=token)

            # Nothing published yet: no check.
            self.assertEqual(ticket({"version": "0.1.0", "platform": "windows"})[0], 200)
            publish(updates, "0.17.1")
            publish(os.path.join(updates, "linux"), "0.17.0")
            self.assertEqual(ticket({"version": "0.17.1", "platform": "windows"})[0], 200)
            self.assertEqual(ticket({"version": "0.17.2", "platform": "windows"})[0], 200)
            status, body = ticket({"version": "0.17.0", "platform": "windows"})
            self.assertEqual(status, 426)
            self.assertIn("0.17.1", body["error"])
            self.assertEqual(ticket({"version": "dev", "platform": "windows"})[0], 426)
            self.assertEqual(ticket({"version": "0.17.0", "platform": "linux"})[0], 200)
            # 0.9 < 0.17: numbers, not text.
            self.assertEqual(ticket({"version": "0.9.9", "platform": "linux"})[0], 426)
            # A launcher from before the check: fine until both channels moved past 0.17.0.
            self.assertEqual(ticket({})[0], 200)
            publish(os.path.join(updates, "linux"), "0.17.1")
            self.assertEqual(ticket({})[0], 426)
            self.assertEqual(ticket({"version": "0.17.1", "platform": "linux"})[0], 200)

            # Games already running when a release comes out: signed out (the presence
            # answer names them), refused at the Blaze sign-in, and told in the chat.
            import struct
            port, key = gated.tunnel.port, {"X-Server-Key": "k"}
            carl = self.register("Carl_1")
            xb, xc = matchserver.xuid_for("Bob_1"), matchserver.xuid_for("Carl_1")
            games = []
            for xuid, proof in ((xb, ticket({"version": "0.17.1", "platform": "windows"})[1]["ticket"]),
                                (xc, self.call("POST", "/api/game-ticket", {"version": "0.17.1", "platform": "windows"},
                                               token=carl)[1]["ticket"])):
                g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                g.settimeout(3)
                g.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 7, xuid) + proof.encode(),
                         ("127.0.0.1", port))
                g.recvfrom(64)
                games.append(g)

            def verify(xuid):
                return self.call("GET", f"/api/server/verify?xuid={xuid}&ip=127.0.0.1", headers=key)[1]["verified"]

            def presence():
                status, body = self.call("POST", "/api/server/presence", {"players": {}}, headers=key)
                self.assertEqual(status, 200, body)
                return body["outdated"]

            self.assertTrue(verify(xb))
            self.assertEqual(presence(), [])
            publish(updates, "0.17.2")
            self.assertEqual(presence(), ["Bob_1", "Carl_1"])
            self.assertFalse(verify(xb))
            # What the running games show in their corner.
            self.assertIn("0.17.2", self.call("GET", "/api/release?version=0.17.1&platform=windows")[1]["notice"])
            self.assertEqual(self.call("GET", "/api/release?version=0.17.2&platform=windows")[1]["notice"], "")
            lines = self.call("GET", "/api/chat?after=0", token=token)[1]["messages"]
            self.assertEqual([(l["from"], "0.17.2" in l["text"]) for l in lines], [("RinkSide", True)])
            presence()  # said once
            self.assertEqual(len(self.call("GET", "/api/chat?after=0", token=token)[1]["messages"]), 1)
            for g in games:
                g.close()
            self.assertEqual(self.call("POST", "/api/register", {"username": "rinkSIDE", "password": "whatever123"})[0], 409)
        finally:
            self.base = base
            gated.stop()
            gated.accounts._db.close()

    def test_accounts(self):
        token = self.register("Alice_1")
        self.assertEqual(self.call("GET", "/api/me", token=token)[1]["username"], "Alice_1")
        # Usernames are unique case-insensitively.
        self.assertEqual(self.call("POST", "/api/register",
                                   {"username": "alice_1", "password": "whatever123"})[0], 409)
        self.assertEqual(self.call("POST", "/api/register",
                                   {"username": "x", "password": "whatever123"})[0], 400)
        self.assertEqual(self.call("POST", "/api/register",
                                   {"username": "Bobby", "password": "short"})[0], 400)
        self.assertEqual(self.call("POST", "/api/login",
                                   {"username": "alice_1", "password": "nope nope"})[0], 401)
        status, body = self.call("POST", "/api/login",
                                 {"username": "alice_1", "password": "correct horse"})
        self.assertEqual((status, body["username"]), (200, "Alice_1"))
        self.assertEqual(self.call("GET", "/api/me", token="bogus")[0], 401)

    def test_queue_match_and_relay(self):
        ta, tb = self.register("Alice"), self.register("Bob")
        self.assertEqual(self.call("POST", "/api/queue", {"mode": "nope"}, ta)[0], 400)

        ticket_a = self.call("POST", "/api/queue", {"mode": "versus"}, ta)[1]["ticket"]
        self.assertEqual(self.call("GET", f"/api/queue/{ticket_a}", token=ta)[1]["status"], "waiting")
        # Another user's token cannot read the ticket.
        self.assertEqual(self.call("GET", f"/api/queue/{ticket_a}", token=tb)[0], 404)

        ticket_b = self.call("POST", "/api/queue", {"mode": "versus"}, tb)[1]["ticket"]
        ma = self.call("GET", f"/api/queue/{ticket_a}", token=ta)[1]
        mb = self.call("GET", f"/api/queue/{ticket_b}", token=tb)[1]
        self.assertEqual((ma["status"], mb["status"]), ("matched", "matched"))
        ma, mb = ma["match"], mb["match"]
        self.assertEqual((ma["role"], ma["slot"], ma["opponent"]), ("host", 0, "Bob"))
        self.assertEqual((mb["role"], mb["slot"], mb["opponent"]), ("guest", 1, "Alice"))
        self.assertEqual(ma["match_id"], mb["match_id"])

        mid, key = bytes.fromhex(ma["match_id"]), bytes.fromhex(ma["key"])
        relay = ("127.0.0.1", ma["relay_port"])
        a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        for s in (a, b):
            s.settimeout(2)
        try:
            # Both register their address with a keepalive, then exchange data.
            a.sendto(matchserver.relay_packet(key, mid, 0, b""), relay)
            b.sendto(matchserver.relay_packet(key, mid, 1, b""), relay)
            a.sendto(matchserver.relay_packet(key, mid, 0, b"pads from host"), relay)
            got = b.recv(2048)
            self.assertEqual(got[21:], b"pads from host")
            self.assertEqual(got[13:21], matchserver.relay_tag(key, mid, 0, b"pads from host"))
            b.sendto(matchserver.relay_packet(key, mid, 1, b"pads from guest"), relay)
            self.assertEqual(a.recv(2048)[21:], b"pads from guest")

            # A forged packet (wrong key) is dropped, not forwarded.
            b.sendto(matchserver.relay_packet(b"\0" * 16, mid, 1, b"forged"), relay)
            a.settimeout(QUIET)
            with self.assertRaises(socket.timeout):
                a.recv(2048)
        finally:
            a.close()
            b.close()

    def test_host_assignment(self):
        ta, tb, tc = self.register("Hosty"), self.register("Watcher"), self.register("Watcher2")
        # Two players who can't host are never paired.
        t1 = self.call("POST", "/api/queue", {"mode": "versus", "can_host": False}, tb)[1]["ticket"]
        t2 = self.call("POST", "/api/queue", {"mode": "versus", "can_host": False}, tc)[1]["ticket"]
        self.assertEqual(self.call("GET", f"/api/queue/{t1}", token=tb)[1]["status"], "waiting")
        # A host-capable player matches the first waiting guest and hosts.
        t3 = self.call("POST", "/api/queue", {"mode": "versus", "can_host": True}, ta)[1]["ticket"]
        m3 = self.call("GET", f"/api/queue/{t3}", token=ta)[1]["match"]
        m1 = self.call("GET", f"/api/queue/{t1}", token=tb)[1]["match"]
        self.assertEqual((m3["role"], m3["opponent"]), ("host", "Watcher"))
        self.assertEqual((m1["role"], m1["opponent"]), ("guest", "Hosty"))
        self.assertEqual(self.call("GET", f"/api/queue/{t2}", token=tc)[1]["status"], "waiting")

    def play_match(self, mode, host_tok, guest_tok):
        """Queues host then guest in mode; returns the match id."""
        t1 = self.call("POST", "/api/queue", {"mode": mode, "can_host": True}, host_tok)[1]["ticket"]
        t2 = self.call("POST", "/api/queue", {"mode": mode, "can_host": False}, guest_tok)[1]["ticket"]
        m = self.call("GET", f"/api/queue/{t1}", token=host_tok)[1]["match"]
        self.call("GET", f"/api/queue/{t2}", token=guest_tok)
        self.assertEqual(m["role"], "host")
        return m["match_id"]

    def test_results_stats_and_leaderboard(self):
        # One ranked game places a player here; test_placement covers the real count.
        self.addCleanup(setattr, matchserver, "PLACEMENT_GAMES", matchserver.PLACEMENT_GAMES)
        matchserver.PLACEMENT_GAMES = 1
        ha, gb, gc = self.register("HostA"), self.register("GuestB"), self.register("GuestC")

        # Ranked: host wins 3-1, guest confirms -> Elo moves 16 each way (equal ratings).
        mid = self.play_match("ranked_versus", ha, gb)
        self.assertEqual(self.call("GET", f"/api/matches/{mid}")[1]["status"], "playing")
        # Only the host reports, only the guest confirms, scores are validated.
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/result",
                                   {"host_score": 3, "guest_score": 1}, gb)[0], 403)
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/result",
                                   {"host_score": -1, "guest_score": 1}, ha)[0], 400)
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/confirm", {"agree": True}, gb)[0], 409)
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/result",
                                   {"host_score": 3, "guest_score": 1}, ha)[0], 200)
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/confirm", {"agree": True}, ha)[0], 403)
        self.assertEqual(self.call("POST", f"/api/matches/{mid}/confirm", {"agree": True}, gb)[1]["status"],
                         "confirmed")
        board = self.call("GET", "/api/leaderboard?mode=ranked_versus")[1]["players"]
        self.assertEqual([(p["username"], p["rating"]) for p in board], [("HostA", 1016), ("GuestB", 984)])
        # Every account, also those without games (the game's Community leaderboard).
        everyone = self.call("GET", "/api/players")[1]["players"]
        self.assertEqual([(p["username"], p["rating"], p["wins"]) for p in everyone],
                         [("HostA", 1016, 1), ("GuestC", 1000, 0), ("GuestB", 984, 0)])
        self.assertEqual([(p["rank"], p["placement"]["played"]) for p in everyone],
                         [("Prospect", 1), ("Unranked", 0), ("Prospect", 1)])

        # Unranked (casual Versus, Team Play): off the record entirely.
        mid2 = self.play_match("versus", ha, gc)
        self.call("POST", f"/api/matches/{mid2}/result", {"host_score": 2, "guest_score": 4}, ha)
        self.assertEqual(self.call("POST", f"/api/matches/{mid2}/confirm", {"agree": True}, gc)[1]["status"],
                         "confirmed")
        host = self.call("GET", "/api/players/HostA")[1]
        self.assertEqual((host["rating"], host["games"], host["wins"], host["losses"],
                          host["goals_for"], host["goals_against"]), (1016, 1, 1, 0, 3, 1))
        self.assertEqual(self.call("GET", "/api/players/GuestC")[1]["games"], 0)
        self.assertEqual([m["mode"] for m in host["recent"]], ["ranked_versus"])  # ranked only

        # Disputed: counts for nothing.
        mid3 = self.play_match("ranked_versus", ha, gb)
        self.call("POST", f"/api/matches/{mid3}/result", {"host_score": 9, "guest_score": 0}, ha)
        self.assertEqual(self.call("POST", f"/api/matches/{mid3}/confirm", {"agree": False}, gb)[1]["status"],
                         "disputed")
        self.assertEqual(self.call("GET", "/api/players/GuestB")[1]["games"], 1)
        self.assertEqual(self.call("GET", "/api/players/Nobody")[0], 404)

    def test_staging_is_for_devs_only(self):
        dev, player, donator = self.register("Dev_1"), self.register("Player_1"), self.register("Donor_1")
        self.server.accounts.set_role("Dev_1", "dev")
        self.server.accounts.set_role("Donor_1", "donator")

        def get(path, token=None):
            req = urllib.request.Request(self.base + path)
            if token:
                req.add_header("Authorization", f"Bearer {token}")
            try:
                with urllib.request.urlopen(req, timeout=5) as r:
                    return r.status, r.read()
            except urllib.error.HTTPError as e:
                with e:
                    return e.code, e.read()

        # Caddy's forward_auth in front of the staging /updates/: 2xx lets the request through.
        for path in ("/api/auth/dev", "/api/staging"):
            self.assertEqual(get(path)[0], 401, path)
            self.assertEqual(get(path, "not-a-token")[0], 401, path)
            self.assertEqual(get(path, player)[0], 403, path)
            self.assertEqual(get(path, donator)[0], 403, path)
        self.assertEqual(get("/api/auth/dev", dev), (204, b""))
        # No --staging-url-file: nowhere to send a dev.
        self.assertEqual(get("/api/staging", dev)[0], 404)

        staged = matchserver.MatchServer(os.path.join(self.tmp.name, "s.db"), "127.0.0.1", 0, 0,
                                         tunnel_port=0, staging_url="https://staging.example")
        staged.start()
        try:
            self.base = f"http://127.0.0.1:{staged.http_port}"
            dev = self.register("Dev_2")
            staged.accounts.set_role("Dev_2", "dev")
            self.assertEqual(get("/api/staging", self.register("Player_2"))[0], 403)
            status, body = get("/api/staging", dev)
            self.assertEqual((status, json.loads(body)), (200, {"url": "https://staging.example"}))
        finally:
            staged.stop()
            staged.accounts._db.close()

    def test_name_tags(self):
        self.register("Rookie1")
        self.register("Staffer")
        player = self.call("GET", "/api/players/Rookie1")[1]
        # A new account has no rank until its placement games: default dark grey, no glow.
        self.assertEqual((player["rank"], player["role"], player["tag"], player["placement"]),
                         ("Unranked", "", {"color": 0x2B2F36, "glow": None},
                          {"played": 0, "required": 5}))
        accounts = self.server.accounts
        self.assertEqual(accounts.set_role("staffer", "dev"), "Staffer")
        self.assertEqual(self.call("GET", "/api/players/Staffer")[1]["tag"],
                         {"color": 0xA71936, "glow": 0xA71936})
        accounts.set_role("Staffer", "donator")
        self.assertEqual(self.call("GET", "/api/players/Staffer")[1]["tag"],
                         {"color": 0x5CFF7A, "glow": 0x1AFF4A})
        accounts.set_role("Staffer", "")
        self.assertEqual(self.call("GET", "/api/players/Staffer")[1]["role"], "")
        with self.assertRaises(matchserver.ApiError):
            accounts.set_role("Staffer", "admin")
        with self.assertRaises(matchserver.ApiError):
            accounts.set_role("Nobody", "dev")
        # Rank colors: dark grey, emerald, sapphire, violet, gold; dev is ruby.
        self.assertEqual(matchserver.name_tag("Rookie"), {"color": 0x2B2F36, "glow": None})
        self.assertEqual(matchserver.name_tag("Prospect"), {"color": 0x146B4A, "glow": None})
        self.assertEqual(matchserver.name_tag("Starter"), {"color": 0x0643A3, "glow": None})
        self.assertEqual(matchserver.name_tag("All-Star"), {"color": 0x6330B5, "glow": 0x6330B5})
        self.assertEqual(matchserver.name_tag("Hall of Fame"), {"color": 0xA67C24, "glow": 0xA67C24})
        self.assertEqual(matchserver.name_tag("Hall of Fame", "dev"), {"color": 0xA71936, "glow": 0xA71936})

    def server_result(self, match_id, host, guest, hs, gs, mode="ranked_versus"):
        return self.call("POST", "/api/server/results",
                         {"match_id": match_id, "mode": mode, "host": host, "guest": guest,
                          "host_score": hs, "guest_score": gs}, headers={"X-Server-Key": "blaze-key"})

    def club_game(self, game_id, home, away, overtime=False, key="blaze-key"):
        return self.call("POST", "/api/server/club-game",
                         {"game_id": game_id, "home": home, "away": away, "overtime": overtime},
                         headers={"X-Server-Key": key})

    def test_eashl_clubs(self):
        a, b = {"id": 1, "name": "Ducks", "score": 2}, {"id": 2, "name": "Kings", "score": 1}
        self.assertEqual(self.club_game("g1", a, b, key="wrong")[0], 403)
        self.assertEqual(self.club_game("g1", a, b)[1]["status"], "recorded")
        self.assertEqual(self.club_game("g1", a, b)[1]["status"], "already recorded")
        self.assertEqual(self.club_game("g2", dict(b, score=4), dict(a, score=3), overtime=True)[1]["status"], "recorded")
        self.assertEqual(self.club_game("g3", a, dict(a, score=3))[0], 400)  # a club can't play itself
        self.assertEqual(self.club_game("g3", a, dict(b, score=2))[0], 400)  # no winner
        board = self.call("GET", "/api/eashl")[1]
        # Ducks: a win and an overtime loss (3 points) ahead of Kings: a win and a loss (2).
        self.assertEqual([(c["name"], c["wins"], c["losses"], c["otl"], c["points"]) for c in board["clubs"]],
                         [("Ducks", 1, 0, 1, 3), ("Kings", 1, 1, 0, 2)])
        self.assertEqual([(g["home"], g["home_score"], g["overtime"]) for g in board["games"]],
                         [("Kings", 4, 1), ("Ducks", 2, 0)])

    def test_placement(self):
        self.register("NewA")
        self.register("NewB")
        for i in range(4):
            self.server_result(f"p{i}", "NewA", "NewB", 3, 1)
        a = self.call("GET", "/api/players/NewA")[1]
        self.assertEqual((a["rank"], a["placement"]), ("Unranked", {"played": 4, "required": 5}))
        self.assertGreater(a["rating"], 1000)  # placement games still move the rating
        self.assertEqual(self.call("GET", "/api/leaderboard?mode=ranked_versus")[1]["players"], [])
        self.server_result("p4", "NewA", "NewB", 3, 1)
        a = self.call("GET", "/api/players/NewA")[1]
        self.assertEqual(a["placement"], {"played": 5, "required": 5})
        self.assertEqual(a["rank"], matchserver.rank_for_rating(a["rating"]))
        community = {p["username"]: p for p in self.call("GET", "/api/players")[1]["players"]}
        self.assertEqual(community["NewA"]["rank"], matchserver.rank_for_rating(a["rating"]))
        board = self.call("GET", "/api/leaderboard?mode=ranked_versus")[1]["players"]
        self.assertEqual([p["username"] for p in board], ["NewA", "NewB"])
        # Unranked versus games never count toward placement.
        self.register("NewC")
        self.server_result("v0", "NewC", "NewA", 1, 0, mode="versus")
        self.assertEqual(self.call("GET", "/api/players/NewC")[1]["placement"]["played"], 0)
        community = {p["username"]: p for p in self.call("GET", "/api/players")[1]["players"]}
        self.assertEqual((community["NewC"]["rank"], community["NewC"]["placement"]),
                         ("Unranked", {"played": 0, "required": 5}))

    def test_history_head_to_head_and_last_ranked(self):
        self.register("Alpha")
        self.register("Beta")
        self.assertEqual(self.call("GET", "/api/players/Alpha/last-ranked")[0], 404)
        for i in range(6):
            self.server_result(f"h{i}", "Alpha", "Beta", 4, 1)
        self.server_result("h6", "Beta", "Alpha", 3, 0)
        self.server_result("v0", "Alpha", "Beta", 2, 2, mode="versus")
        history = self.call("GET", "/api/players/Alpha/history")[1]
        self.assertEqual(len(history["points"]), 7)  # ranked games only
        self.assertEqual(history["points"][0]["change"], 16)
        self.assertEqual(history["points"][-1]["rating"],
                         self.call("GET", "/api/players/Alpha")[1]["rating"])
        h2h = self.call("GET", "/api/players/alpha/vs/BETA")[1]
        self.assertEqual((h2h["player"], h2h["opponent"], h2h["games"], h2h["wins"], h2h["losses"],
                          h2h["draws"]), ("Alpha", "Beta", 7, 6, 1, 0))  # ranked only
        self.assertEqual(self.call("GET", "/api/players/Alpha/vs/Nobody")[0], 404)
        last = self.call("GET", "/api/players/Alpha/last-ranked")[1]
        self.assertLess(last["change"], 0)
        self.assertEqual((last["rank"], last["promoted"], last["forfeit"]),
                         (matchserver.rank_for_rating(last["rating"]), False, False))
        self.assertEqual((last["next_rank"], last["to_next"]),
                         ("Starter", 1100 - last["rating"]))
        # Beta's 5th ranked game placed it: a promotion out of Unranked.
        self.register("Gamma")
        self.register("Delta")
        for i in range(5):
            self.server_result(f"g{i}", "Gamma", "Delta", 5, 0)
        gamma = self.call("GET", "/api/players/Gamma/last-ranked")[1]
        self.assertEqual((gamma["rank_before"], gamma["rank"], gamma["promoted"]),
                         ("Unranked", "Prospect", True))

    def test_records_rebuilt_ranked_only(self):
        # A database from before records were ranked-only: casual games on the record.
        self.register("Old1")
        self.register("Old2")
        self.server_result("r0", "Old1", "Old2", 3, 1)
        self.server_result("r1", "Old2", "Old1", 2, 2)
        self.server_result("v0", "Old1", "Old2", 0, 5, mode="versus")
        db = self.server.accounts._db
        with db:
            db.execute("UPDATE stats SET games = games + 1, wins = wins + 1, goals_for = goals_for + 5 "
                       "WHERE user_id = (SELECT id FROM users WHERE username = 'Old2')")
            db.execute("PRAGMA user_version = 0")
        rating = self.call("GET", "/api/players/Old2")[1]["rating"]
        matchserver.Records(self.server.accounts)
        old2 = self.call("GET", "/api/players/Old2")[1]
        self.assertEqual((old2["rating"], old2["games"], old2["wins"], old2["losses"], old2["draws"],
                          old2["goals_for"], old2["goals_against"]), (rating, 2, 0, 1, 1, 3, 5))
        self.assertEqual(db.execute("PRAGMA user_version").fetchone()[0], 1)

    def test_forfeits(self):
        self.register("Stayer")
        self.register("Quitter")
        key = {"X-Server-Key": "blaze-key"}
        def forfeit(match_id, elapsed, quitter="Quitter", opponent="Stayer"):
            return self.call("POST", "/api/server/forfeit",
                             {"match_id": match_id, "mode": "ranked_versus", "quitter": quitter,
                              "opponent": opponent, "elapsed": elapsed}, headers=key)
        self.assertEqual(self.call("POST", "/api/server/forfeit", {}, headers={"X-Server-Key": "no"})[0],
                         403)
        self.assertEqual(forfeit("f0", -1)[0], 400)
        # Early disconnect: voided, nobody's record changes.
        self.assertEqual(forfeit("f1", 29.5)[1]["status"], "voided")
        for name in ("Stayer", "Quitter"):
            p = self.call("GET", f"/api/players/{name}")[1]
            self.assertEqual((p["games"], p["rating"]), (0, 1000))
        # Rage quit after the grace period: a loss for the quitter.
        self.assertEqual(forfeit("f2", 600)[1]["status"], "forfeit")
        stayer, quitter = (self.call("GET", f"/api/players/{n}")[1] for n in ("Stayer", "Quitter"))
        self.assertEqual((stayer["wins"], quitter["losses"]), (1, 1))
        self.assertEqual((stayer["rating"], quitter["rating"]), (1016, 984))
        self.assertEqual(quitter["placement"]["played"], 1)
        # The game's own end-of-match result for the same match doesn't count twice,
        # and a forfeit for a match already reported stands as reported.
        self.assertEqual(self.server_result("f2", "Stayer", "Quitter", 0, 5)[1]["status"],
                         "already recorded")
        self.server_result("f3", "Stayer", "Quitter", 2, 1)
        self.assertEqual(forfeit("f3", 900)[1]["status"], "already recorded")
        self.assertEqual(forfeit("f4", 900, quitter="Nobody")[1]["status"], "no account Nobody")
        # Both games dropped together (or the game had finished): voided, records unchanged.
        status, body = self.call("POST", "/api/server/forfeit",
                                 {"match_id": "f5", "mode": "ranked_versus", "quitter": "Quitter",
                                  "opponent": "Stayer", "elapsed": 900, "no_forfeit": True}, headers=key)
        self.assertEqual((status, body["status"]), (200, "voided"))
        stayer, quitter = (self.call("GET", f"/api/players/{n}")[1] for n in ("Stayer", "Quitter"))
        self.assertEqual((stayer["games"], quitter["games"]), (2, 2))

    def test_server_results(self):
        self.register("Home1")
        self.register("Away1")
        result = {"match_id": "g-1", "mode": "ranked_versus", "host": "home1", "guest": "Away1",
                  "host_score": 1, "guest_score": 0}
        key = {"X-Server-Key": "blaze-key"}
        self.assertEqual(self.call("POST", "/api/server/results", result)[0], 403)
        self.assertEqual(self.call("POST", "/api/server/results", result,
                                   headers={"X-Server-Key": "wrong"})[0], 403)
        self.assertEqual(self.call("POST", "/api/server/results", result, headers=key)[1]["status"],
                         "confirmed")
        # Both games report; the second copy changes nothing.
        self.assertEqual(self.call("POST", "/api/server/results", result, headers=key)[1]["status"],
                         "already recorded")
        home = self.call("GET", "/api/players/Home1")[1]
        away = self.call("GET", "/api/players/Away1")[1]
        self.assertEqual((home["wins"], home["games"], home["goals_for"]), (1, 1, 1))
        self.assertEqual((away["losses"], away["goals_against"]), (1, 1))
        self.assertGreater(home["rating"], away["rating"])
        unknown = dict(result, match_id="g-2", guest="Nobody")
        self.assertEqual(self.call("POST", "/api/server/results", unknown, headers=key)[1]["status"],
                         "no account Nobody")

    def test_server_posts_idempotent(self):
        # A retried post (same Idempotency-Key) gets the first answer and changes nothing;
        # the key is per endpoint, and a post without one behaves as before.
        self.register("Home1")
        self.register("Away1")
        key = {"X-Server-Key": "blaze-key", "Idempotency-Key": "uuid-1"}
        result = {"match_id": "uuid-1", "mode": "ranked_versus", "host": "Home1", "guest": "Away1",
                  "host_score": 1, "guest_score": 0}
        forfeit = {"match_id": "uuid-1", "mode": "ranked_versus", "quitter": "Away1", "opponent": "Home1",
                   "elapsed": 600}
        club = {"game_id": "uuid-1", "home": {"id": 1, "name": "Ducks", "score": 2},
                "away": {"id": 2, "name": "Kings", "score": 1}}
        for path, body, first in (("/api/server/results", result, "confirmed"),
                                  ("/api/server/forfeit", forfeit, "already recorded"),
                                  ("/api/server/club-game", club, "recorded")):
            for _ in range(2):
                self.assertEqual(self.call("POST", path, body, headers=key), (200, {"status": first}), path)
        self.assertEqual(self.call("POST", "/api/server/results", result, headers={"X-Server-Key": "blaze-key"}),
                         (200, {"status": "already recorded"}))
        # A bad server key never reads the stored answer.
        self.assertEqual(self.call("POST", "/api/server/results", result,
                                   headers={"X-Server-Key": "no", "Idempotency-Key": "uuid-1"})[0], 403)
        self.assertEqual(self.call("GET", "/api/players/Home1")[1]["games"], 1)

    def test_game_tunnel(self):
        import struct
        port = self.server.tunnel.port

        def client(xuid):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.settimeout(3)
            s.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 7, xuid), ("127.0.0.1", port))
            data, _ = s.recvfrom(64)
            self.assertEqual(data[:5], b"NHLT" + bytes((2,)))
            self.assertEqual(struct.unpack_from("<I", data, 8)[0], 7)
            return s, data[12:16]

        a, va = client(0x0009000011111111)
        # A restarted game (new endpoint) while the old registration lives gets
        # another address, and keeps it when it re-registers (its keepalive).
        a2, va2 = client(0x0009000011111111)
        self.assertNotEqual(va2, va)
        a2.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 8, 0x0009000011111111), ("127.0.0.1", port))
        self.assertEqual(a2.recvfrom(64)[0][12:16], va2)
        a2.close()
        b, vb = client(0x0009000022222222)
        self.assertNotEqual(va, vb)
        self.assertEqual(va[:2], bytes((10, 66)))
        a.sendto(b"NHLT" + bytes((4, 0, 0, 0)) + vb + struct.pack("<HH", 1000, 1000) + b"hello",
                 ("127.0.0.1", port))
        data, _ = b.recvfrom(64)
        self.assertEqual(data[8:12], va)
        self.assertEqual(data[16:], b"hello")
        a.close()
        b.close()

    def test_online_players(self):
        self.assertEqual(self.call("GET", "/api/online")[1], {"players": [], "in_game": 0})
        ta = self.register("Alice")
        self.register("Bob")
        self.call("GET", "/api/online", token=ta)  # RinkSide's poll
        self.assertEqual(self.call("GET", "/api/online")[1],
                         {"players": [{"username": "Alice", "in_game": False, "avatar": "", "status": "In launcher"}],
                          "in_game": 0})
        self.assertEqual(self.call("GET", "/api/summary")[1]["players_online"], 1)
        # The Blaze server's statuses: only with its key, and they win over "In launcher".
        presence = {"players": {"alice": "Queue: Ranked", "Bob": "Playing Versus"}}
        self.assertEqual(self.call("POST", "/api/server/presence", presence,
                                   headers={"X-Server-Key": "no"})[0], 403)
        self.assertEqual(self.call("POST", "/api/server/presence", presence,
                                   headers={"X-Server-Key": "blaze-key"})[1], {"players": 2, "outdated": []})
        self.assertEqual(self.call("GET", "/api/online")[1]["players"][0]["status"], "Queue: Ranked")
        statuses = {p["username"]: p["status"] for p in self.call("GET", "/api/players")[1]["players"]}
        self.assertEqual(statuses, {"Alice": "Queue: Ranked", "Bob": "Playing Versus"})
        tb = self.call("POST", "/api/login", {"username": "Bob", "password": "correct horse"})[1]["token"]
        self.call("POST", "/api/friends", {"username": "Bob"}, ta)
        self.call("POST", "/api/friends", {"username": "Alice"}, tb)
        self.assertEqual(self.call("GET", "/api/friends", token=ta)[1]["friends"][0]["status"], "Playing Versus")
        # Statuses the Blaze server stopped sending expire.
        presence = matchserver.Presence()
        presence.update({"Alice": "In menus"})
        self.assertEqual(presence.get("ALICE"), "In menus")
        presence._at -= matchserver.PRESENCE_TTL + 1
        self.assertIsNone(presence.get("Alice"))
        self.server.accounts._seen = {k: (n, t - matchserver.ONLINE_TTL - 1)
                                      for k, (n, t) in self.server.accounts._seen.items()}
        self.assertEqual(self.call("GET", "/api/online")[1]["players"], [])

    def test_online_is_cached(self):
        self.addCleanup(setattr, matchserver, "ONLINE_CACHE_TTL", matchserver.ONLINE_CACHE_TTL)
        matchserver.ONLINE_CACHE_TTL = 60
        self.assertEqual(self.call("GET", "/api/online")[1]["players"], [])
        self.call("GET", "/api/online", token=self.register("Alice"))
        self.assertEqual(self.call("GET", "/api/online")[1]["players"], [])  # the answer built before
        self.assertEqual(self.call("GET", "/api/summary")[1]["players_online"], 1)  # counted now
        matchserver.ONLINE_CACHE_TTL = 0
        self.assertEqual([p["username"] for p in self.call("GET", "/api/online")[1]["players"]], ["Alice"])

    def test_avatars_query_uses_the_username_index(self):
        db = self.server.accounts._db
        self.register("MixedCase")
        db.execute("UPDATE users SET discord_avatar = 'pic' WHERE username = 'MixedCase'")
        db.commit()
        ran = []
        db.set_trace_callback(ran.append)
        try:
            self.assertEqual(self.server.accounts.avatars(["mixedcase", "MIXEDCASE", "nobody"]), {"mixedcase": "pic"})
        finally:
            db.set_trace_callback(None)
        query = next(q for q in ran if "discord_avatar FROM users" in q)
        plan = " ".join(r[3] for r in db.execute("EXPLAIN QUERY PLAN " + query))
        self.assertNotIn("SCAN", plan)

    def test_lobbies(self):
        # This test changes the server's state behind its back (scores, presence age): no cached answer.
        self.addCleanup(setattr, matchserver, "LOBBIES_CACHE_TTL", matchserver.LOBBIES_CACHE_TTL)
        matchserver.LOBBIES_CACHE_TTL = 0
        self.assertEqual(self.call("GET", "/api/lobbies")[1], {"rooms": [], "games": [], "queues": [], "players": 0})
        self.register("Alice")
        db = self.server.accounts._db
        db.execute("UPDATE users SET discord_avatar = 'https://cdn.discordapp.com/embed/avatars/1.png' "
                   "WHERE username = 'Alice'")
        db.commit()
        key = {"X-Server-Key": "blaze-key"}
        report = {"players": {"Alice": "Lobby: Versus", "bob": "In menus"},
                  "rooms": [{"name": "Versus Lobby", "kind": "versus", "locked": False, "capacity": 100, "host": "",
                             "members": ["bob", "Alice"]},
                            {"name": "Late night", "kind": "player", "locked": True, "capacity": 24, "host": "bob",
                             "members": ["bob"], "password": "secret"},
                            {"name": 5}, "junk"]}
        self.assertEqual(self.call("POST", "/api/server/presence", report, headers=key)[0], 200)
        lobbies = self.call("GET", "/api/lobbies")[1]
        self.assertEqual(lobbies["players"], 3)
        versus, mine = lobbies["rooms"]
        self.assertEqual((versus["name"], versus["kind"], versus["capacity"]), ("Versus Lobby", "versus", 100))
        self.assertEqual(versus["members"], [
            {"username": "Alice", "avatar": "https://cdn.discordapp.com/embed/avatars/1.png", "status": "Lobby: Versus"},
            {"username": "bob", "avatar": "", "status": "In menus"}])
        self.assertEqual((mine["locked"], mine["host"]), (True, "bob"))
        self.assertNotIn("password", mine)
        # The games going on: being played first, an EASHL club game's players by club.
        report["games"] = [
            {"id": "7", "mode": "Versus", "playing": False, "minutes": 0, "players": ["Alice", "bob"], "clubs": None},
            {"id": "9", "mode": "EASHL Club", "playing": True, "minutes": 12, "players": ["Alice", "bob", "cy"],
             "clubs": [{"name": "Night Owls", "players": ["Alice", "cy"]}, {"name": "Ice Dogs", "players": ["bob"]}]},
            {"id": "x", "players": []}, "junk"]
        self.assertEqual(self.call("POST", "/api/server/presence", report, headers=key)[0], 200)
        games = self.call("GET", "/api/lobbies")[1]["games"]
        self.assertEqual([g["id"] for g in games], ["9", "7"])
        self.assertEqual(games[0]["clubs"][0]["name"], "Night Owls")
        self.assertEqual(games[0]["clubs"][0]["players"][0],
                         {"username": "Alice", "avatar": "https://cdn.discordapp.com/embed/avatars/1.png"})
        self.assertIsNone(games[1]["clubs"])
        # The scoreboard a player's game sends shows on the game they're playing in.
        self.assertIsNone(games[0]["score"])
        alice = self.call("POST", "/api/login", {"username": "Alice", "password": "correct horse"})[1]["token"]
        board = {"away": "NOWL", "home": "DOGS", "away_score": 2, "home_score": 1, "period": "2nd", "clock": "12:34"}
        self.assertEqual(self.call("POST", "/api/live", board)[0], 401)
        self.assertEqual(self.call("POST", "/api/live", dict(board, away="<b>"), token=alice)[0], 400)
        self.assertEqual(self.call("POST", "/api/live", dict(board, home_score=-1), token=alice)[0], 400)
        self.assertEqual(self.call("POST", "/api/live", dict(board, away="(A)", home="(H)"), token=alice)[0], 200)
        self.assertEqual(self.call("POST", "/api/live", board, token=alice)[0], 200)
        games = self.call("GET", "/api/lobbies")[1]["games"]
        self.assertEqual(games[0]["score"], board)
        self.assertIsNone(games[1]["score"])  # being set up: no scoreboard
        self.server.presence._scores["alice"] = (board, time.time() - matchserver.LIVE_SCORE_TTL - 1)
        self.assertIsNone(self.call("GET", "/api/lobbies")[1]["games"][0]["score"])
        # Who is searching, by mode.
        report["players"] = {"Alice": "Queue: EASHL Drop-In", "bob": "Queue: EASHL Drop-In", "cy": "Queue: Ranked"}
        self.call("POST", "/api/server/presence", report, headers=key)
        self.assertEqual(self.call("GET", "/api/lobbies")[1]["queues"],
                         [{"mode": "EASHL Drop-In", "players": 2}, {"mode": "Ranked", "players": 1}])
        # An older Blaze server's report (no rooms) keeps the last rooms; a quiet one empties them.
        self.call("POST", "/api/server/presence", {"players": {"Alice": "In menus"}}, headers=key)
        self.assertEqual(len(self.call("GET", "/api/lobbies")[1]["rooms"]), 2)
        self.server.presence._at -= matchserver.PRESENCE_TTL + 1
        self.assertEqual(self.call("GET", "/api/lobbies")[1]["rooms"], [])

    def test_admin_dashboard(self):
        alice, bob = self.register("Alice"), self.register("Bob")
        self.register("Cara")
        db = self.server.accounts._db
        with db:
            db.execute("UPDATE users SET discord_id = '42' WHERE username = 'Alice'")
            db.execute("UPDATE users SET discord_id = '77' WHERE username = 'Bob'")
        # No admins file: nobody gets in.
        self.assertEqual(self.call("GET", "/api/admin/overview")[0], 401)
        self.assertEqual(self.call("GET", "/api/admin/overview", token=alice)[0], 403)
        admins = os.path.join(self.tmp.name, "admins.txt")
        with open(admins, "w") as f:
            f.write("# admins\n42  # alice\nnot-an-id\n")
        self.server.admin.admins.path = matchserver.pathlib.Path(admins)
        self.assertEqual(self.call("GET", "/api/admin/me", token=alice)[1], {"admin": True, "username": "Alice"})
        self.assertEqual(self.call("GET", "/api/admin/overview", token=bob)[0], 403)
        self.assertTrue(self.call("GET", "/api/me", token=alice)[1]["admin"])
        self.assertFalse(self.call("GET", "/api/me", token=bob)[1]["admin"])

        # Ranked results; counting them all again gives the same ratings as one at a time.
        records = self.server.records
        records.server_result("m1", "ranked_versus", "Alice", "Bob", 3, 1)
        records.server_result("m2", "ranked_versus", "Bob", "Cara", 2, 0)
        records.server_result("m3", "ranked_versus", "Alice", "Cara", 1, 4)
        rating = lambda n: self.call("GET", f"/api/players/{n}")[1]["rating"]  # noqa: E731
        before = {n: rating(n) for n in ("Alice", "Bob", "Cara")}
        with records._lock, records._db:
            records._recount_locked()
        self.assertEqual({n: rating(n) for n in before}, before)

        # Change a score: Bob won m1 after all; ratings and records counted again.
        status, body = self.call("POST", "/api/admin/matches/m1", {"action": "score", "host_score": 1,
                                                                    "guest_score": 3}, token=alice)
        self.assertEqual(status, 200, body)
        self.assertEqual((body["match"]["host_score"], body["match"]["guest_score"]), (1, 3))
        bob_p = self.call("GET", "/api/players/Bob")[1]
        self.assertEqual((bob_p["wins"], bob_p["losses"]), (2, 0))
        self.assertLess(rating("Alice"), before["Alice"])
        self.assertEqual(self.call("POST", "/api/admin/matches/m1", {"action": "score", "host_score": -1,
                                                                      "guest_score": 3}, token=alice)[0], 400)
        self.assertEqual(self.call("POST", "/api/admin/matches/nope", {"action": "void"}, token=alice)[0], 404)
        self.assertEqual(self.call("POST", "/api/admin/matches/m1", {"action": "void"}, token=bob)[0], 403)
        # Void one: off both records.
        self.assertEqual(self.call("POST", "/api/admin/matches/m2", {"action": "void"}, token=alice)[1]["match"]["status"],
                         "voided")
        cara = self.call("GET", "/api/players/Cara")[1]
        self.assertEqual((cara["games"], cara["wins"], cara["losses"]), (1, 1, 0))

        # The lists.
        found = self.call("GET", "/api/admin/matches?player=cara", token=alice)[1]
        self.assertEqual(sorted(m["id"] for m in found["matches"]), ["m2", "m3"])
        self.assertEqual(self.call("GET", "/api/admin/matches?status=voided", token=alice)[1]["total"], 1)
        players = self.call("GET", "/api/admin/players?sort=rating", token=alice)[1]
        self.assertEqual(players["total"], 3)
        self.assertEqual(players["players"][0]["username"], "Bob")
        self.assertEqual([p["username"] for p in self.call("GET", "/api/admin/players?q=car", token=alice)[1]["players"]],
                         ["Cara"])
        self.assertEqual(self.call("POST", "/api/admin/players/Cara/role", {"role": "donator"}, token=alice)[0], 200)
        self.assertEqual(self.call("GET", "/api/players/Cara")[1]["role"], "donator")
        log = self.call("GET", "/api/admin/log", token=alice)[1]["entries"]
        self.assertEqual([(e["admin"], e["action"], e["target"]) for e in log],
                         [("Alice", "set role", "Cara"), ("Alice", "void match", "m2"), ("Alice", "set score", "m1")])
        self.assertIn("Alice 3-1 Bob (confirmed) -> 1-3 (confirmed)", log[2]["detail"])

        # Now and over time.
        overview = self.call("GET", "/api/admin/overview", token=alice)[1]
        self.assertEqual((overview["totals"]["accounts"], overview["totals"]["matches"],
                          overview["totals"]["voided_7d"]), (3, 2, 1))
        self.assertEqual(len(overview["per_day"]), 30)
        self.assertEqual(sum(d["matches"] for d in overview["per_day"]), 2)
        self.assertEqual(overview["modes_7d"], [{"mode": "ranked_versus", "matches": 2}])
        self.server.admin.sample()
        history = self.call("GET", "/api/admin/history?days=1", token=alice)[1]
        self.assertEqual(len(history["points"]), 1)
        self.assertGreaterEqual(history["points"][0]["online"], 2)  # Alice and Bob used the API just now
        # The admins file changes: Alice is out, no restart.
        time.sleep(0.05)
        with open(admins, "w") as f:
            f.write("77\n")
        os.utime(admins, (time.time() + 5, time.time() + 5))
        self.assertEqual(self.call("GET", "/api/admin/overview", token=alice)[0], 403)
        self.assertEqual(self.call("GET", "/api/admin/overview", token=bob)[0], 200)

    def test_global_chat(self):
        ta, tb = self.register("Alice"), self.register("Bob")
        self.assertEqual(self.call("GET", "/api/chat")[0], 401)
        self.assertEqual(self.call("GET", "/api/chat", token=ta)[1], {"messages": [], "last": 0})
        self.assertEqual(self.call("POST", "/api/chat", {"text": "   "}, ta)[0], 400)
        self.assertEqual(self.call("POST", "/api/chat", {"text": "hi all\n"}, ta)[1], {"id": 1})
        self.assertEqual(self.call("POST", "/api/chat", {"text": "x" * 500}, tb)[1], {"id": 2})
        got = self.call("GET", "/api/chat?after=0", token=tb)[1]
        self.assertEqual(got["last"], 2)
        self.assertEqual([(m["from"], m["text"]) for m in got["messages"]], [("Alice", "hi all"), ("Bob", "x" * 96)])
        self.assertEqual([m["id"] for m in self.call("GET", "/api/chat?after=1", token=ta)[1]["messages"]], [2])
        for _ in range(4):
            self.call("POST", "/api/chat", {"text": "spam"}, ta)
        self.assertEqual(self.call("POST", "/api/chat", {"text": "spam"}, ta)[0], 429)

    def test_friends(self):
        ta, tb, tc = self.register("Alice"), self.register("Bob"), self.register("Cara")
        self.assertEqual(self.call("POST", "/api/friends", {"username": "nobody"}, token=ta)[0], 404)
        self.assertEqual(self.call("POST", "/api/friends", {"username": "alice"}, token=ta)[0], 400)
        self.assertEqual(self.call("POST", "/api/friends", {"username": "bob"}, token=ta)[1]["status"], "requested")
        self.assertEqual(self.call("GET", "/api/friends", token=ta)[1]["outgoing"], ["Bob"])
        self.assertEqual(self.call("GET", "/api/friends", token=tb)[1]["incoming"], ["Alice"])
        # Asking back accepts.
        self.assertEqual(self.call("POST", "/api/friends", {"username": "Alice"}, token=tb)[1]["status"], "friends")
        listing = self.call("GET", "/api/friends", token=ta)[1]
        self.assertEqual(listing, {"friends": [{"username": "Bob", "online": False, "status": "In launcher",
                                                "avatar": ""}],
                                   "incoming": [], "outgoing": [], "avatars": {}})
        self.call("POST", "/api/friends", {"username": "Cara"}, token=ta)
        self.assertEqual(self.call("DELETE", "/api/friends/Alice", token=tc)[0], 200)
        self.assertEqual(self.call("GET", "/api/friends", token=ta)[1]["outgoing"], [])

    def test_tunnel_friends_and_invites(self):
        import struct
        port = self.server.tunnel.port
        ta, tb = self.register("Alice"), self.register("Bob")
        tc = self.register("Cara")
        self.call("POST", "/api/friends", {"username": "Bob"}, token=ta)
        self.call("POST", "/api/friends", {"username": "Alice"}, token=tb)
        xa, xb, xc = (matchserver.xuid_for(n) for n in ("Alice", "Bob", "Cara"))

        def ticket(token):
            return self.call("POST", "/api/game-ticket", {}, token=token)[1]["ticket"].encode()

        def client(xuid, proof=b""):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.settimeout(3)
            s.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 7, xuid) + proof, ("127.0.0.1", port))
            s.recvfrom(64)
            return s

        def verify(xuid):
            return self.call("GET", f"/api/server/verify?xuid={xuid}&ip=127.0.0.1",
                             headers={"X-Server-Key": "blaze-key"})[1]

        # A game claiming Alice's XUID with no ticket, or with Bob's, proves nothing.
        fake = client(xa)
        self.assertEqual(verify(xa), {"verified": False, "username": None})
        fake.sendto(b"NHLT" + bytes((5, 0, 0, 0)) + struct.pack("<I", 41), ("127.0.0.1", port))
        self.assertEqual(struct.unpack_from("<IB", fake.recvfrom(4096)[0], 8), (41, 0))
        fake.close()
        fake = client(xa, ticket(tb))
        self.assertFalse(verify(xa)["verified"])
        fake.close()

        a, b, c = client(xa, ticket(ta)), client(xb, ticket(tb)), client(xc, ticket(tc))
        self.assertEqual(verify(xa), {"verified": True, "username": "Alice"})
        self.assertFalse(self.call("GET", f"/api/server/verify?xuid={xa}&ip=10.0.0.9",
                                   headers={"X-Server-Key": "blaze-key"})[1]["verified"])
        self.assertEqual(self.call("GET", f"/api/server/verify?xuid={xa}&ip=127.0.0.1")[0], 403)
        a.sendto(b"NHLT" + bytes((5, 0, 0, 0)) + struct.pack("<I", 42), ("127.0.0.1", port))
        data = a.recvfrom(4096)[0]
        self.assertEqual(data[4], 6)
        nonce, count = struct.unpack_from("<IB", data, 8)
        self.assertEqual((nonce, count), (42, 1))
        xuid, flags = struct.unpack_from("<QB", data, 13)
        self.assertEqual((xuid, flags, data[22:38].rstrip(b"\0")), (xb, 1, b"Bob"))
        self.assertEqual(self.call("GET", "/api/friends", token=ta)[1]["friends"],
                         [{"username": "Bob", "online": True, "status": "In menus", "avatar": ""}])

        info = bytes(range(60))
        a.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 5, xb, len(info)) + info, ("127.0.0.1", port))
        data = b.recvfrom(4096)[0]
        self.assertEqual(data[4], 8)
        invite_id, from_xuid = struct.unpack_from("<IQ", data, 8)
        self.assertEqual((invite_id, from_xuid, data[20:36].rstrip(b"\0")), (5, xa, b"Alice"))
        self.assertEqual(data[37:37 + data[36]], info)
        self.assertEqual(data[37 + len(info)], 0)  # Alice's game mode isn't known: no "what"
        self.assertEqual(a.recvfrom(64)[0][8:13], struct.pack("<IB", 5, 0))
        # From a Versus lobby: the invite says so.
        self.server.presence.update({"Alice": "Lobby: Versus", "Bob": "In menus"})
        a.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 15, xb, len(info)) + info, ("127.0.0.1", port))
        data = b.recvfrom(4096)[0]
        at = 37 + len(info)
        self.assertEqual(data[at + 1:at + 1 + data[at]], b"a Versus game")
        self.assertEqual(a.recvfrom(64)[0][8:13], struct.pack("<IB", 15, 0))
        self.server.presence.update({"Alice": "In menus", "Bob": "In menus"})
        # Not friends: refused.
        c.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 6, xa, 0), ("127.0.0.1", port))
        self.assertEqual(c.recvfrom(64)[0][8:13], struct.pack("<IB", 6, 2))
        # GMs of one GM Connected league: delivered, friends or not.
        class Mates:
            def league_mates(self, x, y):
                return {x, y} == {xa, xc}
        self.server.tunnel.gmc = Mates()
        try:
            c.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 7, xa, 0), ("127.0.0.1", port))
            self.assertEqual(struct.unpack_from("<IQ", a.recvfrom(4096)[0], 8), (7, xc))
            self.assertEqual(c.recvfrom(64)[0][8:13], struct.pack("<IB", 7, 0))
        finally:
            self.server.tunnel.gmc = None
        # Players in one lobby room (the Blaze server's presence): delivered, friends or not;
        # once they're in different rooms, refused again.
        room = {"name": "Team Play Lobby", "kind": "team_play", "members": ["Alice", "Cara"]}
        self.server.presence.update({"Alice": "In menus", "Cara": "In menus"}, [room])
        c.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 8, xa, 0), ("127.0.0.1", port))
        self.assertEqual(struct.unpack_from("<IQ", a.recvfrom(4096)[0], 8), (8, xc))
        self.assertEqual(c.recvfrom(64)[0][8:13], struct.pack("<IB", 8, 0))
        self.server.presence.update({"Alice": "In menus", "Cara": "In menus"}, [dict(room, members=["Alice"])])
        c.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 9, xa, 0), ("127.0.0.1", port))
        self.assertEqual(c.recvfrom(64)[0][8:13], struct.pack("<IB", 9, 2))

        # A message (GM Connected's Invite Friends): to a friend, delivered with the league it
        # names, and the league service is told.
        def message(sock, message_id, to, text):
            body = text.encode()
            sock.sendto(b"NHLT" + bytes((14, 0, 0, 0)) + struct.pack("<IQH", message_id, to, len(body)) + body,
                        ("127.0.0.1", port))

        noted = []

        class Leagues:
            def league_mates(self, x, y):
                return False

            def note_invite(self, sender, invitee, text):
                noted.append((sender, invitee, text))
                return ["Pros"]
        self.server.tunnel.gmc = Leagues()
        try:
            message(a, 21, xb, "Join my new league Pros.")
            data = b.recvfrom(4096)[0]
            self.assertEqual(data[4], 15)
            self.assertEqual(struct.unpack_from("<IQ", data, 8), (21, xa))
            self.assertEqual(data[20:36].rstrip(b"\0"), b"Alice")
            n = struct.unpack_from("<H", data, 36)[0]
            self.assertEqual(data[38:38 + n], b"Join my new league Pros.")
            self.assertEqual(data[39 + n:39 + n + data[38 + n]], b"Pros")
            self.assertEqual(a.recvfrom(64)[0][8:13], struct.pack("<IB", 21, 0))
            self.assertEqual(noted, [(xa, xb, "Join my new league Pros.")])
            # Not friends: refused, nothing kept.
            message(c, 22, xa, "Join my new league Pros.")
            self.assertEqual(c.recvfrom(64)[0][8:13], struct.pack("<IB", 22, 2))
            self.assertEqual(len(noted), 1)
            # A friend who isn't in the game: kept for when they look (status 1).
            b.close()
            self.server.tunnel._endpoint_of.pop(xb, None)
            message(a, 23, xb, "Join my new league Pros.")
            self.assertEqual(a.recvfrom(64)[0][8:13], struct.pack("<IB", 23, 1))
            self.assertEqual(len(noted), 2)
        finally:
            self.server.tunnel.gmc = None
        for s in (a, b, c):
            s.close()

    def test_tunnel_voice(self):
        import struct
        port = self.server.tunnel.port
        ta, tb = self.register("VoiceA"), self.register("VoiceB")
        xa, xb = (matchserver.xuid_for(n) for n in ("VoiceA", "VoiceB"))

        def ticket(token):
            return self.call("POST", "/api/game-ticket", {}, token=token)[1]["ticket"].encode()

        def client(xuid, proof):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.settimeout(1)
            s.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 1, xuid) + proof,
                     ("127.0.0.1", port))
            s.recvfrom(100)
            return s

        tc, td = self.register("VoiceC"), self.register("VoiceD")
        xc, xd = (matchserver.xuid_for(n) for n in ("VoiceC", "VoiceD"))
        a, b = client(xa, ticket(ta)), client(xb, ticket(tb))
        c = client(xc, ticket(tc))  # a player of the game who hasn't turned voice on
        d = client(xd, ticket(td))  # signed in, in another game
        u = client(matchserver.xuid_for("Nobody"), b"")  # no ticket: not verified
        presence = self.server.presence
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True},
                                   {"id": "78", "players": ["VoiceD"], "playing": True}])

        def join(s, game=77, flags=0, side=None):
            body = struct.pack("<QB", game, flags) + (bytes((side,)) if side is not None else b"")
            s.sendto(b"NHLT" + bytes((12, 0, 0, 0)) + body, ("127.0.0.1", port))
            return s.recvfrom(512)[0]

        def voice(seq, payload=b"opus", game=77):
            return b"NHLT" + bytes((10, 0, 0, 0)) + struct.pack("<QHBB", game, seq, 0, 0) + payload

        def silent(*socks):
            for s in socks:
                s.settimeout(QUIET)
                with self.assertRaises(socket.timeout):
                    s.recvfrom(512)
                s.settimeout(1)

        # The game is in its lobby: voice waits for the match.
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": False}])
        self.assertEqual(struct.unpack_from("<QBB", join(a), 8), (77, 4, 0))
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True},
                                   {"id": "78", "players": ["VoiceD"], "playing": True}])
        # Refused: not verified; not a player of that game.
        self.assertEqual(struct.unpack_from("<QBB", join(u), 8), (77, 1, 0))
        # D asks for game 77 but plays game 78: joined to 78.
        self.assertEqual(struct.unpack_from("<QBB", join(d), 8), (78, 0, 0))
        # In no game at all: refused.
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True}])
        self.assertEqual(struct.unpack_from("<QBB", join(d), 8), (77, 2, 0))
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True},
                                   {"id": "78", "players": ["VoiceD"], "playing": True}])
        # Joining under a game the player isn't in (a stale one in the game's list): the server
        # answers with the player's own game, which the game then uses.
        self.assertEqual(struct.unpack_from("<QBB", join(a, 999), 8), (77, 0, 0))
        # Joined; the second sees the first in the roster.
        self.assertEqual(struct.unpack_from("<QBB", join(a), 8), (77, 0, 0))
        roster = join(b)
        self.assertEqual(struct.unpack_from("<QBBQ", roster, 8), (77, 0, 1, xa))
        self.assertEqual(roster[26:42].rstrip(b"\0"), b"VoiceA")
        # A frame reaches the other joined player only (not the sender, not C who hasn't
        # joined, not D in another game).
        a.sendto(b"NHLT" + bytes((10, 0, 0, 0)) + struct.pack("<QHBB", 77, 19, 1, 0) + b"opus", ("127.0.0.1", port))
        forwarded = b.recvfrom(512)[0]
        self.assertEqual(forwarded[4], 11)
        self.assertEqual(struct.unpack_from("<QQ", forwarded, 8), (77, xa))
        self.assertEqual(forwarded[24:40].rstrip(b"\0"), b"VoiceA")
        self.assertEqual(forwarded[40:44], struct.pack("<HBB", 19, 1, 0))
        self.assertEqual(forwarded[44:], b"opus")
        silent(a, c, d)
        # Not joined to that game, or too big: dropped. A player who sends for game 78 isn't in it.
        c.sendto(voice(1), ("127.0.0.1", port))
        a.sendto(voice(2, b"x" * 401), ("127.0.0.1", port))
        a.sendto(voice(3, game=78), ("127.0.0.1", port))
        silent(b)
        # The rate limit: a burst of 20, then about 60 a second.
        for i in range(40):
            a.sendto(voice(100 + i), ("127.0.0.1", port))
        got = 0
        b.settimeout(QUIET)
        try:
            while True:
                b.recvfrom(512)
                got += 1
        except socket.timeout:
            pass
        b.settimeout(1)
        self.assertGreaterEqual(got, 19)
        self.assertLess(got, 40)
        # A player who leaves the game (presence) is heard no more.
        presence.update({}, games=[{"id": "77", "players": ["VoiceB", "VoiceC"], "playing": True}])
        time.sleep(0.4)  # tokens back
        a.sendto(voice(200), ("127.0.0.1", port))
        silent(b)
        presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True}])
        # Leaving voice: at once.
        self.assertEqual(struct.unpack_from("<QBB", join(a, 77, 1), 8), (77, 3, 0))
        b.sendto(voice(5), ("127.0.0.1", port))
        silent(a)
        # Joins expire after VOICE_TTL without a refresh.
        join(a)
        real = matchserver.time.time
        matchserver.time.time = lambda: real() + matchserver.VOICE_TTL + 1
        try:
            presence.update({}, games=[{"id": "77", "players": ["VoiceA", "VoiceB", "VoiceC"], "playing": True}])
            self.assertEqual(struct.unpack_from("<QBB", join(b), 8), (77, 0, 0))  # A is gone from the roster
            b.sendto(voice(6), ("127.0.0.1", port))
            silent(a)
        finally:
            matchserver.time.time = real
        # EASHL: voice is team only (JOIN flag 4). A and C on side 0, B on side 1: A is heard by
        # C only. The roster names everyone of the match, both sides, with side and voice.
        join(a, 77, 1)
        join(b, 77, 1)
        self.assertEqual(struct.unpack_from("<QBB", join(a, flags=4, side=0), 8), (77, 0, 0))
        self.assertEqual(struct.unpack_from("<QBB", join(b, flags=4, side=1), 8), (77, 0, 1))
        roster = join(c, flags=4, side=0)
        self.assertEqual(struct.unpack_from("<QBB", roster, 8), (77, 0, 2))
        entries = {struct.unpack_from("<Q", roster, 18 + i * 26)[0]: roster[18 + i * 26 + 24:18 + i * 26 + 26]
                   for i in range(2)}
        self.assertEqual(entries, {xa: bytes((0, 1)), xb: bytes((1, 1))})
        a.sendto(voice(300), ("127.0.0.1", port))
        self.assertEqual(struct.unpack_from("<QQ", c.recvfrom(512)[0], 8), (77, xa))
        silent(b)
        b.sendto(voice(301), ("127.0.0.1", port))
        silent(a, c)
        # Voice off (flag 2): in the players list with voice 0, never heard and hears no one.
        roster = join(c, flags=4 | 2, side=0)
        self.assertEqual(struct.unpack_from("<QBB", roster, 8), (77, 0, 2))
        roster = join(a, flags=4, side=0)
        entries = {struct.unpack_from("<Q", roster, 18 + i * 26)[0]: roster[18 + i * 26 + 24:18 + i * 26 + 26]
                   for i in range(2)}
        self.assertEqual(entries[xc], bytes((0, 0)))
        a.sendto(voice(302), ("127.0.0.1", port))
        silent(b, c)
        c.sendto(voice(303), ("127.0.0.1", port))
        silent(a, b)
        for s in (a, b, c, d, u):
            s.close()
        # The fan-out's index by game holds exactly the joined endpoints.
        by_game = {}
        for endpoint, entry in self.server.tunnel._voice.items():
            by_game.setdefault(entry[0], set()).add(endpoint)
        self.assertEqual(self.server.tunnel._voice_games, by_game)

    def test_voice_index_follows_games(self):
        t = self.server.tunnel
        t._voice_set("p1", (77, 0.0, 20.0, 0.0, 0, 0))
        t._voice_set("p2", (77, 0.0, 20.0, 0.0, 0, 0))
        t._voice_set("p1", (78, 0.0, 20.0, 0.0, 0, 0))  # moved to another game
        self.assertEqual(t._voice_games, {77: {"p2"}, 78: {"p1"}})
        self.assertEqual(t._voice_drop("p2")[0], 77)
        self.assertIsNone(t._voice_drop("p2"))
        self.assertEqual(t._voice_games, {78: {"p1"}})

    def test_invite_what(self):
        self.assertEqual(matchserver.invite_what("Lobby: Team Play"), "a Team Play lobby")
        self.assertEqual(matchserver.invite_what("Playing EASHL Club"), "an EASHL Club game")
        self.assertEqual(matchserver.invite_what("Lobby: Versus"), "a Versus game")
        self.assertEqual(matchserver.invite_what("In menus"), "")
        self.assertEqual(matchserver.invite_what("Lobby: Online"), "")
        self.assertEqual(matchserver.invite_what(None), "")

    def test_restart_warning(self):
        def release(version=""):
            return self.call("GET", f"/api/release?version={version}&platform=windows")[1]

        self.assertEqual((release()["notice"], release()["title"], release()["restart_at"]), ("", "", None))
        restart = self.server.restart
        at = restart.set(10)
        body = release()
        self.assertEqual(body["title"], "Server restart")
        self.assertEqual(body["notice"], "The servers restart in 10 minutes. Finish your games before then.")
        self.assertAlmostEqual(body["restart_at"], at, delta=1)
        # Said once in the menus' chat, on the Blaze server's next presence push.
        token = self.register("Alice")
        key = {"X-Server-Key": "blaze-key"}
        for _ in range(2):
            self.assertEqual(self.call("POST", "/api/server/presence", {"players": {}}, headers=key)[0], 200)
        lines = self.call("GET", "/api/chat?after=0", token=token)[1]["messages"]
        self.assertEqual([l["text"] for l in lines],
                         ["The servers restart in 10 minutes. Finish your games before then."])
        # A minute out, then past the time, then long past it (shown no more).
        restart.set(1 / 60)
        self.assertIn("in 1 minute.", release()["notice"])
        restart.path.write_text(str(time.time() - 60))
        self.assertTrue(release()["notice"].startswith("The servers are restarting now."))
        restart.path.write_text(str(time.time() - restart.SHOWN_AFTER - 5))
        self.assertEqual(release()["notice"], "")
        # Taken back; a bad number is refused.
        restart.set(5)
        self.assertEqual(restart.set(0), None)
        self.assertEqual(release()["notice"], "")
        with self.assertRaises(matchserver.ApiError):
            restart.set("soon")
        with self.assertRaises(matchserver.ApiError):
            restart.set(-1)

    def test_restart_warning_with_update(self):
        warning = matchserver.RestartWarning(os.path.join(self.tmp.name, "w.restart"))
        warning.set(15)
        title, text = warning.notice("0.22.0")
        self.assertEqual(title, "New update available")
        self.assertEqual(text, "RinkSide 0.22.0 is out. Close the game and restart RinkSide to update and keep "
                               "playing online. The servers restart in 15 minutes.")
        self.assertEqual(matchserver.RestartWarning(None).notice(None), ("", ""))
        # A match server starting clears it: the restart happened.
        db = os.path.join(self.tmp.name, "r.db")
        matchserver.RestartWarning(db + ".restart").set(5)
        started = matchserver.MatchServer(db, "127.0.0.1", 0, 0, tunnel_port=0)
        try:
            self.assertIsNone(started.restart.at())
            self.assertFalse(os.path.exists(db + ".restart"))
        finally:
            started.http.server_close()
            started.relay.sock.close()
            started.tunnel.sock.close()
            started.accounts._db.close()

    def test_server_result_chunked(self):
        """The Blaze server's HttpClient may send the body chunked (no Content-Length)."""
        import http.client
        self.register("Alice")
        self.register("Bob")
        body = json.dumps({"match_id": "m-chunk", "mode": "ranked_versus", "host": "Alice", "guest": "Bob",
                           "host_score": 3, "guest_score": 2}).encode()
        conn = http.client.HTTPConnection("127.0.0.1", self.server.http_port, timeout=5)
        conn.putrequest("POST", "/api/server/results")
        conn.putheader("Content-Type", "application/json")
        conn.putheader("X-Server-Key", "blaze-key")
        conn.putheader("Transfer-Encoding", "chunked")
        conn.endheaders()
        conn.send(b"%x\r\n" % len(body) + body + b"\r\n0\r\n\r\n")
        reply = conn.getresponse()
        self.assertEqual((reply.status, json.loads(reply.read())["status"]), (200, "confirmed"))
        conn.close()

    def test_password_change_and_logout(self):
        token = self.register("Carol", "first password")
        other = self.call("POST", "/api/login", {"username": "Carol", "password": "first password"})[1]["token"]
        self.assertEqual(self.call("POST", "/api/password", {"password": "wrong one!", "new_password": "x" * 10},
                                   token=token)[0], 403)
        status, body = self.call("POST", "/api/password", {"password": "first password",
                                                           "new_password": "second password"}, token=token)
        self.assertEqual(status, 200)
        new = body["token"]
        # Every other sign-in ended; the new password works, the old one does not.
        self.assertEqual(self.call("GET", "/api/me", token=other)[0], 401)
        self.assertEqual(self.call("GET", "/api/me", token=new)[0], 200)
        self.assertEqual(self.call("POST", "/api/login", {"username": "carol", "password": "first password"})[0], 401)
        self.assertEqual(self.call("POST", "/api/logout", {}, token=new)[0], 200)
        self.assertEqual(self.call("GET", "/api/me", token=new)[0], 401)

    def test_username_change(self):
        import socket
        import struct
        alice, bob = self.register("Alice_1"), self.register("Bob_1")
        me = self.call("GET", "/api/me", token=alice)[1]
        self.assertEqual((me["id_name"], me["next_rename"]), ("Alice_1", 0))
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "Bob_1"}, token=alice)[0], 409)
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "no spaces"}, token=alice)[0], 400)
        status, body = self.call("POST", "/api/account/username", {"username": "Ace"}, token=alice)
        self.assertEqual(status, 200, body)
        self.assertEqual((body["username"], body["id_name"]), ("Ace", "Alice_1"))
        self.assertGreater(body["next_rename"], time.time())
        # Signed in still, under the new name; the password goes with it.
        self.assertEqual(self.call("GET", "/api/me", token=alice)[1]["username"], "Ace")
        self.assertEqual(self.call("POST", "/api/login", {"username": "ace", "password": "correct horse"})[1]["id_name"],
                         "Alice_1")
        # A week before the next change; capitals only are free.
        status, body = self.call("POST", "/api/account/username", {"username": "Ace_2"}, token=alice)
        self.assertEqual(status, 429)
        self.assertIn("7 days", body["error"])
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "ACE"}, token=alice)[1]["username"], "ACE")
        # The sign-up name stays the account's for good (the XUID is built from it), the old
        # name too for a week; the old profile link shows the player under the new name.
        self.assertEqual(self.call("POST", "/api/register", {"username": "alice_1", "password": "x" * 10})[0], 409)
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "Alice_1"}, token=bob)[0], 409)
        self.assertEqual(self.call("GET", "/api/players/Alice_1")[1]["username"], "ACE")
        self.assertEqual(self.call("GET", "/api/players/Alice_1/history")[1]["username"], "ACE")

        # The game signs in with the XUID of the sign-up name, and is verified as ACE.
        ticket = self.call("POST", "/api/game-ticket", {}, token=alice)[1]["ticket"]
        xuid = matchserver.xuid_for("Alice_1")
        g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        g.settimeout(3)
        g.sendto(b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 7, xuid) + ticket.encode(),
                 ("127.0.0.1", self.server.tunnel.port))
        g.recvfrom(64)
        g.close()
        verified = self.call("GET", f"/api/server/verify?xuid={xuid}&ip=127.0.0.1",
                             headers={"X-Server-Key": "blaze-key"})[1]
        self.assertEqual(verified, {"verified": True, "username": "ACE"})
        # Friends know the account by its new name and the old XUID.
        self.call("POST", "/api/friends", {"username": "ACE"}, token=bob)
        self.call("POST", "/api/friends", {"username": "Bob_1"}, token=alice)
        self.assertEqual(self.server.friends.user_for_xuid(xuid)[1], "ACE")
        self.assertTrue(self.call("GET", "/api/friends", token=bob)[1]["friends"][0]["online"])

        # A week on: another change, and the name given up a week ago is free to take.
        db = self.server.accounts._db
        with db:
            db.execute("UPDATE users SET renamed_at = renamed_at - 8 * 86400")
            db.execute("UPDATE name_history SET changed = changed - 8 * 86400")
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "Alfie"}, token=alice)[0], 200)
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "ACE"}, token=bob)[0], 409)  # held
        with db:
            db.execute("UPDATE name_history SET changed = changed - 8 * 86400")
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "ace"}, token=bob)[0], 200)
        self.assertEqual(self.call("GET", "/api/players/ace")[1]["username"], "ace")
        self.assertEqual(self.call("GET", "/api/players/Alice_1")[1]["username"], "Alfie")
        self.assertEqual(self.server.accounts.xuid("Alfie"), xuid)
        self.assertEqual(self.server.accounts.xuid("ace"), matchserver.xuid_for("Bob_1"))

    # --- Sign in with Discord (DiscordAuth; Discord itself is stood in for) ---

    def discord_on(self, profiles):
        """Turns Discord sign-in on, with codes standing for the given Discord accounts."""
        d = self.server.discord
        d.client_id, d.client_secret = "123", "secret"
        d.redirect_uri = "https://example.org/auth/discord"
        d.fetch_profile = lambda code: dict(profiles[code])

    def page(self, method, path, form=None, cookie=None):
        """A Discord sign-in page: (status, html, Set-Cookie value or None)."""
        data = urllib.parse.urlencode(form).encode() if form is not None else None
        req = urllib.request.Request(self.base + path, data=data, method=method)
        if cookie:
            req.add_header("Cookie", cookie)
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, r.read().decode(), r.headers.get("Set-Cookie")
        except urllib.error.HTTPError as e:
            with e:
                return e.code, e.read().decode(), e.headers.get("Set-Cookie")

    def discord_start(self, mode="login", token=None):
        status, start = self.call("POST", "/api/discord/start", {"mode": mode}, token=token)
        self.assertEqual(status, 200, start)
        query = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(start["url"]).query))
        self.assertEqual((query["scope"], query["redirect_uri"]), ("identify", "https://example.org/auth/discord"))
        self.assertNotIn("prompt", query)  # Discord always shows its approval screen
        return start, query["state"]

    def discord_flow(self, code, mode="login", token=None, answer="yes"):
        """start, the browser's return to /auth/discord, the confirm, then poll:
        (confirm status, poll reply)."""
        start, state = self.discord_start(mode, token)
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": start["poll"]})[1], {"status": "pending"})
        status, html, cookie = self.page("GET", "/auth/discord?" + urllib.parse.urlencode({"code": code, "state": state}))
        if status != 200:
            return status, self.call("POST", "/api/discord/poll", {"poll": start["poll"]})
        # The confirm page shows the launcher's code; nothing has happened yet.
        self.assertIn(start["code"], html)
        self.assertIn("SameSite=Strict", cookie)
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": start["poll"]})[1], {"status": "pending"})
        status, html, _ = self.page("POST", "/auth/discord", {"state": state, "answer": answer},
                                    cookie=cookie.split(";")[0])
        return status, self.call("POST", "/api/discord/poll", {"poll": start["poll"]})

    def test_discord_confirm_needs_the_browser_discord_sent_back(self):
        self.discord_on({"c1": {"id": "42", "username": "puck", "name": "puck", "avatar": "pic"}})
        start, state = self.discord_start()
        status, html, cookie = self.page("GET", "/auth/discord?" + urllib.parse.urlencode({"code": "c1", "state": state}))
        self.assertEqual(status, 200)
        # Without the cookie (another browser, or a site posting the form): refused, still open.
        self.assertEqual(self.page("POST", "/auth/discord", {"state": state, "answer": "yes"})[0], 403)
        self.assertEqual(self.page("POST", "/auth/discord", {"state": state, "answer": "yes"},
                                   cookie="rs_discord=guess")[0], 403)
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": start["poll"]})[1], {"status": "pending"})
        status, _, _ = self.page("POST", "/auth/discord", {"state": state, "answer": "yes"},
                                 cookie=cookie.split(";")[0])
        self.assertEqual(status, 200)
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": start["poll"]})[1]["status"], "signed_in")

    def test_discord_confirm_cancel(self):
        self.discord_on({"c1": {"id": "42", "username": "puck", "name": "puck", "avatar": "pic"}})
        status, (poll_status, body) = self.discord_flow("c1", answer="no")
        self.assertEqual((status, poll_status), (400, 400))
        self.assertIn("cancelled", body["error"])
        self.assertIsNone(self.server.accounts.user_for_discord("42"))  # no account was made

    def test_discord_off_without_settings(self):
        status, body = self.call("POST", "/api/discord/start", {"mode": "login"})
        self.assertEqual(status, 503, body)

    def test_discord_sign_up_then_sign_in(self):
        pic = "https://cdn.discordapp.com/avatars/42/abc.png?size=256"
        self.discord_on({"c1": {"id": "42", "username": "puck.head", "name": "puck.head", "avatar": pic}})
        page, (status, body) = self.discord_flow("c1")
        self.assertEqual((page, status, body["status"]), (200, 200, "signed_in"), body)
        # The username comes from Discord's, made to fit; no password until one is set.
        self.assertEqual(body["username"], "puck_head")
        self.assertEqual(body["discord"], {"id": "42", "name": "puck.head", "avatar": pic})
        self.assertFalse(body["has_password"])
        me = self.call("GET", "/api/me", token=body["token"])[1]
        self.assertEqual((me["username"], me["discord"]["id"]), ("puck_head", "42"))
        # The same Discord account signs in to that account again.
        page, (status, again) = self.discord_flow("c1")
        self.assertEqual((again["status"], again["username"]), ("signed_in", "puck_head"))
        # It can't be unlinked before it has a password; its first one needs no current one.
        self.assertEqual(self.call("POST", "/api/discord/unlink", {}, token=again["token"])[0], 409)
        status, pw = self.call("POST", "/api/password", {"new_password": "a new password"}, token=again["token"])
        self.assertEqual(status, 200, pw)
        self.assertEqual(self.call("POST", "/api/login", {"username": "puck_head",
                                                          "password": "a new password"})[0], 200)

    def test_discord_sign_up_takes_a_free_username(self):
        self.register("puck_head")
        self.discord_on({"c1": {"id": "42", "username": "puck_head", "name": "puck_head", "avatar": "x"}})
        body = self.discord_flow("c1")[1][1]
        self.assertNotEqual(body["username"].lower(), "puck_head")
        self.assertTrue(body["username"].startswith("puck_head"))
        self.assertTrue(matchserver.USERNAME_RE.match(body["username"]))

    def test_discord_sign_up_drops_a_refused_name(self):
        self.discord_on({"c1": {"id": "43", "username": "big.d1ck", "name": "x", "avatar": "x"},
                         "c2": {"id": "44", "username": "__ab__cd__", "name": "y", "avatar": "y"}})
        name = self.discord_flow("c1")[1][1]["username"]
        self.assertTrue(name.startswith("player"), name)
        self.assertIsNone(matchserver.name_problem(name))
        self.assertEqual(self.discord_flow("c2")[1][1]["username"], "ab_cd")

    def test_refused_usernames(self):
        for name in ("f_u_c_k", "Sh1tHead", "xXbigdickXx", "has space", "name\n", "dash-name", "ab",
                     "sixteen_chars_xx", "_lead", "two__under", "1234"):
            with self.subTest(name=name):
                status, body = self.call("POST", "/api/register", {"username": name, "password": "correct horse"})
                self.assertEqual(status, 400, body)
        token = self.register("Clean_Name")
        for name in ("Fuuuck_U", "n1gg4", "bad name"):
            with self.subTest(rename=name):
                status, body = self.call("POST", "/api/account/username", {"username": name}, token=token)
                self.assertEqual(status, 400, body)
        self.assertEqual(self.call("GET", "/api/me", token=token)[1]["username"], "Clean_Name")

    def test_discord_link_existing_account(self):
        token = self.register("Erin")
        other = self.register("Frank")
        self.discord_on({"c1": {"id": "7", "username": "erin", "name": "erin", "avatar": "pic"},
                         "c2": {"id": "7", "username": "erin", "name": "erin", "avatar": "pic"}})
        # Linking needs a sign-in.
        self.assertEqual(self.call("POST", "/api/discord/start", {"mode": "link"})[0], 401)
        page, (status, body) = self.discord_flow("c1", "link", token)
        self.assertEqual((page, status, body["status"]), (200, 200, "linked"), body)
        self.assertEqual(body["discord"]["id"], "7")
        # Signing in with that Discord account now opens Erin's account.
        self.assertEqual(self.discord_flow("c2")[1][1]["username"], "Erin")
        # One RinkSide account per Discord account.
        self.discord_on({"c3": {"id": "7", "username": "erin", "name": "erin", "avatar": "pic"}})
        page, (status, body) = self.discord_flow("c3", "link", other)
        self.assertEqual((page, status), (400, 400))
        self.assertIn("already linked to Erin", body["error"])
        # Erin has a password, so she can unlink.
        status, body = self.call("POST", "/api/discord/unlink", {}, token=token)
        self.assertEqual((status, body["discord"]), (200, None))

    def test_discord_pictures_show_wherever_players_are_listed(self):
        token, other, third = self.register("Gwen"), self.register("Hal"), self.register("Ivy")
        pic = "https://cdn.discordapp.com/avatars/8/abc.png?size=256"
        self.discord_on({"c1": {"id": "8", "username": "gwen", "name": "gwen", "avatar": pic}})
        self.assertEqual(self.discord_flow("c1", "link", token)[1][1]["status"], "linked")
        self.call("GET", "/api/online", token=token)
        self.call("GET", "/api/online", token=other)
        online = {p["username"]: p["avatar"] for p in self.call("GET", "/api/online")[1]["players"]}
        self.assertEqual(online, {"Gwen": pic, "Hal": ""})
        self.assertEqual(self.call("GET", "/api/players/Gwen")[1]["avatar"], pic)
        self.assertEqual(self.call("GET", "/api/players/Hal")[1]["avatar"], "")
        # Friends and friend requests.
        self.call("POST", "/api/friends", {"username": "Gwen"}, token=other)
        self.call("POST", "/api/friends", {"username": "Hal"}, token=token)
        self.call("POST", "/api/friends", {"username": "Gwen"}, token=third)
        listing = self.call("GET", "/api/friends", token=other)[1]
        self.assertEqual(listing["friends"][0]["avatar"], pic)
        self.assertEqual(self.call("GET", "/api/friends", token=third)[1]["avatars"], {"Gwen": pic})
        self.assertEqual(self.call("GET", "/api/friends", token=token)[1]["avatars"], {})
        # Unlinking takes the picture away.
        self.call("POST", "/api/discord/unlink", {}, token=token)
        self.assertEqual(self.call("GET", "/api/players/Gwen")[1]["avatar"], "")

    def test_discord_pictures_stay_current_with_the_bot_token(self):
        token, plain = self.register("Joe"), self.register("Kim")
        old = "https://cdn.discordapp.com/avatars/9/old.png?size=256"
        self.discord_on({"c1": {"id": "9", "username": "jo", "name": "jo", "avatar": old}})
        self.assertEqual(self.discord_flow("c1", "link", token)[1][1]["status"], "linked")
        pics = self.server.pictures
        self.assertFalse(pics.enabled)  # no token: nothing to do
        pics.token = "bot-token"
        looked_up = []
        current = {"9": {"name": "jo_new", "avatar": "https://cdn.discordapp.com/avatars/9/new.png?size=256"}}
        pics.fetch_user = lambda did: looked_up.append(did) or current.get(did)
        # Just linked: not due, and opening RinkSide doesn't ask yet.
        self.call("GET", "/api/me", token=token)
        self.assertFalse(pics.step())
        # Six hours on, opening RinkSide looks it up; the unlinked account never is.
        db = self.server.accounts._db
        db.execute("UPDATE users SET discord_checked = ? WHERE username = 'Joe'",
                   (time.time() - pics.POKE_AFTER - 5,))
        self.call("GET", "/api/me", token=token)
        self.call("GET", "/api/me", token=plain)
        self.assertTrue(pics.step())
        self.assertFalse(pics.step())
        self.assertEqual(looked_up, ["9"])
        self.assertEqual(self.call("GET", "/api/players/Joe")[1]["avatar"], current["9"]["avatar"])
        self.assertEqual(self.call("GET", "/api/me", token=token)[1]["discord"]["name"], "jo_new")
        # Once a day, everyone linked; a Discord account that's gone keeps its last picture.
        db.execute("UPDATE users SET discord_checked = ? WHERE username = 'Joe'", (time.time() - pics.DAY - 5,))
        current.clear()
        self.assertTrue(pics.step())
        self.assertEqual(self.call("GET", "/api/players/Joe")[1]["avatar"],
                         "https://cdn.discordapp.com/avatars/9/new.png?size=256")
        self.assertFalse(pics.step())

    def test_discord_forgot_password(self):
        token = self.register("Lena")
        other = self.register("Milo")
        pic = "https://cdn.discordapp.com/embed/avatars/1.png"
        self.discord_on({"c1": {"id": "11", "username": "lena", "name": "lena", "avatar": pic},
                         "c2": {"id": "11", "username": "lena", "name": "lena", "avatar": pic},
                         "c3": {"id": "12", "username": "stranger", "name": "stranger", "avatar": pic}})
        self.assertEqual(self.discord_flow("c1", "link", token)[1][1]["status"], "linked")
        # A Discord account linked to nobody can't reset anything, and no account is made.
        page, (status, body) = self.discord_flow("c3", "reset")
        self.assertEqual((page, status), (400, 400))
        self.assertIn("isn't linked", body["error"])
        self.assertIsNone(self.server.accounts.user_for_discord("12"))
        # Lena forgot her password: Discord signs her in with a one-time reset key.
        page, (status, body) = self.discord_flow("c2", "reset")
        self.assertEqual((page, status, body["status"], body["username"]), (200, 200, "signed_in", "Lena"))
        fresh, key = body["token"], body["reset"]
        # A new password that's too short doesn't use the key up.
        self.assertEqual(self.call("POST", "/api/password", {"reset": key, "new_password": "short"}, token=fresh)[0], 400)
        # Only her own session can use it, and only once.
        self.assertEqual(self.call("POST", "/api/password", {"reset": key, "new_password": "brand new pw"},
                                   token=other)[0], 403)
        status, body = self.call("POST", "/api/password", {"reset": key, "new_password": "brand new pw"}, token=fresh)
        self.assertEqual(status, 200, body)
        self.assertEqual(self.call("POST", "/api/password", {"reset": key, "new_password": "another pw 2"},
                                   token=body["token"])[0], 403)
        self.assertEqual(self.call("POST", "/api/login", {"username": "Lena", "password": "brand new pw"})[0], 200)
        # Without a key the current password is still needed.
        self.assertEqual(self.call("POST", "/api/password", {"new_password": "another pw 2"}, token=body["token"])[0], 403)

    def test_admin_reset_password(self):
        self.register("Nico")
        name, temp = self.server.accounts.admin_reset_password("nico")
        self.assertEqual(name, "Nico")
        self.assertEqual(self.call("POST", "/api/login", {"username": "Nico", "password": temp})[0], 200)
        with self.assertRaises(matchserver.ApiError):
            self.server.accounts.admin_reset_password("nobody")

    # --- The Discord bot (DiscordBot): signed slash commands, embed replies ---

    def interact(self, body, key=b"k" * 32, timestamp=None, tamper=False):
        """Sends a slash command the way Discord does, signed with `key`'s secret."""
        raw = json.dumps(body).encode()
        ts = str(int(time.time()) if timestamp is None else timestamp)
        _, sig = ed25519_sign(key, ts.encode() + raw)
        if tamper:
            raw = raw.replace(b"}", b" }", 1)
        req = urllib.request.Request(self.base + "/api/discord/interactions", data=raw, method="POST",
                                     headers={"Content-Type": "application/json", "X-Signature-Ed25519": sig.hex(),
                                              "X-Signature-Timestamp": ts})
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def test_ed25519_matches_rfc8032(self):
        # RFC 8032 section 7.1, tests 1 and 2.
        secret = bytes.fromhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")
        public = bytes.fromhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")
        sig = bytes.fromhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bac"
                            "c61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b")
        self.assertEqual(ed25519_sign(secret, b""), (public, sig))
        self.assertTrue(matchserver.ed25519_verify(public, b"", sig))
        self.assertFalse(matchserver.ed25519_verify(public, b"x", sig))
        self.assertFalse(matchserver.ed25519_verify(public, b"", sig[:63] + bytes([sig[63] ^ 1])))
        public2 = bytes.fromhex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c")
        sig2 = bytes.fromhex("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e"
                             "458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00")
        self.assertTrue(matchserver.ed25519_verify(public2, b"\x72", sig2))
        self.assertFalse(matchserver.ed25519_verify(public2, b"\x72", sig))
        self.assertFalse(matchserver.ed25519_verify(b"\xff" * 32, b"", sig))

    def test_discord_bot_commands(self):
        bot = self.server.bot
        bot.public_key, _ = ed25519_sign(b"k" * 32, b"")
        bot.site = "https://example.org"
        ping = {"type": 1}
        self.assertEqual(self.interact(ping), (200, {"type": 1}))
        # Anything not signed by Discord's key, or too old, is refused.
        self.assertEqual(self.interact(ping, key=b"x" * 32)[0], 401)
        self.assertEqual(self.interact(ping, tamper=True)[0], 401)
        self.assertEqual(self.interact(ping, timestamp=int(time.time()) - 3600)[0], 401)

        def command(name, user_id="500", **options):
            body = {"type": 2, "data": {"name": name, "options": [{"name": k, "value": v} for k, v in options.items()]},
                    "member": {"user": {"id": user_id}}}
            status, answer = self.interact(body)
            self.assertEqual((status, answer["type"]), (200, 4), answer)
            return answer["data"]["embeds"][0], answer["data"]["flags"] == 64

        embed, private = command("leaderboard")
        self.assertIn("No one has placed yet", embed["description"])
        self.assertFalse(private)
        # Players with ranked records.
        db = self.server.accounts._db
        pic = "https://cdn.discordapp.com/avatars/500/a.png"
        for i, (name, rating) in enumerate([("Ace_1", 1520), ("Bob", 1310), ("Cyd", 1105), ("Dia", 950), ("Eddy", 880), ("Finn", 870)]):
            self.server.accounts.register(name, "correct horse", f"10.0.0.{i}")  # past the per-address limit
            uid = db.execute("SELECT id FROM users WHERE username = ?", (name,)).fetchone()[0]
            db.execute("INSERT INTO stats (user_id, rating, games, wins, losses, draws, goals_for, goals_against, "
                       "ranked_games) VALUES (?, ?, 10, ?, ?, 1, 30, 20, 10)", (uid, rating, 9 - i, i))
        db.execute("UPDATE users SET discord_id = '500', discord_name = 'ace', discord_avatar = ? WHERE username = 'Ace_1'", (pic,))
        db.commit()
        embed, _ = command("leaderboard")
        lines = embed["description"].split("\n")
        self.assertEqual(len(lines), 5)
        self.assertIn("**1.** [Ace\\_1](https://example.org/player/Ace_1)  **1520**  Hall of Fame  (9-0-1)", lines[0])
        self.assertNotIn("Finn", embed["description"])
        self.assertEqual(embed["thumbnail"]["url"], pic)
        self.assertEqual(embed["url"], "https://example.org/#standings")
        # /stats with a name, without one (linked), unlinked, and someone who doesn't exist.
        embed, private = command("stats", player="bob")
        self.assertEqual((embed["title"], private), ("Bob", False))
        fields = {f["name"]: f["value"] for f in embed["fields"]}
        self.assertEqual((fields["Rating"], fields["Rank"], fields["Record"]), ("1310", "All-Star", "8-1-1"))
        self.assertEqual(embed["thumbnail"]["url"], "https://example.org/ranks/all-star.png")
        self.assertEqual(embed["color"], matchserver.RANK_COLORS["All-Star"])
        embed, _ = command("stats")
        self.assertEqual((embed["title"], embed["thumbnail"]["url"]), ("Ace_1", pic))
        embed, private = command("stats", user_id="999")
        self.assertTrue(private)
        self.assertIn("isn't linked", embed["title"])
        self.assertIn("Link Discord", embed["description"])
        self.assertIn("https://example.org/#signin", embed["description"])
        embed, private = command("stats", player="nobody")
        self.assertTrue(private)
        self.assertIn("nobody", embed["description"])
        # Placement players show their progress.
        self.server.accounts.register("Newbie", "correct horse", "10.0.1.1")
        fields = {f["name"]: f["value"] for f in command("stats", player="Newbie")[0]["fields"]}
        self.assertEqual(fields["Placement"], "0/5 games")
        embed, private = command("whatever")
        self.assertTrue(private and "embeds" not in embed and embed["title"] == "Unknown command")

    def test_discord_bot_lobbies(self):
        bot = self.server.bot
        bot.site = "https://example.org"
        embed = bot.lobbies()
        self.assertEqual((embed["title"], embed["url"]), ("Games on now", "https://example.org/#lobbies"))
        self.assertIn("No games being played", embed["description"])
        self.assertNotIn("fields", embed)
        alice = self.register("Alice")
        report = {"players": {"Alice": "Playing", "bob": "Queue: Ranked", "cy": "Queue: Ranked"},
                  "rooms": [{"name": "Versus Lobby", "kind": "versus", "members": ["dee"]}],
                  "games": [{"id": "1", "mode": "Ranked", "playing": True, "minutes": 9, "capacity": 2,
                             "players": ["Alice", "b_ob"], "clubs": None},
                            {"id": "2", "mode": "EASHL Club", "playing": True, "minutes": 3, "capacity": 12,
                             "players": ["x", "y"], "clubs": [{"name": "Night Owls", "players": ["x"]},
                                                              {"name": "Ice Dogs", "players": ["y"]}]},
                            {"id": "3", "mode": "EASHL Drop-In", "playing": False, "minutes": 0, "capacity": 12,
                             "players": ["z"], "clubs": None}]}
        self.call("POST", "/api/server/presence", report, headers={"X-Server-Key": "blaze-key"})
        self.call("POST", "/api/live", {"away": "ANA", "home": "VAN", "away_score": 1, "home_score": 3,
                                        "period": "2nd", "clock": "8:42"}, token=alice)
        embed = bot.lobbies()
        self.assertEqual(embed["description"].split("\n"),
                         ["**2** searching for Ranked", "EASHL Drop-In: **11** spots open", "1 game being set up."])
        ranked, club = embed["fields"]
        self.assertEqual(ranked["name"], "Ranked \u00b7 2nd 8:42")
        self.assertEqual(ranked["value"], "**ANA 1 - 3 VAN**\nAlice vs b\\_ob")
        self.assertEqual((club["name"], club["value"]), ("EASHL Club \u00b7 started 3 min ago", "Night Owls vs Ice Dogs"))
        # Past MAX_GAMES: the rest are on the website.
        report["games"] = [dict(report["games"][0], id=str(i)) for i in range(bot.MAX_GAMES + 3)]
        self.call("POST", "/api/server/presence", report, headers={"X-Server-Key": "blaze-key"})
        embed = bot.lobbies()
        self.assertEqual(len(embed["fields"]), bot.MAX_GAMES)
        self.assertEqual(embed["footer"]["text"], "And 3 more on the website.")

    def test_discord_bot_status(self):
        import discordbot
        data = discordbot.RemoteBotData(self.base, None)
        bot = discordbot.DiscordBot(data, "1", "token", None)

        def fields(embed):
            return {f["name"]: f["value"] for f in embed["fields"]}

        # Blaze never reported: the match server is up but Blaze counts as down.
        s, _ = data.status()
        self.assertEqual((s["blaze"]["up"], s["latency"], s["tunnel_games"]), (False, None, 0))
        embed = bot.status()
        self.assertEqual((embed["description"], embed["color"]), ("**Down: Blaze (login and lobbies)**", discordbot.BOT_RED))
        self.assertIn("Not responding", fields(embed)["Blaze (login and lobbies)"])
        # Healthy: Blaze reports, a relay game with a 40 ms ping.
        report = {"players": {"Alice": "Playing", "bob": "Playing", "cy": "In menus"}, "rooms": [],
                  "games": [{"id": "7", "mode": "Ranked", "playing": True, "minutes": 2, "capacity": 2,
                             "players": ["Alice", "bob"], "clubs": None}]}
        self.call("POST", "/api/server/presence", report, headers={"X-Server-Key": "blaze-key"})

        def telemetry(rtt, loss_resends=0):
            now = int(time.time())
            lines = [{"v": 1, "src": "relay", "game": 7, "ts": now, "kind": "player", "slot": slot, "interval_s": 10,
                      "rtt_ms": rtt, "jitter_ms": 4, "resend_requests": loss_resends} for slot in (0, 1)]
            raw = "\n".join(json.dumps(x) for x in lines).encode()
            req = urllib.request.Request(self.base + "/api/server/telemetry", data=raw, method="POST",
                                         headers={"X-Server-Key": "blaze-key"})
            urllib.request.urlopen(req, timeout=5).close()

        telemetry(40)
        bot._status = None
        embed = bot.status()
        self.assertEqual((embed["description"], embed["color"]), ("**All systems normal**", discordbot.BOT_GREEN))
        f = fields(embed)
        self.assertIn("3 players online, 1 match in progress", f["Blaze (login and lobbies)"])
        self.assertIn("**40 ms** average ping", f["Latency"])
        self.assertIn("Answered in", f["Match server"])
        self.assertIn("0 games connected", f["Game tunnel"])
        self.assertIn("Release", f["Release"])
        self.assertIn("timestamp", embed)
        self.assertNotIn("Alice", json.dumps(embed))
        # Cached: a new fact doesn't show until STATUS_TTL passes.
        telemetry(220)
        self.assertEqual(bot.status(), embed)
        bot._status = (time.monotonic() - discordbot.STATUS_TTL - 1, embed)
        embed = bot.status()
        self.assertEqual(embed["description"], "**Degraded: Players' connections are poor**")
        self.assertEqual(embed["color"], discordbot.BOT_AMBER)
        # A pending restart is a notice, not a fault.
        self.server.restart.set(10)
        bot._status = None
        embed = bot.status()
        self.assertIn("Restart announced for <t:", fields(embed)["Release"])
        self.assertEqual(embed["description"], "**Degraded: Players' connections are poor**")
        # The match server can't be reached: still an answer.
        down = discordbot.DiscordBot(discordbot.RemoteBotData("http://127.0.0.1:1", None), "1", "token", None)
        embed = down.status()
        self.assertEqual((embed["description"], embed["color"]), ("**Down: Match server**", discordbot.BOT_RED))
        self.assertEqual(fields(embed)["Match server"], "Not reachable")
        self.assertIn("whole server is down", embed["footer"]["text"])

    def test_discord_bot_status_cache_and_slow(self):
        import discordbot

        class Data:
            calls = 0

            def status(self):
                Data.calls += 1
                return ({"uptime_s": 90000, "blaze": {"up": True, "reporting_s": 5000, "players": 2}, "matches": 0,
                         "tunnel_games": 1, "latency": None, "release": "1.2.3", "restart_at": None}, 3000)

        bot = discordbot.DiscordBot(Data(), "1", "token", None)
        first = bot.status()
        self.assertEqual(bot.status(), first)
        self.assertEqual(Data.calls, 1)
        self.assertEqual(first["description"], "**Degraded: Match server is slow**")
        self.assertIn("Up 1d 1h 0m", first["fields"][0]["value"])
        self.assertIn("No ping data", first["fields"][3]["value"])

    def test_discord_bot_as_its_own_service(self):
        """discordbot.py against a running match server: its public API and, read-only, its database."""
        import discordbot
        db = self.server.accounts._db
        self.server.accounts.register("Ace_1", "correct horse", "10.9.0.1")
        uid = db.execute("SELECT id FROM users WHERE username = 'Ace_1'").fetchone()[0]
        db.execute("INSERT INTO stats (user_id, rating, games, wins, losses, draws, goals_for, goals_against, "
                   "ranked_games) VALUES (?, 1520, 10, 9, 0, 1, 30, 20, 10)", (uid,))
        db.execute("UPDATE users SET discord_id = '500', discord_avatar = 'https://cdn.discordapp.com/a.png' "
                   "WHERE id = ?", (uid,))
        db.commit()
        data = discordbot.RemoteBotData(self.base, os.path.join(self.tmp.name, "t.db"))
        self.assertEqual(data.name_for_discord("500"), "Ace_1")
        self.assertIsNone(data.name_for_discord("999"))
        self.assertIsNone(data.player("nobody"))
        self.assertEqual(data.leaderboard(5)["placement_games"], matchserver.PLACEMENT_GAMES)
        bot = discordbot.DiscordBot(data, "1", "token", "https://example.org")
        bot.public_key, _ = ed25519_sign(b"k" * 32, b"")
        http = discordbot.ThreadingHTTPServer(("127.0.0.1", 0), discordbot.make_handler(bot))
        threading.Thread(target=http.serve_forever, args=(matchserver.HTTP_POLL,), daemon=True).start()
        try:
            base = f"http://127.0.0.1:{http.server_address[1]}"

            def ask(name, **options):
                raw = json.dumps({"type": 2, "data": {"name": name, "options": [{"name": k, "value": v} for k, v in options.items()]},
                                  "member": {"user": {"id": "500"}}}).encode()
                ts = str(int(time.time()))
                _, sig = ed25519_sign(b"k" * 32, ts.encode() + raw)
                req = urllib.request.Request(base + "/api/discord/interactions", data=raw, method="POST",
                                             headers={"X-Signature-Ed25519": sig.hex(), "X-Signature-Timestamp": ts})
                with urllib.request.urlopen(req, timeout=5) as r:
                    return json.loads(r.read())["data"]["embeds"][0]

            self.assertIn("[Ace\\_1](https://example.org/player/Ace_1)", ask("leaderboard")["description"])
            self.assertEqual(ask("stats")["title"], "Ace_1")  # linked: the Discord id from the database
            self.assertEqual(ask("stats", player="ace_1")["fields"][0]["value"], "1520")
            self.assertIn("No games being played", ask("lobbies")["description"])
            # Unsigned: refused.
            req = urllib.request.Request(base + "/api/discord/interactions", data=b"{}", method="POST")
            with self.assertRaises(urllib.error.HTTPError) as e:
                urllib.request.urlopen(req, timeout=5)
            self.assertEqual(e.exception.code, 401)
            e.exception.close()
        finally:
            http.shutdown()
            http.server_close()
        # The match server leaves the commands to the service with --no-discord-bot.
        quiet = matchserver.MatchServer(os.path.join(self.tmp.name, "q.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                        discord_client_id="1", discord_bot_token="t", discord_bot=False)
        self.assertFalse(quiet.bot.enabled)
        self.assertTrue(quiet.pictures.enabled)  # the picture refresh keeps the token
        quiet.http.server_close()
        quiet.relay.sock.close()
        quiet.tunnel.sock.close()
        quiet.accounts._db.close()

    def test_discord_cancel_and_reuse(self):
        self.discord_on({})
        status, start = self.call("POST", "/api/discord/start", {"mode": "login"})
        state = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(start["url"]).query))["state"]
        for _ in range(2):  # the second visit finds the flow used up
            try:
                urllib.request.urlopen(f"{self.base}/auth/discord?error=access_denied&state={state}", timeout=5)
            except urllib.error.HTTPError as e:
                self.assertEqual(e.code, 400)
                e.close()
        status, body = self.call("POST", "/api/discord/poll", {"poll": start["poll"]})
        self.assertEqual(status, 400)
        self.assertIn("cancelled", body["error"])
        # The outcome is given once; a made-up key is unknown.
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": start["poll"]})[0], 404)
        self.assertEqual(self.call("POST", "/api/discord/poll", {"poll": "made-up"})[0], 404)

    def test_login_rate_limit(self):
        self.register("Dave", "the right one")
        for _ in range(matchserver.LOGIN_FAILS_PER_USER):
            self.assertEqual(self.call("POST", "/api/login", {"username": "dave", "password": "guess"})[0], 401)
        # Locked out, even with the right password, until the window passes.
        status, body = self.call("POST", "/api/login", {"username": "Dave", "password": "the right one"})
        self.assertEqual(status, 429, body)
        self.assertIn("try again", body["error"])

    def test_summary(self):
        self.register("Alice")
        self.register("Bob")
        self.call("POST", "/api/server/results", {"match_id": "s1", "mode": "ranked_versus", "host": "Alice",
                                                  "guest": "Bob", "host_score": 4, "guest_score": 1},
                  headers={"X-Server-Key": "blaze-key"})
        status, body = self.call("GET", "/api/summary")
        self.assertEqual(status, 200)
        self.assertEqual((body["players"], body["games"], body["online"]), (2, 1, 0))
        self.assertEqual((body["recent"][0]["host"], body["recent"][0]["host_score"]), ("Alice", 4))

    def test_reports(self):
        token = self.register("Reporter1")
        req = urllib.request.Request(self.base + "/api/reports", method="POST", data=b"line 1\nline 2\n")
        req.add_header("Authorization", f"Bearer {token}")
        with urllib.request.urlopen(req, timeout=5) as r:
            name = json.loads(r.read())["report"]
        self.assertTrue(name.endswith("-Reporter1.log"))
        saved = os.path.join(self.tmp.name, "reports", name)
        with open(saved, "rb") as f:
            self.assertEqual(f.read(), b"line 1\nline 2\n")
        req = urllib.request.Request(self.base + "/api/reports", method="POST", data=b"x")
        with self.assertRaises(urllib.error.HTTPError) as cm:
            urllib.request.urlopen(req, timeout=5)
        self.assertEqual(cm.exception.code, 401)
        cm.exception.close()

    def test_desync_trace(self):
        token = self.register("Tracer1")
        req = urllib.request.Request(self.base + "/api/desync", method="POST", data=b"NHLDSY1\0data")
        req.add_header("Authorization", f"Bearer {token}")
        with urllib.request.urlopen(req, timeout=5) as r:
            name = json.loads(r.read())["trace"]
        self.assertTrue(name.endswith("-Tracer1.bin"))
        with open(os.path.join(self.tmp.name, "reports", "desync", name), "rb") as f:
            self.assertEqual(f.read(), b"NHLDSY1\0data")
        req = urllib.request.Request(self.base + "/api/desync", method="POST", data=b"junk")
        req.add_header("Authorization", f"Bearer {token}")
        with self.assertRaises(urllib.error.HTTPError) as cm:
            urllib.request.urlopen(req, timeout=5)
        self.assertEqual(cm.exception.code, 400)
        cm.exception.close()

    def test_website_served(self):
        req = urllib.request.Request(self.base + "/")
        with urllib.request.urlopen(req, timeout=5) as r:
            self.assertEqual(r.status, 200)
            self.assertIn(b"<html", r.read().lower())
        # No escaping the web root.
        self.assertEqual(self.call("GET", "/..%2fmatchserver.py")[0], 404)

    def test_website_files_revalidate(self):
        import http.client

        def get(path, etag=None):
            conn = http.client.HTTPConnection("127.0.0.1", self.server.http_port, timeout=5)
            try:
                conn.request("GET", path, headers={"If-None-Match": etag} if etag else {})
                r = conn.getresponse()
                return r.status, r.getheader("ETag"), r.getheader("Cache-Control"), r.read()
            finally:
                conn.close()
        status, etag, cache, body = get("/ranks/rookie.png")
        self.assertEqual((status, cache), (200, "public, max-age=3600"))
        self.assertTrue(etag and body)
        self.assertEqual(get("/ranks/rookie.png", etag)[::3], (304, b""))
        # As Caddy's encode passes it back for a compressed answer, and weak.
        self.assertEqual(get("/ranks/rookie.png", etag[:-1] + '-gzip"')[0], 304)
        self.assertEqual(get("/ranks/rookie.png", "W/" + etag)[0], 304)
        self.assertEqual(get("/ranks/rookie.png", '"other"')[0], 200)
        status, etag, cache, _ = get("/")
        self.assertEqual((status, cache), (200, "no-cache"))  # the page itself is checked every time
        self.assertEqual(get("/", etag)[0], 304)

    def get(self, path):
        try:
            with urllib.request.urlopen(self.base + path, timeout=10) as r:
                return r.status, r.headers.get("Content-Type"), r.read()
        except urllib.error.HTTPError as e:
            with e:
                return e.code, e.headers.get("Content-Type"), e.read()

    def test_player_link_previews(self):
        self.register("Ace_1")
        uid = self.server.accounts._db.execute("SELECT id FROM users WHERE username = 'Ace_1'").fetchone()[0]
        self.server.accounts._db.execute(
            "INSERT INTO stats (user_id, rating, games, wins, losses, draws, goals_for, goals_against, ranked_games) "
            "VALUES (?, 1310, 18, 12, 5, 1, 48, 31, 18)", (uid,))
        self.server.accounts._db.commit()
        # The profile's address is the website, its preview that player's (any spelling).
        status, kind, page = self.get("/player/ace_1")
        page = page.decode()
        self.assertEqual((status, kind), (200, "text/html; charset=utf-8"))
        self.assertIn('<base href="/">', page)
        self.assertIn("<title>Ace_1 on RinkSide</title>", page)
        self.assertIn('<meta property="og:title" content="Ace_1 on RinkSide">', page)
        self.assertIn("All-Star, 1310 rating. 12-5-1 over 18 games, 67% won.", page)
        self.assertIn('/player/Ace_1">', page)
        self.assertIn('<meta name="theme-color" content="#c294f5">', page)
        # Someone who doesn't exist: the site's own preview.
        status, _, page = self.get("/player/nobody")
        self.assertEqual(status, 404)
        self.assertIn('content="RinkSide: NHL Legacy, on your PC"', page.decode())
        if not self.server.cards.enabled:
            self.skipTest("no Pillow: no share cards")
        image = re.search(r'<meta property="og:image" content="([^"]+)"', self.get("/player/Ace_1")[2].decode())[1]
        self.assertRegex(image, r"^http://127\.0\.0\.1:\d+/og/player/Ace_1\.png\?v=[0-9a-f]{12}$")
        status, kind, png = self.get(urllib.parse.urlsplit(image).path)
        self.assertEqual((status, kind, png[:8]), (200, "image/png", b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(struct.unpack(">II", png[16:24]), (1200, 630))
        self.assertIs(self.server.cards.png("Ace_1"), self.server.cards.png("ace_1"))  # drawn once
        self.assertEqual(self.get("/og/player/nobody.png")[0], 404)
        # A new game is a new card, at a new address.
        self.server.accounts._db.execute("UPDATE stats SET games = 19, wins = 13 WHERE user_id = ?", (uid,))
        self.server.accounts._db.commit()
        self.assertNotIn(image, self.get("/player/Ace_1")[2].decode())
        self.assertNotEqual(self.get("/og/player/Ace_1.png")[2], png)

    def test_cancel_and_requeue(self):
        ta = self.register("Carol")
        t1 = self.call("POST", "/api/queue", {"mode": "versus"}, ta)[1]["ticket"]
        # Re-queueing replaces the old ticket rather than matching against yourself.
        t2 = self.call("POST", "/api/queue", {"mode": "versus"}, ta)[1]["ticket"]
        self.assertEqual(self.call("GET", f"/api/queue/{t1}", token=ta)[0], 404)
        self.assertEqual(self.call("GET", "/api/modes")[1]["queued"]["versus"], 1)
        self.assertEqual(self.call("DELETE", f"/api/queue/{t2}", token=ta)[1]["status"], "cancelled")
        self.assertEqual(self.call("GET", "/api/modes")[1]["queued"]["versus"], 0)

    def test_main_server_sign_in_is_off_without_main_server_url(self):
        self.assertEqual(self.call("POST", "/api/auth/main", {"token": "anything"})[0], 404)


class FakeMainServer(BaseHTTPRequestHandler):
    """The main server's /api/auth/dev and /api/me, for the accounts in server.users:
    token -> [user_id, username, role]."""

    def do_GET(self):
        auth = self.headers.get("Authorization", "")
        user = self.server.users.get(auth[len("Bearer "):]) if auth.startswith("Bearer ") else None
        if user is None:
            status, body = 401, {"error": "not logged in"}
        elif self.path == "/api/auth/dev":
            status, body = (204, None) if user[2] == "dev" else (403, {"error": "developers only"})
        elif self.path == "/api/me":
            status, body = 200, {"user_id": user[0], "username": user[1]}
        else:
            status, body = 404, {"error": "not found"}
        raw = json.dumps(body).encode() if body is not None else b""
        self.send_response(status)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def log_message(self, *args):
        pass


class MainServerSignInTest(unittest.TestCase):
    """POST /api/auth/main on a staging server (--main-server-url): a dev's main-server
    session signs in to a staging account of its own."""
    call = MatchServerTest.call
    register = MatchServerTest.register

    def setUp(self):
        self.main = ThreadingHTTPServer(("127.0.0.1", 0), FakeMainServer)
        self.main.users = {"dev-tok": [7, "Dev_1", "dev"], "player-tok": [8, "Player_1", ""]}
        threading.Thread(target=self.main.serve_forever, args=(matchserver.HTTP_POLL,), daemon=True).start()
        self.tmp = tempfile.TemporaryDirectory()
        self.server = matchserver.MatchServer(
            os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
            main_server_url=f"http://127.0.0.1:{self.main.server_address[1]}")
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"

    def tearDown(self):
        self.main.shutdown()
        self.main.server_close()
        self.server.stop()
        self.server.accounts._db.close()
        self.tmp.cleanup()

    def sign_in(self, token):
        return self.call("POST", "/api/auth/main", {"token": token})

    def test_dev_gets_a_staging_session(self):
        status, body = self.sign_in("dev-tok")
        self.assertEqual((status, body.get("username")), (200, "Dev_1"), body)
        status, me = self.call("GET", "/api/me", token=body["token"])
        self.assertEqual((status, me["username"]), (200, "Dev_1"))
        # A dev on staging too: its updates (Caddy's forward_auth) are served.
        req = urllib.request.Request(self.base + "/api/auth/dev", headers={"Authorization": f"Bearer {body['token']}"})
        with urllib.request.urlopen(req, timeout=5) as r:
            self.assertEqual(r.status, 204)

    def test_non_dev_is_refused(self):
        self.assertEqual(self.sign_in("player-tok")[0], 403)

    def test_bad_token_is_refused(self):
        self.assertEqual(self.sign_in("not-a-token")[0], 401)
        self.assertEqual(self.sign_in("")[0], 401)

    def test_main_server_down(self):
        self.main.shutdown()
        self.main.server_close()
        self.assertEqual(self.sign_in("dev-tok")[0], 502)

    def test_same_main_user_same_staging_account(self):
        first = self.call("GET", "/api/me", token=self.sign_in("dev-tok")[1]["token"])[1]
        second = self.call("GET", "/api/me", token=self.sign_in("dev-tok")[1]["token"])[1]
        self.assertEqual(first["user_id"], second["user_id"])

    def test_rename_on_main_follows(self):
        first = self.call("GET", "/api/me", token=self.sign_in("dev-tok")[1]["token"])[1]
        self.main.users["dev-tok"][1] = "Dev_Renamed"
        status, body = self.sign_in("dev-tok")
        self.assertEqual((status, body.get("username")), (200, "Dev_Renamed"), body)
        me = self.call("GET", "/api/me", token=body["token"])[1]
        self.assertEqual((me["user_id"], me["username"]), (first["user_id"], "Dev_Renamed"))

    def test_name_taken_by_unlinked_account(self):
        token = self.register("Dev_1")
        status, body = self.sign_in("dev-tok")
        self.assertEqual((status, body.get("error")), (409, "that name is taken on the staging server"))
        # The existing account is left alone: not made a dev, still its owner's.
        self.assertEqual(self.server.accounts.role(self.call("GET", "/api/me", token=token)[1]["user_id"]), "")


if __name__ == "__main__":
    unittest.main()
