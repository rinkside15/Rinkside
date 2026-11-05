"""The EASHL > Lobby pictures: how the lobby works, drawn where the game shows a lobby view's and
a room's picture. The Blaze server names them (RoomsComponent.PictureUrl: the view's
OSDK.image0 is l.png, each room's r.png) and the match server serves them from
tools/matchserver/web/. The room list's band is 920 x 200 (tools/ui_patch.py widens it) and a
room screen's picture has about the same shape, so both are drawn at 1472 x 320, see-through
around the text. Run it again after changing the text: python tools/lobby_picture.py"""
import pathlib
from PIL import Image, ImageDraw, ImageFont

WEB = pathlib.Path(__file__).resolve().parent / "matchserver" / "web"
W, H = 1472, 320
GREEN, YELLOW, BLUE, GREY = (110, 190, 60), (235, 190, 40), (60, 130, 220), (200, 200, 200)
PICTURES = {
    # The room list (EASHL > Lobby).
    "l.png": (40, (
        ("A", GREEN, "Join a room to see its players and game sessions."),
        ("", None, "In a room, X creates a game session (Public or Invite Only)."),
        ("Y", YELLOW, "Create a room, with a password if you want it private."),
        ("RS", GREY, "In your game session: invite friends."),
    )),
    # A room's screen: a smaller picture, so fewer and bigger lines.
    "r.png": (56, (
        ("X", BLUE, "Create a game session"),
        ("Y", YELLOW, "See this room's sessions, join one"),
        ("A", GREEN, "On a player: join or invite them"),
    )),
}


def draw(name, size, lines):
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    text = ImageFont.truetype(str(WEB / "fonts" / "Archivo-Medium.ttf"), size)
    button = ImageFont.truetype(str(WEB / "fonts" / "Archivo-ExtraBold.ttf"), int(size * 0.75))
    # The room list's band ends in a divider just under the picture: the lines keep to its top 80%.
    top, step = int(H * 0.04), int(H * 0.8) // len(lines)
    r = int(size * 0.65)
    left = 2 * r + 110
    for i, (label, color, line) in enumerate(lines):
        cy = top + step * i + step // 2
        if label:
            cx, wide = left - r - 30, 8 if len(label) > 1 else 0
            d.ellipse([cx - r - wide, cy - r, cx + r + wide, cy + r], fill=color + (255,))
            d.text((cx, cy), label, font=button, fill=(20, 20, 20, 255), anchor="mm")
        d.text((left, cy), line, font=text, fill=(235, 240, 245, 255), anchor="lm")
    out = WEB / name
    im.save(out, optimize=True)
    print(out, out.stat().st_size, "bytes")


def main():
    for name, (size, lines) in PICTURES.items():
        draw(name, size, lines)


if __name__ == "__main__":
    main()
