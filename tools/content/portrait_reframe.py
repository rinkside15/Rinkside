"""Menu photos (fe/ion/artassets/playerheads and playerheadssmall) that sit wrong in their picture, drawn again.

Puck Peak's drawing (legacy_roster.art.images) cuts the backdrop away by colour. Where that fails it guesses the
head's place and size, so a player's face filled his Hockey Ultimate Team card in a pale oval; and a photo that ends
at the neck left the head floating over the card's bottom edge. This tool measures every photo of the roster's
players, takes the odd ones' source photo again (or, without one, the picture the game has), cuts the player out with
a person segmentation model and puts his head where the game's own portraits have it, standing on the bottom edge.

    python tools/content/portrait_reframe.py --game <game> --puckpeak <repo> --model u2net_human_seg.onnx
        --photos <folder: the downloaded photos are kept there> --out <folder: gets fe/ion/artassets/...> [--sheet s.png]

The game folder is only read. Needs numpy, Pillow and onnxruntime; the model is rembg's u2net_human_seg.onnx
(github.com/danielgatis/rembg, release v0.0.0). `--check` only measures (exit code 1 when any photo is odd).
"""
import argparse
import collections
import concurrent.futures as cf
import gzip
import io
import json
import pathlib
import sys
import urllib.request

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
import art_x360  # noqa: E402

ART = pathlib.Path("fe/ion/artassets")
KINDS = ("playerheads", "playerheadssmall")
# canvas size -> top of the hair, middle of the head, head width, last row (medians of the game's own portraits,
# legacy_roster.art.images.PORTRAIT_SPOTS), rows the shoulders fade out over
SPOTS = {(512, 512): (26, 235, 144, 247, 26), (512, 256): (16, 233, 145, 242, 26), (256, 128): (13, 101, 74, 127, 0)}
MAX_GROWTH = 1.4  # a photo that ends at the neck is drawn at most this much bigger, then moved down


def measure(img):
    """{row and column shares} of a small picture: where its opaque part starts and ends, the width it fills at
    30 % of its height (the head) and the share of it that is opaque."""
    a = np.asarray(img.convert("RGBA"))[..., 3] > 100
    rows, h = np.where(a.any(1))[0], a.shape[0]
    if not len(rows):
        return None
    return {"top": rows[0] / h, "bottom": rows[-1] / h, "head": a[int(h * .3)].mean(), "area": a.mean()}


def odd(m):
    """Why a measured picture sits wrong, or None. The game's own 9,229: bottom at least 0.977, head 0.18-0.36
    (99 % 0.21-0.32), area at most 0.334."""
    if m is None:
        return "empty"
    if m["bottom"] < .97:
        return "floating"
    if m["head"] > .33 or m["area"] > .34:
        return "too big"
    return "too small" if m["head"] < .2 else None


def find(game, kind, aid):
    for tree in ("_mods", "_compiled"):
        for f in (game / tree / ART / kind).glob(f"*/p{aid}.big"):
            return f
    return None


def _measure_file(job):
    aid, path = job
    return aid, odd(measure(art_x360.pixels(pathlib.Path(path).read_bytes())))


class Cutter:
    """The player's alpha mask in a studio photo (u2net_human_seg: 320 x 320 in, a saliency map out)."""

    def __init__(self, model, always=False):
        import onnxruntime
        opts = onnxruntime.SessionOptions()
        opts.intra_op_num_threads = 1
        self.always = always  # cut even a picture that is a cut-out already
        self.net = onnxruntime.InferenceSession(str(model), opts, providers=["CPUExecutionProvider"])

    def __call__(self, img):
        x = np.asarray(img.convert("RGB").resize((320, 320), Image.LANCZOS), np.float32)
        x = (x / max(x.max(), 1) - (.485, .456, .406)) / (.229, .224, .225)
        y = self.net.run(None, {self.net.get_inputs()[0].name: x.transpose(2, 0, 1)[None].astype(np.float32)})[0][0, 0]
        y = (y - y.min()) / max(y.max() - y.min(), 1e-6)
        mask = Image.fromarray((y * 255).astype(np.uint8)).resize(img.size, Image.LANCZOS)
        return mask.filter(ImageFilter.GaussianBlur(.6)).point(lambda v: max(0, min(255, (v - 96) * 2)))


def plain_backdrop(img):
    """The alpha mask of a face photographed close up on a plain light backdrop, or None for any other photo: the
    person model misses a face without shoulders. The backdrop is what joins the top and upper sides in its colour."""
    rgb = np.asarray(img.convert("RGB"), np.int16)
    h, w = rgb.shape[:2]
    edge = np.concatenate([rgb[1], rgb[:h // 3, 1], rgb[:h // 3, -2]])
    colour = np.median(edge, 0)
    if colour.min() < 225:
        return None
    far = np.abs(rgb - colour).max(2)
    ring = Image.new("L", (w + 2, h + 2), 255)
    ring.paste(Image.fromarray(np.where(far < 22, 255, 0).astype(np.uint8)), (1, 1))
    ImageDraw.Draw(ring).line((0, h + 1, w + 1, h + 1), fill=0)  # not in from below: a white collar
    ImageDraw.floodfill(ring, (0, 0), 128)
    player = np.asarray(ring)[1:-1, 1:-1] != 128
    if not player[int(h * .5)].mean() > .5 or player.mean() > .9 or player[h // 8:].any(1).mean() < 1:
        return None
    mask = Image.fromarray((player * 255).astype(np.uint8)).filter(ImageFilter.MedianFilter(3))
    return mask.filter(ImageFilter.MinFilter(3)).filter(ImageFilter.GaussianBlur(.8))


def cut_out(img, cutter):
    """The photo with everything but the player transparent; a cut-out photo stays as it is."""
    img = img.convert("RGBA")
    a = np.asarray(img)[..., 3]
    # a picture of the game's own (no source photo) may carry the pale oval: it is on black, so cut on its colours
    clear = (a < 16).mean()
    if clear > .15 and not cutter.always:
        return img
    flat = Image.new("RGBA", img.size, (255, 255, 255, 255))
    flat.alpha_composite(img)
    plain = plain_backdrop(flat)
    if plain is None:  # room above and beside him: the model wants a person, not a face from edge to edge
        x, y = int(img.width * .35), int(img.height * .35)
        room = Image.new("RGB", (img.width + 2 * x, img.height + y), flat.convert("RGB").getpixel((2, 2)))
        room.paste(flat, (x, y), flat)
        plain = cutter(room).crop((x, y, x + img.width, y + img.height))
    mask = np.minimum(np.asarray(plain), a)
    out = img.copy()
    out.putalpha(Image.fromarray(mask.astype(np.uint8)))
    return out


def head(img):
    """(top of the hair, middle, head width, last row) of a cut-out, as legacy_roster.art.images.head: the widest
    row before the jaw."""
    a = np.asarray(img)[..., 3] > 128
    n, w = a.sum(1), a.shape[1]
    rows = np.where(n > max(3, w // 50))[0]
    if not len(rows):
        return None
    top, widest, centre, y = int(rows[0]), 0, 0, int(rows[0])
    while y < len(n) and (widest == 0 or y < top + .8 * widest):
        if n[y] > widest:
            widest, centre = int(n[y]), float(np.where(a[y])[0].mean())
        y += 1
    return (top, centre, widest, int(rows[-1])) if widest > w // 20 else None


def draw(cut, size):
    """The cut-out at the game's place in a picture of `size`, standing on its last row."""
    top, cx, width, last, fade = SPOTS[size]
    found = head(cut)
    if found is None:
        raise ValueError("no head found")
    s_top, s_cx, s_width, s_last = found
    scale = width / s_width
    tall = (s_last - s_top) * scale
    scale *= min(MAX_GROWTH, max(1, (last - top + 1) / max(tall, 1)))
    dy = top - s_top * scale
    dy += max(0, last + 1 - (s_last * scale + dy))
    scaled = cut.resize((max(1, round(cut.width * scale)), max(1, round(cut.height * scale))), Image.LANCZOS)
    layer = Image.new("RGBA", size, (0, 0, 0, 0))
    layer.paste(scaled, (round(cx - s_cx * scale), round(dy)))
    out = np.asarray(layer).copy()
    ramp = np.ones(size[1])
    ramp[last + 1:] = 0
    if fade:
        ramp[last + 1 - fade:last + 1] = np.arange(fade, 0, -1) / (fade + 1)
    out[..., 3] = (out[..., 3] * ramp[:, None]).astype(np.uint8)
    return Image.fromarray(out, "RGBA")


def players(game, puckpeak):
    """{portrait number: (first, last, (month, day))} of the roster's players with a photo."""
    from legacy_roster import tdb
    from legacy_roster.art import portraits
    import hut_cards
    import roster_default
    path = game / "_mods" / "db" / "nhlng.db"
    bio = roster_default.parse_db(tdb, path.read_bytes()).tables["cPbu"]
    out = {}
    for i in range(bio.cur_rec):
        # not the PWHL's (tools/content/pwhl_merge.py): hair tied up measures as a small head
        if bio.get(i, "hasportrait") and bio.get(i, "game_id") < hut_cards.FIRST_PWHL_PLAYER:
            birth = portraits.birth_of(bio, i)
            out[bio.get(i, "artid")] = (bio.get(i, "firstname"), bio.get(i, "lastname"), tuple(birth[1:3]))
    return out


def sources(people, puckpeak):
    """{portrait number: photo link} from Puck Peak's data pack: the same name and birthday only."""
    import roster_gear
    import roster_sysdata
    pack = json.loads(gzip.decompress((puckpeak / "legacy_roster" / "data" / "datapack.json.gz").read_bytes()))
    by = collections.defaultdict(list)
    for first, last, birth, link in roster_sysdata.photo_links(pack):
        by[last, birth].append((first, link))
    out = {}
    for aid, (first, last, birth) in people.items():
        named = [link for f, link in by[roster_gear.plain(last), birth]
                 if roster_sysdata.same_first(roster_gear.plain(first), f)]
        if named:
            out[aid] = named[0]
    return out


def download(links, folder):
    folder.mkdir(parents=True, exist_ok=True)

    def one(item):
        aid, link = item
        f = folder / str(aid)
        if not f.exists():
            try:
                req = urllib.request.Request(link, headers={"User-Agent": "Mozilla/5.0"})
                f.write_bytes(urllib.request.urlopen(req, timeout=15).read(8 << 20))
            except OSError as e:
                print(f"p{aid}: no photo ({e})")
    with cf.ThreadPoolExecutor(8) as ex:
        list(ex.map(one, links.items()))


W = {}  # a worker process's own model and folders


def _worker(model, game, photos, out):
    W.update(game=game, photos=photos, out=out, cut=Cutter(model), redraw=Cutter(model, always=True))


def _redraw(aid):
    """(portrait number, the picture as it was, the new one or None), the new art files written."""
    game, photos, out = W["game"], W["photos"], W["out"]
    before = art_x360.pixels(find(game, KINDS[1], aid).read_bytes())
    tries = []
    if (photos / str(aid)).is_file():
        tries.append((lambda: Image.open(io.BytesIO((photos / str(aid)).read_bytes())), W["cut"]))
    tries.append((lambda: art_x360.pixels(find(game, KINDS[0], aid).read_bytes()), W["redraw"]))
    for load, cut in tries:
        try:
            player = cut_out(load(), cut)
            after = draw(player, before.size)
        except (OSError, ValueError, TypeError) as e:
            print(f"p{aid}: {e}", flush=True)
            continue
        m = measure(after)
        if odd(m) in (None, "too small") or m and m["bottom"] >= .97 and m["head"] < .4:  # big hair is no fault
            break
    else:
        return aid, before, None
    for kind in KINDS:
        template = find(game, kind, aid)
        art = template.read_bytes()
        rel = out / ART / kind / template.parent.name / template.name
        rel.parent.mkdir(parents=True, exist_ok=True)
        rel.write_bytes(art_x360.art_file(art, draw(player, art_x360.template_size(art))))
    return aid, before, after


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, type=pathlib.Path)
    ap.add_argument("--puckpeak", required=True, type=pathlib.Path)
    ap.add_argument("--model", type=pathlib.Path)
    ap.add_argument("--photos", type=pathlib.Path)
    ap.add_argument("--out", type=pathlib.Path)
    ap.add_argument("--sheet", type=pathlib.Path, help="a before/after picture of every photo drawn")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    sys.path.insert(0, str(args.puckpeak))
    people = players(args.game, args.puckpeak)
    jobs = [(aid, str(f)) for aid in sorted(people) if (f := find(args.game, KINDS[1], aid))]
    with cf.ProcessPoolExecutor(6) as ex:
        why = {aid: w for aid, w in ex.map(_measure_file, jobs, chunksize=64) if w}
    print(f"{len(jobs)} photos of {len(people)} players: {dict(collections.Counter(why.values()))} odd")
    if args.check:
        return int(bool(why))
    links = sources({aid: people[aid] for aid in why}, args.puckpeak)
    download(links, args.photos)
    left, pairs = [], []
    with cf.ProcessPoolExecutor(6, initializer=_worker, initargs=(args.model, args.game, args.photos, args.out)) as ex:
        for aid, before, after in ex.map(_redraw, sorted(why), chunksize=4):
            if after is None:
                left.append(aid)
            else:
                pairs.append((aid, before, after))
    done = len(pairs)
    print(f"{done} photos drawn again -> {args.out}; {len(left)} left as they were: {left}")
    if args.sheet and pairs:
        sheet = Image.new("RGB", (8 * 210, (len(pairs) + 7) // 8 * 75), (60, 70, 90))
        d = ImageDraw.Draw(sheet)
        for n, (aid, a, b) in enumerate(pairs):
            x, y = n % 8 * 210, n // 8 * 75
            for k, im in enumerate((a, b)):
                im = im.crop((36, 0, 166, 128)).resize((66, 65))
                sheet.paste(im, (x + 36 + k * 70, y + 5), im)
            d.text((x + 2, y + 30), str(aid), fill="white")
        sheet.save(args.sheet)
    return 0


if __name__ == "__main__":
    sys.exit(main())
