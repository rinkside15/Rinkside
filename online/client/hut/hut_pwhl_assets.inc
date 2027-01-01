// The stock movie draws cardTeamLogos over the background in both sizes.
// All PWHL teams share the same four textures. Only the frame and foil vary.
namespace pwhl_cards {
constexpr int kFirst = 600, kLast = 611, kBackground = 16;

Entry &Texture(std::vector<Entry> &entries) {
  for (auto &e : entries) {
    if (e.marker || e.bytes.size() < 4) continue;
    Bytes data = Unpack(e.bytes);
    if (data.size() < 96 || Word(data, 0) != 0x58505232) continue;
    e.bytes = std::move(data);
    return e;
  }
  throw std::runtime_error("no HUT background texture");
}

Image ReadImage(const Bytes &original) {
  auto entries = Parse(original);
  const auto &t = Texture(entries).bytes;
  return Decode(t, Describe(t));
}

Bytes Background(const Bytes &original, bool compact, bool rare, Image &grey) {
  auto entries = Parse(original);
  Bytes &t = Texture(entries).bytes;
  const auto layout = Describe(t);
  if (layout.w != 256 || layout.h != (compact ? 128 : 256)) throw std::runtime_error("unexpected HUT card size");
  Image img = Decode(t, layout);
  if (grey.w != img.w || grey.h != img.h) throw std::runtime_error("unexpected HUT frame size");
  // Preserve the bevels and foil highlights, with a lighter grade panel on rare cards
  // for their dark lettering. The visible face occupies only the left 160 texels.
  const unsigned left = compact ? 43 : 37, bottom = compact ? 112 : 134;
  for (unsigned y = 0; y < img.h; ++y) {
    for (unsigned x = 0; x < img.w; ++x) {
      auto p = img.at(x, y);
      // Keep the stock silver common's outer bevel, including its rounded corners.
      // The two card sizes have different visible bounds within the padded texture.
      const unsigned rim = compact ? 2 : 3;
      if (!rare && (x < rim || x >= 159 || y < rim || y >= (compact ? 112u : 229u))) {
        std::copy_n(grey.at(x, y), 4, p);
        continue;
      }
      const int light = (p[0] * 3 + p[1] * 6 + p[2]) / 10;
      p[0] = 24 + light * 43 / 100;
      p[1] = 6 + light * 19 / 100;
      p[2] = 54 + light * 70 / 100;
      if (rare && (x < left || y >= bottom)) {
        p[0] = 95 + light * 60 / 100;
        p[1] = 59 + light * 70 / 100;
        p[2] = 134 + light * 47 / 100;
      }
    }
  }
  Encode(t, layout, img, 0, 0, img.w, img.h);
  return Repack(original, entries);
}

void WriteBackgrounds(const std::filesystem::path &root, const std::filesystem::path &cache) {
  const std::filesystem::path cards = "fe/ion/artassets/cards";
  for (bool compact : {false, true}) {
    const auto folder = cards / (compact ? "player_backgrounds_small" : "player_backgrounds");
    auto grey = ReadImage(Source(root, folder / "common_2.big"));
    for (bool rare : {false, true}) {
      const std::string prefix = rare ? "rare_" : "common_";
      const auto original = Source(root, folder / (prefix + "3.big"));
      Write(cache / folder / (prefix + std::to_string(kBackground) + ".big"), Background(original, compact, rare, grey));
    }
  }
}

void Install(Script &a) {
  for (const char *name : {"PlayerCardCommon", "PlayerCardRare", "PlayerCardSmall"}) {
    const unsigned skip = a.Label();
    a.Var("game").Mem("components").Mem("cards").Mem("cardtype").Mem(name).Mem("prototype").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, skip);
    KeepMethod(a, "initStaticElements", "rsPlayerFace");
    Method(a, "initStaticElements", {}, 6, [&] {
      const unsigned normal = a.Label();
      a.Reg(1).Mem("mCardData").Set(3);
      a.Reg(3).Mem("TEAM_ASSET_ID").Op({K::kToNumber}).Set(4);
      a.Reg(4).Int(kFirst - 1).Op({K::kGreater, K::kNot});
      a.Branch(K::kIf, normal);
      a.Reg(4).Int(kLast).Op({K::kGreater});
      a.Branch(K::kIf, normal);
      a.Reg(3).Mem("CARD_LEVEL").Set(5);
      a.Reg(3).S("CARD_LEVEL").Int(kBackground).Op({K::kSetMember});
      a.Int(0).Reg(1).CallAnyPop("rsPlayerFace");
      a.Reg(3).S("CARD_LEVEL").Reg(5).Op({K::kSetMember, K::kUndefined, K::kReturn});
      a.Bind(normal);
      a.Int(0).Reg(1).CallAnyPop("rsPlayerFace");
    });
    a.Bind(skip);
  }
}
}  // namespace pwhl_cards
