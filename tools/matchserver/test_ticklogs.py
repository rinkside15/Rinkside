"""Tests for ticklogs.py and POST /api/ticklog in matchserver.py.

    python -m unittest discover -s tools/matchserver -v
"""

import os
import pathlib
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import matchserver  # noqa: E402
import ticklogs  # noqa: E402

KEY = bytes(range(32))
UUID = "00000000-0000-4000-8000-000000000001"


class TickLogsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = pathlib.Path(self.tmp.name)
        self.logs = ticklogs.TickLogs(self.dir, {"node-1": KEY})

    def tearDown(self):
        self.tmp.cleanup()

    def post(self, offset, body, uuid=UUID, key=KEY, node="node-1"):
        return self.logs.append(node, ticklogs.mac(key, uuid, offset, body), uuid, offset, body)

    def test_appends_in_order_and_acknowledges_repeats(self):
        self.assertEqual(self.post(0, b'{"k":"setup"}\n'), (200, {"size": 14}))
        self.assertEqual(self.post(14, b'{"k":"tick"}\n'), (200, {"size": 27}))
        # A retry whose answer was lost: acknowledged, not written twice.
        self.assertEqual(self.post(14, b'{"k":"tick"}\n'), (200, {"size": 27}))
        # Overlapping: only the new part is written.
        self.assertEqual(self.post(14, b'{"k":"tick"}\n{"k":"end"}\n'), (200, {"size": 39}))
        self.assertEqual((self.dir / f"{UUID}.jsonl").read_bytes(), b'{"k":"setup"}\n{"k":"tick"}\n{"k":"end"}\n')

    def test_gap_is_refused_with_the_size(self):
        self.post(0, b"a\n")
        self.assertEqual(self.post(5, b"b\n"), (409, {"size": 2}))
        self.assertEqual((self.dir / f"{UUID}.jsonl").read_bytes(), b"a\n")

    def test_refuses_bad_mac_node_uuid_and_size(self):
        self.assertEqual(self.post(0, b"a\n", key=bytes(32))[0], 403)
        self.assertEqual(self.post(0, b"a\n", node="node-2")[0], 403)
        # Tampered body under a MAC for another one.
        self.assertEqual(self.logs.append("node-1", ticklogs.mac(KEY, UUID, 0, b"a\n"), UUID, 0, b"b\n")[0], 403)
        # The uuid is the file name: nothing but a lowercase GUID.
        for bad in ("../../etc/passwd", UUID.replace("1", "A"), UUID + "x"):
            self.assertEqual(self.post(0, b"a\n", uuid=bad)[0], 400)
        self.assertEqual(self.post(0, b"x" * (ticklogs.MAX_CHUNK + 1))[0], 413)
        with mock_max_file(10):
            self.assertEqual(self.post(0, b"x" * 11)[0], 413)
        self.assertEqual(list(self.dir.iterdir()), [])

    def test_total_is_capped_oldest_first(self):
        other = [f"00000000-0000-4000-8000-00000000000{n}" for n in (2, 3)]
        self.logs.max_total = 10
        self.post(0, b"aaaa\n", uuid=other[0])
        os.utime(self.dir / f"{other[0]}.jsonl", (1, 1))
        self.post(0, b"bbbb\n", uuid=other[1])
        # 5 + 5 + 5 > 10: the oldest file goes, the others stay.
        self.assertEqual(self.post(0, b"cccc\n")[0], 200)
        self.assertEqual(sorted(p.name for p in self.dir.iterdir()), sorted([f"{other[1]}.jsonl", f"{UUID}.jsonl"]))
        # One match alone past the cap: nothing else to drop, refused, and nothing written.
        self.assertEqual(self.post(5, b"d" * 20)[0], 507)
        self.assertEqual((self.dir / f"{UUID}.jsonl").read_bytes(), b"cccc\n")

    def test_old_files_are_deleted(self):
        self.post(0, b"a\n")
        old = self.dir / "00000000-0000-4000-8000-000000000002.jsonl"
        old.write_bytes(b"b\n")
        os.utime(old, (time.time() - 15 * 86400,) * 2)
        self.logs._pruned = 0
        self.post(2, b"c\n")
        self.assertFalse(old.exists())
        self.assertTrue((self.dir / f"{UUID}.jsonl").exists())

    def test_parse_keys(self):
        keys = ticklogs.parse_keys(["# comment", "", f"node-1 {KEY.hex()}"])
        self.assertEqual(keys, {"node-1": KEY})
        with self.assertRaises(ValueError) as e:
            ticklogs.parse_keys(["node-1 abc"])
        self.assertNotIn("abc", str(e.exception))

    def test_mac_matches_the_node(self):
        # The vector rinkside-node's auth::ticklog_mac test checks (crates/node/src/auth.rs).
        self.assertEqual(ticklogs.mac(bytes([0x11] * 32), UUID, 5, b"{}\n"),
                         "77cee667755e9e6956f5f81945c1a2eca55e20b34691de6f3f1dafd440224dda")


class mock_max_file:
    def __init__(self, n):
        self.n = n

    def __enter__(self):
        self.old, ticklogs.MAX_FILE = ticklogs.MAX_FILE, self.n

    def __exit__(self, *exc):
        ticklogs.MAX_FILE = self.old


class TickLogServerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        keys = os.path.join(self.tmp.name, "node-keys.txt")
        pathlib.Path(keys).write_text(f"node-1 {KEY.hex()}\n")
        self.server = matchserver.MatchServer(os.path.join(self.tmp.name, "t.db"), "127.0.0.1", 0, 0, tunnel_port=0,
                                              node_keys=keys)
        self.server.start()
        self.base = f"http://127.0.0.1:{self.server.http_port}"

    def tearDown(self):
        self.server.stop()
        self.server.accounts._db.close()
        self.tmp.cleanup()

    def post(self, path, body, headers):
        req = urllib.request.Request(self.base + path, method="POST", data=body, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            with e:
                return e.code, e.read()

    def test_endpoint(self):
        body = b'{"t":0,"k":"setup"}\n'
        signed = {"X-Node": "node-1", "X-Node-Mac": ticklogs.mac(KEY, UUID, 0, body)}
        self.assertEqual(self.post(f"/api/ticklog/{UUID}?offset=0", body, signed), (200, b'{"size": 20}'))
        self.assertEqual(self.post(f"/api/ticklog/{UUID}?offset=1", body, signed)[0], 403, "offset is signed")
        self.assertEqual(self.post(f"/api/ticklog/{UUID}", body, signed)[0], 400)
        stored = pathlib.Path(self.tmp.name) / "ticklogs" / f"{UUID}.jsonl"
        self.assertEqual(stored.read_bytes(), body)

    def test_off_without_node_keys(self):
        plain = matchserver.MatchServer(os.path.join(self.tmp.name, "p.db"), "127.0.0.1", 0, 0, tunnel_port=0)
        plain.start()
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{plain.http_port}/api/ticklog/{UUID}?offset=0",
                                         method="POST", data=b"a\n")
            with self.assertRaises(urllib.error.HTTPError) as e:
                urllib.request.urlopen(req, timeout=5)
            self.assertEqual(e.exception.code, 404)
            e.exception.close()
        finally:
            plain.stop()
            plain.accounts._db.close()


if __name__ == "__main__":
    unittest.main()
