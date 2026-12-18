#!/usr/bin/env python3
"""Pass/fail per scenario of a test-rig run, from the sync records in its logs.

    python tools/analysis/rig_report.py <folder of run folders>

Each subfolder is a scenario (no subfolders: the folder is one). Every
*.log and synth.txt under it is read (synth.txt: "match i: NOT STARTED" fails):
  - game logs (online/client/netplay/sync_vote.cpp): "[sync-check] N records compared, M differed",
    "... the game rewinds" (2 players) and "[sync-vote] ... differ" (3+ players);
  - relay logs (ZamboniDedicated SyncVote, Dedicated; ZamboniSynth writes relay.log):
    "Play started" (sync records reached the relay), "DESYNC ... out of step with",
    "DESYNC no majority", and LAGKICK (shown, not judged).
A scenario passes when sync records were seen and none differed. Exit code 1 if any failed.
"""

from __future__ import annotations

import pathlib
import re
import sys

COMPARED = re.compile(r"\[sync-check\] (\d+) records compared, (\d+) differed")
PATTERNS = {
    "rewinds": re.compile(r"\[sync-check\] record .* the game rewinds"),
    "votes": re.compile(r"\[sync-vote\] record .* differ"),
    "plays": re.compile(r"Play started"),
    "desyncs": re.compile(r"DESYNC .* out of step with"),
    "no_majority": re.compile(r"DESYNC no majority"),
    "kicks": re.compile(r"LAGKICK"),
    "not_started": re.compile(r"match \d+: NOT STARTED"),  # synth.txt
}


def scan(folder: pathlib.Path) -> dict:
    counts = dict.fromkeys(["compared", "differed", *PATTERNS], 0)
    for log in sorted([*folder.rglob("*.log"), *folder.rglob("synth.txt")]):
        compared = differed = 0  # the game's counters are running totals: keep each file's last
        with log.open(encoding="utf-8", errors="replace") as f:
            for line in f:
                if m := COMPARED.search(line):
                    compared, differed = int(m[1]), int(m[2])
                for key, pattern in PATTERNS.items():
                    if pattern.search(line):
                        counts[key] += 1
        counts["compared"] += compared
        counts["differed"] += differed
    return counts


def verdict(c: dict) -> tuple[bool, str]:
    if not c["compared"] and not c["plays"]:
        return False, "no sync records seen"
    bad = [k for k in ("differed", "rewinds", "votes", "desyncs", "no_majority", "not_started") if c[k]]
    return not bad, ", ".join(f"{k} {c[k]}" for k in bad) or "in step"


def main(argv: list[str]) -> int:
    if len(argv) != 1 or not pathlib.Path(argv[0]).is_dir():
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    run = pathlib.Path(argv[0])
    scenarios = sorted(p for p in run.iterdir() if p.is_dir()) or [run]
    failed = 0
    for folder in scenarios:
        c = scan(folder)
        ok, why = verdict(c)
        failed += not ok
        print(f"{'PASS' if ok else 'FAIL'}  {folder.name}: {why} (records compared {c['compared']}, "
              f"relay plays started {c['plays']}, lag kicks {c['kicks']})")
    print(f"{len(scenarios) - failed}/{len(scenarios)} scenarios passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
