"""contact.py <folder> <sheet.png> <id ...>: the drafts, two across, each with its name."""
import sys
from pathlib import Path

from PIL import Image, ImageDraw

folder, sheet, ids = Path(sys.argv[1]), sys.argv[2], sys.argv[3:]
W, H = 760, 214
out = Image.new("RGB", (2 * W, (len(ids) + 1) // 2 * H), "#181B22")
for i, card in enumerate(ids):
    x, y = i % 2 * W + 6, i // 2 * H + 4
    out.paste(Image.open(folder / f"{card}_all.png").convert("RGB").resize((W - 12, 187), Image.LANCZOS), (x, y))
    ImageDraw.Draw(out).text((x, y + 191), card, fill="white")
out.save(sheet)
print(sheet)
