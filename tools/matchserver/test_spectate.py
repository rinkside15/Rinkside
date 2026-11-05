"""Checks for spectate.py: python -m unittest test_spectate (from tools/matchserver)."""

import json
import unittest
import urllib.parse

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

    def _call(self, method, body=None):
        return self.answers.pop(0)


GOOD = {"name": "@Observer1", "token": "42:1900000000:cce8e2818def94c061161900bf40dd46:@Observer1",
        "relay": "192.0.2.1:47800", "gameId": "42", "mode": "teamplay", "delay": 30}


class MintTest(unittest.TestCase):
    def test_mint_and_link(self):
        o = FakeObservers([(200, dict(GOOD))])
        m = o.mint("user_1")
        link = Observers.link(m)
        self.assertTrue(link.startswith("rinkside://watch?"))
        q = dict(urllib.parse.parse_qsl(link.split("?", 1)[1]))
        self.assertEqual(q, {"name": "@Observer1", "token": GOOD["token"], "stream": "192.0.2.1:47800",
                             "mode": "teamplay"})
        self.assertIn("%40Observer1", link)  # '@' and ':' are encoded
        self.assertEqual(o.delay("42"), 30)
        self.assertEqual(o.delay("43"), spectate.DEFAULT_DELAY)

    def test_mint_errors(self):
        for status in (403, 404, 409, 429):
            with self.assertRaises(SpectateError) as e:
                FakeObservers([(status, None)]).mint("user_1")
            self.assertEqual(e.exception.status, status)
        with self.assertRaises(SpectateError) as e:
            FakeObservers([(0, None)]).mint("user_1")
        self.assertEqual(e.exception.status, 503)

    def test_mint_refuses_odd_answers(self):
        for bad in ({"name": "Observer1"}, {"relay": "192.0.2.1"}, {"mode": "eashl"}, {"token": "a b"},
                    {"gameId": "x"}, {"delay": "30"}):
            with self.assertRaises(SpectateError):
                FakeObservers([(200, dict(GOOD, **bad))]).mint("user_1")

    def test_watchers(self):
        o = FakeObservers([(200, {"42": ["@Observer1", "@Observer2"], "bad": ["x"]})])
        o.poll()
        self.assertEqual(o.watchers("42"), ["@Observer1", "@Observer2"])
        self.assertEqual(o.watchers("7"), [])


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
    def test_delay_and_stream(self):
        f = RinkFeed("YOUR_RINK_KEY_HERE")
        self.assertTrue(f.check_key("YOUR_RINK_KEY_HERE"))
        self.assertFalse(f.check_key("wrong"))
        raw = json.dumps({"t": 5, "hz": 10, "samples": [sample()]}).encode()
        self.assertEqual(f.ingest("42", raw), 1)
        self.assertTrue(f.live("42"))
        self.assertEqual(f.due("42", 0, 30), [])               # held back by the delay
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
