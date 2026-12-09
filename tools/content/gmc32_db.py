"""GM Connected with 32 teams: the game's database files with room for 32 NHL teams in the league tables.

A league (offline Season / Be a GM, and GM Connected) keeps its data in the game's league tables (league*). Their
layout comes from db/nhlng-meta.xml (each field's range and bits, each table's extra rows) and the empty table
templates in db/nhlng.db, and a few of them have room for 30 NHL teams only:
- team fields of -1..30 in 5 bits (Vegas, 31, would come back as -1, "no team");
- leagueteams.ahlaffiliate -1..62 in 6 bits (farm keys go up to 63);
- leaguegmdata / leaguestaffdata hold 30 rows, leaguedraftpick 30 x 42 picks.
This writes both files into <game>/_mods/db (the loose tree serves them instead of _compiled/db) with those fields
wide enough and those tables big enough, as the Puck Peak Legacy Updater's game patch does for the PS3 game
(legacy_roster/gamepatch.py fit_meta / fit_db, MIT). Only the league tables change: the roster's own tables (and
so roster saves) stay as they are. Running it again on its own output changes nothing.

    python tools/content/gmc32_db.py --game "<...>/game" --puckpeak <puckpeak-nhl-legacy-rosters repo>
"""
import argparse
import pathlib
import re
import sys

ROWS = {"leaguegmdata": 32, "leaguestaffdata": 32, "leaguedraftpick": 32 * 42}
TEAM_FIELDS = (("leaguegamemodesvars", "team"), ("leaguescoutvisits", "team"),
               ("leaguefreeagentdata", "originalteamid"), ("leaguefreeagentdata", "signedteamid"),
               ("leaguerookiedata", "draftteam"), ("leaguecontractoffers", "teamnotification"),
               ("leaguedraftpick", "origteamid"), ("leaguedraftpick", "owner"),
               ("leagueplayerbiotable", "proteam"), ("leagueplayerbiotable", "tradeblockteam"),
               ("leagueplayerbiotable", "draftteam"))
HIGH = {**{tf: 31 for tf in TEAM_FIELDS}, ("leagueteams", "ahlaffiliate"): 126}


def _bits(low, high):
    return max(1, (high - low).bit_length())


def _blocks(text):
    return {m.group(1): (m.start(), text.index("</table>", m.start()))
            for m in re.finditer(r'<table name="([^"]+)"', text)}


def _set_attr(tag, name, value):
    if re.search(rf'\b{name}="', tag):
        return re.sub(rf'\b{name}="[^"]*"', f'{name}="{value}"', tag)
    end = len(tag) - (2 if tag.endswith("/>") else 1)
    return tag[:end].rstrip(" ") + f' {name}="{value}"' + tag[end:]


def fit_meta(data):
    """db/nhlng-meta.xml (bytes) with ROWS rows and HIGH ranges in the bits they need."""
    text = data.decode("utf-8")
    blocks = _blocks(text)
    edits = []
    for table, rows in ROWS.items():
        start = blocks[table][0]
        tag = text[start:text.index(">", start) + 1]
        edits.append((start, start + len(tag), _set_attr(tag, "maxinsert", rows)))
    for (table, field), high in HIGH.items():
        start, end = blocks[table]
        m = re.search(rf'<field name="{field}" [^>]*/>', text[start:end])
        if not m:
            raise SystemExit(f"the game's database description has no field {table}.{field}")
        tag = m.group(0)
        low = int(re.search(r'rangelow="(-?\d+)"', tag).group(1))
        tag = _set_attr(_set_attr(tag, "rangehigh", high), "depth", _bits(low, high))
        edits.append((start + m.start(), start + m.end(), tag))
    for start, end, new in sorted(edits, reverse=True):
        text = text[:start] + new + text[end:]
    return text.encode("utf-8")


def meta_depths(meta):
    """{(table tag, field tag): bits} of a db/nhlng-meta.xml (bytes), league tables only."""
    out = {}
    for tm in re.finditer(r'<table name="(league[^"]*)" shortname="([^"]+)"[^>]*>(.*?)</table>', meta.decode("utf-8"),
                          re.S):
        for fm in re.finditer(r"<field [^>]*/>", tm.group(3)):
            a = dict(re.findall(r'(\w+)="([^"]*)"', fm.group(0)))
            out[tm.group(2), a["shortname"]] = int(a["depth"])
    return out


def fit_db(tdb, data, meta):
    """db/nhlng.db (bytes) with every league table field as wide as `meta` says (later fields move along)."""
    f = tdb.RosterFile.__new__(tdb.RosterFile)
    f._parse_db(data)
    depths = meta_depths(meta)
    for name in f.order:
        T = f[name]
        for fld in sorted(T.fields.values(), key=lambda x: -x.offset):
            want = depths.get((name, fld.name))
            if want is not None and want != fld.bits:
                T.widen(fld.name, want)
    out = f.build_db()
    check = tdb.RosterFile.__new__(tdb.RosterFile)
    check._parse_db(out)  # every CRC must hold
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo (its table code)")
    args = ap.parse_args()
    sys.path.insert(0, args.puckpeak)
    from legacy_roster import tdb

    game = pathlib.Path(args.game)
    mods = game / "_mods" / "db"
    meta_src = mods / "nhlng-meta.xml" if (mods / "nhlng-meta.xml").exists() else game / "_compiled/db/nhlng-meta.xml"
    db_src = mods / "nhlng.db" if (mods / "nhlng.db").exists() else game / "_compiled/db/nhlng.db"
    meta = fit_meta(meta_src.read_bytes())
    db = fit_db(tdb, db_src.read_bytes(), meta)
    mods.mkdir(parents=True, exist_ok=True)
    for name, data in (("nhlng-meta.xml", meta), ("nhlng.db", db)):
        target = mods / name
        if target.exists() and target.read_bytes() == data:
            print(f"{target}: already made")
            continue
        if target.exists():
            target.unlink()  # a hard link into another game folder stays as it was
        target.write_bytes(data)
        print(f"wrote {target} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
