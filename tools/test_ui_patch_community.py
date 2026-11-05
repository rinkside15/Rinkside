"""Checks of the menu patches on the game's own files:
  python tools/test_ui_patch_community.py --game "<...>/NHL Legacy/game"
"""
import argparse
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ui_patch


def check_main_menu(game):
    archive = (game / "_compiled" / ui_patch.MAIN_MENU).read_bytes()
    original = ui_patch.entry_data(archive, "0")
    patched_archive, count, _ = ui_patch.patch_main_menu(archive)
    patched = ui_patch.entry_data(patched_archive, "0")
    assert count == len(ui_patch.DROPPED_MENU_ITEMS) + 2
    for item in ui_patch.DROPPED_MENU_ITEMS:
        assert item not in patched
    # Root: Play, Leaderboards (where Community was), Customize, Featured.
    assert ui_patch.COMMUNITY_ITEM not in patched
    assert patched.count(ui_patch.LEADERBOARDS_ITEM + ui_patch.ROOT_PUSH) == 1
    assert ui_patch.FEATURED_ITEMS not in patched
    assert patched.count(ui_patch.NEW_FEATURED_ITEMS) == 1
    header = patched.index(bytes.fromhex("a200a302d9a302da73"))  # {name: FUT_LiveTournaments, isHeader: true}
    assert patched.index(ui_patch.NEW_FEATURED_ITEMS) > header
    assert patched.index(ui_patch.LEADERBOARDS_ITEM) < patched.index(bytes.fromhex("a200a301c6a201ae2ca302d2"))  # {TXT_CUSTOMIZATION, arrCustomize}
    assert len(patched) == len(original)
    try:
        ui_patch.patch_main_menu(patched_archive)
    except ValueError:
        pass
    else:
        raise AssertionError("patching an already-patched menu should fail")


def check_club_campus(game):
    archive = (game / "_compiled" / ui_patch.CLUB_CAMPUS_MENU).read_bytes()
    original = ui_patch.entry_data(archive, "0")
    patched_archive, count, _ = ui_patch.patch_club_campus_menu(archive)
    patched = ui_patch.entry_data(patched_archive, "0")
    const = ui_patch.entry_data(patched_archive, "1")
    assert count == len(ui_patch.DROPPED_CLUB_ITEMS) + 1
    assert ui_patch.CLUB_DROP_IN_SEARCH not in patched
    assert len(patched) == len(original)
    items = struct.unpack_from(">I", const, 0x1C)[0]
    kind, at = struct.unpack_from(">II", const, items + 8 * ui_patch.CLUB_DROP_IN_NAME)
    assert kind == 1 and const[at:const.index(b"\0", at)] == b"OSDK_LOBBY"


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
    check_main_menu(game)
    check_club_campus(game)
    check_matchmaking(game)
    for path, patch, _ in ui_patch.PATCHES:
        patch((game / "_compiled" / path).read_bytes())
    print("PASS")


if __name__ == "__main__":
    main()
