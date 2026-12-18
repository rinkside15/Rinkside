"""Utah, Seattle and Vegas in the 3D game (jerseys, pants, socks, helmet decals,
the jerseys' menu pictures, centre ice) on the Xbox 360, made by Puck Peak's
art/looks.py: Utah plays in Arizona's slot, Seattle and Vegas in the All-Star
slots, so their files show the Coyotes and the All-Star teams.

Puck Peak reads the PS3 game's files; here its Maker gets the Xbox files: the
3D textures through tools/content/rx2.py (rpsgl.Rpsgl swapped for rx2.Rx2, `.rpsgl`
paths read as `.rx2`) and the menu pictures through tools/content/art_x360.py. The
files go into <game>/_mods like the other art (roster_pack / art_pack ship them).

    write(game, roster_data, builder)    after a Puck Peak build (roster_default.py --photos)
"""
import pathlib

import art_x360
import rx2

TEAMS = tuple(range(32))   # every NHL team: this season's jerseys from the look pack; Utah (Arizona's slot), Seattle and Vegas (the All-Star slots) made from their colours without it


class GameFiles:
    """The player's own game files the way Puck Peak's art code reads a disc."""

    def __init__(self, game):
        self.compiled = pathlib.Path(game) / "_compiled"

    @staticmethod
    def xbox_path(inner):
        return inner[:-len(".rpsgl")] + ".rx2" if inner.endswith(".rpsgl") else inner

    def _read(self, inner):
        p = self.compiled / self.xbox_path(inner)
        return p.read_bytes() if p.is_file() else None

    def render(self, inner):
        return self._read(inner)

    def find(self, inner):
        return self._read(inner)

    def has(self, inner):
        return (self.compiled / self.xbox_path(inner)).is_file()


def _preview_picture(art_file):
    return art_x360.pixels(art_file)


def write(game, roster_data, builder, say=print):
    """Make the looks of TEAMS into <game>/_mods. Returns the number of files written."""
    from legacy_roster import datasource
    from legacy_roster.art import install, looks, rpsgl
    from legacy_roster.art.lookpack import LookPack
    from legacy_roster.art.photopack import PhotoPack, PictureCache
    from legacy_roster.roster import Roster
    rpsgl.Rpsgl = rx2.Rx2
    rpsgl.RpsglError = rx2.Rx2Error
    install.art_file, install._template_size, install._saturation = (
        art_x360.art_file, art_x360.template_size, art_x360.saturation)
    looks.preview_picture = _preview_picture
    game = pathlib.Path(game)
    data = datasource.load_pack(offline=True)
    R = Roster(roster_data)
    links = looks.club_logos(R, data.get("leagues"))
    links.update(builder.logos)
    nhl_logos = getattr(builder.data, "nhl_logos", None) or data.get("nhl_logos") or {}
    look_pack = LookPack.open()
    made = [m for m in looks.looks_from(R, {}, links, nhl_logos, PhotoPack.open(), PictureCache(),
                                        look_pack=look_pack) if m.art in TEAMS]
    maker = looks.Maker(GameFiles(game), look_pack)
    written = 0
    for look in made:
        say(f"jerseys and ice: team {look.art}")
        for inner, blob in sorted(maker.files(look).items()):
            target = game / "_mods" / GameFiles.xbox_path(inner)
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)  # a hard link here would write through into the game's own file
            target.write_bytes(blob)
            written += 1
    say(f"jerseys and ice: {written} files for {len(made)} teams")
    written += write_center_ice(game, say)
    return written


# Hand-made centre ice that replaces the look pack's (shared/assets/center-ice/centerlogo_<arena>_cm.rx2).
CENTER_ICE = pathlib.Path(__file__).resolve().parents[2] / "shared" / "assets" / "center-ice"


def write_center_ice(game, say=print):
    """Copy every centre ice in CENTER_ICE into <game>/_mods/rendering/icesurface, after the
    look pack's. Each must match the game's own file raster for raster (name, size, format,
    mips), or the game would read it wrong: a mismatch raises. Returns the files written."""
    game = pathlib.Path(game)
    written = 0
    for src in sorted(CENTER_ICE.glob("centerlogo_*_cm.rx2")):
        rel = f"rendering/icesurface/{src.name}"
        shipped = game / "_compiled" / rel
        if not shipped.is_file():
            raise rx2.Rx2Error(f"{src.name}: the game has no {rel}")
        raw = src.read_bytes()
        keys = ("width", "height", "format", "mips")
        mine = {n: tuple(r[k] for k in keys) for n, r in rx2.Rx2(raw).rasters.items()}
        theirs = {n: tuple(r[k] for k in keys) for n, r in rx2.Rx2(shipped.read_bytes()).rasters.items()}
        if mine != theirs:
            raise rx2.Rx2Error(f"{src.name}: rasters {mine} differ from the game's {theirs}")
        target = game / "_mods" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(raw)
        written += 1
        say(f"centre ice: {src.name}")
    return written
