"""tools/content/spectate_texts.py against a stand-in for Puck Peak's loc.LocFile.

    cd tools; python -m unittest test_spectate_texts
"""
import pathlib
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

    def test_version_refusal_text(self):
        loc = FakeLoc({}, bytes(range(256)))
        spectate_texts(loc)
        text = "Client version and server version out of sync, please update your game."
        self.assertEqual(loc.get("RS_VERSION_OUT_OF_SYNC"), text)
        # The game's English fallback, for an install whose text files lack the key.
        src = pathlib.Path(__file__).resolve().parents[2] / "online" / "client" / "network" / "version_refusal.cpp"
        self.assertIn(f'kEnglish[] = "{text}"', src.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
