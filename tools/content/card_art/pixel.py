"""pixel.py <folder>: Pixel Quest, drawn as a 2D game's screen: a grid of 128 x 32 pixels, one small palette, no blending.
Each is 8 x 8 in the packed 1024 x 256 picture: a whole JPEG block, and still whole at the half and quarter sizes the game uses."""
import random
import sys

from PIL import Image, ImageDraw

W, H, K = 128, 32, 8
PAL = {"k": "#1A1028", "w": "#FFF6E0", "s": "#C8D4F0", "S": "#7E8CC0", "d": "#4A4E86", "r": "#E83A48", "R": "#A01E44", "p": "#FF7A6A", "o": "#FF9A2E", "O": "#C85A1E", "y": "#FFD84A",
       "Y": "#FFF2A0", "g": "#58C84A", "G": "#1E7A4A", "l": "#A8EC5A", "b": "#8A4A2E", "B": "#54283A", "t": "#C87A3E", "v": "#5A2E86", "V": "#38206A", "m": "#8A3E9A", "n": "#C8508E", "u": "#3A7AF0", "U": "#2450B0",
       "f": "#F8B888", "e": "#E89A70"}
rgb = lambda c: tuple(int(PAL[c][i:i + 2], 16) for i in (1, 3, 5)) + (255,)


def layer():
    return Image.new("RGBA", (W, H), (0, 0, 0, 0))


def put(im, x, y, c):
    if 0 <= x < W and 0 <= y < H:
        im.putpixel((x, y), rgb(c))


def sprite(im, x, y, rows, flip=False):
    for j, row in enumerate(rows):
        for i, c in enumerate(row[::-1] if flip else row):
            if c not in ". ":
                put(im, x + i, y + j, c)


KNIGHT = """
......rrr............
.....rrrrr...........
....rrkkkkkk.........
....rkssssswk.........
...rrksssswws.........
...rkSssskkkk.........
...rkSsskkyky.........
...rkSsssskkkk......
....kSSssswskkk.....
.....kkkkkkkktbk....
...kkkyyyyyksskk....
..kuukssswwkssk.....
.kuuukSssswskk......
.kuyukSSsssk........
.kuuukyyyyyk........
.kuyukSSsssk........
..kuukSSkssk........
...kkkSSkssk........
....kddkkddk........
....kkkkkkkkk.......
""".strip("\n").split("\n")
KNIGHT_X, KNIGHT_Y = 42, 7

DRAGON = """
..........kk.kk.....................kkkk....
.........kYkkYk................kkkkkrrrk....
.........kYYkYk..............kkrrrrRRrk.....
.......kkkrrkrrkk..........kkrrpprRRrk......
.....kkrrrrrrrrrrk.......kkrpppprRRrk.......
...kkrrppprrrrrrrk......krppppprRRrk........
..krrrrrrrwkrrrrrk.....krppppprRRrk.........
.krkrrrrrrkkrrrrRk....krppppprRRrk...kk.....
.krrrrrrrrrrrrrRRk...krpppprrRRrrk..kyyk....
.kkkkkkrrrrrrrRRk...krpppprRRrppk...kyook...
..wkwkwkkrrrrRRkk...krpprrRRrppk....koOOk...
...kRRkwkrrrRRkyyk.krpprRRrrppk.....krkkk...
..kwkkkkrrrrRkkyyk.krprRRrpppk.....krrk.....
.krrrrrrrrrRk.krrkkkrrRRrkkkk......krRk.....
..kkkkkkkrrRkkkrrrrrrrRRrrk.......krrRk.....
.......kyyrrrrrrrrrrrrrrrrrkk.....krRk......
.......kyYyrrrpprrrrrrrrrrrrrkk..krrRk......
......kkoyYyrrrrrrrrRRRRrrrrrrrkkrrRk.......
.....krrkoyYyrrrrrrRrrrrRrrrrrrrrrRRk.......
....krrRkkoyYyrrrrRrrpprrRrrrrrrRRRk........
...kwkwkk.koyYyrrrRrpprrrRRRrrRRRkk.........
....k.k....koyyyrrRrrrrrRRRRRRRkk...........
............kkoyyrRRrrrRRkkkkkk.............
..............kkkkkRrrRRk...................
................krrkRrRk....................
...............kwkwkwkwkk...................
""".strip("\n").split("\n")
DRAGON_X, DRAGON_Y = 67, 1

COIN = [".kkk.", "kyYyk", "kYyok", "kyyok", "kyook", ".kkk."]
HEART = ["kk.kk", "krprk", "krrrk", ".krk.", "..k.."]
CHEST = ["..kkkkkkkk..", ".kttttttttk.", "kttttttttttk", "kbbbbyybbbbk", "kkkkkyykkkkk", "kttttyyttttk", "kbbbbbbbbbbk", "kkkkkkkkkkkk"]
BRICK = ["kkkkkkkk", "ktttottk", "ktbbbbtk", "kobbbbbk", "ktbbbbbk", "ktbbbbbk", "kbbbbbBk", "kkkkkkkk"]
PRIZE = ["kkkkkkkk", "kYyyyyyk", "kyyYYyok", "kyYwwYok", "kyYwwYok", "kyyYYyok", "kyoooook", "kkkkkkkk"]


def sky(im):
    """Bands of sunset, each melting into the next through a checkerboard."""
    bands = [("V", 0), ("v", 4), ("m", 9), ("n", 14), ("p", 18), ("o", 22), ("y", 26)]
    for y in range(H):
        i = max(k for k, (_, y0) in enumerate(bands) if y0 <= y)
        for x in range(W):
            c = bands[i][0]
            if i + 1 < len(bands):
                d = bands[i + 1][1] - y
                if d == 1 and (x + y) % 2 == 0 or d == 2 and x % 4 == (y % 2) * 2:
                    c = bands[i + 1][0]
            put(im, x, y, c)


def back():
    im = layer()
    d = ImageDraw.Draw(im)
    r = random.Random(4)
    sky(im)
    for _ in range(30):
        put(im, r.randrange(W), r.randrange(0, 10), r.choice("wsf"))
    cx, cy = 60, 14  # the sun, behind the fight
    for y in range(-15, 16):
        for x in range(-15, 16):
            q = x * x + y * y
            if q <= 210:
                if y > 1 and y % 4 == 0:
                    continue
                put(im, cx + x, cy + y, "Y" if q < 120 or y < -4 else "y")
    for x, y, n in [(8, 10, 12), (30, 1, 9), (112, 3, 14)]:  # clouds
        for row, (a, b) in enumerate([(n // 3, 2 * n // 3), (n // 6, n - n // 5), (0, n)]):
            d.line([(x + a, y + row), (x + b, y + row)], fill=rgb("f" if row < 2 else "n"))
    for base, col, lit, step, hh in [(26, "m", "n", 19, 12), (28, "v", "m", 14, 8)]:  # mountains, sunlit on the side of the sun
        for i, x0 in enumerate(range(-6, W + 10, step)):
            h = hh - (i * 5 + base) % 5
            for y in range(h):
                for x in range(-y, y + 1):
                    side = (x < 0) == (x0 > cx)
                    put(im, x0 + x, base - h + y, lit if side and (abs(x) > y - 2 - y % 2) else ("f" if y < 3 and hh > 10 else col))
    # the castle on its hill
    for x, y, w, h in [(107, 16, 18, 11), (105, 13, 6, 14), (121, 13, 6, 14), (113, 9, 7, 18)]:
        d.rectangle([x, y, x + w - 1, y + h], fill=rgb("V")), d.line([(x, y), (x, y + h)], fill=rgb("m"))
    for x, y in [(105, 13), (121, 13), (113, 9)]:
        w = 7 if x == 113 else 6
        for j in range(4):
            d.line([(x + j * w // 8, y - 1 - j), (x + w - 1 - j * w // 8, y - 1 - j)], fill=rgb("R" if j % 2 else "r"))
    for x, y in [(107, 16), (123, 16), (116, 12), (116, 17), (111, 20), (120, 20)]:
        put(im, x, y, "y"), put(im, x, y + 1, "o")
    d.rectangle([114, 22, 118, 27], fill=rgb("k"))
    for x0, h in [(4, 12), (13, 9), (102, 7)]:  # pines
        for y in range(h):
            q = (y % 4) + y // 4
            for x in range(-q, q + 1):
                put(im, x0 + x, 27 - h + y - 1, "G" if x > -q + 1 else "g")
    for x in range(W):  # the ground: grass over earth
        top = 27 if (x * 7 // 3) % 5 else 26
        for y in range(top, H):
            c = "l" if y == top else "g" if y < 28 + (x // 2 % 3 == 0) else "G" if y < 29 + (x // 3 % 2) else "b" if (x + 3 * y) % 11 else "t"
            put(im, x, y, "B" if y == H - 1 else c)
    for x in (18, 26, 34):
        sprite(im, x, 10, PRIZE if x == 26 else BRICK), sprite(im, x + 2, 3, COIN)
    sprite(im, 25, 19, CHEST)
    for x, c in [(20, "r"), (103, "r"), (122, "w")]:  # flowers
        put(im, x, 25, c), put(im, x - 1, 25, c), put(im, x + 1, 25, c), put(im, x, 24, c), put(im, x, 26, "G")
    for i in range(2):
        sprite(im, 2 + 6 * i, 2, HEART)
    return im


def hero():
    im = layer()
    sprite(im, DRAGON_X, DRAGON_Y, DRAGON)
    sprite(im, KNIGHT_X, KNIGHT_Y, KNIGHT)
    blade = [(56 + i, 15 - i) for i in range(10)]  # the sword, raised: dark all round, so it shows on the sun
    for x, y in blade:
        for dx in (-1, 0, 1, 2):
            for dy in (-1, 0, 1):
                put(im, x + dx, y + dy, "k")
    for x, y in blade:
        put(im, x, y, "w"), put(im, x + 1, y, "u" if (x + y) % 9 == 0 else "s")
    for x, y in ((54, 13), (55, 14), (56, 15), (57, 16), (58, 17)):
        put(im, x, y, "y"), put(im, x, y + 1, "O")
    return im


if __name__ == "__main__":
    whole = back()
    whole.alpha_composite(hero())
    for name, im in (("back", back()), ("hero", hero()), ("all", whole)):
        im.resize((W * K, H * K), Image.NEAREST).save(f"{sys.argv[1]}/pixel_quest_{name}.png")
