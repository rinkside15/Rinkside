"""tools/spectate_texts.py against a stand-in for Puck Peak's loc.LocFile.

    cd tools; python -m unittest test_spectate_texts
"""
import unittest

from spectate_texts import spectate_texts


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


class SpectateTextsTest(unittest.TestCase):
    def test_skips_unencodable_text(self):
        loc = FakeLoc({}, (b"RS_SPECTATEGBLIVWHNOPMUQAKYXF0123456789abcdefghijklmnopqrstuvwxyz"))
        spectate_texts(loc)
        self.assertIsNone(loc.get("RS_GB_LIVE_WATCHING"))  # "<", ">", "-" and " " are missing


if __name__ == "__main__":
    unittest.main()
