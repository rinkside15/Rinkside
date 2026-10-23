"""Make an updated roster the game's built-in one (no Load needed).

The game's own roster lives in db/nhlng.db; its roster tables are the ones a
roster save holds (tools/roster_xbox.py). This copies a roster's tables into a
copy of nhlng.db and writes it to <game>/_mods/db/nhlng.db, which the loose
tree device serves instead of _compiled/db/nhlng.db (the install is left as
it is). Tables the game stores exactly full grow to a roster save's room, as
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
    """SYS-DATA bytes: the game's own roster brought up to date by Puck Peak (offline)."""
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
    return result.data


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
        print(f"removed {target}: the game uses its own roster again")
        return
    if not args.puckpeak:
        ap.error("--puckpeak is needed (its table code reads and writes the database)")
    pp = load_puckpeak(args.puckpeak)
    db = original.read_bytes()
    roster = pathlib.Path(args.roster).read_bytes() if args.roster else build_roster(pp, db)
    out = merge(pp[3], db, roster)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(out)
    print(f"wrote {target} ({len(out)} bytes, sha256 {hashlib.sha256(out).hexdigest()[:16]})")


if __name__ == "__main__":
    main()
