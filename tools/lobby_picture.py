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
    # The room list (EASHL > Lobby). Drop-In Game and Play > Online Team Play are gone from the
    # menus: their games are made and joined here, which the first line says.
    "l.png": (30, (
        ("", None, "Drop-In and Online Team Play games are now played here, in the Lobby."),
        ("A", GREEN, "Join the Team Play Lobby to meet players and join their game sessions."),
        ("Y", YELLOW, "Or create your own room: open to everyone, or locked with a password."),
        ("X", BLUE, "In a room, create a game session. Y lists the sessions you can join."),
        ("RS", GREY, "In your game session, invite your friends."),
    )),
    # A room's screen: a smaller picture, so fewer and bigger lines.
    "r.png": (56, (
        ("X", BLUE, "Create a game session"),
        ("Y", YELLOW, "See this room's sessions, join one"),
        ("A", GREEN, "On a player: join or invite them"),
    )),
}


def draw(name, size, lines):
    """Lines of `size` px text, each after its button (a line with none, the first, is a bold
    heading), as a block in the middle across and in the picture's top 80% (the room list's band ends in a
    divider just under the picture)."""
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    text = ImageFont.truetype(str(WEB / "fonts" / "Archivo-Medium.ttf"), size)
    heading = ImageFont.truetype(str(WEB / "fonts" / "Archivo-Bold.ttf"), size)
    button = ImageFont.truetype(str(WEB / "fonts" / "Archivo-ExtraBold.ttf"), int(size * 0.7))
    step, r = int(size * 1.6), int(size * 0.6)
    top = (int(H * 0.8) - step * len(lines)) // 2 + int(H * 0.02)
    # The block in the middle across, too.
    indent = 2 * r + 30
    width = max(d.textlength(line, font=heading if not label else text) + (0 if not label else indent)
                for label, _, line in lines)
    margin = int((W - width) // 2)
    left = margin + indent
    for i, (label, color, line) in enumerate(lines):
        cy = top + step * i + step // 2
        if not label:
            d.text((margin, cy), line, font=heading, fill=(120, 200, 255, 255), anchor="lm")
            continue
        cx, wide = margin + r, int(r * 0.35) if len(label) > 1 else 0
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
