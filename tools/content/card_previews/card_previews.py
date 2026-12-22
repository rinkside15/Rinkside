#!/usr/bin/env python3
"""Pictures of the player card backgrounds, drawn by the game's own source without the game.

previews.cpp links online/client/ui/nhl_scorer_backgrounds.cpp and nhl_card_art.cpp with ImGui and a small software
rasteriser, on any machine with a C++20 compiler, and shows the pictures of shared/assets/card-art as the game does. This builds it, then:

  card_previews.py check [--out DIR]   the checks below, a contact sheet (sheet.png) and result.txt
  card_previews.py launcher            the same, then the launcher's pictures: launcher/app/ui/assets/banners/<id>.webp
                                       and launcher/app/ui/banners.js (their names and challenges)
  card_previews.py goal                the scorer card shown over a player who scores: goal.png, each state and its opening
  card_previews.py badges              the level badges, every tier: badges.png
  card_previews.py sheet --only a,b --at 2.5 --out DIR   a closer look at some

Run `launcher` after changing a background or adding one, and commit what it writes.

Checks (exit 1 when one fails): every background draws; each has its picture; each keeps to the vertex budget at six moments of its
life; each moves; no two look alike; none goes past what the lobby card's list can hold; the server
lists (card_bg.rs, matchserver.py) have the same ids, stats and needs; the launcher's pictures are there for
all of them (after `launcher`).

Needs: g++ or clang++ (CXX), Python with Pillow, git or network access for ImGui once (CARD_IMGUI=<folder> to use
one you have; it is kept in out/card-previews/imgui).
"""
import argparse
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageStat

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
UI = REPO / "online/client/ui"
LAUNCHER = REPO / "launcher/app/ui"
ART = REPO / "shared/assets/card-art"
IMGUI = "v1.92.0"
BUDGET = 4000  # vertices as a lobby card (nhl_scorer_backgrounds.h)
MOVES, ALIKE = 0.3, 12.0  # the rig's own thresholds (tools/e2e/card_backgrounds_sheet.ps1)
STILL_AT = 2.0  # the moment a picture shows; some have a better one
BEST = {"thunderstorm": 1.65}


def build(work: Path) -> Path:
    imgui = Path(os.environ["CARD_IMGUI"]) if os.environ.get("CARD_IMGUI") else work / "imgui"
    if not (imgui / "imgui.cpp").exists():
        print(f"fetching ImGui {IMGUI}")
        url = f"https://codeload.github.com/ocornut/imgui/tar.gz/refs/tags/{IMGUI}"
        with urllib.request.urlopen(url, timeout=60) as r, tarfile.open(fileobj=io.BytesIO(r.read())) as tar:
            tmp = work / "fetch"
            shutil.rmtree(tmp, ignore_errors=True)
            tar.extractall(tmp, filter="data")
            next(tmp.iterdir()).rename(imgui)
            tmp.rmdir()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if not cxx:
        sys.exit("no C++ compiler (set CXX)")
    exe = work / ("previews.exe" if os.name == "nt" else "previews")
    sources = [imgui / f for f in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp")]
    sources += [UI / "nhl_scorer_backgrounds.cpp", UI / "nhl_card_art.cpp", UI / "nhl_scorer_card.cpp", UI / "nhl_level_badge.cpp", HERE / "previews.cpp"]
    headers = [p.stat().st_mtime for p in [*UI.glob("nhl_card_*.h"), UI / "nhl_scorer_backgrounds.h", UI / "nhl_scorer_card.h", UI / "nhl_level_badge.h", *(HERE / "stubs").rglob("*.h")]]

    def compile_one(src: Path) -> Path:
        obj = work / (src.stem + ".o")
        ours = src.parent != imgui
        if obj.exists() and obj.stat().st_mtime > max([src.stat().st_mtime, *(headers if ours else [0])]):
            return obj
        subprocess.run([cxx, "-std=c++20", "-O2", *(["-Wall", "-Wextra", "-Werror"] if ours else []), f"-I{HERE / 'stubs'}", f"-I{REPO}",
                        "-isystem", str(imgui), "-c", str(src), "-o", str(obj)], check=True)
        return obj

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        objects = list(pool.map(compile_one, sources))
    subprocess.run([cxx, *map(str, objects), "-o", str(exe)], check=True)
    return exe


class Previews:
    def __init__(self, work: Path):
        self.exe = build(work)
        self.env = dict(os.environ, CARD_FONT=str(REPO / "shared/assets/branding/fonts/Archivo-ExtraBold.ttf"),
                        CARD_DISPLAY_FONT=str(REPO / "shared/assets/branding/fonts/BarlowCondensed-Bold.ttf"))
        # The piracy screen's picture, as the game embeds it (tools/embed_card_picture.py).
        inc = (REPO / "shared/renderer/core/piracy_screen_jpg.inc").read_text(encoding="ascii")
        data = re.sub(r"//.*", "", inc)
        jpg = bytes(int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", data[data.find("{") + 1:]))
        picture = Image.open(io.BytesIO(jpg)).convert("RGBA")
        raw = work / "piracy.rgba"
        raw.write_bytes(picture.tobytes())
        # The painted cards' pictures, decoded (the game uses WIC).
        art = work / "art"
        shutil.rmtree(art, ignore_errors=True)
        art.mkdir()
        for jpg_file in sorted(ART.glob("*.jpg")):
            im = Image.open(jpg_file).convert("RGBA")
            (art / f"{jpg_file.stem}.rgba").write_bytes(f"{im.width} {im.height}\n".encode() + im.tobytes())
        self.env["CARD_ART"] = str(art)
        for png in (REPO / "shared/assets/level-badges").glob("*.png"):
            (art / f"{png.stem.upper()}.rgba").write_bytes(Image.open(png).convert("RGBA").tobytes())
        self.env["CARD_BADGES"] = str(art)
        self.env["CARD_PIRACY"] = f"{picture.width}x{picture.height}:{raw}"
        self.rows = [json.loads(line) for line in self.run("list").decode().splitlines()]

    def run(self, *args) -> bytes:
        return subprocess.run([str(self.exe), *map(str, args)], env=self.env, check=True, stdout=subprocess.PIPE).stdout

    def draw(self, bg: str, mode: str, w: int, h: int, at: float) -> Image.Image:
        return Image.frombytes("RGB", (w, h), self.run("draw", bg, mode, w, h, at, 0, 1))


def print_of(im: Image.Image) -> Image.Image:
    return im.resize((12, 6), Image.BOX)


def differs(a: Image.Image, b: Image.Image) -> float:
    return sum(ImageStat.Stat(ImageChops.difference(a, b)).mean) / 3


def server_lists() -> dict[str, dict[str, tuple[str, int]]]:
    rust = (REPO / "online/rust/crates/matchserver/src/card_bg.rs").read_text(encoding="utf-8")
    py = (REPO / "online/matchserver/matchserver.py").read_text(encoding="utf-8")
    rust = rust[rust.index("pub const CARD_BACKGROUNDS"):]
    py = py[py.index("\nCARD_BACKGROUNDS = {"):]
    return {
        "card_bg.rs": {i: (s, int(n)) for i, s, n in re.findall(r'\("(\w+)", "(\w*)", (\d+)\)', rust[:rust.index("];")])},
        "matchserver.py": {i: (s, int(n)) for i, s, n in re.findall(r'"(\w+)": \("(\w*)", (\d+)\)', py[:py.index("\n}")])},
    }


def sheet(p: Previews, ids: list[str], at: float | None, path: Path) -> None:
    """Each background bare, as a scorer card and as a lobby card."""
    by = {r["id"]: r for r in p.rows}
    cols, cw, ch = 2, 918, 172
    font = ImageFont.truetype(str(LAUNCHER / "assets/fonts/Archivo.ttf"), 13)
    out = Image.new("RGB", (cols * cw, -(-len(ids) // cols) * ch), (24, 27, 34))
    draw = ImageDraw.Draw(out)

    def cell(bg: str):
        t = at if at is not None else BEST.get(bg, STILL_AT)
        return p.draw(bg, "bare", 592, 148, t), p.draw(bg, "scorer", 300, 60, t), p.draw(bg, "lobby", 300, 60, t)

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for i, (bg, (bare, scorer, lobby)) in enumerate(zip(ids, pool.map(cell, ids))):
            x, y = i % cols * cw + 6, i // cols * ch + 2
            out.paste(bare, (x, y)), out.paste(scorer, (x + 602, y)), out.paste(lobby, (x + 602, y + 70))
            r = by[bg]
            draw.text((x, y + 150), f"{r['name']}   {r['stat'] or 'everyone'}{' ' + str(r['need']) if r['need'] > 1 else ''}", fill=(226, 230, 238), font=font)
    out.save(path)


def check(p: Previews, out: Path) -> bool:
    results = []

    def verdict(what: str, bad: list, note: str = ""):
        results.append(f"{'FAIL' if bad else 'PASS'} {what}{': ' + ', '.join(map(str, bad[:12])) + (f' and {len(bad) - 12} more' if len(bad) > 12 else '') if bad else note and f' ({note})'}")

    ids = [r["id"] for r in p.rows]
    prints, empty = {}, []
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        shots = pool.map(lambda bg: p.draw(bg, "scorer", 470, 74, BEST.get(bg, STILL_AT)), ids)
        for bg, im in zip(ids, shots):
            part = im.crop((258, 0, 376, 74))  # the background's own part, right of the text
            prints[bg] = print_of(part)
            if max(ImageStat.Stat(part).stddev) < 2:
                empty.append(bg)
    verdict("every background draws something", empty, f"{len(ids)} backgrounds")
    verdict("every painted background has its picture", [r["id"] for r in p.rows if not r["art"]])
    verdict("every picture belongs to a background", sorted(f.stem for f in ART.glob("*.jpg") if f.stem not in ids))
    verdict("ids are unique", sorted({i for i in ids if ids.count(i) > 1}))
    verdict(f"each keeps to {BUDGET} vertices", [f"{r['id']}={r['vertices']}" for r in p.rows if not 0 < r["vertices"] < BUDGET],
            f"most {max(r['vertices'] for r in p.rows)}")
    verdict("each one moves", [f"{r['id']} ({r['moved']:.2f})" for r in p.rows if r["moved"] < MOVES])
    alike = [f"{a}~{b} ({differs(prints[a], prints[b]):.1f})" for i, a in enumerate(ids) for b in ids[i + 1:] if differs(prints[a], prints[b]) < ALIKE]
    verdict("no two look alike", alike)
    game = {r["id"]: (r["stat"], r["need"]) for r in p.rows}
    for name, server in server_lists().items():
        verdict(f"{name} has the same backgrounds", sorted(i for i in game.keys() | server.keys() if game.get(i) != server.get(i)))
    verdict("the launcher has a picture of each", [i for i in ids if not (LAUNCHER / f"assets/banners/{i}.webp").exists()])
    sheet(p, ids, None, out / "sheet.png")
    text = "\n".join(results)
    (out / "result.txt").write_text(text + "\n", encoding="utf-8")
    print(text)
    print(f"sheet: {out / 'sheet.png'}")
    return not any(r.startswith("FAIL") for r in results)


def goal(p: Previews, out: Path) -> None:
    """The scorer card: first, second, third, fourth goal; no career line yet; a long name; level tiers; glowing name tags; then its first second."""
    s, name = 1.5, "vCanuckle"
    states = [("shark_week", 2, 1, 23, name, "-", 1), ("koi_pond", 2, 2, 47, name, "4FC3F7", 1), ("dino_skate", 2, 3, 68, name, "FF5252", 1),
              ("neon", 2, 4, 100, name, "B388FF", 1), ("classic", 2, 1, -1, name, "-", 0), ("pixel_quest", 2, 1, 85, "WWWWWWWWWWWWWWW", "FFD54F", 1),
              ("goal_light", 2, 2, 5, "Li", "101010", 1), ("great_wave", 2, 3, 35, "xX Sniper 99 Xx", "69F0AE", 1)]
    # Glowing name tags: the ranks' (All-Star, Hall of Fame), bright, pale, near-black and clashing ones, over bright and busy art.
    states += [("shark_week", 2, 1, 61, name, "6330B5,6330B5", 1), ("classic", 2, 2, 90, name, "A67C24,A67C24", 1),
               ("frutiger_metro", 2, 1, 30, "xX Sniper 99 Xx", "FF2D55,FF2D55", 1), ("comic_pow", 2, 3, 55, "WWWWWWWWWWWWWWW", "00E5FF,00E5FF", 1),
               ("goal_light", 2, 1, 12, name, "FF0000,FF0000", 1), ("cherry_blossom", 2, 1, 40, name, "FFFFFF,FFFFFF", 1),
               ("koi_pond", 2, 1, 77, name, "101010,39FF14", 1), ("pixel_quest", 2, 2, 100, "xX Sniper 99 Xx", "2B2F36,1A1A60", 1)]
    states += [("maple_stack", at, 3, 52, name, "-", 1) for at in (0.08, 0.2, 0.35, 0.6, 0.9, 1.4)]
    w, h = int(530 * s), int(150 * s)
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        shots = list(pool.map(lambda a: Image.frombytes("RGB", (w, h), p.run("goal", a[0], s, *a[1:])), states))
    im = Image.new("RGB", (w * 2, h * ((len(shots) + 1) // 2)))
    for i, shot in enumerate(shots):
        im.paste(shot, (i % 2 * w, i // 2 * h))
    im.save(out / "goal.png")
    print(out / "goal.png")


def launcher(p: Previews) -> None:
    folder = LAUNCHER / "assets/banners"
    folder.mkdir(parents=True, exist_ok=True)
    ids = [r["id"] for r in p.rows]

    def one(bg: str):
        im = p.draw(bg, "bare", 640, 160, BEST.get(bg, STILL_AT))
        im.save(folder / f"{bg}.webp", quality=84, method=6)

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(one, ids))
    for old in folder.glob("*.webp"):
        if old.stem not in ids:
            old.unlink()
    table = {r["id"]: {"name": r["name"], "challenge": r["challenge"]} for r in p.rows}
    lines = ",\n".join(f"  {json.dumps(k)}: {json.dumps(v)}" for k, v in table.items())
    (LAUNCHER / "banners.js").write_text("// Generated by tools/content/card_previews/card_previews.py launcher (kBackgrounds): do not edit.\n"
                                         f"window.RS_BANNERS = {{\n{lines}\n}};\n", encoding="utf-8", newline="\n")
    size = sum(f.stat().st_size for f in folder.glob("*.webp"))
    print(f"{len(ids)} pictures, {size // 1024} KB, in {folder}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["check", "launcher", "sheet", "goal", "badges"])
    ap.add_argument("--out", type=Path, default=REPO / "out/card-previews")
    ap.add_argument("--only", default="")
    ap.add_argument("--at", type=float)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    p = Previews(a.out)
    if a.what == "sheet":
        sheet(p, [i for i in a.only.split(",") if i] or [r["id"] for r in p.rows], a.at, a.out / "sheet.png")
        print(a.out / "sheet.png")
        return
    if a.what == "badges":
        Image.frombytes("RGB", (1680, 800), p.run("badges", 1680, 800, a.at or 0.4)).save(a.out / "badges.png")
        return print(a.out / "badges.png")
    if a.what == "goal":
        return goal(p, a.out)
    if a.what == "launcher":
        launcher(p)
    sys.exit(0 if check(p, a.out) else 1)


if __name__ == "__main__":
    main()
