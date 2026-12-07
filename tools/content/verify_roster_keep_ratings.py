"""Independently check a community roster merge that keeps shipped player ratings.

  py -3 tools/content/verify_roster_keep_ratings.py <puckpeak repo> <live.db> <save RosterFile> <out.db> [--report <json path>]

Reads inputs only. Checks exact ratings, save lineups/slots and bios, new-player
ratings, empty Create Player records and free-agent integrity. Prints PASS/FAIL
with counts and at most 15 examples per check; exits 1 on any failure. The JSON
report retains all failures. Birth/draft/UFA years are deliberately not compared.
Existing players match by id and name even when birthdays change. Shared lineup
person keys are disambiguated by game id; new people lack both live matches.
Does not import or use the merge implementation.
"""
import argparse
import collections
import json
import pathlib
import sys

from roster_default import load_puckpeak, parse_db
from roster_sysdata import OC_pid
from roster_xbox import check


RATINGS = ("yvSd", "yuHm")
PERSON = ("firstname", "lastname", "day", "month")


def person(table, i):
    return tuple(table.get(i, f) for f in PERSON)


def label(key):
    text = f"{key[0]} {key[1]} (day={key[2]}, month={key[3]})"
    return f"{text} id={key[4]}" if len(key) > 4 else text


class Roster:
    def __init__(self, db):
        self.tables = db.tables
        self.players = db.tables["cPbu"]
        self.ids = collections.defaultdict(list)
        self.people = collections.defaultdict(list)
        for i in range(self.players.cur_rec):
            self.ids[self.players.get(i, "game_id")].append(i)
            key = person(self.players, i)
            if key[0] or key[1]:
                self.people[key].append(i)
        self.ratings = {}
        for tag in RATINGS:
            t = self.tables[tag]
            index = collections.defaultdict(list)
            for i in range(t.cur_rec):
                index[t.get(i, "game_id")].append(i)
            self.ratings[tag] = index
        c = self.tables["caBZ"]
        self.links = OC_pid(c)
        self.link_counts = collections.Counter(c.get(i, "qEfv") for i in range(c.cur_rec))

    def resolve(self, link):
        if self.link_counts[link] != 1:
            raise ValueError(f"link {link} has {self.link_counts[link]} caBZ rows")
        pid = self.links[link]
        rows = self.ids.get(pid, ())
        if len(rows) != 1:
            raise ValueError(f"link {link} names id {pid} with {len(rows)} cPbu rows")
        key = person(self.players, rows[0])
        if not (key[0] or key[1]):
            raise ValueError(f"link {link} names empty player id {pid}")
        return pid, key

    def match(self, source, i):
        """Prefer an unchanged id/name; otherwise require a unique person key."""
        key = person(source.players, i)
        pid = source.players.get(i, "game_id")
        direct = [j for j in self.ids.get(pid, ())
                  if person(self.players, j)[:2] == key[:2]]
        if len(direct) == 1:
            return direct[0]
        if len(source.people[key]) > 1 or len(self.people.get(key, ())) > 1:
            raise ValueError(f"ambiguous person key: {label(key)}")
        rows = self.people.get(key, ())
        return rows[0] if rows else None


def rating_signature(roster, pid, ignore_id=False):
    result = {}
    for tag in RATINGS:
        t = roster.tables[tag]
        records = []
        for i in roster.ratings[tag].get(pid, ()):
            raw = t.record_bytes(i)
            if ignore_id:
                f = t.field("game_id")
                shift = t.rec_bits - f.offset - f.bits
                raw = (int.from_bytes(raw, "big") & ~(((1 << f.bits) - 1) << shift)).to_bytes(t.rec_len, "big")
            records.append(raw)
        if records:
            result[tag] = collections.Counter(records)
    return result


def verify(live, save, out):
    checks = []

    def verdict(name, count, errors):
        checks.append(dict(name=name, checked=count, failures=len(errors), examples=errors))
        print(f"{'FAIL' if errors else 'PASS'} {name}: checked={count}, failures={len(errors)}")
        for error in errors[:15]:
            print(f"  {error}")

    errors, kept, checked = [], 0, 0
    for key, rows in out.people.items():
        for i in rows:
            pid = out.players.get(i, "game_id")
            old = [j for j in live.ids.get(pid, ()) if person(live.players, j)[:2] == key[:2]]
            if not old:
                continue
            checked += 1
            a, b = rating_signature(live, pid), rating_signature(out, pid)
            if len(old) != 1 or len(out.ids[pid]) != 1:
                errors.append(f"{label(key)} id={pid}: duplicate player id")
            elif not a or any(sum(c.values()) != 1 for c in a.values()) or any(sum(c.values()) != 1 for c in b.values()):
                errors.append(f"{label(key)} id={pid}: missing/duplicate rating rows")
            elif a.keys() != b.keys():
                errors.append(f"{label(key)} id={pid}: rating kind {list(a)} -> {list(b)}")
            elif a != b:
                errors.append(f"{label(key)} id={pid}: rating bytes differ")
            else:
                kept += 1
    verdict("1 ratings kept", checked, errors)

    errors = []
    teams = {save.tables["ulGe"].get(i, "team") for i in range(save.tables["ulGe"].cur_rec)}
    lineups = []
    for name, roster in (("save", save), ("out", out)):
        t = roster.tables["ulGe"]
        skip = {t.alias.get(f, f) for f in ("TWSX", "key")}
        fields = sorted(set(t.fields) - skip)
        entries = collections.defaultdict(collections.Counter)
        for i in range(t.cur_rec):
            team = t.get(i, "team")
            if team not in teams:
                continue
            try:
                pid, key = roster.resolve(t.get(i, "TWSX"))
                if any(len(r.people.get(key, ())) > 1 for r in (save, out)):
                    # Use the same identity on both sides, even if only one
                    # roster contains the extra record of this person.
                    for r in (save, out):
                        matches = [j for j in r.people.get(key, ())
                                   if r.players.get(j, "game_id") == pid]
                        if len(matches) != 1:
                            raise ValueError(f"ambiguous person key: {label(key)} id={pid}")
                    key = key + (pid,)
                entries[team][(key, tuple((f, t.get(i, f)) for f in fields))] += 1
            except ValueError as e:
                errors.append(f"{name} ulGe row {i}: {e}")
        lineups.append(entries)
    for team in sorted(teams):
        a, b = (entries[team] for entries in lineups)
        people_a = collections.Counter()
        people_b = collections.Counter()
        for entries, people in ((a, people_a), (b, people_b)):
            for (key, _), count in entries.items():
                people[key] += count
        if people_a != people_b:
            missing = [(label(k), n) for k, n in (people_a - people_b).items()]
            extra = [(label(k), n) for k, n in (people_b - people_a).items()]
            errors.append(f"team {team}: people differ; missing={missing}, extra={extra}")
        for key in sorted(people_a.keys() & people_b.keys()):
            slots_a = collections.Counter({fields: n for (p, fields), n in a.items() if p == key})
            slots_b = collections.Counter({fields: n for (p, fields), n in b.items() if p == key})
            if slots_a != slots_b:
                # Show only differing columns, retaining multiplicity for repeated entries.
                columns = sorted({f for row in slots_a.keys() | slots_b.keys() for f, _ in row})
                different = []
                aliases = {tag: name for name, tag in save.tables["ulGe"].alias.items()}
                for f in columns:
                    av = collections.Counter()
                    bv = collections.Counter()
                    for slots, values in ((slots_a, av), (slots_b, bv)):
                        for row, n in slots.items():
                            values[dict(row).get(f, "MISSING")] += n
                    if av != bv:
                        different.append(f"{aliases.get(f, f)}: save={dict(av)}, out={dict(bv)}")
                detail = "; ".join(different) or "entry field combinations differ"
                errors.append(f"team {team}, {label(key)}: {detail}")
    verdict("2 lineups and entry fields", len(teams), errors)

    errors, checked = [], 0
    fields = ["team", "proteam", "jersey", "position"]
    fields += sorted(f for f in save.players.alias if f.startswith("contract"))
    for key, rows in save.people.items():
        for i in rows:
            try:
                j = out.match(save, i)
                if j is None:
                    continue
                checked += 1
                for f in fields:
                    if not out.players.has(f) or save.players.get(i, f) != out.players.get(j, f):
                        value = out.players.get(j, f) if out.players.has(f) else "MISSING"
                        errors.append(f"{label(key)} {f}: save={save.players.get(i, f)}, out={value}")
            except ValueError as e:
                errors.append(str(e))
    verdict("3 bio from save", checked, errors)
    print("  year/draftyear/yearufa are allowed to differ (not compared).")

    errors = []
    new, changed_birthdays = {}, 0
    for key, rows in save.people.items():
        for i in rows:
            pid = save.players.get(i, "game_id")
            old = [j for j in live.ids.get(pid, ())
                   if person(live.players, j)[:2] == key[:2]]
            if old:
                if not any(person(live.players, j) == key for j in old):
                    changed_birthdays += 1
            elif key not in live.people:
                new.setdefault(key, []).append(i)
    print(f"  Save people matched to live by id+name despite a changed birthday: {changed_birthdays}")
    for key, rows in new.items():
        if len(rows) != 1:
            errors.append(f"ambiguous new person key: {label(key)}")
            continue
        i = rows[0]
        try:
            j = out.match(save, i)
            if j is None:
                errors.append(f"{label(key)}: missing from out")
                continue
            a = rating_signature(save, save.players.get(i, "game_id"), True)
            b = rating_signature(out, out.players.get(j, "game_id"), True)
            schema_same = all(save.tables[t].field_defs == out.tables[t].field_defs for t in a.keys() | b.keys())
            if not a or a != b or not schema_same or any(sum(c.values()) != 1 for c in a.values()):
                errors.append(f"{label(key)}: new ratings differ/missing/duplicate (save={list(a)}, out={list(b)})")
        except ValueError as e:
            errors.append(str(e))
    verdict("4 new people ratings (excluding game_id)", len(new), errors)

    errors = []
    for pid in range(16000, 16180):
        for i in out.ids.get(pid, ()):
            key = person(out.players, i)
            if key[0] or key[1]:
                errors.append(f"Create Player id {pid} holds {label(key)}")
    rostered, free, fa_errors = set(), set(), []
    for tag in ("ulGe", "QEoV"):
        t = out.tables[tag]
        for i in range(t.cur_rec):
            link = t.get(i, "TWSX")
            pid = out.links.get(link)
            if pid is not None and 16000 <= pid < 16180:
                errors.append(f"{tag} row {i}, link {link}: Create Player id {pid}")
            try:
                pid, key = out.resolve(link)
                if tag == "ulGe":
                    rostered.add(pid)
                else:
                    if pid in free:
                        fa_errors.append(f"QEoV row {i}: duplicate {label(key)} id={pid}")
                    free.add(pid)
            except ValueError as e:
                (fa_errors if tag == "QEoV" else errors).append(f"{tag} row {i}: {e}")
    verdict("5 Create Player slots and references", 180, errors)
    for pid in sorted(free & rostered):
        fa_errors.append(f"free agent id={pid} is also on ulGe: {label(person(out.players, out.ids[pid][0]))}")
    verdict("6 free agents", out.tables["QEoV"].cur_rec, fa_errors)

    changed, ambiguous = [], []
    for key, rows in out.people.items():
        for i in rows:
            try:
                j = live.match(out, i)
                if j is not None:
                    a, b = live.players.get(j, "team"), out.players.get(i, "team")
                    if a != b:
                        changed.append(dict(name=label(key), live_id=live.players.get(j, "game_id"),
                                            out_id=out.players.get(i, "game_id"), live_team=a, out_team=b))
            except ValueError as e:
                ambiguous.append(str(e))
    if ambiguous:
        verdict("summary identity matches", sum(map(len, out.people.values())), ambiguous)
    summary = dict(kept_ratings=kept, new_people=len(new), team_changes=changed)
    print(f"Summary: players kept-ratings={kept}, new people={len(new)}, team changes={len(changed)}")
    for entry in changed[:15]:
        print(f"  {entry['name']}: team {entry['live_team']} -> {entry['out_team']}")
    return dict(checks=checks, summary=summary)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("puckpeak", "live", "save", "out"):
        ap.add_argument(name, type=pathlib.Path)
    ap.add_argument("--report", type=pathlib.Path)
    args = ap.parse_args()
    try:
        _, _, _, tdb = load_puckpeak(args.puckpeak)
        raw = args.save.read_bytes()
        check(raw)
        live = Roster(parse_db(tdb, args.live.read_bytes()))
        save = Roster(tdb.RosterFile(data=raw))
        out = Roster(parse_db(tdb, args.out.read_bytes()))
        result = verify(live, save, out)
    except (ImportError, OSError, ValueError, KeyError, AssertionError) as e:
        print(f"FAIL loading/checking inputs: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    if args.report:
        args.report.write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"Report: {args.report}")
    return int(any(c["failures"] for c in result["checks"]))


if __name__ == "__main__":
    sys.exit(main())
