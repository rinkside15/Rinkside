#include "../../offline/rosters/modern_team_assets.cpp"
#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
  using namespace nhl::modern;
  assert(argc == 3);
  assert(Find(kSeattle)->art == 90001 && Find(kVegas)->art == 90002 &&
         Find(22)->art == 90003);
  assert(!Find(0) && !Find(999));
  const auto root = std::filesystem::path(argv[1]);
  const auto cache = std::filesystem::path(argv[2]);
  PrepareAssets(root, cache);
  Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  for (unsigned style = 0; style < 2; ++style) {
    const unsigned height = style ? 512 : 256;
    const auto directory = style ? "fe/ion/artassets/teamlogosreflection"
                                 : "fe/ion/artassets/teamlogos";
    const auto original =
        Read(root / directory / (style ? "r0.big" : "t0.big"));
    const auto source = Parse(original);
    for (unsigned team = 0; team < 3; ++team) {
      assert(ArtReady(kTeams[team].id));
      const auto output = Read(
          cache / directory /
          ((style ? "r" : "t") + std::to_string(kTeams[team].art) + ".big"));
      const uint32_t length = output[4] | (uint32_t(output[5]) << 8) |
                              (uint32_t(output[6]) << 16) |
                              (uint32_t(output[7]) << 24);
      assert(length == output.size() - 16);
      const auto entries = Parse(output);
      assert(entries.size() == source.size());
      const auto rgba = Pixels(10101 + team);
      for (size_t i = 0; i < entries.size(); ++i) {
        assert(entries[i].name == source[i].name);
        if (entries[i].name != "2") {
          assert(entries[i].bytes == source[i].bytes);
          continue;
        }
        const auto texture = Unpack(entries[i].bytes);
        const auto before = Unpack(source[i].bytes);
        assert(
            std::equal(texture.begin(), texture.begin() + 96, before.begin()));
        std::vector<bool> visited(256 * height);
        for (unsigned y = 0; y < height; ++y)
          for (unsigned x = 0; x < 256; ++x) {
            const unsigned source_y = y < 256 ? y : 511 - y;
            const unsigned alpha =
                y < 256 ? 256 : (y < 384 ? (384 - y) * 90 / 128 : 0);
            const size_t src = (source_y * 256 + x) * 4,
                         dst = 96 + Offset(x, y);
            assert(!visited[Offset(x, y) / 4]);
            visited[Offset(x, y) / 4] = true;
            assert(texture[dst] == unsigned(rgba[src + 3]) * alpha / 256 &&
                   texture[dst + 1] == rgba[src] &&
                   texture[dst + 2] == rgba[src + 1] &&
                   texture[dst + 3] == rgba[src + 2]);
          }
      }
    }
  }
  CoUninitialize();
  bool rejected = false;
  try {
    Parse(Bytes(12));
  } catch (const std::exception &) {
    rejected = true;
  }
  assert(rejected);
  rejected = false;
  try {
    Unpack(Bytes{0x10, 0xFB, 0, 0, 4, 0, 0});
  } catch (const std::exception &) {
    rejected = true;
  }
  assert(rejected);
  std::cout << "All three embedded PNGs, six BIG wrappers, reflection alpha "
               "and 589824 tiled ARGB pixels verified\n";
}
