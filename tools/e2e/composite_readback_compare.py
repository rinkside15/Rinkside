"""Check equipment composite readbacks for a pixel-parity pattern.

The SDK writes each composite readback to NHL_VK_READBACK_DUMP_DIR as
rbNNNN_<address>_f<format>_p<pitch>_h<height>.bin (tiled guest bytes, see
tools/sdk/rexglue-vk-resolution-scale-1-5x.patch). This script detiles them and, per
composite, measures for each class of guest pixel (X even/odd x Y even/odd) how
far a pixel is from the mean of its 4 neighbours. In a correct image the four
classes are alike. The 1.5x readback bug (dark dot grid on goalie pads, gloves,
sticks) filled one class, odd X / even Y, from a never-written row, so that
class stands far above the others.

No reference run is needed; give a 720p dump folder too as a control.
Framebuffer-sized resolves (1280x720) that land in the dump window are skipped.

Usage:
  py tools/e2e/composite_readback_compare.py <out_dir> <label> <dump_dir>...
Writes <out_dir>/summary_<label>.txt (last line "result: PASS" or "result: FAIL ...")
and <out_dir>/<label>_NN.png (the largest composites of the last dump folder,
2x zoom). Exit code 0 on PASS.
"""

import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

NAME = re.compile(r"rb(\d+)_([0-9A-F]{8})_f(\d+)_p(\d+)_h(\d+)\.bin$")
MAX_RATIO = 1.5   # the worst class may be this many times the best one
MIN_DETAIL = 1.0  # composites smoother than this (mean residual) say nothing
CLASSES = ("x even,y even", "x odd,y even", "x even,y odd", "x odd,y odd")


def align(v, a):
    return (v + a - 1) // a * a


def tiled_offsets(width, height, pitch, bpp_log2):
    """Byte offsets of every (x, y) in Xenos 2D tiling (texture_address.xesli)."""
    y, x = np.mgrid[0:height, 0:width].astype(np.int64)
    macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (bpp_log2 + 7)
    micro = ((x & 7) + ((y & 0xE) << 2)) << bpp_log2
    off = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4)
    return (((off & ~0x1FF) << 3) + ((y & 16) << 7) + ((off & 0x1C0) << 2)
            + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (off & 0x3F))


def load(path):
    m = NAME.search(path.name)
    fmt, pitch, height = int(m.group(3)), int(m.group(4)), int(m.group(5))
    if (pitch, height) == (1280, 720):
        return None
    data = np.frombuffer(path.read_bytes(), dtype=np.uint8)
    pitch_a, height_a = align(pitch, 32), align(height, 32)
    bpp = len(data) // (pitch_a * height_a) if pitch_a and height_a else 0
    if bpp not in (1, 2, 4, 8):
        return None
    idx = tiled_offsets(pitch, height, pitch_a, bpp.bit_length() - 1)[..., None] + np.arange(bpp)
    if idx.max() >= len(data):
        return None
    return {"name": path.name, "fmt": fmt, "w": pitch, "h": height, "px": data[idx]}


def residuals(px):
    """Mean |pixel - mean of 4 neighbours| per parity class (all channels)."""
    p = px.astype(np.float32)
    n = (p[:-2, 1:-1] + p[2:, 1:-1] + p[1:-1, :-2] + p[1:-1, 2:]) / 4
    r = np.abs(p[1:-1, 1:-1] - n).mean(axis=2)
    # r[i, j] is pixel (x = j + 1, y = i + 1).
    return [r[(cy + 1) % 2::2, (cx + 1) % 2::2].mean() for cy, cx in ((0, 0), (0, 1), (1, 0), (1, 1))]


def picture(c):
    px = c["px"]
    if px.shape[2] == 4:   # A8R8G8B8, big-endian in guest memory: A R G B
        return Image.fromarray(np.ascontiguousarray(px[..., [1, 2, 3]]), "RGB")
    return Image.fromarray(np.ascontiguousarray(px[..., 0]), "L")


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    out, label, dirs = Path(sys.argv[1]), sys.argv[2], sys.argv[3:]
    out.mkdir(parents=True, exist_ok=True)
    lines, failures, checked = [], [], 0
    comps = []
    for d in dirs:
        files = sorted(Path(d).glob("rb*.bin"), key=lambda p: int(NAME.search(p.name).group(1)))
        comps = [c for c in (load(p) for p in files) if c is not None]
        total = np.zeros(4)
        n = 0
        for c in comps:
            res = residuals(c["px"])
            if max(res) < MIN_DETAIL:
                continue
            checked += 1
            n += 1
            total += res
            ratio = max(res) / max(min(res), 1e-3)
            ok = ratio <= MAX_RATIO
            if not ok:
                failures.append(f"{d}: {c['name']}")
            lines.append(f"{Path(d).name}/{c['name']} {c['w']}x{c['h']}: "
                         + " ".join(f"({k}) {v:.2f}" for k, v in zip(CLASSES, res))
                         + f" worst/best {ratio:.2f} {'ok' if ok else 'BAD'}")
        if n:
            avg = total / n
            lines.append(f"== {d}: {n} composites checked; mean residual "
                         + " ".join(f"({k}) {v:.2f}" for k, v in zip(CLASSES, avg)))
        else:
            lines.append(f"== {d}: no composites with detail")
    for i, c in enumerate(sorted(comps, key=lambda c: -c["w"] * c["h"])[:4]):
        pic = picture(c)
        pic.resize((pic.width * 2, pic.height * 2), Image.NEAREST).save(out / f"{label}_{i:02d}.png")
    if not checked:
        lines.append("result: FAIL no composites to check (NHL_VK_READBACK_DUMP_DIR unset, or no match loaded)")
    elif failures:
        lines.append(f"result: FAIL {len(failures)} of {checked} composites have a pixel class standing out")
    else:
        lines.append("result: PASS")
    (out / f"summary_{label}.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(l for l in lines if not l.endswith(" ok")))
    return 0 if lines[-1] == "result: PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
