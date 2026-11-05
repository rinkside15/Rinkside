"""Checks for spectate.py: python -m unittest test_spectate (from tools/matchserver)."""

import json
import unittest

import spectate
from spectate import Observers, RinkFeed, SpectateError, clean_batch


def sample(**over):
    s = {"puck": [1.0, 0.1, -2.0], "players": [[0, 3, 4.5, -1.25], [1, 19, -10, 6]],
         "score": [1, 2], "period": 2, "clock": 754}
    s.update(over)
    return s


class FakeObservers(Observers):
    def __init__(self, answers):
        super().__init__("http://192.0.2.1:8082/nhl14", "YOUR_OBSERVER_KEY_HERE")
        self.answers = answers

    def _call(self, method):
        return self.answers.pop(0)


class WatchersTest(unittest.TestCase):
    def test_watchers(self):
        o = FakeObservers([(200, {"42": ["@Observer1", "@Observer2"], "bad": ["x"]})])
        o.poll()
        self.assertEqual(o.watchers("42"), ["@Observer1", "@Observer2"])
        self.assertEqual(o.watchers("7"), [])

    def test_failed_poll_keeps_the_last_list(self):
        o = FakeObservers([(200, {"42": ["@Observer1"]}), (0, None)])
        o.poll()
        o.poll()
        self.assertEqual(o.watchers("42"), ["@Observer1"])

    def test_off_without_key(self):
        self.assertFalse(Observers("http://192.0.2.1:8082/nhl14", None).enabled)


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
        self.assertEqual(f.due("42", 0, spectate.RINK_DELAY), [])  # held back by the delay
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
