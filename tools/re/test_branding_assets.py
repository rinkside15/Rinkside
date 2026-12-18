"""Read-only integration checks for Rinkside's generated branding overlays.

Run after launching the game once, with --game-root and --cache-root pointing
at that launch's extracted game directory and cache root (not cache/guest).
"""
import argparse
import struct
from pathlib import Path
from frontend_asset_probe import unpack


def entries(path):
    data = path.read_bytes()
    assert data[:4] == b"BIGF", path
    count, end = struct.unpack_from(">II", data, 8)
    assert 0 < count <= 256 and 16 <= end <= len(data), path
    out = {}
    pos = 16
    for _ in range(count):
        offset, size = struct.unpack_from(">II", data, pos)
        pos += 8
        stop = data.index(0, pos, end)
        key = data[pos:stop].decode("ascii")
        pos = stop + 1
        assert offset <= len(data) and size <= len(data) - offset, key
        out[key] = data[offset:offset + size]
    return out


def linear_bc3(texture, height):
    assert texture[:4] == b"XPR2" and texture[79] == 0x54
    assert len(texture) == 96 + 512 * height
    assert struct.unpack_from(">I", texture, 80)[0] == ((height - 1) << 13 | 511)
    result = bytearray(512 * height)
    for y in range(height // 4):
        for x in range(128):
            macro = ((x >> 5) + (y >> 5) * 4) << 11
            micro = ((x & 7) + ((y & 14) << 2)) << 4
            o = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 1) << 4)
            offset = ((o & ~511) << 3) + ((y & 16) << 7) + ((o & 448) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (o & 63)
            block = texture[96 + offset:112 + offset]
            block = b"".join(block[i:i + 2][::-1] for i in range(0, 16, 2))
            start = (y * 128 + x) * 16
            result[start:start + 16] = block
    return result


def check(game, cache):
    resources = Path(__file__).resolve().parents[2] / "shared" / "assets" / "branding"
    specs = [
        ("fe/ion/game/screens/bootflow/03_pressstart.big", "4", 512, "title.bc3", {"1", "4"}),
        ("fe/ion/artassets/pressstart/pressstartlogo.big", "2", 256, "secondary.bc3", {"2"}),
    ]
    for relative, key, height, resource, changed in specs:
        original = entries(game / "_compiled" / relative)
        overlay = entries(cache / "guest" / relative)
        assert original.keys() == overlay.keys()
        for name in original.keys() - changed:
            assert original[name] == overlay[name], (relative, name)
        assert linear_bc3(unpack(overlay[key]), height) == (resources / resource).read_bytes()
        if "1" in changed:
            constants = unpack(overlay["1"])
            assert b"txtCopyright\0" in constants and b"TitleScreen_Copyright\0" not in constants
        print("PASS:", relative, "texture and untouched UI entries")

    # The bootflow movie step stays (the menus' music starts once a movie has played),
    # but it plays the silent replay wipe at _alpha 0 instead of the EA SPORTS movie.
    relative = "fe/ion/game/pods/helpers/generalhelpers.big"
    assert not (cache / "guest" / relative).exists() or         entries(cache / "guest" / relative) == entries(game / "_compiled" / relative)
    movies = "fe/movies/ntsc/"
    assert (cache / "guest" / movies / "ealogo.vp6").read_bytes() == (game / "_compiled" / movies / "replaywipe.vp6").read_bytes()
    relative = "fe/ion/external/ion_sports07/fw/main.big"
    original = entries(game / "_compiled" / relative)
    overlay = entries(cache / "guest" / relative)
    assert original.keys() == overlay.keys() and original["1"] == overlay["1"]
    visible = bytes.fromhex("a302c65da302a01ca302b14ea2e2734f99")
    alpha = bytes.fromhex("a302c65da302a01ca302b14ea28a594f99")
    before, after = unpack(original["0"]), unpack(overlay["0"])
    assert before.count(visible) == 1 and after == before.replace(visible, alpha)
    print("PASS:", relative, "boot movie (replay wipe) plays at _alpha 0")

    relative = "fe/ion/game/components/nhl_proshopnotification.big"
    original = entries(game / "_compiled" / relative)
    overlay = entries(cache / "guest" / relative)
    assert original.keys() == overlay.keys()
    for name in original.keys() - {"0", "1"}:
        assert original[name] == overlay[name], (relative, name)
    before, after = unpack(original["0"]), unpack(overlay["0"])
    trace = bytes.fromhex("ae00a28b4726a299ae0d4726a29ab902af8c4726a29bb902af8d4726")
    welcome = bytes.fromhex("ae039d0000000014b9024ca28da29b4f4ca2a2754fa29c754fb90217")
    assert before.count(trace) == 1 and len(trace) == len(welcome)
    assert before.replace(trace, welcome) == after
    before, after = unpack(original["1"]), unpack(overlay["1"])
    # The welcome line, or a recent ranked game's notice (online/client/profile/name_tags.h).
    expected = bytearray(before)
    struct.pack_into(">I", expected, 32 + 0x9B * 8 + 4, len(before))
    text = after[len(before):]
    assert bytes(expected) == after[:len(before)] and text.endswith(b"\0") and b"\0" not in text[:-1]
    assert text == b"Welcome to rinkside!\0" or text.startswith((b"Last ranked game: ", b"Promoted to "))
    print("PASS:", relative, "main-menu welcome copy, no promotional link, other entries untouched")

    # Menu and overlay EA logos (kSlots in shared/frontend/branding_assets.cpp): only the
    # listed textures change, each keeps its XPR2 header, and each now differs.
    for relative, keys in MENU_SLOTS.items():
        original = entries(game / "_compiled" / relative)
        overlay = entries(cache / "guest" / relative)
        assert original.keys() == overlay.keys(), relative
        for name in original.keys() - keys:
            assert original[name] == overlay[name], (relative, name)
        for name in keys:
            before, after = unpack(original[name]), unpack(overlay[name])
            assert len(before) == len(after) and before[:96] == after[:96], (relative, name)
            assert before[96:] != after[96:], (relative, name)
        if relative == "fe/ion/game/components/menu.big":
            # DXT5 endpoints and selectors all zero: every texel has zero alpha.
            blocks = linear_bc3(unpack(overlay["118"]), 128)
            assert all(blocks[i:i + 8] == bytes(8) for i in range(0, len(blocks), 16))
        print("PASS:", relative, f"{len(keys)} EA logo texture(s) redrawn, everything else untouched")

    # Boot splash and save/load indicator (.rx2): same size, headers and
    # dictionary untouched (everything before the texel section), texels changed.
    for name in ("texlib_0", "texlib_1", "texlib_3", "texlib_5", "texlib_6"):
        relative = f"rendering/boot/{name}.rx2"
        before = (game / "_compiled" / relative).read_bytes()
        after = (cache / "guest" / relative).read_bytes()
        texels = struct.unpack_from(">I", before, 0x44)[0]
        assert len(before) == len(after) and before[:texels] == after[:texels], relative
        assert before[texels:] != after[texels:], relative
        print("PASS:", relative, "texels redrawn, RW4 headers untouched")

    # Boot autosave notice: Handle_DialogBox answers the localized
    # SL_AutoSaveAlwaysOn text as its Okay button would; other dialogs still show
    # with the same popup object (now built with one InitObject).
    relative = "fe/ion/external/fesaveload/main/saveloadmain.big"
    original = entries(game / "_compiled" / relative)
    overlay = entries(cache / "guest" / relative)
    assert original.keys() == overlay.keys()
    for name in original.keys() - {"0", "1"}:
        assert original[name] == overlay[name], (relative, name)
    before, after = unpack(original["0"]), unpack(overlay["0"])
    handler = bytes.fromhex(
        "a21db908ae1eb907b50342472659b901af05a20e5212129d00000003a20f26"
        "59b901a20152870000000000061759a21f408700000000000317b905af20"
        "8700000000000417b903a214ae004fb903a216734fb903a218744fb903"
        "a215b9074fb903a219b9044fb903a21ab9084f")
    patched = bytes.fromhex(
        "b907a21d5ab901a20f5249129d00000000000013"            # text == ltxt(key)?
        "59b901af05a2995259b502b901af24b225593e"              # NotifyUserSelection; return
        "59b901a201528700000000000617" "b905af208700000000000417"
        "a214ae00a21673a21874a215b907a219b904a21ab908b50643"  # InitObject
        "87000000000317" + "5917" * 6)
    assert before.count(handler) == 1 and before.index(handler) == 0x294
    assert len(handler) == len(patched) and before.replace(handler, patched) == after
    before, after = unpack(original["1"]), unpack(overlay["1"])
    expected = bytearray(before)
    for index, text in ((0x1D, b"SL_AutoSaveAlwaysOn\0"), (0x0F, b"ltxt\0")):
        struct.pack_into(">I", expected, 32 + index * 8 + 4, len(expected))
        expected += text
    assert bytes(expected) == after
    print("PASS:", relative, "boot autosave notice answered, other dialogs untouched")

    # Team select is patched only with NHL_TEAM_SELECT_TAGS=1 (see shared/frontend/branding_assets.cpp).
    team_select = "fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big"
    if (cache / "guest" / team_select).exists():
        from test_ranked_team_select import check_ranked_team_select
        check_ranked_team_select(game, cache)
    else:
        print("SKIP:", team_select, "not patched (NHL_TEAM_SELECT_TAGS unset)")


PAUSE = {"111", "119", "123", "127", "131", "135", "139", "141"}
MENU_SLOTS = {
    "fe/ion/game/components/menu.big": {"118"},
    "fe/ion/external/ion_sports07/components/ticker/logo/logo_ea.big": {"3", "7"},
    "fe/ion/external/ion_sports07/components/stdticker.big": {"64"},
    "fe/ion/game/components/dataviz/pausemenuheader.big": PAUSE,
    "fe/ion/game/components/nhlmatchuppanel.big": {"44", "52", "56", "60", "64", "68", "72", "74"},
    "fe/ion/game/overlays/overlay_17.big": {"42", "45", "47", "50", "54", "58", "61", "63"},
    "fe/ion/game/overlays/overlay_23.big": {"22"},
    "fe/ion/game/overlays/overlay_27.big": {"93", "96", "98", "101", "105", "109", "112", "114"},
    "fe/ion/game/overlays/overlay_33.big": {"43"},
    "fe/ion/game/screens/playnow/loadingscreen/loadingscreenhub.big": {"59"},
    "fe/ion/game/screens/playnow/loadingscreen/subscreens/subscreendynamicmsg.big": {"15"},
    "fe/ion/online/components/gameinfocomponent.big": {"13"},
    "fe/ion/game/overlays/overlay_0.big": {"124", "127", "129", "132", "136", "140", "143", "145"},
    "fe/ion/game/overlays/overlay_1.big": {"86", "94", "98", "102", "106", "110", "114", "116"},
    "fe/ion/game/overlays/overlay_24.big": {"49", "52", "54", "57", "61", "65", "68", "70"},
    "fe/ion/game/overlays/overlay_28.big": {"34", "37", "39", "42", "46", "50", "53", "55"},
    "fe/ion/game/overlays/overlay_29.big": {"54", "57", "59", "62", "66", "70", "73", "75"},
    "fe/ion/game/custom/leaderboardsummarycard/leaderboardplayercard.big": {"26"},
    "fe/ion/game/screens/playnow/loadingscreen/subscreens/subscreenscenariomodedescription.big": {"17", "20"},
    "fe/ion/ion/component/branded/carouselitemonlinetrophyimage.big": {"92"},
    "fe/ion/artassets/onlineclubs/eashl_logo_eng.big": {"6"},
    "fe/ion/artassets/onlineclubs/eashl_logo_fre.big": {"6"},
    "fe/ion/artassets/onlineclubs/eashllogosmalleng.big": {"4"},
    "fe/ion/artassets/onlineclubs/eashl_playoffs_eng.big": {"4"},
    "fe/ion/artassets/onlineclubs/eashl_playoffs_fre.big": {"8"},
    "fe/ion/artassets/onlineclubs/eashl_joincreateclub_eng.big": {"2"},
    "fe/ion/artassets/onlineclubs/eashl_joincreateclub_fre.big": {"2"},
}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-root", required=True, type=Path)
    parser.add_argument("--cache-root", required=True, type=Path)
    args = parser.parse_args()
    check(args.game_root, args.cache_root)

