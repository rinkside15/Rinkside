"""Independently check an installed Hometown Remix jersey pack against BEFORE copies.

  py -3 tools/content/verify_hometown_remix.py --puckpeak <repo> --game <game> \
      --before-db <nhlng.db> --before-loc <loc folder> --pack <pack> [--report <json>]

Reads inputs only. Checks roster preservation, the 32 jersey rows, other tables,
all installed languages, and all 160 pack assets (including RX2 raster names).
Prints PASS/FAIL with counts and at most 15 examples per check; exits 1 on any
failure. JSON retains every failure and the team/variant/light table. Does not
import the installer. The shipped 2026-12-07 roster already has the author's 32
remix rows after its original 703 rows. BEFORE rows must remain unchanged; only
missing teams' remix rows may be appended, with table room capped at 749. Each
remix index is one above that team's other rows, excluding the remix row itself.
"""
import argparse
import collections
import json
import pathlib
import sys


VARIANTS = {t: (10 if t == 9 else 8 if t == 29 else 9) for t in range(32)}
LIGHT_TEAMS = {7, 8, 9, 15, 18, 27}
TIE_TEAMS = {2, 5, 6, 7, 8, 9, 10, 12, 14, 18, 20, 24, 29, 30}


def pack_root(path):
    for root in (path / "game" / "_mods", path / "_mods", path):
        if (root / "rendering").is_dir() and (root / "fe").is_dir():
            return root
    raise ValueError(f"no pack asset tree at {path}")


def assets():
    for t, v in VARIANTS.items():
        suffix = f"1_{t}_{v}"
        yield f"fe/ion/artassets/jerseys/jersey_{suffix}.big", None
        yield f"rendering/jersey/texlib_{suffix}.rx2", {
            f"{kind}_{suffix}_{channel}" for kind in ("font", "jersey")
            for channel in (("cm", "nm", "sm") if kind == "font" else ("cm", "sm", "0_nm"))}
        yield f"rendering/jersey/name_{suffix}_cm.rx2", {f"name_{suffix}_cm"}
        yield f"rendering/pant/texlib_{suffix}.rx2", {f"pant_{suffix}_{c}" for c in ("cm", "nm", "sm")}
        yield f"rendering/sock/sock_{suffix}_cm.rx2", {f"sock_{suffix}_cm"}


def verify(args):
    result = dict(checks=[], light_table=[])

    def verdict(name, count, errors):
        result["checks"].append(dict(check=name, checked=count, failures=errors))
        print(f"{'FAIL' if errors else 'PASS'} {name}: {count} checked, {len(errors)} failures")
        for error in errors[:15]:
            print(f"  {error}")

    mods = args.game / "_mods"
    before = after = None
    try:
        sys.path.insert(0, str(args.puckpeak))
        from roster_default import load_puckpeak, parse_db
        tdb = load_puckpeak(args.puckpeak)[3]
        before = parse_db(tdb, args.before_db.read_bytes())
        after = parse_db(tdb, (mods / "db/nhlng.db").read_bytes())
        verdict("roster loading", 2, [])
    except Exception as e:
        verdict("roster loading", 2, [f"{type(e).__name__}: {e}"])

    if before is not None and after is not None:
        try:
            a, b = before.tables["wgjx"], after.tables["wgjx"]

            def matches(table, t, v):
                return [i for i in range(table.cur_rec) if
                        tuple(table.get(i, f) for f in ("gXCm", "LQDG", "RLVc", "TccF")) == (t, t, 1, v)]

            existing = {t: matches(a, t, v) for t, v in VARIANTS.items()}
            missing = {t for t, rows in existing.items() if not rows}
            errors = []
            expected = a.cur_rec + len(missing)
            if b.cur_rec != expected:
                errors.append(f"row count BEFORE={a.cur_rec}, AFTER={b.cur_rec}, expected={expected}")
            if set(a.fields) != set(b.fields):
                errors.append("wgjx field set changed")
            for i in range(min(a.cur_rec, b.cur_rec)):
                for field in a.fields:
                    if field not in b.fields or a.get(i, field) != b.get(i, field):
                        errors.append(f"BEFORE row {i} field {field} changed")
            appended = collections.Counter(
                tuple(b.get(i, f) for f in ("gXCm", "LQDG", "RLVc", "TccF"))
                for i in range(a.cur_rec, b.cur_rec))
            expected_appended = collections.Counter((t, t, 1, VARIANTS[t]) for t in missing)
            if appended != expected_appended:
                errors.append(f"appended remix rows={dict(appended)}, expected={dict(expected_appended)}")
            verdict("1 existing jersey rows and append count", a.cur_rec, errors)

            errors = []
            fixed = dict(RLVc=1, TccF=None, XOdd=None, gZuU=6, MSFy=0,
                         PnIv=0, aWpJ=0, NfEa=1)
            for t, v in VARIANTS.items():
                rows = matches(b, t, v)
                if len(rows) != 1:
                    errors.append(f"team {t} variant {v}: {len(rows)} matching rows, expected 1")
                    continue
                i = rows[0]
                if t in missing and i < a.cur_rec:
                    errors.append(f"team {t}: remix row {i} was not appended")
                for field, value in fixed.items():
                    want = v if value is None else value
                    if b.get(i, field) != want:
                        errors.append(f"team {t} {field}: {b.get(i, field)}, expected {want}")
                tie = b.get(i, "JcWt")
                if tie != int(t in TIE_TEAMS):
                    errors.append(f"team {t}: hastie={tie}, expected {int(t in TIE_TEAMS)}")
                prior = [b.get(j, "xnYt") for j in range(b.cur_rec)
                         if b.get(j, "gXCm") == t and j != i]
                index = b.get(i, "xnYt")
                want = 1 + max(prior, default=-1)
                if not prior:
                    errors.append(f"team {t}: no other jerseys to establish maximum index")
                if index != want or not 0 <= index < 32:
                    errors.append(f"team {t} jerseyindex={index}, expected {want} and <32")
                duplicates = sum(b.get(j, "gXCm") == t and b.get(j, "xnYt") == index
                                 for j in range(b.cur_rec))
                if duplicates != 1:
                    errors.append(f"team {t} jerseyindex {index} occurs {duplicates} times")
                light = b.get(i, "rhgU")
                result["light_table"].append(dict(T=t, V=v, light=light))
                if light != int(t in LIGHT_TEAMS):
                    errors.append(f"team {t}: islightcolor={light}, expected {int(t in LIGHT_TEAMS)}")
            verdict("2 remix jersey rows", 32, errors)
            errors = []
            if b.cur_rec > 749:
                errors.append(f"cur_rec {b.cur_rec} exceeds 749")
            if b.max_rec > 749:
                errors.append(f"max_rec {b.max_rec} exceeds 749")
            verdict("3a jersey capacity", b.cur_rec,
                    errors)
        except Exception as e:
            verdict("jersey checks", 0, [f"{type(e).__name__}: {e}"])
        errors, count = [], 0
        for tag in sorted(set(before.tables) | set(after.tables)):
            if tag == "wgjx":
                continue
            count += 1
            try:
                a, b = before.tables[tag], after.tables[tag]
                if a.cur_rec != b.cur_rec:
                    errors.append(f"{tag}: row count {a.cur_rec} -> {b.cur_rec}")
                if a.field_defs != b.field_defs:
                    errors.append(f"{tag}: field schema changed")
                for i in range(min(a.cur_rec, b.cur_rec)):
                    if a.record_bytes(i) != b.record_bytes(i):
                        errors.append(f"{tag}: row {i} changed")
            except Exception as e:
                errors.append(f"{tag}: {type(e).__name__}: {e}")
        verdict("3b other roster tables", count, errors)

    errors, count = [], 0
    try:
        from legacy_roster.art.loc import LocFile
        keys = {f"Vintage_1_{t}_{v}" for t, v in VARIANTS.items()}
        locdir = mods / "fe/loc"
        names = {p.name for p in locdir.glob("nhl_*.db")} | {p.name for p in args.before_loc.glob("nhl_*.db")}
        names.discard("nhl_lng_lg.db")
        if not names or "nhl_eng_us.db" not in names:
            errors.append("language inventory must include nhl_eng_us.db")
        for name in sorted(names):
            count += 1
            try:
                a = LocFile((args.before_loc / name).read_bytes())
                b = LocFile((locdir / name).read_bytes())
                for key in sorted(keys):
                    if b.get(key) != "Hometown Remix":
                        errors.append(f"{name} {key}: {b.get(key)!r}, expected 'Hometown Remix'")
                old = collections.Counter(tuple(e) for e in a.entries if e[1] not in keys)
                new = collections.Counter(tuple(e) for e in b.entries if e[1] not in keys)
                for label, diff in (("removed/changed", old - new), ("added/changed", new - old)):
                    for entry, n in diff.items():
                        errors.append(f"{name}: {label} entry {entry!r} (x{n})")
            except Exception as e:
                errors.append(f"{name}: {type(e).__name__}: {e}")
    except Exception as e:
        errors.append(f"{type(e).__name__}: {e}")
    verdict("4 language texts and preservation", count, errors)

    pack = None
    try:
        pack = pack_root(args.pack)
        import rx2
        errors, count = [], 0
        for rel, names in assets():
            count += 1
            raw = {}
            for label, root in (("pack", pack), ("installed", mods)):
                try:
                    raw[label] = (root / rel).read_bytes()
                    if names is not None:
                        actual = set(rx2.Rx2(raw[label]).rasters)
                        if actual != names:
                            errors.append(f"{label} {rel}: rasters={sorted(actual)}, expected={sorted(names)}")
                except Exception as e:
                    errors.append(f"{label} {rel}: {type(e).__name__}: {e}")
            if len(raw) == 2 and raw["pack"] != raw["installed"]:
                errors.append(f"{rel}: installed bytes differ from pack")
        verdict("5 pack assets and RX2 rasters", count, errors)
    except Exception as e:
        verdict("5 pack assets and RX2 rasters", 0, [f"{type(e).__name__}: {e}"])
    try:
        if pack is None:
            raise ValueError("pack asset tree unavailable")
        rel = "fe/loc/nhl_eng_us.db"
        errors = ["installed eng_us is identical to pack eng_us"] if (mods / rel).read_bytes() == (pack / rel).read_bytes() else []
    except Exception as e:
        errors = [f"{type(e).__name__}: {e}"]
    verdict("6 pack English text not copied", 1, errors)
    print("T  V  light")
    for row in result["light_table"]:
        print(f"{row['T']:2} {row['V']:2} {row['light']}")
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("puckpeak", "game", "before-db", "before-loc", "pack"):
        ap.add_argument("--" + name, type=pathlib.Path, required=True)
    ap.add_argument("--report", type=pathlib.Path)
    args = ap.parse_args()
    result = verify(args)
    if args.report:
        try:
            args.report.write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        except OSError as e:
            print(f"FAIL writing report: {e}", file=sys.stderr)
            return 1
    return int(any(c["failures"] for c in result["checks"]))


if __name__ == "__main__":
    sys.exit(main())
