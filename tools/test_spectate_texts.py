"""tools/spectate_texts.py against a stand-in for Puck Peak's loc.LocFile.

    cd tools; python -m unittest test_spectate_texts
"""
import unittest

from spectate_texts import TEXTS, spectate_texts


class FakeLoc:
    def __init__(self, existing, alphabet):
        self.values = dict(existing)
        self.tree = None
        self.alphabet = alphabet

    def _codes(self, tree):
        return {b: "0" for b in self.alphabet}

    def get(self, key):
        return self.values.get(key)

    def set(self, key, value):
        self.values[key] = value


ALL_BYTES = bytes(range(256))


class SpectateTextsTest(unittest.TestCase):
    def test_adds_every_text_once(self):
        loc = FakeLoc({}, ALL_BYTES)
        self.assertEqual(spectate_texts(loc), len(TEXTS))
        self.assertEqual(loc.get("RS_SPECTATE"), "Spectate")
        self.assertEqual(spectate_texts(loc), 0)

    def test_keeps_existing_text(self):
        loc = FakeLoc({"RS_SPECTATE": "Regarder"}, ALL_BYTES)
        spectate_texts(loc)
        self.assertEqual(loc.get("RS_SPECTATE"), "Regarder")

    def test_skips_unencodable_text(self):
        loc = FakeLoc({}, (b"RS_SPECTATEGBLIVWHNOPMUQAKYXF0123456789abcdefghijklmnopqrstuvwxyz"))
        spectate_texts(loc)
        self.assertIsNone(loc.get("RS_GB_LIVE_WATCHING"))  # "<", ">", "-" and " " are missing

    def test_no_text_mentions_a_delay(self):
        for value in TEXTS.values():
            self.assertNotIn("delay", value.lower())
            self.assertNotIn("second", value.lower())

    def test_placeholders_are_the_games(self):
        self.assertIn("<0>", TEXTS["RS_N_WATCHING"])
        self.assertIn("<0>", TEXTS["RS_GB_LIVE_WATCHING"])


if __name__ == "__main__":
    unittest.main()
