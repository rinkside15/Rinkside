"""The menu pictures in <game>/_mods/fe/ion/artassets (tools/art_x360.py) and the 3D
textures in <game>/_mods/rendering (tools/looks_x360.py) as
picture packs: ~60 chunks, each a roster-pack-format pack (tools/roster_pack.py)
of the files of one kind and id range, and an index. Launchers download the
chunks they don't have yet (tools/launcher/rosterpack.h, SyncArtPacks), so a
new player's photo costs one small chunk, not every picture again.

    python tools/art_pack.py --game "<...>/NHL Legacy/game" --out out/art

    <out>/index.json         {"chunks": [{"name", "file", "sha256", "size", "files"}]}
    <out>/<name>-<sha12>.nhlpack

The server serves them at /updates/art/ (tools/deploy/publish_rosters.ps1).
"""
import argparse
import hashlib
import json
import pathlib
import re

import roster_pack

PORTRAITS_PER_CHUNK = 400


def chunk_of(rel):
    """The chunk a picture file belongs to: portraits by id range, logos and 3D textures
    (jerseys, ice) by kind."""
    m = re.fullmatch(r"fe/ion/artassets/(playerheads(?:small)?)/[^/]+/p(\d+)\.big", rel)
    if m:
        return f"{m.group(1)}-{int(m.group(2)) // PORTRAITS_PER_CHUNK:03d}"
    if rel.startswith("rendering/"):
        return f"3d-{rel.split('/')[1]}"
    return rel.split("/")[3]  # the art kind's folder (teamlogos, teamlogossmall, ...)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    game, out = pathlib.Path(args.game), pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.nhlpack"):
        old.unlink()
    chunks = {}
    for rel in roster_pack.mod_files(game):
        if rel.startswith(roster_pack.PICTURES):
            chunks.setdefault(chunk_of(rel), []).append(rel)
    index, total = [], 0
    for name in sorted(chunks):
        data = roster_pack.build(game, chunks[name], name, say=None)
        sha = hashlib.sha256(data).hexdigest()
        file = f"{name}-{sha[:12]}.nhlpack"
        (out / file).write_bytes(data)
        index.append({"name": name, "file": file, "sha256": sha, "size": len(data), "files": len(chunks[name])})
        total += len(data)
    (out / "index.json").write_text(json.dumps({"chunks": index}, indent=1))
    print(f"{len(index)} picture packs, {sum(c['files'] for c in index)} files, {total // 1024 // 1024} MB -> {out}")


if __name__ == "__main__":
    main()
