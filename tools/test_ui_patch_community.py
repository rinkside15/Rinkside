"""Regression check for the original Community menu patch."""
import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ui_patch


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--game", required=True)
    game = pathlib.Path(parser.parse_args().game)
    archive = (game / "_compiled" / ui_patch.MAIN_MENU).read_bytes()
    original = ui_patch.entry_data(archive, "0")
    patched_archive, count, _ = ui_patch.patch_main_menu(archive)
    patched = ui_patch.entry_data(patched_archive, "0")

    assert count == len(ui_patch.DROPPED_MENU_ITEMS)
    assert ui_patch.DROPPED_MENU_ITEMS[0] not in patched
    assert ui_patch.DROPPED_MENU_ITEMS[1] not in patched
    assert ui_patch.DROPPED_MENU_ITEMS[2] not in patched
    assert ui_patch.DROPPED_MENU_ITEMS[3] not in patched
    assert ui_patch.COMMUNITY_ITEM in patched
    lobby = bytes.fromhex("a200a302d1a20ea20fb502435aae2ca302444ea3018c5d")
    assert lobby in patched
    assert len(patched) == len(original)
    try:
        ui_patch.patch_main_menu(patched_archive)
    except ValueError:
        pass
    else:
        raise AssertionError("patching an already-patched menu should fail")
    print("PASS")


if __name__ == "__main__":
    main()
