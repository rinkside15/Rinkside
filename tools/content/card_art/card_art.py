#!/usr/bin/env python3
"""The card backgrounds' art: renders shared/assets/card-art/<id>.jpg from the scenes in this folder.

    python3 card_art.py setup                 downloads Blender (as a Python module), the models, lights and fonts
    python3 card_art.py draft  [id ...]       quick small renders and a contact sheet (seconds a card)
    python3 card_art.py final  [id ...]       the real renders (half a minute to a few minutes a card), then `pack`
    python3 card_art.py pack   [id ...]       grades and packs what is rendered into the repo

Everything it makes or downloads goes in out/card-art (git-ignored; CARD_ART_WORK changes it). The scenes: scenes_*.py, one
function a card, on studio.py (camera, light, materials, model loading); flat.mjs draws the print and vector ones.
documentation/tools/card-art.md explains how a card is made.
"""
import base64
import os
import re
import subprocess
import sys
import venv
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
WORK = Path(os.environ.get("CARD_ART_WORK", REPO / "out/card-art")).resolve()
OUT = REPO / "shared/assets/card-art"
PY = WORK / "v" / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
# Kenney's and Quaternius's low-poly models, all CC0 (public domain). Only take models from places that ask for no credit:
# the pictures ship in the game with none.
MODELS = "@netforge/asset-library-files@0.2.0"
UNPACK = ["@gltf-transform/core@4.5.1", "@gltf-transform/extensions@4.5.1", "@gltf-transform/functions@4.5.1", "meshoptimizer@1.3.0"]
FLAT = ["comic_pow", "great_wave", "frutiger_metro"]
PIXEL = "pixel_quest"


def scenes():
    """id -> the file its scene is in."""
    return {name: f for f in sorted(HERE.glob("scenes_*.py")) for name in re.findall(r"@scene\ndef (\w+)", f.read_text(encoding="utf-8"))}


def fetch(package, folder):
    """An npm package unpacked in a folder of its own; nothing in it is run."""
    if (folder / "package").is_dir():
        return
    folder.mkdir(parents=True, exist_ok=True)
    name = subprocess.run(["npm", "pack", "--silent", package], cwd=folder, check=True, capture_output=True, text=True, shell=os.name == "nt").stdout.split()[-1]
    subprocess.run(["tar", "xzf", name], cwd=folder, check=True)


def setup():
    WORK.mkdir(parents=True, exist_ok=True)
    if not PY.exists():
        venv.create(WORK / "v", with_pip=True)
    # bpy's wheels are for one Python version each: 5.3.1 is for Python 3.13.
    subprocess.run([PY, "-m", "pip", "install", "-q", "bpy==5.3.1", "numpy", "scipy", "pillow"], check=True)
    fetch(MODELS, WORK / "packs/netforge")
    if not (WORK / "cc0").is_dir():
        (WORK / "node").mkdir(exist_ok=True)
        (WORK / "node/package.json").write_text("{}")
        subprocess.run(["npm", "install", "--silent", "--ignore-scripts", *UNPACK], cwd=WORK / "node", check=True, shell=os.name == "nt")
        subprocess.run(["node", HERE / "unpack.mjs", WORK / "packs/netforge/package/library/lowpoly", WORK / "cc0", WORK / "node"], check=True)
    fetch("@pmndrs/assets@1.7.0", WORK / "hd")
    (WORK / "env").mkdir(exist_ok=True)
    for f in (WORK / "hd/package/hdri").glob("*.exr.js"):
        data = re.search(r"base64,([A-Za-z0-9+/=]+)", f.read_text())
        if data:
            (WORK / "env" / f.name[:-3]).write_bytes(base64.b64decode(data[1]))
    fetch("@fontsource/bangers@5.3.1", WORK / "fnt/fontsource-bangers-5.3.1")
    fetch("@fontsource/dela-gothic-one@5.3.1", WORK / "fnt/fontsource-dela-gothic-one-5.3.1")
    print("ready:", WORK)


def render(ids, final):
    """One process a card, a few at a time. Returns the ones that failed."""
    folder = "fin" if final else "out"
    env = {**os.environ, "Q": "final" if final else "draft", "CARD_OUT": folder}
    for d in ("fin", "out", "flat"):
        (WORK / d).mkdir(exist_ok=True)
    where, failed = scenes(), []
    unknown = [i for i in ids if i not in where and i not in [*FLAT, PIXEL]]
    if unknown:
        sys.exit(f"no such card: {', '.join(unknown)}")
    flat = [i for i in ids if i in FLAT] + (["chalk"] if "chalk_talk" in ids else [])
    if flat:
        subprocess.run(["node", HERE / "flat.mjs", *flat], cwd=WORK, check=True)
        for i in flat:
            for layer in ("back", "hero"):
                if final and i != "chalk":
                    (WORK / "fin" / f"{i}_{layer}.png").write_bytes((WORK / "out" / f"{i}_{layer}.png").read_bytes())

    if PIXEL in ids:
        subprocess.run([PY, HERE / "pixel.py", WORK / folder], check=True)

    def one(card):
        log = WORK / folder / f"{card}.log"
        with log.open("w") as f:
            code = subprocess.run([PY, where[card], card], cwd=WORK, env=env, stdout=f, stderr=subprocess.STDOUT).returncode
        made = WORK / folder / (f"{card}_back.png" if final else f"{card}_all.png")
        ok = code == 0 and made.exists()
        print("rendered" if ok else "FAILED  ", card, "" if ok else f"({log})", flush=True)
        if not ok:
            failed.append(card)

    with ThreadPoolExecutor(2 if final else 3) as pool:
        list(pool.map(one, [i for i in ids if i in where]))
    return failed


def badges(tiers):
    """The level badges' emblems (badges.py), packed into shared/assets/level-badges."""
    (WORK / "badges").mkdir(exist_ok=True)
    env = {**os.environ, "Q": "final", "CARD_OUT": "badges"}
    with ThreadPoolExecutor(2) as pool:
        for tier, run in [(t, pool.submit(subprocess.run, [PY, HERE / "badges.py", t], cwd=WORK, env=env, capture_output=True, text=True))
                          for t in tiers or ["bronze", "silver", "gold", "platinum", "diamond", "legend"]]:
            if run.result().returncode:
                sys.exit(f"{tier}: {run.result().stderr[-2000:]}")
    subprocess.run([PY, HERE / "badge_pack.py", WORK / "badges", OUT.parent / "level-badges"], check=True)


def main():
    mode, ids = (sys.argv[1] if len(sys.argv) > 1 else ""), sys.argv[2:]
    if mode == "setup":
        return setup()
    if mode == "badges":
        return badges(ids)
    if mode not in ("draft", "final", "pack"):
        sys.exit(__doc__)
    ids = ids or [*scenes(), *FLAT, PIXEL]
    failed = render(ids, mode == "final") if mode != "pack" else []
    done = [i for i in ids if i not in failed]
    if mode == "draft":
        subprocess.run([PY, HERE / "contact.py", WORK / "out", WORK / "contact.png", *done], check=True)
    elif done:
        subprocess.run([PY, HERE / "pack.py", WORK / "fin", OUT, *done], check=True)
    if failed:
        sys.exit(f"{len(failed)} failed: {', '.join(failed)}")


if __name__ == "__main__":
    main()
