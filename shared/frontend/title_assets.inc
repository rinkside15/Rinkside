// Included by shared/frontend/branding_assets.cpp with the private asset helpers in scope.

// The boot splash (shown before language select) is a 1280x720 DXT1 picture
// (640x480 for 4:3) stretched to the screen, so a logo drawn into it at its own
// size comes out blocky. Rebuilt here at twice the size: the picture is
// decoded, the EA logo's clip refilled from its sides, the clouds upscaled,
// and the art drawn at full detail, centred, at the height the old logo had.
// The file holds one raster whose texels end the file, so they are replaced
// by the larger ones and the three places that record their size updated:
// the header, the texel resource's dictionary entry and the fetch constant.
Bytes Splash(const Bytes &rx2, const Slot &slot, const Art &art) {
  constexpr unsigned kScale = 2;
  const uint32_t count = Word(rx2, 0x20), dict = Word(rx2, 0x30), base = Word(rx2, 0x44);
  size_t raster = 0, resource = 0;
  for (uint32_t i = 1; i < count && i < 4096; ++i) {
    const size_t e = dict + size_t(i) * 24, prev = e - 24;
    if (Word(rx2, e + 20) == 0x00020003 && Word(rx2, prev + 20) == 0x00010031) {
      if (raster)
        throw std::runtime_error("splash library holds more than one raster");
      raster = Word(rx2, e), resource = prev;
    }
  }
  if (!raster)
    throw std::runtime_error("splash raster missing");
  const Layout old = Rx2Raster(rx2, 0);
  const uint32_t old_size = Word(rx2, resource + 8);
  if (old.format != kDxt1 || old.max_level || old.data + old_size != rx2.size() ||
      Word(rx2, 0x54) != old_size || old.data != base + Word(rx2, resource))
    throw std::runtime_error("unexpected splash layout");

  // The original, with the EA logo's clip refilled from the clouds beside it.
  Image orig = Decode(rx2, old);
  const unsigned *c = slot.clip;
  if (c[2] > orig.w || c[3] > orig.h)
    throw std::runtime_error("texture smaller than expected");
  FillFromSides(orig, c[0], c[1], c[2], c[3], 0, orig.w);

  // Twice the size, bilinear (the clouds are soft; only the art needs detail).
  Image big{orig.w * kScale, orig.h * kScale, {}};
  big.rgba.resize(size_t(big.w) * big.h * 4);
  for (unsigned y = 0; y < big.h; ++y) {
    const float fy = std::clamp((y + 0.5f) / kScale - 0.5f, 0.f, float(orig.h - 1));
    const unsigned y0 = unsigned(fy), y1 = std::min(y0 + 1, orig.h - 1);
    const float v = fy - y0;
    for (unsigned x = 0; x < big.w; ++x) {
      const float fx = std::clamp((x + 0.5f) / kScale - 0.5f, 0.f, float(orig.w - 1));
      const unsigned x0 = unsigned(fx), x1 = std::min(x0 + 1, orig.w - 1);
      const float u = fx - x0;
      for (unsigned k = 0; k < 4; ++k) {
        const float top = orig.at(x0, y0)[k] * (1 - u) + orig.at(x1, y0)[k] * u,
                    bottom = orig.at(x0, y1)[k] * (1 - u) + orig.at(x1, y1)[k] * u;
        big.at(x, y)[k] = uint8_t(top * (1 - v) + bottom * v + 0.5f);
      }
    }
  }

  // The art: as tall as the old logo was (the clip's height), centred.
  unsigned h = (c[3] - c[1]) * kScale, w = unsigned(h * art.aspect() + 0.5);
  if (w > (c[2] - c[0]) * kScale)
    w = (c[2] - c[0]) * kScale, h = unsigned(w / art.aspect() + 0.5);
  Over(big, art.Draw(w, h, slot.white), (big.w - w) / 2, (big.h - h) / 2);

  // The larger raster: same format and tiling, pitch and height in whole
  // 32-block tiles as the guest lays them out.
  Layout l = old;
  l.w = big.w, l.h = big.h;
  l.pitch = ((l.w + 3) / 4 + 31) & ~31u;
  l.pitch_div32 = l.pitch * 4 / 32;
  const size_t size = size_t(l.pitch) * ((((l.h + 3) / 4) + 31) & ~31u) * l.bytes();
  if (l.pitch_div32 > 0x1FF || l.w > 0x2000 || l.h > 0x2000 || size > 0xFFFFFFFFu)
    throw std::runtime_error("splash too large");
  Bytes out(rx2.begin(), rx2.begin() + l.data);
  out.resize(l.data + size, 0);
  Encode(out, l, big, 0, 0, l.w, l.h);

  const size_t fetch = raster + 0x1C;
  Store(out, fetch, (Word(out, fetch) & ~(0x1FFu << 22)) | (l.pitch_div32 << 22));
  Store(out, fetch + 8, (Word(out, fetch + 8) & ~0x3FFFFFFu) | ((l.h - 1) << 13) | (l.w - 1));
  Store(out, resource + 8, uint32_t(size));
  Store(out, 0x54, uint32_t(size));
  return out;
}

// PRESS START's title (03_pressstart.big): texture entry 4, a 512x512 DXT5
// XPR2, drawn by shape entry 5, a 476x365 quad (-2.2..473.8, -1..364) whose
// bitmap fill maps shape units to texels one to one (scale 1, offset 2.2, 1).
// A 512 logo is blocky on a large screen, so the texture is rebuilt at
// 1024x1024 from the full-size art and the fill's scale and offset doubled:
// the quad shows the same area at twice the detail. The quad covers texels
// 0..476, so the art is centred on 238 across (not 256), and 163 down, where
// the EA logo sat.
Bytes WithTitle(const Bytes &original, const Art &art) {
  constexpr unsigned kOld = 512, kSize = 1024, kScale = kSize / kOld;
  auto entries = Parse(original);
  const auto find = [&](const char *name) {
    auto it = std::find_if(entries.begin(), entries.end(),
                           [&](const Entry &e) { return e.name == name && !e.marker; });
    if (it == entries.end())
      throw std::runtime_error(std::string("title entry ") + name + " missing");
    return it;
  };
  auto tex = find("4"), shape = find("5");
  const auto texture = Unpack(tex->bytes);
  if (texture.size() != 96 + kOld * kOld || Word(texture, 0) != 0x58505232 ||
      Word(texture, 4) != 0x54 || Word(texture, 8) != kOld * kOld)
    throw std::runtime_error("unsupported title XPR2 layout");
  Layout l = Describe(texture);
  if (l.format != kDxt5 || l.w != kOld || l.h != kOld || l.max_level)
    throw std::runtime_error("unsupported title texture");
  // The fill: a 2x2 matrix then the offset, big-endian floats at 0x40.
  auto geometry = Unpack(shape->bytes);
  const uint32_t fill[6] = {0x3F800000, 0, 0, 0x3F800000, 0x400CCCCD, 0x3F800000};  // 1 0 0 1 2.2 1
  for (unsigned i = 0; i < 6; ++i)
    if (Word(geometry, 0x40 + 4 * i) != fill[i])
      throw std::runtime_error("unexpected title shape fill");
  const uint32_t doubled[6] = {0x40000000, 0, 0, 0x40000000, 0x408CCCCD, 0x40000000};  // 2 0 0 2 4.4 2
  for (unsigned i = 0; i < 6; ++i)
    Store(geometry, 0x40 + 4 * i, doubled[i]);
  shape->bytes = std::move(geometry);

  Image img{kSize, kSize, Bytes(size_t(kSize) * kSize * 4, 0)};
  unsigned h = 290 * kScale, w = unsigned(h * art.aspect() + 0.5);
  if (w > 440 * kScale)
    w = 440 * kScale, h = unsigned(w / art.aspect() + 0.5);
  const float cx = 238.0f * kScale, cy = 163.0f * kScale;
  Over(img, art.Draw(w, h, false), unsigned(cx - w / 2.0f + 0.5f), unsigned(cy - h / 2.0f + 0.5f));

  l.w = l.h = kSize;
  l.pitch = kSize / 4;
  l.pitch_div32 = kSize / 32;
  const size_t size = size_t(l.pitch) * (kSize / 4) * l.bytes();
  Bytes out(texture.begin(), texture.begin() + 96);
  out.resize(96 + size, 0);
  Encode(out, l, img, 0, 0, kSize, kSize);
  Store(out, 8, uint32_t(size));
  Store(out, 0x48, (Word(out, 0x48) & ~(0x1FFu << 22)) | (l.pitch_div32 << 22));
  Store(out, 0x50, (Word(out, 0x50) & ~0x3FFFFFFu) | ((kSize - 1) << 13) | (kSize - 1));
  tex->bytes = std::move(out);
  WithoutCopyright(entries);
  return Repack(original, entries);
}
