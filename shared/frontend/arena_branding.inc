// Included by shared/frontend/branding_assets.cpp with the private asset helpers in scope.

// --- EA logos in the arenas ---------------------------------------------------
// Arena textures (rendering/stadium containers, jumbotron screens) are matched
// by an FNV-1a hash of their texels, base level plus mips, so every arena that
// shares a texture is covered by one entry. Several entries can share a hash.
struct ArenaSlot {
  uint64_t hash;
  Slot slot;
};
constexpr unsigned kStrip = 128; // board strips: 512x2048 of 16 ads, one per 128 rows
constexpr ArenaSlot Tile(uint64_t hash, ArtId art, unsigned x0, unsigned y0, unsigned x1,
                         unsigned y1) {
  return {hash, {nullptr, nullptr, art, Fit::kTile, false, {x0, y0, x1, y1}}};
}
constexpr ArenaSlot Erase(uint64_t hash, unsigned x0, unsigned y0, unsigned x1, unsigned y1) {
  return {hash, {nullptr, nullptr, kEmblem, Fit::kErase, false, {x0, y0, x1, y1}}};
}
constexpr ArenaSlot Backdrop(uint64_t hash, ArtId art, unsigned x0, unsigned y0, unsigned x1,
                             unsigned y1, unsigned ax0 = 0, unsigned ax1 = 0) {
  return {hash, {nullptr, nullptr, art, Fit::kBackdrop, false, {x0, y0, x1, y1},
                 {ax0, 0, ax1, ax1 ? 1u : 0u}}};
}
constexpr ArenaSlot Disc(uint64_t hash, uint32_t fill = 0) {
  return {hash, {nullptr, nullptr, kTitle, Fit::kBareDisc, false, {144, 144, 880, 880}, {}, fill}};
}
// The round white EA SPORTS badge on a logo (centre, radius of its white
// face): repainted white with the emblem in it; the silver ring stays.
constexpr ArenaSlot Badge(uint64_t hash, unsigned cx, unsigned cy, unsigned r) {
  return {hash, {nullptr, nullptr, kEmblem, Fit::kDisc, false, {cx - r, cy - r, cx + r, cy + r}, {}, 0xFFFFFF}};
}
constexpr ArenaSlot Clear(uint64_t hash) {
  return {hash, {nullptr, nullptr, kEmblem, Fit::kClear}};
}
constexpr ArenaSlot Contain(uint64_t hash, ArtId art) {
  return {hash, {nullptr, nullptr, art, Fit::kContain}};
}
// Hashes and rectangles from the arena texture inventory; the comment names
// the first file holding each texture.
// Dasher-board ad strips (512x2048, 16 ads of 128 rows each, shared by every
// arena): all ads cleared to a plain board, with the RinkSide wordmark on
// kBoardLogoTiles and the Zamboni.gg partner wordmark on kBoardPartnerTiles.
const uint64_t kBoardStrips[] = {
    0xC6EDD4DCC8876D38ull, // stadium_0 r6
    0x35104FF1D49DB384ull, // stadium_145 r4
    0x4E6D7072BD947133ull, // stadium_197 r6
    0x5576B87EA0C33A93ull, // stadium_252 r4
    0x98EB46DAF7329D82ull, // stadium_321 r8
    0x39CB1E63C34FB042ull, // stadium_361 r4
    0x7B1C6F7F358BE69Full, // stadium_47 r4
    0x6A6AF21243D50784ull, // stadium_507 r4
    0x48CFC54ECB439E50ull, // stadium_514 r4
    0x898AA81130AF2C64ull, // stadium_600 r4
    0xC99490BA0ED77AAEull, // stadium_66 r6
    0xCF3D32A296D10F07ull, // stadium_87 r4
};
constexpr unsigned kBoardLogoTiles[] = {0, 8};
constexpr unsigned kBoardPartnerTiles[] = {4, 12};
constexpr unsigned kBoardTiles = 16;
// The plain dasher boards between the ad panels (512x512 board atlas: glass
// clips, red band, white board over the yellow kickplate; one texture shared
// by almost every arena). Its white is a cooler blue-grey than the ad strip's,
// so with the ads cleared the joints read as pale rectangles: its light-grey
// texels are warmed to the strip's tone (WarmBoardTrim).
constexpr uint64_t kBoardTrims[] = {0x153E4607579F8FA3ull};
void WarmBoardTrim(Image &img) {
  // Mean board white: atlas (201, 205, 208), cleaned ad strip (220, 215, 211).
  constexpr float kGain[3] = {220.f / 201, 215.f / 205, 211.f / 208};
  for (unsigned y = 0; y < img.h; ++y)
    for (unsigned x = 0; x < img.w; ++x) {
      auto p = img.at(x, y);
      const int mx = std::max({p[0], p[1], p[2]}), mn = std::min({p[0], p[1], p[2]});
      // Full strength on light greys, fading out towards colours and shadows
      // so the red band, kickplate and dark edges keep theirs.
      const float w = std::clamp((mn - 110) / 30.f, 0.f, 1.f) *
                      std::clamp((40 - (mx - mn)) / 15.f, 0.f, 1.f);
      if (w <= 0)
        continue;
      for (unsigned c = 0; c < 3; ++c)
        p[c] = uint8_t(std::clamp(int(std::lround(p[c] * (1 + w * (kGain[c] - 1)))), 0, 255));
    }
}
// Removes every ad from a board strip but keeps the boards' scuffed surface:
// a flat fill reads as a clean white panel next to the worn boards around it.
// Each ad's lettering (plus a small margin) is refilled with the surface the
// other ads show at the same spot, shifted to the local brightness of its own
// ad so no ghost of the letters remains.
void CleanBoardStrip(Image &img) {
  constexpr unsigned W = 512, T = kStrip, N = kBoardTiles, kMargin = 3, kBox = 24;
  if (img.w != W || img.h != T * N)
    throw std::runtime_error("unexpected board strip size");
  auto luma = [](const uint8_t *p) { return (int(p[0]) + p[1] + p[2]) / 3; };
  auto grey = [](const uint8_t *p, int lo) {
    const int mx = std::max({p[0], p[1], p[2]}), mn = std::min({p[0], p[1], p[2]});
    return mn >= lo && mx - mn <= 20;
  };
  // The bare surface: per texel, the median brightness of the ads' plain
  // light-grey texels there (gaps take their nearest row neighbour's).
  std::vector<int> ref(size_t(W) * T, -1);
  std::vector<int> vals;
  for (unsigned y = 0; y < T; ++y)
    for (unsigned x = 0; x < W; ++x) {
      vals.clear();
      for (unsigned t = 0; t < N; ++t)
        if (const auto p = img.at(x, t * T + y); grey(p, 165))
          vals.push_back(luma(p));
      if (!vals.empty()) {
        std::nth_element(vals.begin(), vals.begin() + vals.size() / 2, vals.end());
        ref[y * W + x] = vals[vals.size() / 2];
      }
    }
  for (unsigned y = 0; y < T; ++y)
    for (unsigned x = 0; x < W; ++x)
      for (unsigned d = 1; ref[y * W + x] < 0 && d < W; ++d)
        for (const int xx : {int(x) - int(d), int(x + d)})
          if (xx >= 0 && xx < int(W) && ref[y * W + xx] >= 0) {
            ref[y * W + x] = ref[y * W + xx];
            break;
          }
  // Surface texels: grey and near the bare surface's brightness. Everything
  // else (lettering, its anti-aliased edge) and kMargin around it is replaced.
  std::vector<uint8_t> keep(size_t(W) * T * N), bad(size_t(W) * T);
  for (unsigned t = 0; t < N; ++t) {
    for (unsigned y = 0; y < T; ++y)
      for (unsigned x = 0; x < W; ++x) {
        const auto p = img.at(x, t * T + y);
        bad[y * W + x] = !grey(p, 0) || std::abs(luma(p) - ref[y * W + x]) > 22;
      }
    for (unsigned y = 0; y < T; ++y)
      for (unsigned x = 0; x < W; ++x) {
        bool ok = true;
        for (unsigned yy = y > kMargin ? y - kMargin : 0; ok && yy < std::min(T, y + kMargin + 1); ++yy)
          for (unsigned xx = x > kMargin ? x - kMargin : 0; ok && xx < std::min(W, x + kMargin + 1); ++xx)
            ok = !bad[yy * W + xx];
        keep[(size_t(t) * T + y) * W + x] = ok;
      }
  }
  // Per ad, its low-frequency brightness offset from the bare surface (box
  // average over its kept texels, widened where too few are near).
  std::vector<float> offset(size_t(W) * T * N);
  std::vector<double> sum(size_t(W + 1) * (T + 1));
  std::vector<unsigned> cnt(size_t(W + 1) * (T + 1));
  for (unsigned t = 0; t < N; ++t) {
    for (unsigned y = 0; y < T; ++y)
      for (unsigned x = 0; x < W; ++x) {
        const bool k = keep[(size_t(t) * T + y) * W + x];
        const size_t i = size_t(y + 1) * (W + 1) + x + 1;
        sum[i] = sum[i - 1] + sum[i - W - 1] - sum[i - W - 2] +
                 (k ? luma(img.at(x, t * T + y)) - ref[y * W + x] : 0);
        cnt[i] = cnt[i - 1] + cnt[i - W - 1] - cnt[i - W - 2] + k;
      }
    for (unsigned y = 0; y < T; ++y)
      for (unsigned x = 0; x < W; ++x) {
        double s = 0;
        unsigned n = 0;
        for (unsigned b = kBox;; b *= 2) {
          const size_t y0 = y > b ? y - b : 0, y1 = std::min(T, y + b + 1),
                       x0 = x > b ? x - b : 0, x1 = std::min(W, x + b + 1);
          auto box = [&](const auto &v) {
            return v[y1 * (W + 1) + x1] - v[y0 * (W + 1) + x1] - v[y1 * (W + 1) + x0] +
                   v[y0 * (W + 1) + x0];
          };
          s = box(sum), n = box(cnt);
          if (n >= 40 || b >= W)
            break;
        }
        offset[(size_t(t) * T + y) * W + x] = n ? float(s / n) : 0.f;
      }
  }
  // Refill from the next ad that shows plain surface there.
  Image src = img;
  for (unsigned t = 0; t < N; ++t)
    for (unsigned y = 0; y < T; ++y)
      for (unsigned x = 0; x < W; ++x) {
        const size_t i = (size_t(t) * T + y) * W + x;
        if (keep[i])
          continue;
        const uint8_t r = uint8_t(ref[y * W + x]);
        uint8_t p[3] = {r, r, r};
        float shift = offset[i];
        for (unsigned k = 1; k < N; ++k) {
          const unsigned u = (t + k) % N;
          if (const size_t j = (size_t(u) * T + y) * W + x; keep[j]) {
            std::copy_n(src.at(x, u * T + y), 3, p);
            shift -= offset[j];
            break;
          }
        }
        auto q = img.at(x, t * T + y);
        for (unsigned c = 0; c < 3; ++c)
          q[c] = uint8_t(std::clamp(int(std::lround(p[c] + shift)), 0, 255));
        q[3] = 255;
      }
}
const ArenaSlot kArenaSlots[] = {
    // EA SPORTS hockey league jumbotron screens (with an "EA.com" tag).
    Backdrop(0x7FD8201DDABDA25Bull, kEmblem, 524, 16, 1016, 496, 520, 1024),
    Backdrop(0x7FD8201DDABDA25Bull, kEmblem, 524, 528, 1016, 1008, 520, 1024),
    Erase(0x7FD8201DDABDA25Bull, 406, 6, 512, 58), // stadium_511 r76
    Backdrop(0x9B6A2AB97A742700ull, kEmblem, 524, 16, 1016, 496, 520, 1024),
    Backdrop(0x9B6A2AB97A742700ull, kEmblem, 524, 528, 1016, 1008, 520, 1024),
    Erase(0x9B6A2AB97A742700ull, 406, 6, 512, 58), // stadium_510 r76
    // "EA SPORTS NHL" screen atlas.
    Backdrop(0xFFB7EFFF3703BD58ull, kTitle, 560, 24, 1000, 488, 516, 1024),
    Backdrop(0xFFB7EFFF3703BD58ull, kTitle, 560, 536, 1000, 1000, 516, 1024),
    Tile(0xFFB7EFFF3703BD58ull, kEmblem, 172, 460, 260, 504),
    Erase(0xFFB7EFFF3703BD58ull, 480, 456, 510, 664), // stadium_255 r80
    // Board ads, glass decals and banners.
    Tile(0xCBEADC43C8D9E2F6ull, kEmblem, 0, 384, 256, 512),
    Tile(0xCBEADC43C8D9E2F6ull, kEmblem, 256, 384, 512, 512), // stadium_604 r16
    Tile(0x7F87D46DA7C1BB8Cull, kEmblem, 96, 0, 256, 236),
    Tile(0x7F87D46DA7C1BB8Cull, kEmblem, 258, 0, 416, 236),
    Backdrop(0x7F87D46DA7C1BB8Cull, kEmblem, 300, 290, 470, 470, 258, 512), // stadium_602 r16
    Tile(0x7B7F5383D929402Bull, kEmblem, 256, 0, 512, 256),
    Tile(0x7B7F5383D929402Bull, kEmblem, 256, 256, 512, 512), // stadium_600 r32
    Tile(0x08964B521325D011ull, kEmblem, 340, 44, 496, 216),
    Tile(0x08964B521325D011ull, kEmblem, 4, 294, 176, 470), // stadium_514 r14
    Tile(0x8E50218AFD60EE3Bull, kWordmark, 14, 12, 498, 118),
    Tile(0x8E50218AFD60EE3Bull, kWordmark, 14, 394, 498, 500), // stadium_3 r40
    Tile(0xCCD1127C06C0A5D4ull, kWordmark, 14, 12, 498, 118), // stadium_27 r78
    Tile(0xA848EBBDD474F7C4ull, kEmblem, 172, 2, 284, 128),   // stadium_27 r54
    Backdrop(0x8E1C0CACD69DCD34ull, kEmblem, 282, 288, 404, 410),
    Tile(0x8E1C0CACD69DCD34ull, kEmblem, 202, 424, 244, 460),
    Tile(0x8E1C0CACD69DCD34ull, kEmblem, 202, 466, 244, 504), // stadium_254 r88
    Backdrop(0xE0519EC25F355275ull, kEmblem, 316, 16, 450, 160, 258, 512), // stadium_254 r40
    Tile(0x2F24000E2E98939Cull, kEmblem, 100, 40, 276, 216),
    Tile(0x2F24000E2E98939Cull, kEmblem, 4, 294, 176, 470), // stadium_0 r20 (47 arenas)
    Tile(0x332BF47CD4660FB2ull, kWordmark, 6, 4, 250, 60),  // stadium_321 r124
    Tile(0xDA3BDB613F83A6F9ull, kEmblem, 0, 0, 84, 64),
    Tile(0xDA3BDB613F83A6F9ull, kWordmark, 2, 138, 98, 182),
    Tile(0xDA3BDB613F83A6F9ull, kEmblem, 150, 200, 190, 236), // stadium_329 r16
    Tile(0xF6D4E48EE45E6159ull, kEmblem, 136, 138, 200, 188),
    Tile(0xF6D4E48EE45E6159ull, kWordmark, 184, 184, 256, 206), // stadium_329 r100
    Backdrop(0xC326C8A5623EEDBDull, kEmblem, 20, 58, 110, 152),  // stadium_514 r32
    Backdrop(0x1450939084A6C5ACull, kEmblem, 6, 14, 88, 96),     // stadium_254 r76
    // Jumbotron screens.
    Backdrop(0x53C34EA107878EB4ull, kEmblem, 40, 36, 216, 212),  // jumbotron texlib_600 r1
    Backdrop(0xAC153C45CCB1DC72ull, kEmblem, 66, 0, 192, 128),   // jumbotron texlib_600 r3
    Backdrop(0x4B602E3950D1B6F9ull, kEmblem, 48, 30, 208, 206),  // jumbotron texlib_511 r1
    Backdrop(0xECFBA2F4C260C269ull, kEmblem, 48, 30, 208, 206),  // jumbotron texlib_510 r1
    Backdrop(0x51508A1B3503F229ull, kEmblem, 30, 8, 224, 202),   // jumbotron texlib_255 r1
    // Pucks (256x512: face on top, underside below, a band strip along the
    // top edge). Their EA marks, and the band's "EA SPORTS" print.
    Tile(0x3AFDABB166732107ull, kEmblem, 66, 350, 190, 452),     // puck_295 (= puck_280)
    Tile(0x95A70EDD61175B18ull, kEmblem, 64, 340, 192, 448),     // puck_127
    Tile(0x05252A13A9229FFBull, kEmblem, 64, 340, 192, 448),     // puck_180
    Tile(0x5B25F0A2EDEF6CB2ull, kEmblem, 64, 340, 192, 448), Erase(0x5B25F0A2EDEF6CB2ull, 0, 10, 96, 38), // puck_195
    Tile(0x4EBED6FCB2781073ull, kEmblem, 64, 340, 192, 448),     // puck_300
    Tile(0x421732F2FFC9347Bull, kEmblem, 64, 340, 192, 448),     // puck_320
    Tile(0x7DCE53CDB9C2A8DCull, kEmblem, 64, 340, 192, 448),     // puck_34
    Tile(0xFE153E33920E13B3ull, kEmblem, 64, 340, 192, 448),     // puck_82
    Tile(0xDD0932622DFE70CAull, kEmblem, 40, 296, 216, 472), Erase(0xDD0932622DFE70CAull, 0, 10, 96, 38), // puck_186
    Tile(0xFAF7A2947CD8F59Full, kEmblem, 40, 296, 216, 472), Erase(0xFAF7A2947CD8F59Full, 0, 10, 96, 38), // puck_289
    Tile(0x135C09404B06A9F9ull, kEmblem, 40, 296, 216, 472), Erase(0x135C09404B06A9F9ull, 0, 10, 96, 38), // puck_252
    Erase(0xA091D97791E0ACDEull, 0, 10, 96, 38),                 // puck_409
    Tile(0xF4DD8243A6BFFB17ull, kEmblem, 40, 296, 216, 472), Tile(0xF4DD8243A6BFFB17ull, kEmblem, 24, 36, 232, 232),
    Erase(0xF4DD8243A6BFFB17ull, 0, 10, 96, 38),                 // puck_450
    Tile(0x2F40654C9467A6E0ull, kEmblem, 96, 364, 160, 436), Tile(0x2F40654C9467A6E0ull, kEmblem, 36, 36, 220, 220),
    Erase(0x2F40654C9467A6E0ull, 0, 10, 96, 38),                 // puck_500
    Tile(0x0B55F64F7CEB4F9Full, kEmblem, 96, 364, 160, 436), Erase(0x0B55F64F7CEB4F9Full, 0, 10, 96, 38), // puck_501
    Tile(0xE0438EBB9C828DD7ull, kEmblem, 40, 296, 216, 472), Tile(0xE0438EBB9C828DD7ull, kEmblem, 104, 100, 152, 140),
    Erase(0xE0438EBB9C828DD7ull, 0, 10, 96, 38),                 // puck_507
    Tile(0x4F48D278889FCD72ull, kEmblem, 40, 296, 216, 472), Tile(0x4F48D278889FCD72ull, kEmblem, 104, 100, 152, 140),
    Erase(0x4F48D278889FCD72ull, 0, 10, 96, 38),                 // puck_508
    Tile(0x7148A610F62EB735ull, kEmblem, 40, 296, 216, 472), Tile(0x7148A610F62EB735ull, kEmblem, 104, 100, 152, 140),
    Erase(0x7148A610F62EB735ull, 0, 10, 96, 38),                 // puck_510
    Tile(0x69553C7E4FF1042Full, kEmblem, 40, 296, 216, 472), Tile(0x69553C7E4FF1042Full, kEmblem, 104, 100, 152, 140),
    Erase(0x69553C7E4FF1042Full, 0, 10, 96, 38),                 // puck_511
    Tile(0xE6C31E7F72275F43ull, kEmblem, 40, 296, 216, 472), Tile(0xE6C31E7F72275F43ull, kEmblem, 24, 24, 232, 232),
    Erase(0xE6C31E7F72275F43ull, 0, 10, 96, 38),                 // puck_777
    Tile(0xEB79BEF60ABE4CCCull, kEmblem, 40, 296, 216, 472), Erase(0xEB79BEF60ABE4CCCull, 0, 10, 96, 38), // puck_77
    // Centre-ice discs (1024x1024, centre 512, rim at about 380): the EA
    // SPORTS ones left as plain ice; the Ultimate Team and Hockey League ones
    // (their modes' arenas) keep their shields, with the emblem in place of
    // the EA SPORTS badge on top.
    Disc(0x8E24C5083AC16F13ull, 0xE6E8E6),                       // centerlogo_254 EA SPORTS
    Disc(0xCEF2C0C7F450B812ull, 0xE6E8E6),                       // centerlogo_500 EA SPORTS
    Disc(0x547ADADE3611E0A2ull),                                 // centerlogo_515 EA SPORTS (cyan)
    Badge(0x136283D2BF8608C3ull, 511, 295, 79),
    Badge(0x3A643B2D5C056C43ull, 512, 296, 80),                  // centerlogo_507/508 Hockey UT
    Badge(0x5CB66B3169902891ull, 512, 301, 81),
    Badge(0xA06C90D480BDACE3ull, 512, 298, 79),                  // centerlogo_510/511 Hockey League
    // Ice decals and rafter banners (transparent): replaced whole; the
    // EA SPORTS ice decals are cleared.
    Clear(0x9B07E660056DEB91ull), Clear(0xF7DC62B66FBEC51Dull),                            // EA SPORTS
    Contain(0x9EF93951A99F30FBull, kTitle), Contain(0x0CEA32D201B13A78ull, kTitle),        // league shields
    Contain(0x86149EF951A45730ull, kTitle), Contain(0xC22E924EC14B802Cull, kTitle),
    Contain(0xD5C810EED81DF127ull, kWordmark), Contain(0x48AE31AE7475CCE8ull, kWordmark), // EASHL playoffs
    Contain(0x91CE353A29A92E22ull, kWordmark), Contain(0x2608E55B9F991703ull, kWordmark), // EASHL champions
    Contain(0x6838F7DFE74CF19Cull, kWordmark), Contain(0xF3BCE74BAF53ECD7ull, kWordmark), // series LHEAS
    Contain(0xA631C1C9A271D51Aull, kWordmark), Contain(0xA1C4DF60C063660Full, kWordmark), // champions LHEAS
    Contain(0x9C29BD410EE5EB84ull, kWordmark), Contain(0x2C3EF34A758309B1ull, kWordmark), // banners
    // Sponsor ads on the ice (rendering/icesurface ice_hotspot_*; _0_ 512x512
    // and _1_ 512x256 copies): cleared to plain ice.
    Clear(0x43ECD786A32DEE93ull), // ice_hotspot_0_26 Teleclub
    Clear(0x95F72BD28B9E3BB2ull), // ice_hotspot_0_36 orange
    Clear(0x0D9C2A37CA6E615Aull), // ice_hotspot_0_37 Blick am Abend
    Clear(0x4261CBAE627226D5ull), // ice_hotspot_0_3 Subway
    Clear(0xE4751E3A2134D311ull), // ice_hotspot_0_40 Vaillant Arena
    Clear(0x09B7FFCD14E6D204ull), // ice_hotspot_0_42 Kolping Arena
    Clear(0x9DB7A2C52B1744B6ull), // ice_hotspot_0_43 PostFinance Arena
    Clear(0x490DEE5EC3DA0018ull), // ice_hotspot_0_44 Diners Club Arena
    Clear(0x82E4112E2D0B8811ull), // ice_hotspot_0_48 Honda
    Clear(0x584A5AF207144401ull), // ice_hotspot_0_4 Old Dutch
    Clear(0x487E847AE116C54Aull), // ice_hotspot_0_50 Verizon
    Clear(0x867274E535E90D65ull), // ice_hotspot_0_53 Honda
    Clear(0x3FA1628ED93AA9BDull), // ice_hotspot_0_54 Subway
    Clear(0x97D47CEBBB263B8Full), // ice_hotspot_0_55 Tim Hortons
    Clear(0x7B98875F2FD9AD96ull), // ice_hotspot_0_56 Subaru
    Clear(0x9C2545B8DAE5A027ull), // ice_hotspot_0_57 BCF Arena
    Clear(0xE8064E827DD14DEFull), // ice_hotspot_0_58 The Red Bulletin
    Clear(0xA26B3A64681D9B83ull), // ice_hotspot_0_59 Bossard Arena
    Clear(0x325CB20F5C16360Dull), // ice_hotspot_0_65 Radio Sunshine
    Clear(0x2B0FA065499296AAull), // ice_hotspot_0_66 Radio Central
    Clear(0xB80F19E537376B90ull), // ice_hotspot_0_68 Davos Klosters
    Clear(0x82DDC6DF165CBF9Aull), // ice_hotspot_0_69 BMO
    Clear(0x70DBC573000B14F7ull), // ice_hotspot_0_70 BMO
    Clear(0xFBCD541ACEED0CAAull), // ice_hotspot_0_71 MasterCard
    Clear(0xB0EDC7F121E612BAull), // ice_hotspot_0_72 Gatorade
    Clear(0x7C5995A5610BA0ACull), // ice_hotspot_0_74 Rogers
    Clear(0x6B5849F8D2CA863Aull), // ice_hotspot_0_75 Sportal HD
    Clear(0xD7A7920E684EB03Bull), // ice_hotspot_0_76 Zattoo
    Clear(0x1F431B896002C9A3ull), // ice_hotspot_1_26 Teleclub
    Clear(0x28533EC7B9D7EFE9ull), // ice_hotspot_1_36 orange
    Clear(0x68D7F500FA05FB07ull), // ice_hotspot_1_37 Blick am Abend
    Clear(0x53C88B73A0AF13E8ull), // ice_hotspot_1_3 Subway
    Clear(0xA8A0106B9D151C45ull), // ice_hotspot_1_40 Vaillant Arena
    Clear(0x3DD41C57B58EB9DAull), // ice_hotspot_1_42 Kolping Arena
    Clear(0x1B94832F64A5639Cull), // ice_hotspot_1_43 PostFinance Arena
    Clear(0x9C9CA80109096D9Aull), // ice_hotspot_1_44 Diners Club Arena
    Clear(0xE6D9790A32184112ull), // ice_hotspot_1_48 Honda
    Clear(0xED96631AA26EDC24ull), // ice_hotspot_1_4 Old Dutch
    Clear(0xEF4AB38830FB332Aull), // ice_hotspot_1_50 Verizon
    Clear(0xE67838EA30402918ull), // ice_hotspot_1_52 20 Minuten
    Clear(0x33B896BB4ACAD247ull), // ice_hotspot_1_53 Honda
    Clear(0x00B9BEB683126555ull), // ice_hotspot_1_54 Subway
    Clear(0x5094ADE14FCC6D69ull), // ice_hotspot_1_55 Tim Hortons
    Clear(0xEBE8EE49674CBFA8ull), // ice_hotspot_1_56 Subaru
    Clear(0xFFDD47827C311631ull), // ice_hotspot_1_57 BCF Arena
    Clear(0x6B6EA4C2009D99CCull), // ice_hotspot_1_58 The Red Bulletin
    Clear(0xC73EFA245C4D96EEull), // ice_hotspot_1_59 Bossard Arena
    Clear(0x4D9070743E6E7749ull), // ice_hotspot_1_65 Radio Sunshine
    Clear(0xC914072B256E298Full), // ice_hotspot_1_66 Radio Central
    Clear(0xABE0962951D994A2ull), // ice_hotspot_1_68 Davos Klosters
    Clear(0xB7620E69128D5EA4ull), // ice_hotspot_1_69 BMO
    Clear(0x724C19CD9407E9D6ull), // ice_hotspot_1_70 BMO
    Clear(0x02FAA37F587DA781ull), // ice_hotspot_1_71 MasterCard
    Clear(0x409F1F3A19257187ull), // ice_hotspot_1_72 Gatorade
    Clear(0x21D95EC4704A9C25ull), // ice_hotspot_1_74 Rogers
    Clear(0x3AC4D2705C7667A3ull), // ice_hotspot_1_75 Sportal HD
    Clear(0xF6560C22C18E3832ull), // ice_hotspot_1_76 Zattoo
};
uint64_t Fnv1a(const uint8_t *p, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i)
    h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}
// The arena art pieces (ArtId order), decoded once and shared by every thread that opens an
// arena file; Draw calls are serialized.
struct ArtSet {
  std::mutex draw;
  std::unique_ptr<Art> art[6];
};
ArtSet &SharedArt() {
  static ArtSet set;
  static std::once_flag once;
  std::call_once(once, [] {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
      throw std::runtime_error("COM unavailable");
    for (unsigned i = 0; i < 3; ++i)
      set.art[i] = std::make_unique<Art>(10203 + i);
    set.art[kZamboni] = std::make_unique<Art>(10215);
    set.art[kGmConnected] = std::make_unique<Art>(10216);
    set.art[kZamboniIcon] = std::make_unique<Art>(10217);
  });
  return set;
}
// Board strip: every ad removed (CleanBoardStrip), RinkSide on kBoardLogoTiles
// and Zamboni.gg on kBoardPartnerTiles, each in proportion, centred in its box.
void PaintBoardStrip(Image &img, const ArtSet &set) {
  CleanBoardStrip(img);
  auto draw = [&](ArtId id, unsigned tile, unsigned x0, unsigned y0, unsigned x1, unsigned y1) {
    const Art &art = *set.art[id];
    unsigned w = x1 - x0, h = y1 - y0;
    if (w > h * art.aspect())
      w = std::max(1u, unsigned(h * art.aspect() + 0.5));
    else
      h = std::max(1u, unsigned(w / art.aspect() + 0.5));
    Over(img, art.Draw(w, h, false), x0 + (x1 - x0 - w) / 2,
         kStrip * tile + y0 + (y1 - y0 - h) / 2);
  };
  for (const unsigned tile : kBoardLogoTiles)
    draw(kWordmark, tile, 72, 24, 440, 104);
  for (const unsigned tile : kBoardPartnerTiles)
    draw(kZamboni, tile, 56, 36, 456, 92);
}
unsigned RedrawMenuLogos(const std::filesystem::path &root,
                         const std::filesystem::path &cache) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(com) && com != RPC_E_CHANGED_MODE)
    throw std::runtime_error("COM unavailable");
  const Art art[] = {Art(10203), Art(10204), Art(10205)};
  unsigned done = 0;
  for (size_t first = 0; first < std::size(kSlots);) {
    const std::string_view name = kSlots[first].archive;
    size_t end = first;
    while (end < std::size(kSlots) && kSlots[end].archive == name)
      ++end;
    if (nhl::mods::Provides(name)) {
      // A mod brings this file (its own splash, title or menu art): it is served as the mod made it.
      std::error_code ec;
      std::filesystem::remove(cache / name, ec);
      REXLOG_INFO("[branding] {} left to a mod", name);
      done += unsigned(end - first);
      first = end;
      continue;
    }
    try {
      auto original = Source(root, name);
      if (name.ends_with(".rx2")) {
        for (size_t i = first; i < end; ++i) {
          if (kSlots[i].fit == Fit::kSplash)
            original = Splash(original, kSlots[i], art[kSlots[i].art]);
          else
            Redraw(original, Rx2Raster(original, unsigned(std::stoul(kSlots[i].entry))),
                   kSlots[i], art[kSlots[i].art]);
        }
        Write(cache / name, original);
      } else {
        auto entries = Parse(original);
        for (size_t i = first; i < end; ++i) {
          auto entry = std::find_if(entries.begin(), entries.end(), [&](const Entry &e) {
            return e.name == kSlots[i].entry && !e.marker;
          });
          if (entry == entries.end())
            throw std::runtime_error(std::string("entry ") + kSlots[i].entry + " missing");
          auto texture = Unpack(entry->bytes);
          Redraw(texture, Describe(texture), kSlots[i], art[kSlots[i].art]);
          entry->bytes = std::move(texture);
        }
        Write(cache / name, Repack(original, entries));
      }
      done += unsigned(end - first);
    } catch (const std::exception &e) {
      REXLOG_WARN("[branding] {} kept: {}", name, e.what());
    }
    first = end;
  }
  return done;
}
