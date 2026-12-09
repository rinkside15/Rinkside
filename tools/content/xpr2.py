"""Xbox 360 textures of the game's menu art: the "XPR2" packed resource inside
each fe/ion/artassets/*.big (BIGF part, RefPack-compressed), to and from plain
pixels. The PS3 game keeps DDS files there; the Xbox one keeps the GPU's own
layout: a texture fetch constant (format, size, endianness, tiling) and the
data, tiled and byte-swapped.

    XPR2: "XPR2", u32 header size, u32 data size, u32 resource count, then per
          resource "TX2D", u32 offset of its D3D header (from byte 12), u32 size,
          u32 name offset; the D3D header (52 bytes) ends with the 24-byte fetch
          constant; the data starts at 12 + header size.

Only what the menu art uses: one 2D texture, no mipmaps, DXT1/DXT2_3/DXT4_5 or
8_8_8_8. A new texture keeps the template's header (format, size): only the
pixels change.
"""
import struct

FMT_8888, FMT_DXT1, FMT_DXT23, FMT_DXT45 = 6, 18, 19, 20
BLOCK_BYTES = {FMT_DXT1: 8, FMT_DXT23: 16, FMT_DXT45: 16}


class Texture:
    def __init__(self, data):
        if data[:4] != b"XPR2":
            raise ValueError("not an XPR2 resource")
        self.raw = bytes(data)
        self.header_size, self.data_size, count = struct.unpack_from(">III", data, 4)
        if count != 1 or data[16:20] != b"TX2D":
            raise ValueError("expected one 2D texture")
        offset = struct.unpack_from(">I", data, 20)[0]
        self.fetch_at = 12 + offset + 28
        f = struct.unpack_from(">6I", data, self.fetch_at)
        self.tiled = bool(f[0] >> 31)
        self.format = f[1] & 0x3F
        self.endian = (f[1] >> 6) & 3
        self.width = (f[2] & 0x1FFF) + 1
        self.height = ((f[2] >> 13) & 0x1FFF) + 1
        self.data_at = 12 + self.header_size

    @property
    def block(self):
        """(texel width of an element, bytes per element)."""
        return (4, BLOCK_BYTES[self.format]) if self.format in BLOCK_BYTES else (1, 4)

    def linear(self):
        """The data as rows of elements (DXT blocks or 32-bit texels), byte order of a DDS."""
        size, bpe = self.block
        w, h = (self.width + size - 1) // size, (self.height + size - 1) // size
        src = self.raw[self.data_at:self.data_at + self.data_size]
        out = bytearray(w * h * bpe)
        for y in range(h):
            for x in range(w):
                i = tiled_index(x, y, w, bpe) if self.tiled else y * w + x
                out[(y * w + x) * bpe:(y * w + x + 1) * bpe] = src[i * bpe:(i + 1) * bpe]
        return swap(bytes(out), self.endian)

    def with_linear(self, data):
        """A copy holding `data` (rows of elements as linear() gives them) instead."""
        size, bpe = self.block
        w, h = (self.width + size - 1) // size, (self.height + size - 1) // size
        if len(data) != w * h * bpe:
            raise ValueError(f"expected {w * h * bpe} bytes, got {len(data)}")
        data = swap(data, self.endian)
        out = bytearray(self.data_size)
        for y in range(h):
            for x in range(w):
                i = tiled_index(x, y, w, bpe) if self.tiled else y * w + x
                out[i * bpe:(i + 1) * bpe] = data[(y * w + x) * bpe:(y * w + x + 1) * bpe]
        return self.raw[:self.data_at] + bytes(out) + self.raw[self.data_at + self.data_size:]


def swap(data, endian):
    """The GPU's endianness modes: 0 none, 1 8in16, 2 8in32, 3 16in32."""
    b = bytearray(data)
    if endian == 1:
        b[0::2], b[1::2] = data[1::2], data[0::2]
    elif endian == 2:
        b[0::4], b[1::4], b[2::4], b[3::4] = data[3::4], data[2::4], data[1::4], data[0::4]
    elif endian == 3:
        b[0::4], b[1::4], b[2::4], b[3::4] = data[2::4], data[3::4], data[0::4], data[1::4]
    return bytes(b)


def tiled_index(x, y, width, bpe):
    """Element index of (x, y) in a tiled surface `width` elements wide (XGAddress2DTiledOffset)."""
    aligned = (width + 31) & ~31
    log_bpp = (bpe >> 2) + ((bpe >> 1) >> (bpe >> 2))
    macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log_bpp + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << log_bpp
    offset = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4)
    return ((((offset & ~511) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7)
             + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> log_bpp)
