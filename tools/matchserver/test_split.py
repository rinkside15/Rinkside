"""The match server split in two (--role tunnel / --role api, tunnelsplit.py), on loopback.

    python -B -m unittest discover -s tools/matchserver
"""

import json
import os
import socket
import struct
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import matchserver  # noqa: E402
import tunnelsplit  # noqa: E402

matchserver.HTTP_POLL = 0.02
tunnelsplit.PULL_EVERY = 0.1
KEY = "YOUR_SERVER_KEY_HERE"


def hello(xuid: int, ticket: str = "") -> bytes:
    return b"NHLT" + bytes((1, 0, 0, 0)) + struct.pack("<IQ", 7, xuid) + ticket.encode()


def wait_for(check, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if check():
            return True
        time.sleep(0.02)
    return False


class SplitTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.tmp.name, "t.db")
        self.udp = tunnelsplit.TunnelServer("127.0.0.1", 0, 0, "127.0.0.1:0", "http://127.0.0.1:9", KEY)
        self.udp.start()
        self.api = self.start_api(0)
        self.udp.link.url = f"http://127.0.0.1:{self.api.http_port}/api/server/tunnel"
        self.sockets = []

    def start_api(self, port):
        api = matchserver.MatchServer(self.db, "127.0.0.1", port, self.udp.relay.port, server_key=KEY, role="api",
                                      tunnel_urls=[f"http://127.0.0.1:{self.udp.control_port}"])
        api.start()
        return api

    def stop_api(self):
        self.api.stop()
        self.api.accounts._db.close()

    def tearDown(self):
        for s in self.sockets:
            s.close()
        self.stop_api()
        self.udp.stop()
        self.tmp.cleanup()

    def call(self, method, path, body=None, token=None, headers=None):
        req = urllib.request.Request(f"http://127.0.0.1:{self.api.http_port}{path}", method=method,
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

    def player(self, name):
        """(token, game socket, its tunnel address) for a signed-up player whose game registered."""
        token = self.call("POST", "/api/register", {"username": name, "password": "correct horse"})[1]["token"]
        ticket = self.call("POST", "/api/game-ticket", {}, token=token)[1]["ticket"]
        g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        g.bind(("127.0.0.1", 0))  # the address the tunnel sees it from
        g.settimeout(2)
        self.sockets.append(g)
        g.sendto(hello(matchserver.xuid_for(name), ticket), ("127.0.0.1", self.udp.tunnel.port))
        vip = g.recvfrom(64)[0][12:16]
        self.assertTrue(wait_for(lambda: self.udp.tunnel.verified_user(g.getsockname()) is not None))
        return token, g, vip, ticket

    def test_api_restart_keeps_forwarding(self):
        _, ga, _, _ = self.player("Ann_1")
        _, gb, vb, _ = self.player("Ben_1")
        port = self.api.http_port
        sent, got, stop = [0], [], threading.Event()

        def send():
            while not stop.is_set():
                ga.sendto(b"NHLT" + bytes((4, 0, 0, 0)) + vb + struct.pack("<HH", 3074, 3074)
                          + struct.pack("<I", sent[0]), ("127.0.0.1", self.udp.tunnel.port))
                sent[0] += 1
                time.sleep(0.005)

        def receive():
            gb.settimeout(0.5)
            while not stop.is_set():
                try:
                    data = gb.recv(256)
                except socket.timeout:
                    continue
                if data[4] == 4:
                    got.append((struct.unpack_from("<I", data, 16)[0], time.monotonic()))

        threads = [threading.Thread(target=send), threading.Thread(target=receive)]
        for t in threads:
            t.start()
        try:
            time.sleep(0.5)
            self.stop_api()
            # The api is down: a new game still gets its address; its ticket waits for the api.
            cal = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            cal.settimeout(2)
            self.sockets.append(cal)
            cal.sendto(hello(matchserver.xuid_for("Cal_1"), "x" * 32), ("127.0.0.1", self.udp.tunnel.port))
            self.assertEqual(cal.recvfrom(64)[0][4], 2)
            time.sleep(0.5)
            self.api = self.start_api(port)
            time.sleep(0.5)
        finally:
            stop.set()
            for t in threads:
                t.join(5)
        seqs = [s for s, _ in got]
        self.assertGreater(len(seqs), 100)
        self.assertEqual(seqs, sorted(seqs))
        self.assertGreaterEqual(len(seqs), sent[0] - 5)  # the last few may still be on their way
        gap = max(b - a for (_, a), (_, b) in zip(got, got[1:]))
        self.assertLess(gap, 0.25, "forwarding paused while the api restarted")
        # The new api process sees the games the tunnel kept, verified.
        key = {"X-Server-Key": KEY}
        status, out = self.call("GET", f"/api/server/verify?xuid={matchserver.xuid_for('Ann_1')}&ip=127.0.0.1",
                                headers=key)
        self.assertEqual((status, out["username"]), (200, "Ann_1"))
        self.assertEqual(self.call("GET", "/api/summary")[1]["online"], 3)
        self.assertEqual([p["username"] for p in self.call("GET", "/api/online")[1]["players"]],
                         ["Ann_1", "Ben_1"])

    def test_lookups_go_to_the_api(self):
        ta, ga, va, _ = self.player("Ann_1")
        tb, gb, vb, _ = self.player("Ben_1")
        self.call("POST", "/api/friends", {"username": "Ben_1"}, ta)
        self.call("POST", "/api/friends", {"username": "Ann_1"}, tb)
        # Friends list (FRIENDS? -> FRIENDS), answered from the api's accounts.
        ga.sendto(b"NHLT" + bytes((5, 0, 0, 0)) + struct.pack("<I", 9), ("127.0.0.1", self.udp.tunnel.port))
        reply = ga.recv(256)
        self.assertEqual(reply[4], 6)
        self.assertEqual(reply[12], 1)
        self.assertEqual(struct.unpack_from("<QB", reply, 13), (matchserver.xuid_for("Ben_1"), 1))
        self.assertEqual(reply[22:38].rstrip(b"\0"), b"Ben_1")
        # An invite reaches the friend's game.
        ga.sendto(b"NHLT" + bytes((7, 0, 0, 0)) + struct.pack("<IQB", 5, matchserver.xuid_for("Ben_1"), 2) + b"hi",
                  ("127.0.0.1", self.udp.tunnel.port))
        self.assertEqual(gb.recv(256)[4], 8)
        ack = ga.recv(256)
        self.assertEqual((ack[4], ack[12]), (9, 0))
        # The api reads the tunnel: online, friends' status, Blaze sign-in.
        friends = self.call("GET", "/api/friends", token=ta)[1]["friends"]
        self.assertEqual([(f["username"], f["online"]) for f in friends], [("Ben_1", True)])
        # Presence reaches the tunnel (voice, invites by lobby room) by its pull.
        self.call("POST", "/api/server/presence", {"players": {"Ann_1": "Playing Versus"}, "games": [
            {"id": "77", "players": ["Ann_1", "Ben_1"], "playing": True}]},
                  headers={"X-Server-Key": KEY, "X-Blaze-Slot": "a"})
        self.assertTrue(wait_for(lambda: self.udp.presence.game_playing(77)))
        self.assertEqual(self.udp.presence.game_players(77), frozenset({"ann_1", "ben_1"}))

    def test_outdated_and_renamed(self):
        updates = os.path.join(self.tmp.name, "updates")
        os.makedirs(updates)
        self.api.releases.folder = matchserver.pathlib.Path(updates)
        ta, ga, _, _ = self.player("Ann_1")  # no version: an old launcher
        with open(os.path.join(updates, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump({"version": "0.17.2"}, f)
        os.makedirs(os.path.join(updates, "linux"))
        with open(os.path.join(updates, "linux", "manifest.json"), "w", encoding="utf-8") as f:
            json.dump({"version": "0.17.2"}, f)
        self.assertTrue(wait_for(lambda: self.udp.gate.versions.get("windows") == "0.17.2"))
        self.assertTrue(wait_for(lambda: self.call("POST", "/api/server/presence", {"players": {}},
                                                   headers={"X-Server-Key": KEY})[1]["outdated"] == ["ann_1"]))
        # A rename reaches the tunnel: its games go by the new name, with the XUID of the first.
        self.assertEqual(self.call("POST", "/api/account/username", {"username": "Ann_2"}, ta)[0], 200)
        self.assertEqual(self.udp.tunnel.verified_user(ga.getsockname())[1], "Ann_2")
        self.assertEqual(self.udp.link.xuid("Ann_2"), matchserver.xuid_for("Ann_1"))

    def test_relay_match_reaches_the_tunnel(self):
        ta = self.call("POST", "/api/register", {"username": "Ann_1", "password": "correct horse"})[1]["token"]
        tb = self.call("POST", "/api/register", {"username": "Ben_1", "password": "correct horse"})[1]["token"]
        qa = self.call("POST", "/api/queue", {"mode": "versus"}, ta)[1]["ticket"]
        self.call("POST", "/api/queue", {"mode": "versus"}, tb)
        m = self.call("GET", f"/api/queue/{qa}", token=ta)[1]["match"]
        mid, key = bytes.fromhex(m["match_id"]), bytes.fromhex(m["key"])
        self.assertEqual(m["relay_port"], self.udp.relay.port)
        self.assertTrue(wait_for(lambda: mid in self.udp.matchmaker.matches))
        a, b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM), socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sockets += [a, b]
        b.settimeout(2)
        relay = ("127.0.0.1", m["relay_port"])
        b.sendto(matchserver.relay_packet(key, mid, 1, b""), relay)
        time.sleep(0.05)
        a.sendto(matchserver.relay_packet(key, mid, 0, b"pads"), relay)
        self.assertEqual(b.recv(256)[21:], b"pads")

    def test_control_needs_the_key(self):
        req = urllib.request.Request(f"http://127.0.0.1:{self.udp.control_port}/state",
                                     headers={"X-Server-Key": "wrong"})
        with self.assertRaises(urllib.error.HTTPError) as e:
            urllib.request.urlopen(req, timeout=5)
        self.assertEqual(e.exception.code, 403)
        e.exception.close()
        self.assertEqual(self.call("POST", "/api/server/tunnel", {"op": "presence"})[0], 403)
        self.assertEqual(self.call("POST", "/api/server/tunnel", {"op": "nope"}, headers={"X-Server-Key": KEY})[0], 400)


class MergedTunnelsTest(unittest.TestCase):
    def test_states_merge_and_a_quiet_tunnel_drops_out(self):
        client = tunnelsplit.TunnelClient(["http://192.0.2.1:1", "http://192.0.2.2:1"], KEY, matchserver.xuid_for)
        states = {"http://192.0.2.1:1": {"users": ["Ann_1"], "xuids": [1], "count": 2, "outdated": ["Ann_1"]},
                  "http://192.0.2.2:1": {"users": ["ben_1"], "xuids": [2], "count": 1, "outdated": []}}
        real = tunnelsplit._request
        tunnelsplit._request = lambda url, key, body, timeout: states[url.rsplit("/", 1)[0]]
        try:
            self.assertEqual(client.online_users(), ["Ann_1", "ben_1"])
            self.assertEqual((client.online_count(), client.online(1), client.online(2), client.online(3)),
                             (3, True, True, False))
            self.assertEqual(client.outdated_users(), ["Ann_1"])

            def down(url, key, body, timeout):
                if "192.0.2.2" in url:
                    raise OSError("refused")
                return states[url.rsplit("/", 1)[0]]
            tunnelsplit._request = down
            client._at = float("-inf")
            self.assertEqual(client.online_count(), 3)  # its last state, for a restart's length
            client._last["http://192.0.2.2:1"] = (client._last["http://192.0.2.2:1"][0],
                                                   time.monotonic() - matchserver.TUNNEL_ONLINE_TTL - 1)
            client._at = float("-inf")
            self.assertEqual(client.online_users(), ["Ann_1"])
        finally:
            tunnelsplit._request = real


if __name__ == "__main__":
    unittest.main()
