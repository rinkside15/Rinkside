"""Compare host/guest netplay frame captures (NHL_NETPLAY_SHOT_EVERY).

    python tools/archive/netplay_shot_diff.py out/netplay-local [--sheet out.png]

Prints, per captured frame, the mean absolute pixel difference between the two
peers' images (0 = identical) and writes optional side-by-side contact sheets
(host left, guest right) for frames that differ, to eyeball the divergence.
"""
import argparse
import pathlib
import re

import numpy as np
from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=pathlib.Path)
    ap.add_argument("--sheet", type=pathlib.Path, help="write side-by-side PNG per frame here (dir)")
    ap.add_argument("--threshold", type=float, default=1.0)
    args = ap.parse_args()
    for hp in sorted((args.root / "host").glob("netplay_shot_*_host.png")):
        frame = int(re.search(r"_(\d+)_host", hp.name).group(1))
        gp = args.root / "guest" / f"netplay_shot_{frame:06d}_guest.png"
        if not gp.exists():
            continue
        a = np.asarray(Image.open(hp).convert("RGB"), dtype=np.int16)
        b = np.asarray(Image.open(gp).convert("RGB"), dtype=np.int16)
        if a.shape != b.shape:
            print(f"frame {frame:6d}: size mismatch {a.shape} vs {b.shape}")
            continue
        diff = np.abs(a - b).mean()
        print(f"frame {frame:6d}: mean |diff| = {diff:6.2f}{'   <-- differs' if diff > args.threshold else ''}")
        if args.sheet and diff > args.threshold:
            args.sheet.mkdir(parents=True, exist_ok=True)
            h, w = a.shape[:2]
            sheet = Image.new("RGB", (w * 2, h))
            sheet.paste(Image.open(hp).convert("RGB"), (0, 0))
            sheet.paste(Image.open(gp).convert("RGB"), (w, 0))
            sheet.resize((w, h // 2)).save(args.sheet / f"pair_{frame:06d}.png")


if __name__ == "__main__":
    main()
