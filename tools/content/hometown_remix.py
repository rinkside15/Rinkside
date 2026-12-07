"""The Hometown Remix jerseys (a community pack, "RinkSide-Hometown-Remix-Drag-and-Drop") as one more jersey of
every NHL team, named "Hometown Remix" in Select Jerseys.

The pack is a drag-and-drop `game/_mods` folder: per NHL team T (art id = slot = T, cut / style 1) one new jersey
version V (9; Dallas 10, Washington 8) with its 3D files (rendering/jersey/texlib_1_T_V.rx2 + name_1_T_V_cm.rx2,
rendering/pant/texlib_1_T_V.rx2, rendering/sock/sock_1_T_V_cm.rx2), its menu picture
(fe/ion/artassets/jerseys/jersey_1_T_V.big) and an English text file carrying "Vintage_1_T_V" = "Hometown Remix".
Dropped in as it is, nothing shows: the game lists a team's jerseys from the roster's stockteamjerseys table (wgjx),
which the pack cannot carry, and its text file is an older copy of ours (it would undo our text edits). So:

  * the pack's picture and texture files are copied into <game>/_mods (same paths; their raster names already carry
    the version, checked here);
  * every team has a wgjx row: teamid / art T, style 1, variant and fevariant V, the team's next jerseyindex,
    locstring 6 (the game names the jersey from text "Vintage_<style>_<art>_<variant>"), not a default, not
    lockable, helmet numbers on, and the pack author's own choices (AUTHOR: light colour, neck tie; no helmet
    logo). The 2026-12-07 community roster (tools/content/roster_update.py, PR #282) already has these 32 rows,
    made by the pack's author: a row the roster has is kept as it is; a roster without them gets them appended
    (as Puck Peak's art/looks.py alternate_rows does). Roster saves give the table room for 749 rows whatever the
    roster lists (both community saves: 2,456,984 bytes with 703 and with 735 rows), so a save's size stays;
  * "Vintage_1_T_V" = "Hometown Remix" goes into every text file in <game>/_mods/fe/loc (not nhl_lng_lg, which the
    game never reads edits from), keeping every other text.

Run on the roster that will ship, after tools/content/roster_update.py / roster_default.py (they rewrite the roster
tables and the text files): installing is idempotent, a second run changes nothing.

    python tools/content/hometown_remix.py --game "<...>/game" --puckpeak <puckpeak-nhl-legacy-rosters repo> --pack <pack folder>

Check: tools/content/verify_hometown_remix.py (written apart from this file).
"""
import argparse
import pathlib

import roster_default
import rx2

NAME = "Hometown Remix"
STYLE = 1
TEAMS = range(32)
VARIANTS = {9: 10, 29: 8}           # the pack's version number where it is not 9
DEFAULT_VARIANT = 9
TABLE, ROOM = "wgjx", 749
VINTAGE_WORD = 6                     # locstring: the text "Vintage_<style>_<art>_<variant>" names the jersey
# the pack author's rows (2026-12-07 community roster): light jerseys and those with a neck tie; no helmet logo
AUTHOR_LIGHT = frozenset({7, 8, 9, 15, 18, 27})
AUTHOR_TIE = frozenset({2, 5, 6, 7, 8, 9, 10, 12, 14, 18, 20, 24, 29, 30})
F = {"team": "gXCm", "art": "LQDG", "style": "RLVc", "variant": "TccF", "fevariant": "XOdd", "index": "xnYt",
     "word": "gZuU", "default": "MSFy", "light": "rhgU", "tie": "JcWt", "numbers": "NfEa", "logo": "aWpJ",
     "lockable": "PnIv"}
SKIPPED_LOC = ("nhl_lng_lg.db",)


def variant(team):
    return VARIANTS.get(team, DEFAULT_VARIANT)


def pack_files(team):
    """{rel path: [raster names]} of a team's files (a menu picture has none)."""
    v = f"{STYLE}_{team}_{variant(team)}"
    return {f"fe/ion/artassets/jerseys/jersey_{v}.big": [],
            f"rendering/jersey/texlib_{v}.rx2": [f"font_{v}_cm", f"font_{v}_nm", f"font_{v}_sm", f"jersey_{v}_cm",
                                                 f"jersey_{v}_sm", f"jersey_{v}_0_nm"],
            f"rendering/jersey/name_{v}_cm.rx2": [f"name_{v}_cm"],
            f"rendering/pant/texlib_{v}.rx2": [f"pant_{v}_cm", f"pant_{v}_nm", f"pant_{v}_sm"],
            f"rendering/sock/sock_{v}_cm.rx2": [f"sock_{v}_cm"]}


def mods_of(pack):
    """The pack's _mods folder (the pack may be its parent folders)."""
    pack = pathlib.Path(pack)
    for cand in (pack, pack / "_mods", pack / "game" / "_mods"):
        if (cand / "rendering" / "jersey").is_dir():
            return cand
    raise SystemExit(f"{pack}: no rendering/jersey folder (give the pack folder holding game/_mods)")


def read_pack(mods):
    """{rel: bytes} of every file the teams need, raster names checked."""
    files = {}
    for team in TEAMS:
        for rel, rasters in pack_files(team).items():
            raw = (mods / rel).read_bytes()
            if rasters:
                names = sorted(rx2.Rx2(raw).rasters)
                if names != sorted(rasters):
                    raise SystemExit(f"{rel}: rasters {names}, expected {sorted(rasters)}")
            files[rel] = raw
    return files


def copy_files(game, files):
    changed = 0
    for rel, raw in files.items():
        out = game / "_mods" / rel
        if out.exists() and out.read_bytes() == raw:
            continue
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(raw)
        changed += 1
    return changed


def add_rows(t):
    """Appends each team's row (none for a team that has it). Returns [(team, variant, jerseyindex, light)]."""
    get = lambda i, k: t.get(i, F[k])
    added = []
    for team in TEAMS:
        rows = [i for i in range(t.cur_rec) if get(i, "team") == team]
        if any(get(i, "art") == team and get(i, "style") == STYLE and get(i, "variant") == variant(team) for i in rows):
            continue
        index = max((get(i, "index") for i in rows), default=-1) + 1
        if index >= 32 or t.cur_rec >= ROOM:
            raise SystemExit(f"team {team}: no room for a jersey (index {index}, {t.cur_rec} rows of {ROOM})")
        row = {f: 0 for f in t.fields}
        row.update({F["team"]: team, F["art"]: team, F["style"]: STYLE, F["variant"]: variant(team),
                    F["fevariant"]: variant(team), F["index"]: index, F["word"]: VINTAGE_WORD, F["default"]: 0,
                    F["light"]: int(team in AUTHOR_LIGHT), F["tie"]: int(team in AUTHOR_TIE), F["numbers"]: 1,
                    F["logo"]: 0, F["lockable"]: 0})
        if t.cur_rec >= t.max_rec:
            t.grow(ROOM)
        t.add_record(row)
        added.append((team, variant(team), index, team in AUTHOR_LIGHT))
    return added


def write_roster(game, tdb):
    path = game / "_mods" / "db" / "nhlng.db"
    raw = path.read_bytes()
    db = roster_default.parse_db(tdb, raw)
    added = add_rows(db.tables[TABLE])
    if added:
        out = db.build_db()
        check = roster_default.parse_db(tdb, out).tables[TABLE]
        assert check.cur_rec == db.tables[TABLE].cur_rec
        path.write_bytes(out)
    return added


def write_texts(game):
    """Adds the jerseys' name to every text file in _mods/fe/loc. Returns the files written."""
    from legacy_roster.art import loc
    keys = {f"Vintage_{STYLE}_{team}_{variant(team)}": NAME for team in TEAMS}
    written = []
    for path in sorted((game / "_mods" / "fe" / "loc").glob("nhl_*.db")):
        if path.name in SKIPPED_LOC:
            continue
        raw = path.read_bytes()
        text = loc.LocFile(raw)
        if all(text.get(k) == v for k, v in keys.items()):
            continue
        before = {e[1]: e[2] for e in text.entries if e[1]}
        for k, v in keys.items():
            text.set(k, v)
        out = roster_default.build_in_place(text, raw)
        if out is None:
            raise SystemExit(f"{path.name}: the name needs a character this file cannot store")
        check = loc.LocFile(out)
        assert all(check.get(k) == v for k, v in {**before, **keys}.items())
        path.write_bytes(out)
        written.append(path.name)
    return written


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo (table and text code)")
    ap.add_argument("--pack", required=True, help="the Hometown Remix pack folder (holds game/_mods)")
    args = ap.parse_args()
    game = pathlib.Path(args.game)
    tdb = roster_default.load_puckpeak(args.puckpeak)[3]
    files = read_pack(mods_of(args.pack))
    print(f"{copy_files(game, files)} of {len(files)} pack files written into {game / '_mods'}")
    added = write_roster(game, tdb)
    for team, v, index, is_light in added:
        print(f"team {team:2}: version {v}, jersey {index}, {'light' if is_light else 'dark'}")
    print(f"{len(added)} jersey rows added to {TABLE} ({32 - len(added)} the roster had)")
    written = write_texts(game)
    print(f"'{NAME}' written into {len(written)} text files: {', '.join(written) or 'none needed'}")


if __name__ == "__main__":
    main()
