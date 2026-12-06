"""The game's 3D textures on the Xbox 360 (`rendering/...*.rx2`: jerseys, pants,
socks, the ice): a RenderWare 4 file (`\\x89RW4xb2`) of named rasters, each a
Xenos texture (tiled, byte-swapped, full mip chain). The same interface as
Puck Peak's art/rpsgl.py (its PS3 files), so its looks code (jerseys and centre
ice, art/looks.py) works on the Xbox files too (tools/content/looks_x360.py).

    0x44     size of the header; the rasters' data follows it
    header   per raster: its name ('jersey_1_22_3_cm.Raster'), a D3D texture header
             whose fetch constant (24 bytes, after ffff0000 ffff0000) gives format,
             size, pitch, mip levels and the mip chain's offset; and a data block
             record (u32 offset, 0, u32 size, 0x1000, 2, 0x10031, u32 header offset)

The mip layout is the GPU's (as the emulator's texture util: levels padded to
32x32-block tiles, 4 KB aligned, the levels of 16 texels and less packed in one
tail). A raster is replaced by one of the same size and format only, so nothing
else in the file moves.
"""
import io
import re
import struct

import xpr2

# DXT3 (the centre ice) is read as such and written as DXT5, the same size: the
# raster's fetch constant then names DXT5.
FORMATS = {xpr2.FMT_DXT1: "DXT1", xpr2.FMT_DXT45: "DXT5", xpr2.FMT_DXT23: "DXT5"}
FMT_DXN = 49           # two channels (normal maps' X and Y), each a BC4 block like DXT5's alpha
FMT_8888 = 6           # uncompressed ARGB, 4 bytes a texel (the jerseys' name and number masks)
BLOCK_BYTES = {xpr2.FMT_DXT1: 8, xpr2.FMT_DXT23: 16, xpr2.FMT_DXT45: 16, FMT_DXN: 16, FMT_8888: 4}


def block_dim(fmt):
    """Texels on a side of one block of the format: 4 for the DXT kinds, 1 uncompressed."""
    return 1 if fmt == FMT_8888 else 4


def _bc4_decode(b):
    """A BC4 block (8 bytes) as 16 values."""
    a0, a1 = b[0], b[1]
    if a0 > a1:
        ramp = [a0, a1] + [((7 - k) * a0 + k * a1) // 7 for k in range(1, 7)]
    else:
        ramp = [a0, a1] + [((5 - k) * a0 + k * a1) // 5 for k in range(1, 5)] + [0, 255]
    bits = int.from_bytes(b[2:8], "little")
    return [ramp[(bits >> (3 * i)) & 7] for i in range(16)]


def _bc4_encode(values):
    """16 values as a BC4 block (the 8-value ramp between their extremes)."""
    hi, lo = max(values), min(values)
    if hi == lo:
        return bytes((hi, lo)) + bytes(6)
    ramp = [hi, lo] + [((7 - k) * hi + k * lo) // 7 for k in range(1, 7)]
    bits = 0
    for i, v in enumerate(values):
        best = min(range(8), key=lambda k: abs(ramp[k] - v))
        bits |= best << (3 * i)
    return bytes((hi, lo)) + bits.to_bytes(6, "little")


def dxn_decode(blocks, w, h):
    """DXN blocks of a w x h level as a Pillow RGBA picture (X in red, Y in green)."""
    from PIL import Image
    bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
    xs, ys = bytearray(bw * bh * 16), bytearray(bw * bh * 16)
    for by in range(bh):
        for bx in range(bw):
            blk = blocks[(by * bw + bx) * 16:(by * bw + bx + 1) * 16]
            for plane, part in ((xs, blk[0:8]), (ys, blk[8:16])):
                vals = _bc4_decode(part)
                for i, v in enumerate(vals):
                    plane[(by * 4 + i // 4) * bw * 4 + bx * 4 + i % 4] = v
    size = (bw * 4, bh * 4)
    red, green = Image.frombytes("L", size, bytes(xs)), Image.frombytes("L", size, bytes(ys))
    full = Image.new("L", size, 255)
    return Image.merge("RGBA", (red, green, full, full)).crop((0, 0, w, h))


def dxn_encode(img):
    """A Pillow picture's red and green as DXN blocks."""
    w, h = img.size
    bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
    pad = img.convert("RGBA").crop((0, 0, bw * 4, bh * 4))
    red, green = pad.getchannel("R").tobytes(), pad.getchannel("G").tobytes()
    out = bytearray()
    stride = bw * 4
    for by in range(bh):
        for bx in range(bw):
            for plane in (red, green):
                vals = [plane[(by * 4 + i // 4) * stride + bx * 4 + i % 4] for i in range(16)]
                out += _bc4_encode(vals)
    return bytes(out)


class Rx2Error(ValueError):
    """The file is not what this module reads (the message says what)."""


def _log2_ceil(v):
    return max(0, (v - 1).bit_length())


def _next_pow2(v):
    return 1 << _log2_ceil(v)


def _align(v, a):
    return (v + a - 1) // a * a


def packed_mip_offset(width, height, mip, bd=4):
    """(x, y) in blocks of a mip level inside the packed tail, or None when it is not
    packed (GetPackedMipOffset, for 2D textures with bd x bd texel blocks)."""
    lw, lh = _log2_ceil(width), _log2_ceil(height)
    size = min(lw, lh)
    if size > 4 + mip:
        return None
    base = size - 4 if size > 4 else 0
    packed = mip - base
    if packed < 3:
        x, y = (0, 16 >> packed) if lw > lh else (16 >> packed, 0)
    elif lw > lh:
        x, y = (1 << (lw - base)) >> (packed - 2), 0
    else:
        x, y = 0, (1 << (lh - base)) >> (packed - 2)
    return x // bd, y // bd


def mip_places(width, height, max_level, packed, bpb, bd=4, pitch_align=32):
    """{level: (offset in the mip chain, pitch in blocks, x block, y block)} for levels 1..max_level.
    `pitch_align`: rows are a multiple of this many blocks (32; a linear surface's rows are
    also a multiple of 256 bytes, see _places)."""
    packed_level = max(_log2_ceil(min(width, height)) - 4, 0) if packed else 99
    places, offset = {}, 0
    for level in range(1, max_level + 1):
        stored = min(level, packed_level)
        if stored == level:
            pitch = _align((max(_next_pow2(width) >> level, 1) + bd - 1) // bd, pitch_align)
            rows = _align((max(_next_pow2(height) >> level, 1) + bd - 1) // bd, 32)
            tail = offset
            places[level] = (offset, pitch, 0, 0)
            offset += _align(pitch * rows * bpb, 4096)
        if level >= packed_level:
            pitch = _align((max(_next_pow2(width) >> packed_level, 1) + bd - 1) // bd, pitch_align)
            x, y = packed_mip_offset(width, height, level, bd)
            places[level] = (tail, pitch, x, y)
    return places


class Rx2:
    """One texture file: its rasters can be listed, shown and replaced (as rpsgl.Rpsgl)."""

    def __init__(self, raw):
        if raw[1:7] != b"RW4xb2":
            raise Rx2Error("not a RenderWare Xbox 360 file")
        self.data = bytearray(raw)
        self.header = struct.unpack_from(">I", raw, 0x44)[0]
        self.rasters = self._rasters()

    def _rasters(self):
        d, hs = self.data, self.header
        names = [m.group(1).decode() for m in re.finditer(rb"([A-Za-z0-9_]+)\.Raster\x00", bytes(d[:hs]))]
        blocks = []
        for p in range(0x40, hs - 8, 4):
            if (struct.unpack_from(">I", d, p)[0] == 0x10031 and struct.unpack_from(">I", d, p - 4)[0] == 2
                    and struct.unpack_from(">I", d, p - 8)[0] == 0x1000):
                blocks.append((struct.unpack_from(">I", d, p - 20)[0], struct.unpack_from(">I", d, p - 12)[0],
                               struct.unpack_from(">I", d, p + 4)[0]))
        out = {}
        for name, (offset, size, header) in zip(names, blocks):
            fetch = header + 0x1C
            if bytes(d[fetch - 8:fetch]) != b"\xff\xff\x00\x00\xff\xff\x00\x00":
                raise Rx2Error(f"{name}: no texture header where expected")
            f = struct.unpack_from(">6I", d, fetch)
            fmt = f[1] & 0x3F
            w, h = (f[2] & 0x1FFF) + 1, ((f[2] >> 13) & 0x1FFF) + 1
            max_level = (f[4] >> 6) & 15
            out[name] = {"name": name, "at": hs + offset, "size": size, "width": w, "height": h,
                         "mips": max_level + 1, "format": FORMATS.get(fmt), "xenos": fmt, "fetch": fetch,
                         "decode": "DXT3" if fmt == xpr2.FMT_DXT23 else FORMATS.get(fmt),
                         "endian": (f[1] >> 6) & 3, "tiled": bool(f[0] >> 31),
                         "pitch": ((f[0] >> 22) & 0x1FF) * 32, "packed": bool((f[5] >> 11) & 1),
                         "mip_at": (f[5] >> 12) << 12}
        return out

    # --- levels ------------------------------------------------------------------
    def _places(self, r):
        bpb, bd = BLOCK_BYTES[r["xenos"]], block_dim(r["xenos"])
        # Rows of 32 blocks; a linear (untiled) surface's rows are also 256 bytes at least
        # (measured on the 32-bit name masks: a 32-texel level has 64-texel rows).
        align = 32 if r["tiled"] else max(32, 256 // bpb)
        base_pitch = _align((max(r["pitch"], r["width"]) + bd - 1) // bd, align)
        places = {0: (0, base_pitch, 0, 0)}
        for level, (off, pitch, x, y) in mip_places(r["width"], r["height"], r["mips"] - 1, r["packed"], bpb,
                                                    bd, align).items():
            places[level] = (r["mip_at"] + off, pitch, x, y)
        return places, bpb

    def _level(self, r, level):
        """Level `level` of raster r as linear DDS-order blocks."""
        places, bpb = self._places(r)
        off, pitch, bx, by = places[level]
        bd = block_dim(r["xenos"])
        w, h = (max(1, (max(r["width"] >> level, 1) + bd - 1) // bd),
                max(1, (max(r["height"] >> level, 1) + bd - 1) // bd))
        out = bytearray(w * h * bpb)
        for y in range(h):
            for x in range(w):
                i = xpr2.tiled_index(x + bx, y + by, pitch, bpb) if r["tiled"] else (y + by) * pitch + x + bx
                src = r["at"] + off + i * bpb
                out[(y * w + x) * bpb:(y * w + x + 1) * bpb] = self.data[src:src + bpb]
        return xpr2.swap(bytes(out), r["endian"])

    def _put_level(self, r, level, blocks):
        places, bpb = self._places(r)
        off, pitch, bx, by = places[level]
        bd = block_dim(r["xenos"])
        w, h = (max(1, (max(r["width"] >> level, 1) + bd - 1) // bd),
                max(1, (max(r["height"] >> level, 1) + bd - 1) // bd))
        blocks = xpr2.swap(blocks, r["endian"])
        for y in range(h):
            for x in range(w):
                i = xpr2.tiled_index(x + bx, y + by, pitch, bpb) if r["tiled"] else (y + by) * pitch + x + bx
                dst = r["at"] + off + i * bpb
                if dst + bpb > r["at"] + r["size"]:
                    raise Rx2Error(f"{r['name']}: level {level} falls outside the raster's data")
                self.data[dst:dst + bpb] = blocks[(y * w + x) * bpb:(y * w + x + 1) * bpb]

    # --- the rpsgl.Rpsgl interface -------------------------------------------------------------
    def image(self, name):
        """The raster `name` as a Pillow RGBA picture (the first mipmap)."""
        from PIL import Image
        r = self.rasters[name]
        if r["xenos"] == FMT_DXN:
            return dxn_decode(self._level(r, 0), r["width"], r["height"])
        if r["xenos"] == FMT_8888:  # as the GPU reads it (after the byte swap): B, G, R, A
            b, g, rr, a = Image.frombytes("RGBA", (r["width"], r["height"]), self._level(r, 0)).split()
            return Image.merge("RGBA", (rr, g, b, a))
        if r["format"] is None:
            raise Rx2Error(f"{name} is not DXT1 or DXT5")
        w, h = r["width"], r["height"]
        hdr = bytearray(128)
        hdr[0:4] = b"DDS "
        struct.pack_into("<7I", hdr, 4, 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, h, w, 0, 0, 1)
        struct.pack_into("<II4s", hdr, 76, 32, 4, r["decode"].encode())
        struct.pack_into("<I", hdr, 108, 0x1000)
        img = Image.open(io.BytesIO(bytes(hdr) + self._level(r, 0)))
        img.load()
        return img.convert("RGBA")

    def replace(self, name, img, coverage=None, flat=None):
        """Put the picture `img` into the raster `name` with all its mipmaps (as rpsgl.Rpsgl.replace)."""
        from PIL import Image
        from legacy_roster.art import dds
        r = self.rasters[name]
        if r["xenos"] == FMT_DXN:
            img = img.convert("RGBA")
            if img.size != (r["width"], r["height"]):
                img = img.resize((r["width"], r["height"]), Image.LANCZOS)
            for level in range(r["mips"]):
                size = (max(1, r["width"] >> level), max(1, r["height"] >> level))
                self._put_level(r, level, dxn_encode(img if level == 0 else img.resize(size, Image.BOX)))
            return
        if r["xenos"] == FMT_8888:
            img = img.convert("RGBA")
            if img.size != (r["width"], r["height"]):
                img = img.resize((r["width"], r["height"]), Image.LANCZOS)
            for level in range(r["mips"]):
                size = (max(1, r["width"] >> level), max(1, r["height"] >> level))
                rr, g, b, a = (img if level == 0 else img.resize(size, Image.BOX)).split()
                self._put_level(r, level, Image.merge("RGBA", (b, g, rr, a)).tobytes())
            return
        if r["format"] is None:
            raise Rx2Error(f"{name} is not DXT1 or DXT5")
        if coverage is None:
            coverage = not name.endswith("_nm")
        w, h = r["width"], r["height"]
        img = img.convert("RGBA")
        if img.size != (w, h):
            img = img.resize((w, h), Image.LANCZOS) if coverage else \
                Image.merge("RGBA", [c.resize((w, h), Image.LANCZOS) for c in img.split()])
        if coverage and r["format"] == "DXT5":
            encoded = dds.mipmaps(img, r["format"], r["mips"], True, flat=flat)
        elif coverage:
            encoded = dds.mipmaps(img, r["format"], r["mips"], True, colour_slack=None, alpha_slack=None)
        else:
            encoded = dds.mipmaps(img, r["format"], r["mips"], False, colour_slack=None, alpha_slack=None)
        bpb, pos = BLOCK_BYTES[r["xenos"]], 0
        for level in range(r["mips"]):
            n = max(1, (max(w >> level, 1) + 3) // 4) * max(1, (max(h >> level, 1) + 3) // 4) * bpb
            self._put_level(r, level, encoded[pos:pos + n])
            pos += n
        if pos != len(encoded):
            raise Rx2Error(f"{name}: the new picture came out {len(encoded)} bytes, expected {pos}")
        if r["xenos"] == xpr2.FMT_DXT23:
            dword1 = struct.unpack_from(">I", self.data, r["fetch"] + 4)[0]
            struct.pack_into(">I", self.data, r["fetch"] + 4, (dword1 & ~0x3F) | xpr2.FMT_DXT45)
            r["xenos"], r["decode"] = xpr2.FMT_DXT45, "DXT5"

    def copy(self, name, other, other_name):
        """Raster `name` made equal to raster `other_name` of the file `other` (as rpsgl.Rpsgl.copy)."""
        r, o = self.rasters[name], other.rasters[other_name]
        same = all(r[k] == o[k] for k in ("width", "height", "mips", "xenos", "size", "pitch", "packed", "mip_at"))
        if same:
            self.data[r["at"]:r["at"] + r["size"]] = other.data[o["at"]:o["at"] + o["size"]]
        else:
            self.replace(name, other.image(other_name))

    def build(self):
        return bytes(self.data)
