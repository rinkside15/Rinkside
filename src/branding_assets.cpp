#include "branding.h"
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <rex/logging.h>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <windows.h>
namespace nhl::branding {
namespace {
using Bytes = std::vector<uint8_t>;

uint32_t Word(std::span<const uint8_t> b, size_t p) {
  if (p > b.size() || b.size() - p < 4)
    throw std::runtime_error("truncated BIG word");
  return (uint32_t(b[p]) << 24) | (uint32_t(b[p + 1]) << 16) |
         (uint32_t(b[p + 2]) << 8) | b[p + 3];
}
void Store(Bytes &b, size_t p, uint32_t value) {
  for (int i = 3; i >= 0; --i) {
    b.at(p + i) = uint8_t(value);
    value >>= 8;
  }
}
Bytes Read(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file || file.tellg() < 0 || file.tellg() > 4 * 1024 * 1024)
    throw std::runtime_error("missing or oversized logo template");
  Bytes bytes(size_t(file.tellg()));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char *>(bytes.data()), bytes.size()))
    throw std::runtime_error("logo template read failed");
  return bytes;
}
Bytes Unpack(std::span<const uint8_t> input) {
  if (input.size() < 5 || input[0] != 0x10 || input[1] != 0xFB)
    return Bytes(input.begin(), input.end());
  const size_t expected =
      (size_t(input[2]) << 16) | (size_t(input[3]) << 8) | input[4];
  if (expected > 4 * 1024 * 1024)
    throw std::runtime_error("oversized RefPack logo");
  Bytes out;
  out.reserve(expected);
  size_t p = 5;
  auto byte = [&]() {
    if (p == input.size())
      throw std::runtime_error("truncated RefPack logo");
    return unsigned(input[p++]);
  };
  while (p < input.size()) {
    unsigned c = byte(), literals, count = 0, distance = 0;
    bool stop = false;
    if (c >= 0xFC) {
      literals = c & 3;
      stop = true;
    } else if (c >= 0xE0)
      literals = ((c & 31) << 2) + 4;
    else if (c >= 0xC0) {
      unsigned a = byte(), b = byte(), d = byte();
      literals = c & 3;
      count = ((c & 12) << 6) + d + 5;
      distance = ((c & 16) << 12) + (a << 8) + b + 1;
    } else if (c >= 0x80) {
      unsigned a = byte(), b = byte();
      literals = a >> 6;
      count = (c & 63) + 4;
      distance = ((a & 63) << 8) + b + 1;
    } else {
      unsigned a = byte();
      literals = c & 3;
      count = ((c & 28) >> 2) + 3;
      distance = ((c & 96) << 3) + a + 1;
    }
    if (literals > input.size() - p || out.size() + literals + count > expected)
      throw std::runtime_error("invalid RefPack logo lengths");
    for (unsigned i = 0; i < literals; ++i)
      out.push_back(input[p++]);
    if (count && distance > out.size())
      throw std::runtime_error("invalid RefPack back reference");
    for (unsigned i = 0; i < count; ++i)
      out.push_back(out[out.size() - distance]);
    if (stop) {
      if (out.size() != expected)
        throw std::runtime_error("short RefPack logo");
      return out;
    }
  }
  throw std::runtime_error("unterminated RefPack logo");
}
Bytes Pack(std::span<const uint8_t> input) {
  Bytes out = {0x10, 0xFB, uint8_t(input.size() >> 16),
               uint8_t(input.size() >> 8), uint8_t(input.size())};
  size_t pos = 0;
  while (input.size() - pos >= 4) {
    const auto count = std::min(size_t(112), (input.size() - pos) & ~size_t(3));
    out.push_back(uint8_t(0xE0 | ((count - 4) >> 2)));
    out.insert(out.end(), input.begin() + pos, input.begin() + pos + count);
    pos += count;
  }
  out.push_back(uint8_t(0xFC | (input.size() - pos)));
  out.insert(out.end(), input.begin() + pos, input.end());
  return out;
}
struct Entry {
  std::string name;
  Bytes bytes;
  size_t directory;
  bool marker;
};
std::vector<Entry> Parse(const Bytes &input) {
  if (input.size() < 16 || Word(input, 0) != 0x42494746 || Word(input, 8) > 64)
    throw std::runtime_error("unsupported BIG logo template");
  std::vector<Entry> entries;
  size_t p = 16;
  for (unsigned i = 0; i < Word(input, 8); ++i) {
    const size_t off = Word(input, p), size = Word(input, p + 4), directory = p;
    p += 8;
    std::string name;
    while (p < input.size() && input[p] && name.size() < 32)
      name += char(input[p++]);
    if (p == input.size() || input[p++])
      throw std::runtime_error("invalid BIG name");
    if (off > input.size() || size > input.size() - off)
      throw std::runtime_error("invalid BIG bounds");
    entries.push_back({name,
                       Bytes(input.begin() + off, input.begin() + off + size),
                       directory, size == 0});
  }
  if (p > Word(input, 12))
    throw std::runtime_error("unexpected BIG directory size");
  return entries;
}
Bytes Resource(unsigned id) {
  auto module = GetModuleHandleW(nullptr);
  auto resource =
      FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
  if (!resource)
    throw std::runtime_error("Rinkside texture resource missing");
  const auto size = SizeofResource(module, resource);
  const auto data = static_cast<const uint8_t *>(
      LockResource(LoadResource(module, resource)));
  if (!data || (size != 512 * 512 && size != 512 * 256))
    throw std::runtime_error("Rinkside BC3 resource size invalid");
  return Bytes(data, data + size);
}
size_t BlockOffset(unsigned x, unsigned y, unsigned pitch) {
  const auto macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << 11;
  const auto micro = ((x & 7) + ((y & 14) << 2)) << 4;
  const auto o = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 1) << 4);
  return ((o & ~511u) << 3) + ((y & 16) << 7) + ((o & 448) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (o & 63);
}
Bytes Repack(const Bytes &original, const std::vector<Entry> &entries) {
  const auto first = Word(original, 16);
  if (first < Word(original, 12) || first > 4096 || first > original.size())
    throw std::runtime_error("invalid title directory");
  Bytes out(original.begin(), original.begin() + first);
  for (const auto &entry : entries) {
    out.resize((out.size() + 63) & ~size_t(63), 0);
    Store(out, entry.directory, uint32_t(out.size()));
    Store(out, entry.directory + 4, uint32_t(entry.bytes.size()));
    out.insert(out.end(), entry.bytes.begin(), entry.bytes.end());
  }
  const uint32_t size = uint32_t(out.size() - 16);
  for (unsigned i = 0; i < 4; ++i)
    out[4 + i] = uint8_t(size >> (8 * i));
  return out;
}
Bytes Replace(const Bytes &original, const Bytes &blocks, const char *key,
              unsigned height) {
  auto entries = Parse(original);
  bool replaced = false;
  for (auto &entry : entries)
    if (entry.name == key && !entry.marker) {
      auto texture = Unpack(entry.bytes);
      if (texture.size() != 96 + 512 * height ||
          Word(texture, 0) != 0x58505232 || texture[79] != 0x54 ||
          Word(texture, 80) != ((height - 1) << 13 | 511))
        throw std::runtime_error("unsupported title XPR2 layout");
      for (unsigned y = 0; y < height / 4; ++y)
        for (unsigned x = 0; x < 128; ++x) {
          const size_t src = (y * 128 + x) * 16,
                       dst = 96 + BlockOffset(x, y, 128);
          for (unsigned i = 0; i < 16; i += 2) {
            texture.at(dst + i) = blocks.at(src + i + 1);
            texture.at(dst + i + 1) = blocks.at(src + i);
          }
        }
      entry.bytes = std::move(texture);
      replaced = true;
    }
  if (!replaced)
    throw std::runtime_error("title texture entry missing");
  if (height == 512)
    for (auto &entry : entries)
      if (entry.name == "1") {
        auto constants = Unpack(entry.bytes);
        const std::string field = "TitleScreen_Copyright";
        auto found = std::search(constants.begin(), constants.end(),
                                 field.begin(), field.end());
        if (found == constants.end())
          throw std::runtime_error("title copyright binding not found");
        std::fill(found, found + field.size(), 0);
        // Leave the copyright field and logo bindings independent. An empty
        // localization key resolves to empty text.
        entry.bytes = Pack(constants);
      }
  return Repack(original, entries);
}
// The EA SPORTS logo movie between LEGAL and PRESS START is the only entry
// GeneralHelpers.UpdateBootflowMoviePaths stores in _global.BOOTFLOW_MOVIES.
// Renaming that constant (same length) leaves BOOTFLOW_MOVIES unset, so the
// bootflow takes its own "no bootflow movies" path straight to PRESS START.
Bytes WithoutIntroMovie(const Bytes &original) {
  auto entries = Parse(original);
  const std::string from("BOOTFLOW_MOVIES\0", 16), to("BOOTFLOW_MOVIEX\0", 16);
  bool replaced = false;
  for (auto &entry : entries)
    if (entry.name == "1" && !entry.marker) {
      auto constants = Unpack(entry.bytes);
      auto found = std::search(constants.begin(), constants.end(), from.begin(),
                               from.end());
      if (found == constants.end() ||
          std::search(found + 1, constants.end(), from.begin(), from.end()) !=
              constants.end())
        throw std::runtime_error("bootflow movie binding not found");
      std::copy(to.begin(), to.end(), found);
      entry.bytes = Pack(constants);
      replaced = true;
    }
  if (!replaced)
    throw std::runtime_error("bootflow helper constants missing");
  return Repack(original, entries);
}

void Write(const std::filesystem::path &output, const Bytes &bytes) {
  std::filesystem::create_directories(output.parent_path());
  auto temp = output;
  temp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  file.close();
  if (!file || !MoveFileExW(temp.c_str(), output.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw std::runtime_error("title overlay write failed");
}

} // namespace
void PrepareAssets(const std::filesystem::path &root,
                   const std::filesystem::path &cache) {
  try {
    const std::filesystem::path title =
        "fe/ion/game/screens/bootflow/03_pressstart.big";
    const std::filesystem::path secondary =
        "fe/ion/artassets/pressstart/pressstartlogo.big";
    Write(cache / title,
          Replace(Read(root / title), Resource(10201), "4", 512));
    Write(cache / secondary,
          Replace(Read(root / secondary), Resource(10202), "2", 256));
    REXLOG_INFO("[branding] Rinkside title overlays ready");
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] title overlay unavailable: {}", e.what());
  }
  try {
    const std::filesystem::path helpers =
        "fe/ion/game/pods/helpers/generalhelpers.big";
    Write(cache / helpers, WithoutIntroMovie(Read(root / helpers)));
    REXLOG_INFO("[branding] EA intro movie removed from the bootflow");
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] EA intro movie kept: {}", e.what());
  }
}
} // namespace nhl::branding
