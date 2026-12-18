"""Writes shared/renderer/core/piracy_screen_jpg.inc from shared/assets/card-backgrounds/piracy_screen.jpg (the
secret Piracy Screen card background's picture; online/client/ui/nhl_card_pictures.cpp decodes it).
Run from the repo root after changing the picture: py -I tools/embed_card_picture.py"""
import pathlib

root = pathlib.Path(__file__).resolve().parent.parent
data = (root / "shared/assets/card-backgrounds/piracy_screen.jpg").read_bytes()
lines = ["// Generated from shared/assets/card-backgrounds/piracy_screen.jpg (a frame of the anti-piracy screen",
         "// clip, 960x540): py -I tools/embed_card_picture.py. Included by online/client/ui/nhl_card_pictures.cpp.",
         "static const unsigned char kPiracyScreenJpg[] = {"]
lines += ["    " + ",".join(str(b) for b in data[i:i + 24]) + "," for i in range(0, len(data), 24)]
lines.append("};")
(root / "shared/renderer/core/piracy_screen_jpg.inc").write_text("\n".join(lines) + "\n", newline="\n")
