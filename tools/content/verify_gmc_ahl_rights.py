"""Repeatable real-roster verification for the AHL rights repair.

Failure modes: missing or duplicate players, lost rights on roster/shared-affiliate clubs, changed NHL rosters or AHL lineups, wrong contracts,
wrong no-club encoding, unsigned prospects in free agency or a second draft, invalid team rosters.
Run after rebuilding: py tools/content/verify_gmc_ahl_rights.py --before <published.gz> --after <rebuilt.gz>
    --db <nhlng.db> --meta <nhlng-meta.xml> --out out/gmc-ahl-rights/verify.txt
"""
import argparse
import collections
import gzip
import json
import pathlib
import sys

import gmc_template as gt
import gmc_template32 as g32

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "online" / "matchserver"))
import gmconnected as gmc


def counts(tpl, bios):
    players = {p["bio"]["worldPlayerID"]: p["bio"] for p in tpl["players"]}
    out = collections.Counter()
    for b in bios:
        pt, club = b["proteam"], b["team"]
        if not 0 <= pt < 32:
            continue
        kind = "nhl" if club == pt else ("ahl" if 32 <= club < 62 or club in (234, 235)
                                         else "noclub" if club < 0 else "other")
        p = players.get(b["game_id"])
        state = "missing" if p is None else "kept" if p["proTeamID"] == pt else "lost"
        out[kind, b["contractstatus"], state] += 1
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ("before", "after", "db", "meta", "out"):
        ap.add_argument("--" + name, required=True)
    args = ap.parse_args()
    E = gt.load(args.db, args.meta)
    before, after = [json.load(gzip.open(path, "rt", encoding="utf-8")) for path in (args.before, args.after)]
    bios = E["exhibitionplayerbiotable"]
    lines = ["Reproduce with:", "PY_PYTHON=3.14 py " + " ".join(sys.argv), "", "BEFORE"]
    for label, tpl in (("BEFORE", before), ("AFTER", after)):
        if label == "AFTER":
            lines += ["", label]
        lines += [f"{k} {v}" for k, v in sorted(counts(tpl, bios).items(), key=lambda kv: str(kv[0]))]
    assert not g32.check(after), g32.check(after)
    by_world = collections.defaultdict(list)
    for p in after["players"]:
        by_world[p["bio"]["worldPlayerID"]].append(p)
    teams = {t["teamId"]: t for t in after["teams"]}
    before_players = {p["bio"]["playerId"]: p["bio"] for p in before["players"]}
    after_players = {p["bio"]["playerId"]: p["bio"] for p in after["players"]}
    before_world = {p["worldPlayerID"] for p in before_players.values()}
    roster_clubs = {s: s for s in range(62)} | {-1: -1, 234: 62, 235: 63}
    bios_by_world = {b["game_id"]: b for b in bios}
    ahl_added = 0
    for old_team in before["teams"]:
        key = old_team["teamId"]
        old, new = old_team["roster"], teams[key]["roster"]
        world_ids = lambda r, ps: {ps[i]["worldPlayerID"] for i in r["playerID"] if i >= 0}
        if key < 32:
            assert world_ids(old, before_players) == world_ids(new, after_players), ("NHL roster changed", key)
            assert old == new, ("NHL lineup changed", key)
        else:
            old_ids = world_ids(old, before_players)
            new_ids = world_ids(new, after_players)
            assert old_ids <= new_ids, ("AHL player removed", key)
            for world in new_ids - old_ids:
                b = bios_by_world[world]
                assert world not in before_world and 0 <= b["proteam"] < 32, (key, world)
                assert roster_clubs.get(b["team"], -1) == key, (key, world)
                pb = by_world[world][0]["bio"]
                slot = new["playerID"].index(pb["playerId"])
                assert new["rosterStatus"][slot] == 0, ("added player dressed", key, world)
                ahl_added += 1
            # Every existing slot and every line/captain field must be unchanged.
            for field, value in old.items():
                if isinstance(value, list):
                    assert new[field][:old["numPlayers"]] == value[:old["numPlayers"]], (key, field)
                elif field != "numPlayers":
                    assert new[field] == value, (key, field)
    lines += ["", "PASS: NHL roster equality 32/32 teams (worldPlayerIDs); NHL lineups unchanged.",
              f"PASS: AHL lineups/existing roster slots unchanged; {ahl_added} missing rights players appended undressed."]
    exceptions = []
    for b in bios:
        pt = b["proteam"]
        if not 0 <= pt < 32:
            continue
        matches = by_world[b["game_id"]]
        assert len(matches) == 1, (b["game_id"], len(matches))
        p = matches[0]
        pb = p["bio"]
        if pb["proTeamID"] == pt and pb["teamID"] == -1:
            assert pb["contStatus"] in (0, 1), pb  # an unsigned player with no club is any club's in the preseason
        if pb["proTeamID"] != pt:
            assert pb["proTeamID"] != -1 or pb["teamID"] not in (roster_clubs.get(b["team"], -1), pt, teams[pt]["ahlAffiliate"]), pb
            exceptions.append(f"{b['game_id']} {b['firstname']} {b['lastname']}: roster rights {pt}, "
                              f"template club {pb['teamID']}, template rights {pb['proTeamID']}")
        if b["game_id"] not in before_world:
            want = gt.bio_of(b, pb["playerId"], None)
            if pb["teamID"] == -1 and want["contStatus"] == -1:
                want["contStatus"] = 1  # no club, unsigned: his team's unsigned pick (not signable by others)
            assert all(pb[f] == want[f] for f in g32.CONTRACT), pb
            assert not pb["isDraftable"]
            if pb["contStatus"] == -1:
                assert not gmc.signable(pb)
            assert not any(r["playerId"] == pb["playerId"] for r in after.get("freeagent", []))
            if b["team"] == -1 or (b["team"] not in roster_clubs and pb["teamID"] < 64):
                assert pb["teamID"] == -1, pb
                assert not any(pb["playerId"] in t["roster"]["playerID"] for t in after["teams"]), pb
    lines += ["", "Remaining rights differences (already assigned to another NHL rights team; preserved):", *exceptions,
              "", "PASS: check(), unique rights players, no missing rights players, added contracts/no-club/free-agency/draft guards."]
    lines += [f"Players: {len(before['players'])} -> {len(after['players'])}"]
    after_counts = counts(after, bios)
    lines += [f"Signed AHL lost: {counts(before, bios)['ahl', 0, 'lost']} -> {after_counts['ahl', 0, 'lost']}",
              f"No-club missing: {sum(v for k, v in counts(before, bios).items() if k[0] == 'noclub' and k[2] == 'missing')} -> "
              f"{sum(v for k, v in after_counts.items() if k[0] == 'noclub' and k[2] == 'missing')}"]
    pathlib.Path(args.out).write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
