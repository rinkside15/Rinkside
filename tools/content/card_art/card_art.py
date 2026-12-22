#!/usr/bin/env python3
"""The card backgrounds' art: renders shared/assets/card-art/<id>.jpg from the scenes in this folder.

    python3 card_art.py setup                 downloads Blender (as a Python module), the models, lights and fonts
    python3 card_art.py draft  [id ...]       quick small renders and a contact sheet (seconds a card)
    python3 card_art.py final  [id ...]       the real renders (half a minute to a few minutes a card), then `pack`
    python3 card_art.py pack   [id ...]       grades and packs what is rendered into the repo; rewrites CREDITS.md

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
MODELS = [f"pengcut-models-{i}@0.1.0" for i in range(1, 11)]
FLAT = ["comic_pow", "great_wave", "frutiger_metro"]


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
    for package in MODELS:
        fetch(package, WORK / "packs" / package.split("@")[0])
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
    unknown = [i for i in ids if i not in where and i not in FLAT]
    if unknown:
        sys.exit(f"no such card: {', '.join(unknown)}")
    flat = [i for i in ids if i in FLAT] + (["chalk"] if "chalk_talk" in ids else [])
    if flat:
        subprocess.run(["node", HERE / "flat.mjs", *flat], cwd=WORK, check=True)
        for i in flat:
            for layer in ("back", "hero"):
                if final and i != "chalk":
                    (WORK / "fin" / f"{i}_{layer}.png").write_bytes((WORK / "out" / f"{i}_{layer}.png").read_bytes())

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


def credits():
    """Every model in a finished picture, with its maker, from the packages' own CREDITS.md."""
    made = {}
    for f in (WORK / "packs").glob("*/package/CREDITS.md"):
        for m in re.finditer(r"`glb/([\w-]+)\.glb`: (.+?) by (.+?) \((\S+?)\), (CC [^\n]+)", f.read_text(encoding="utf-8")):
            made[m[1]] = m.groups()[1:]
    used = {}
    for f in sorted((WORK / "fin").glob("*_models.txt")):
        card = f.name[: -len("_models.txt")].removesuffix("_lit")
        for model in f.read_text().split():
            used.setdefault(model, set()).add(card)
    lines = ["# Credits for the card backgrounds' art", "",
             "Written by `tools/content/card_art/card_art.py pack`. The pictures in this folder are renders of our own scenes; these models",
             "stand in them, some recoloured, posed or cut down. Licence of each model: CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/),",
             "as stated by the npm packages they come from (pengcut-models-1 to -10).", ""]
    for model, cards in sorted(used.items()):
        name, maker, url, licence = made[model]
        lines.append(f"- {name} by {maker} ({url}), {licence}: {', '.join(sorted(cards))}")
    lines += ["", "Reflections: the HDR environments of `@pmndrs/assets` (CC0). Lettering: Bangers and Dela Gothic One (SIL Open Font License),",
              "drawn into the pictures. The profile-picture tint, the motion and the particles are the game's."]
    (OUT / "CREDITS.md").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(used)} models credited")


def main():
    mode, ids = (sys.argv[1] if len(sys.argv) > 1 else ""), sys.argv[2:]
    if mode == "setup":
        return setup()
    if mode not in ("draft", "final", "pack"):
        sys.exit(__doc__)
    ids = ids or [*scenes(), *FLAT]
    failed = render(ids, mode == "final") if mode != "pack" else []
    done = [i for i in ids if i not in failed]
    if mode == "draft":
        subprocess.run([PY, HERE / "contact.py", WORK / "out", WORK / "contact.png", *done], check=True)
    elif done:
        subprocess.run([PY, HERE / "pack.py", WORK / "fin", OUT, *done], check=True)
        credits()
    if failed:
        sys.exit(f"{len(failed)} failed: {', '.join(failed)}")


if __name__ == "__main__":
    main()
