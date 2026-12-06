"""Checks of the menu patches on the game's own files:
  python tools/content/test_ui_patch_community.py --game "<...>/NHL Legacy/game"
"""
import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ui_patch






def check_matchmaking(game):
    archive = (game / "_compiled" / ui_patch.MATCHMAKING).read_bytes()
    original = ui_patch.entry_data(archive, "0")
    patched_archive, count, _ = ui_patch.patch_matchmaking(archive)
    patched = ui_patch.entry_data(patched_archive, "0")
    assert count == 1 + len(ui_patch.MATCHMAKING_ORDER)
    for old, new in ui_patch.MATCHMAKING_ORDER:
        assert old not in patched and new in patched
    at = patched.index(ui_patch.PS3_TEST)
    tiles = patched.index(bytes.fromhex("b50399"), at)
    assert patched[tiles + 9] == ui_patch.MATCHMAKING_TILES
    assert len(patched) == len(original)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--game", required=True)
    game = pathlib.Path(parser.parse_args().game)
    check_matchmaking(game)
    for path, patch, _ in ui_patch.PATCHES:
        patch((game / "_compiled" / path).read_bytes())
    print("PASS")


if __name__ == "__main__":
    main()
