"""Export the standard PWHL HUT set's web art and stage a local copy for testing."""
import argparse
import json
import pathlib
import shutil

import art_x360
import gmc_template
import hut_cards as h
import hut_lineup_data
from pwhl_merge import PWHL_TEAMS

REPO = h.ROOT.parents[1]
WEB = REPO / "online/matchserver/web"
STAGE = REPO / "out/pwhl-hut/server"


def validate(rows, tables):
    bio = {b["game_id"]: b for b in tables["exhibitionplayerbiotable"]}
    ids = {int(r["carddbid"]) for r in rows}
    if len(ids) != len(rows) or min(ids) < h.FIRST_PWHL_PLAYER or max(ids) >= 1 << 24:
        raise SystemExit("Invalid or duplicate PWHL player ID")
    if {int(r["teamid"]) for r in rows} != PWHL_TEAMS:
        raise SystemExit("Missing PWHL team")
    if max(int(r["rating"]) for r in rows if int(r["fieldpos"]) == 5) > h.PWHL_GOALIE_MAX:
        raise SystemExit("PWHL goalie exceeds cap")
    for r in rows:
        pid = int(r["carddbid"])
        if pid not in bio or any(r[k] != bio[pid][k] for k in ("firstname", "lastname")):
            raise SystemExit(f"Missing or reassigned player {pid}, use the matching expansion roster")


def picture(src, out):
    img = art_x360.pixels(src.read_bytes())
    bounds = img.getbbox()
    if not bounds:
        raise SystemExit(f"Empty picture: {src}")
    img.crop(bounds).save(out, quality=92, method=5)


def web_assets(game, tables, rows):
    folder = WEB / "hut-pwhl"
    folder.mkdir(exist_ok=True)
    assets = game / "_mods" / art_x360.ART
    teams, players = {}, []
    for t in tables["exhibitionteams"]:
        team = t["index"]
        if team in PWHL_TEAMS:
            if t["league"] != h.PWHL_LEAGUE or not 600 <= t["artid"] <= 611:
                raise SystemExit(f"Wrong league or art for team {team}")
            picture(assets / f"teamlogos/t{t['artid']}.big", folder / f"t{team}.webp")
            teams[team] = dict(n=t["fullname"], a=t["artabbr"], l=h.PWHL_LEAGUE, p=1, c=["#592292", "#dfc4ff"])
    bios = {b["game_id"]: b for b in tables["exhibitionplayerbiotable"]}
    heads = {p.stem: p for p in (assets / "playerheads").glob("*/p*.big")}
    for pid, r in rows.items():
        b = bios[pid]
        photo = int(b["hasportrait"])
        if photo:
            picture(heads[f"p{b['artid']}"], folder / f"p{pid}.webp")
        players.append([pid, r["firstname"], r["lastname"], int(r["fieldpos"]), int(r["teamid"]),
                        int(r["nation"]), int(r["rating"]), *(int(r[f"attribute{i}"]) for i in range(1, 6)),
                        int(r["rare"]), 0, int(r["jerseynum"]), photo])
    data = json.dumps(dict(teams=teams, players=players), ensure_ascii=False, separators=(",", ":"))
    (folder / "cards.js").write_text(f"window.HutPwhl = {data};\n", encoding="utf-8")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--game", type=pathlib.Path, required=True)
    p.add_argument("--export", action="store_true", help="refresh the match server's checked-in web assets")
    a = p.parse_args()
    mods = a.game / "_mods/db"
    tables = gmc_template.load(mods / "nhlng.db", mods / "nhlng-meta.xml")
    rows = {pid: r for pid, r in h.read_dump(h.DEFAULT_OUT).items() if int(r["teamid"]) in PWHL_TEAMS}
    validate(list(rows.values()), tables)
    lineup = {int(s.split()[1]) for s in hut_lineup_data.OUT.read_text().splitlines() if s.startswith("P ")}
    if not rows.keys() <= h.match_ratings(h.MATCH_RATINGS).keys() & lineup:
        raise SystemExit("Missing PWHL match or lineup data")
    if a.export:
        web_assets(a.game, tables, rows)
    # Stage the same data as the deploy packages. Only the gallery is local.
    web = STAGE / "web"
    shutil.copytree(WEB, web, dirs_exist_ok=True)
    shutil.copyfile(h.ROOT / "hut_pwhl.html", web / "pwhl.html")
    target = STAGE / "hut/Static"
    target.mkdir(parents=True, exist_ok=True)
    for src in h.DEFAULT_OUT.parent.glob("*.sql"):
        shutil.copyfile(src, target / src.name)
    for src in h.DEFAULT_OUT.parent.parent.glob("*.yml"):
        shutil.copyfile(src, target.parent / src.name)
    print(f"{len(rows)} PWHL cards staged in {STAGE} (goalie cap {h.PWHL_GOALIE_MAX})")


if __name__ == "__main__":
    main()
