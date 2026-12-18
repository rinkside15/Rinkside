"""PWHL expansion: our roster database with the PWHL update's teams and players added.

The PWHL community update (RinkSide 0.33.7 "PWHL", documentation/game/pwhl.md) ships a whole db/nhlng.db and
db/nhlng-meta.xml. Its layout is the one the game code in offline/pwhl/ and the save converter (offline/pwhl/rinksave) are
made for: player ids 20 bits, team / arena ids 12, league 8, room for 1104 teams and arenas. But its rows were made
from an older copy of our roster (other ratings, bios, lines, missing players). So the database is rebuilt here:

- the layout (meta file, table headers and room) is the PWHL file's, after checking that it differs from ours only
  by the PWHL widenings (WIDENED);
- every table's rows are ours, re-encoded on that layout, plus the PWHL content: its 12 teams (league 16), its
  players (ids over 16383) with their bios, AI, equipment and roster rows, its jersey and team equipment rows (the
  equipment rows take the place of our team-255 filler rows), and its fixes to rows we have (teams 234 / 235 get
  their own art, Minnesota's arena name, 10 player heads' hair cards);
- every other difference (its older base roster) is dropped. Any table that differs in a way not listed here stops
  the script.

Then it checks the result: every one of our rows and every PWHL row it took is in it with the same values.

With --files it also writes the rest of the update as a _mods overlay in --out:
- fe/loc/nhl_eng_us.db: ours with the PWHL file's added texts (it only adds: team names by art abbreviation);
- the menu archives we patch too (MENUS): the PWHL file's, which is ours with its code added; checked: every 32 bytes
  of our script are in it, else the script stops (ours changed since: the PWHL code must be added again);
- every other file of the update, except the online screens (ONLINE_SCREENS: online games keep our team lists, so
  no PWHL team is offered online).
Run it after tools/content/ui_patch.py and roster_default.py: they rebuild those files from _compiled.

    python tools/content/pwhl_merge.py --ours "<game>/_mods" --pwhl "<PWHL update>/game/_mods" \
        --puckpeak <puckpeak repo> --out <folder> [--files]
"""
import argparse
import collections
import pathlib
import re
import struct
import sys
import xml.etree.ElementTree as ET

MENUS = ("fe/ion/game/menus/mainmenuitems.big", "fe/ion/game/screens/playnow/01_selectteams08.big",
         "fe/ion/game/custom/customlibrary.big")
ONLINE_SCREENS = ("fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big",
                  "fe/ion/game/screens/online/selector/selector.big")
LOC = "fe/loc/nhl_eng_us.db"
PWHL_TEAMS = frozenset((478, 479, 480, 481, 482, 483, 484, 485, 486, 487, 508, 509))
PWHL_LEAGUE = 16
FIRST_PWHL_PLAYER = 16384  # our player ids end at 16383 (14 bits)
FILLER_TEAM = 255          # stockteamequipmenttable rows of no team

# (table, field) -> (our bits, PWHL bits); tables whose maxinsert changed. Anything else in the meta must be equal.
WIDENED = {
    ("exhibitionteams", "league"): (4, 8), ("leagueteams", "league"): (4, 8),
    ("leaguearena", "index"): (8, 12), ("leagueteams", "arenaid"): (8, 12), ("leagueteams", "teamid"): (8, 12),
    ("leagueplayerbiotable", "game_id"): (14, 20),
}

# Per table: what of the PWHL file's rows is taken ("key" field, which keys) and which of ours it replaces.
#   add:     PWHL rows whose key is in the set are added
#   replace: PWHL rows whose key is in the set replace ours with that key
#   ours:    our rows only (the PWHL file's differences are its older roster)
def plan(players):
    return {
        "exhibitionteams": dict(key="index", add=PWHL_TEAMS, replace={234, 235}),
        "exhibitionteamstrategies": dict(key="index", add=PWHL_TEAMS),
        "exhibitionplayers": dict(key="index", add=players),
        "exhibitionplayerbiotable": dict(key="game_id", add=players),
        "exhibitionskaterai": dict(key="game_id", add=players),
        "exhibitiongoalieai": dict(key="game_id", add=players),
        "exhibitionskaterequipment": dict(key="game_id", add=players),
        "exhibitiongoalieequipment": dict(key="game_id", add=players),
        "exhibitionrostertable": dict(key="team", add=PWHL_TEAMS),
        "stockteamjerseys": dict(new_rows=True),
        "stockteamequipmenttable": dict(new_rows=True, over_filler=True),
        "exhibitionarena": dict(key="index", replace={14}),
        "stockplayerheads": dict(key="headid", replace_all_changed=True),
        "exhibitiondraftpick": dict(ours=True),
        "exhibitionfreeagents": dict(ours=True),
    }


class Db:
    def __init__(self, tdb, folder):
        folder = pathlib.Path(folder) / "db"
        self.meta_bytes = (folder / "nhlng-meta.xml").read_bytes()
        self.file = tdb.RosterFile.__new__(tdb.RosterFile)
        self.file._parse_db((folder / "nhlng.db").read_bytes())
        root = ET.fromstring(self.meta_bytes)
        self.short, self.fields, self.meta = {}, {}, {}
        for t in root.iter("table"):
            name = t.get("name")
            self.short[name] = t.get("shortname")
            self.fields[name] = {f.get("name"): f.get("shortname") for f in t.iter("field")}
            self.meta[name] = (dict(t.attrib), {f.get("name"): dict(f.attrib) for f in t.iter("field")})

    def table(self, name):
        return self.file[self.short[name]]

    def rows(self, name):
        t, fl = self.table(name), self.fields[name]
        cols = {f: t.column(s) for f, s in fl.items()}
        last = [t.records[(i + 1) * t.rec_len - 1] & 1 for i in range(t.cur_rec)]
        return [({f: cols[f][i] for f in fl}, last[i]) for i in range(t.cur_rec)]


def check_meta(ours, pwhl):
    problems = []
    for name in sorted(set(ours.meta) | set(pwhl.meta)):
        if name not in ours.meta or name not in pwhl.meta:
            problems.append(f"table {name} only in one meta")
            continue
        (ta, fa), (tb, fb) = ours.meta[name], pwhl.meta[name]
        for k in set(ta) | set(tb):
            if ta.get(k) != tb.get(k) and k != "maxinsert":
                problems.append(f"{name}: table {k} {ta.get(k)} -> {tb.get(k)}")
        for f in set(fa) | set(fb):
            if f not in fa or f not in fb:
                problems.append(f"{name}.{f} only in one meta")
                continue
            for k in set(fa[f]) | set(fb[f]):
                a, b = fa[f].get(k), fb[f].get(k)
                if a == b or k == "rangehigh":
                    continue
                if k == "depth" and WIDENED.get((name, f)) == (int(a), int(b)):
                    continue
                if k == "depth" and int(b) > int(a) and (f in ("game_id", "key", "index", "teamid", "team", "arenaid",
                                                                  "playerindex", "playerid", "league")
                                                         or f.endswith("teamid") or f.endswith("team")):
                    continue  # an id field widened (player ids 20 bits, team ids 12)
                problems.append(f"{name}.{f}: {k} {a} -> {b}")
    if problems:
        raise SystemExit("the PWHL meta differs from ours in more than its widenings:\n  " + "\n  ".join(problems))


def write_rows(table, fields, rows):
    """Table `table`'s records become `rows` ([(values by name, last bit)]); the room is the table's."""
    if len(rows) > table.max_rec:
        raise SystemExit(f"{table.name}: {len(rows)} rows do not fit in {table.max_rec}")
    old = table.cur_rec
    table.cur_rec = 0
    for values, last in rows:
        i = table.add_record()
        for f, v in values.items():
            table.set(i, fields[f], v)
        end = (i + 1) * table.rec_len - 1
        table.records[end] = (table.records[end] & ~1) | last
    for i in range(len(rows), old):  # rows no longer used: zero, as add_record leaves new ones
        table.records[i * table.rec_len:(i + 1) * table.rec_len] = bytes(table.rec_len)


def merge(ours, pwhl):
    players = {r["index"] for r, _ in pwhl.rows("exhibitionplayers") if r["index"] >= FIRST_PWHL_PLAYER}
    ours_ids = {r["index"] for r, _ in ours.rows("exhibitionplayers")}
    if max(ours_ids) >= FIRST_PWHL_PLAYER:
        raise SystemExit(f"our roster has a player id over {FIRST_PWHL_PLAYER - 1}: the PWHL ids would collide")
    teams = {r["index"]: r for r, _ in ours.rows("exhibitionteams")}
    if PWHL_TEAMS & set(teams):
        raise SystemExit("our roster has a team on a PWHL team id")
    rules = plan(players)
    report, taken = [], {}
    for name in ours.meta:
        a, b = ours.rows(name), pwhl.rows(name)
        ca = collections.Counter(tuple(sorted(r.items())) for r, _ in a)
        cb = collections.Counter(tuple(sorted(r.items())) for r, _ in b)
        if ca == cb:
            continue
        rule = rules.get(name)
        if rule is None:
            raise SystemExit(f"{name}: differs from ours, and no rule says what to take ({sum((cb - ca).values())} "
                             f"PWHL rows not in ours)")
        only_pwhl = [(r, last) for r, last in b if cb[tuple(sorted(r.items()))] > ca[tuple(sorted(r.items()))]]
        rows = list(a)
        took = []
        if rule.get("ours"):
            pass
        elif rule.get("new_rows"):
            took = only_pwhl
            if rule.get("over_filler"):
                filler = [k for k, (r, _) in enumerate(rows) if r["team"] == FILLER_TEAM]
                if len(filler) < len(took):
                    raise SystemExit(f"{name}: {len(took)} PWHL rows, only {len(filler)} filler rows of ours")
                for k, row in zip(filler, took):
                    rows[k] = row
            else:
                rows += took
        else:
            key = rule["key"]
            by_key = {r[key]: (r, last) for r, last in b}
            replace = set(rule.get("replace", ()))
            if rule.get("replace_all_changed"):
                replace = {r[key] for r, _ in only_pwhl}
            for k, (r, _) in enumerate(rows):
                if r[key] in replace:
                    if r[key] not in by_key:
                        raise SystemExit(f"{name}: no PWHL row with {key} {r[key]}")
                    rows[k] = by_key[r[key]]
                    took.append(rows[k])
            add = rule.get("add", frozenset())
            new = [(r, last) for r, last in b if r[key] in add]
            rows += new
            took += new
        write_rows(pwhl.table(name), pwhl.fields[name], rows)
        taken[name] = (a, took, rule)
        report.append(f"{name}: {len(a)} ours + {len(took)} from the PWHL file -> {len(rows)} rows")
    return report, taken, players


def verify(tdb, data, ours, taken):
    """Every one of our rows (less the replaced) and every PWHL row taken is in the result."""
    out = tdb.RosterFile.__new__(tdb.RosterFile)
    out._parse_db(data)
    out_db = Db.__new__(Db)
    out_db.file, out_db.short, out_db.fields = out, ours.short, ours.fields
    for name in ours.meta:
        got = collections.Counter(tuple(sorted(r.items())) for r, _ in out_db.rows(name))
        if name not in taken:
            want = collections.Counter(tuple(sorted(r.items())) for r, _ in ours.rows(name))
            if got != want:
                raise SystemExit(f"verify: {name} is not ours")
            continue
        a, took, rule = taken[name]
        want = collections.Counter(tuple(sorted(r.items())) for r, _ in took)
        if want - got:
            raise SystemExit(f"verify: {name} lacks PWHL rows it took")
        mine = collections.Counter(tuple(sorted(r.items())) for r, _ in a)
        missing = mine - got
        gone = sum(missing.values())
        allowed = len(took) if (rule.get("over_filler") or rule.get("replace") or rule.get("replace_all_changed")) else 0
        if gone > allowed or (rule.get("over_filler") and any(dict(k)["team"] != FILLER_TEAM for k in missing)):
            raise SystemExit(f"verify: {name} lost {gone} of our rows")
        if sum(got.values()) != len(a) + len(took) - (gone if allowed else 0):
            raise SystemExit(f"verify: {name} has {sum(got.values())} rows")


def merge_loc(ours_path, pwhl_path):
    from legacy_roster.art.loc import LocFile
    ours, pwhl = LocFile(ours_path.read_bytes()), LocFile(pwhl_path.read_bytes())
    for h, e in ours.by_hash.items():
        f = pwhl.by_hash.get(h)
        if f is None or (f[2], f[4]) != (e[2], e[4]):
            raise SystemExit(f"{LOC}: the PWHL file changes or drops our text {e[1]!r}: only additions are expected")
    added = [e for h, e in pwhl.by_hash.items() if h not in ours.by_hash]
    for e in added:
        ours.set(e[1], e[2])
    return ours.build(), len(added)


def check_menu(ours_raw, pwhl_raw, path):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import ui_patch
    for name, _, size in ui_patch.big_entries(ours_raw):
        if not size:
            continue
        def data(raw):
            _, off, n = next(e for e in ui_patch.big_entries(raw) if e[0] == name)
            blob = raw[off:off + n]
            return ui_patch.refpack_decode(blob)[0] if len(blob) > 4 and blob[1] == 0xFB else blob
        mine, theirs = data(ours_raw), data(pwhl_raw)
        if mine == theirs:
            continue
        have = {theirs[k:k + 32] for k in range(len(theirs) - 31)}
        missing = sum(mine[k:k + 32] not in have for k in range(0, len(mine) - 31, 32))
        if missing > 4:  # the insertion points
            raise SystemExit(f"{path} entry {name}: {missing} blocks of our script are not in the PWHL one")


def copy_files(ours_mods, pwhl_mods, out):
    copied = skipped = 0
    for src in sorted(pwhl_mods.rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(pwhl_mods).as_posix()
        if rel.startswith("db/") or rel == LOC or rel in ONLINE_SCREENS:
            skipped += rel in ONLINE_SCREENS
            continue
        data = src.read_bytes()
        mine = ours_mods / rel
        if rel in MENUS:
            check_menu(mine.read_bytes(), data, rel)
        elif mine.exists() and mine.read_bytes() != data:
            raise SystemExit(f"{rel}: ours and the PWHL file differ, and no rule says which to keep")
        target = out / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        copied += 1
    loc, added = merge_loc(ours_mods / LOC, pwhl_mods / LOC)
    (out / LOC).parent.mkdir(parents=True, exist_ok=True)
    (out / LOC).write_bytes(loc)
    return f"{copied} files from the update ({skipped} online screens left out), {LOC}: {added} texts added"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--ours", required=True, help="our game's _mods (db/nhlng.db, db/nhlng-meta.xml)")
    ap.add_argument("--pwhl", required=True, help="the PWHL update's game/_mods")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater (its table code, legacy_roster)")
    ap.add_argument("--out", required=True, help="folder for db/nhlng.db and db/nhlng-meta.xml")
    ap.add_argument("--files", action="store_true", help="also the update's other files (a whole _mods overlay)")
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    sys.path.insert(0, args.puckpeak)
    from legacy_roster import tdb

    ours, pwhl = Db(tdb, args.ours), Db(tdb, args.pwhl)
    if ours.file.order != pwhl.file.order or ours.short != pwhl.short or ours.fields != pwhl.fields:
        raise SystemExit("the PWHL database has other tables or fields than ours")
    check_meta(ours, pwhl)
    report, taken, players = merge(ours, pwhl)
    data = pwhl.file.build_db()
    verify(tdb, data, ours, taken)
    out = pathlib.Path(args.out) / "db"
    out.mkdir(parents=True, exist_ok=True)
    (out / "nhlng.db").write_bytes(data)
    (out / "nhlng-meta.xml").write_bytes(pwhl.meta_bytes)
    print("\n".join(report))
    print(f"{len(players)} PWHL players, {len(PWHL_TEAMS)} teams; wrote {out}")
    if args.files:
        print(copy_files(pathlib.Path(args.ours), pathlib.Path(args.pwhl), pathlib.Path(args.out)))


if __name__ == "__main__":
    main()
