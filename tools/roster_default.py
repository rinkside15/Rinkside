"""Make an updated roster the game's built-in one (no Load needed).

The game's own roster lives in db/nhlng.db; its roster tables are the ones a
roster save holds (tools/roster_xbox.py). This copies a roster's tables into a
copy of nhlng.db and writes it to <game>/_mods/db/nhlng.db, which the loose
tree device serves instead of _compiled/db/nhlng.db (the install is left as
it is). The menus take team names from the text databases (fe/loc/nhl_*.db),
so those get the roster's names too (Utah Mammoth in Arizona's slot...). Tables the game stores exactly full grow to a roster save's room, as
the Puck Peak roster updater's own game patch does.

Without --roster, the roster is made with the Puck Peak roster updater
(github.com/MatusRiedl/puckpeak-nhl-legacy-rosters, MIT) from the game's own
roster and the data shipped with it (offline), so every player who runs the
same updater version gets the same file and online roster version.

  python tools/roster_default.py --game "<...>/NHL Legacy/game" --puckpeak <repo>
  python tools/roster_default.py --game ... --puckpeak <repo> --roster SYS-DATA
  python tools/roster_default.py --game ... --remove
"""
import argparse
import hashlib
import pathlib
import sys


def load_puckpeak(repo):
    sys.path.insert(0, str(repo))
    from legacy_roster import datasource, pipeline, stock, tdb  # noqa: F401
    return datasource, pipeline, stock, tdb


def parse_db(tdb, data):
    f = tdb.RosterFile.__new__(tdb.RosterFile)
    f._parse_db(data)
    return f


def build_roster(pp, db):
    """(SYS-DATA bytes, menu team names): the game's own roster brought up to date by Puck Peak
    (offline). No photos: their plan writes this PC's portrait numbers into the roster, which
    would give every PC its own roster version online."""
    datasource, pipeline, stock, _ = pp
    from legacy_roster.roster import Roster
    src = stock.save_from_database(db)
    pack = datasource.load_pack(print, True)
    steps = pipeline.default_steps(pack)
    data = datasource.gather(Roster(src), set(steps), pack, print, True)
    result = pipeline.build(src, data, steps, print)
    for line in result.summary():
        print(line)
    if not result.ok:
        for p in result.problems[:40]:
            print("problem:", p)
        raise SystemExit("the updated roster failed Puck Peak's checks; nothing written")
    from legacy_roster.art import portraits
    return result.data, portraits.names(result.builder)


def write_names(game, names):
    """The text databases with the roster's team names, into _mods (as Puck Peak's install_names)."""
    from legacy_roster.art import loc
    written = 0
    for original in sorted((game / "_compiled" / "fe" / "loc").glob("nhl_*.db")):
        text = loc.LocFile(original.read_bytes())
        limits = text.limits()
        if not loc.apply_names(text, names):
            continue
        over = text.over_limit(limits)
        if over:  # never a text longer than the game's buffers hold
            print(f"{original.name}: names NOT written, {over[0][0]} is {over[0][1]} bytes (room {over[0][2]})")
            continue
        target = game / "_mods" / "fe" / "loc" / original.name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(text.build())
        written += 1
    print(f"team names written in {written} text databases")


def merge(tdb, db, roster_bytes):
    game = parse_db(tdb, db)
    roster = tdb.RosterFile(data=roster_bytes)
    for tag in roster.order:
        T, own = roster.tables[tag], game.tables.get(tag)
        if own is None:
            raise SystemExit(f"nhlng.db has no table {tag}")
        if (T.field_defs, T.rec_len) != (own.field_defs, own.rec_len):
            raise SystemExit(f"table {tag}: the roster's fields differ from the game's")
        if T.cur_rec > own.max_rec:
            own.grow(T.max_rec)
        used = T.cur_rec * T.rec_len
        own.records[:] = T.records[:used] + bytes(len(own.records) - used)
        own.cur_rec = T.cur_rec
    out = game.build_db()
    parse_db(tdb, out)  # re-read: every CRC must hold
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled)")
    ap.add_argument("--puckpeak", help="the Puck Peak roster updater repo")
    ap.add_argument("--roster", help="use this roster save (SYS-DATA or Xbox) instead of making one")
    ap.add_argument("--remove", action="store_true", help="go back to the game's own roster")
    args = ap.parse_args()

    game = pathlib.Path(args.game)
    original = game / "_compiled" / "db" / "nhlng.db"
    target = game / "_mods" / "db" / "nhlng.db"
    if args.remove:
        target.unlink(missing_ok=True)
        for f in (game / "_mods" / "fe" / "loc").glob("nhl_*.db"):
            f.unlink()
        print("removed the roster and team names from _mods: the game uses its own again")
        return
    if not args.puckpeak:
        ap.error("--puckpeak is needed (its table code reads and writes the database)")
    pp = load_puckpeak(args.puckpeak)
    db = original.read_bytes()
    names = None
    if args.roster:
        roster = pathlib.Path(args.roster).read_bytes()
    else:
        roster, names = build_roster(pp, db)
    out = merge(pp[3], db, roster)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(out)
    print(f"wrote {target} ({len(out)} bytes, sha256 {hashlib.sha256(out).hexdigest()[:16]})")
    if names:
        write_names(game, names)


if __name__ == "__main__":
    main()
