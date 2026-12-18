#include "online/client/network/online.h"
#include "shared/frontend/branding.h"
#include "offline/rosters/roster_upgrade.h"
#include "offline/mods/mods.h"
#include "online/client/profile/name_tags.h"
#include "online/client/spectating/spectate_ui_assets.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
namespace nhl::branding {
namespace {
using Bytes = std::vector<uint8_t>;
using Microsoft::WRL::ComPtr;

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
// Files read while the generated files are made (see InputsStamp), else null.
thread_local std::vector<std::filesystem::path> *g_inputs = nullptr;
std::filesystem::path g_menu_root;
// The menu notification's ranked line (StartWelcomeFetch), when one was asked for.
std::future<std::optional<std::string>> g_ranked_message;
Bytes Read(const std::filesystem::path &path) {
  if (g_inputs)
    g_inputs->push_back(path);
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file || file.tellg() < 0 || file.tellg() > 64 * 1024 * 1024)
    throw std::runtime_error("missing or oversized logo template");
  Bytes bytes(size_t(file.tellg()));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char *>(bytes.data()), bytes.size()))
    throw std::runtime_error("logo template read failed");
  return bytes;
}
// A game file as the loose tree serves it: <game>/_mods/<rel> when the menu or
// roster tools replaced it (the team logo archives), else _compiled/<rel>.
std::string RelText(const std::filesystem::path &rel) {
  const auto u8 = rel.generic_u8string();
  return std::string(u8.begin(), u8.end());
}
Bytes Source(const std::filesystem::path &root, const std::filesystem::path &rel) {
  // A player mod (<game>/mods, offline/mods/mods.h) first: RinkSide's patches then go on top of its file.
  if (g_inputs)
    for (const auto &mod_root : nhl::mods::FileRoots())
      g_inputs->push_back(mod_root / rel);
  if (const auto mod = nhl::mods::Find(RelText(rel)))
    return Read(*mod);
  const auto mod = root.parent_path() / "_mods" / rel;
  if (g_inputs)
    g_inputs->push_back(mod); // a mod added later changes the source too
  std::error_code ec;
  return Read(std::filesystem::is_regular_file(mod, ec) ? mod : root / rel);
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
  if (input.size() < 16 || Word(input, 0) != 0x42494746 || Word(input, 8) > 256)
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
// Byte offset of element (x, y) in an Xbox 360 tiled 2D texture: pitch in
// elements (blocks for DXT), 2^log2_bytes bytes per element. Same equation as
// the SDK's texture_util::GetTiledOffset2D.
size_t Tiled(unsigned x, unsigned y, unsigned pitch, unsigned log2_bytes) {
  const auto macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (log2_bytes + 7);
  const auto micro = ((x & 7) + ((y & 6) << 2)) << log2_bytes;
  const auto o = macro + ((micro & ~15u) << 1) + (micro & 15) +
                 ((y & 8) << (3 + log2_bytes)) + ((y & 1) << 4);
  return ((o & ~511u) << 3) + ((o & 448) << 2) + (o & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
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
                       dst = 96 + Tiled(x, y, 128, 4);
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
  return Repack(original, entries);
}
// PRESS START's EA copyright line: its binding is blanked. Leave the copyright
// field and logo bindings independent. An empty localization key resolves to
// empty text.
void WithoutCopyright(std::vector<Entry> &entries) {
  for (auto &entry : entries)
    if (entry.name == "1") {
      auto constants = Unpack(entry.bytes);
      const std::string field = "TitleScreen_Copyright";
      auto found = std::search(constants.begin(), constants.end(),
                               field.begin(), field.end());
      if (found == constants.end())
        throw std::runtime_error("title copyright binding not found");
      std::fill(found, found + field.size(), 0);
      entry.bytes = Pack(constants);
    }
}
// The menus' music only starts once a movie has played (the EA SPORTS logo movie
// between LEGAL and PRESS START, else a game's matchup intro), so that movie step
// stays but shows nothing: the logo movie file is replaced by the 1.7 s replay
// wipe (no sound) and the bootflow plays it at _alpha 0. An unbound movie (the
// "no bootflow movies" path) left the title and menus silent until a game; a
// hidden (_visible false) player never starts its movie; a missing movie file or
// one cut to a few frames hangs the bootflow before PRESS START.
//
// bootflowEventHandler's Handle_AdvanceBootflowScreen, after
// mcMoviePlayer.playVideo(...):  m_bootflowLevel.mcMoviePlayer._visible = true;
// becomes                        m_bootflowLevel.mcMoviePlayer._alpha = 0;
Bytes WithInvisibleBootMovie(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("bootflow framework scripts missing");
  auto actions = Unpack(apt->bytes);
  const auto pool = Unpack(constants->bytes);
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x8A, "_alpha"}, {0xE2, "_visible"}, {0x2A0, "m_bootflowLevel"},
           {0x2B1, "mcMoviePlayer"}, {0x2C6, "playVideo"}}) {
    const size_t record = 32 + index * 8;
    if (record + 8 > pool.size())
      throw std::runtime_error("unexpected bootflow dictionary");
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected bootflow dictionary");
  }
  // PushConstW playVideo, CallMethodPop, PushConstW m_bootflowLevel, GetVariable,
  // PushConstW mcMoviePlayer, GetMember, PushConst _visible, PushTrue, SetMember, Jump
  const Bytes visible = {0xA3, 0x02, 0xC6, 0x5D, 0xA3, 0x02, 0xA0, 0x1C, 0xA3,
                         0x02, 0xB1, 0x4E, 0xA2, 0xE2, 0x73, 0x4F, 0x99};
  const auto found = std::search(actions.begin(), actions.end(), visible.begin(), visible.end());
  if (found == actions.end() ||
      std::search(found + 1, actions.end(), visible.begin(), visible.end()) != actions.end())
    throw std::runtime_error("bootflow movie visibility not found");
  // PushConst _alpha, PushZero (same length as PushConst _visible, PushTrue)
  found[13] = 0x8A;
  found[14] = 0x59;
  apt->bytes = Pack(actions);
  return Repack(original, entries);
}

// Main-menu notification copy is supplied by tips and online dynamic messages.
// Normalize it at UpdateBanner, before either source can display a promotion.
Bytes WithWelcomeMessage(const Bytes &original, const std::string &text) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("menu notification scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  // Reuse UpdateBanner's diagnostic-only string slot for the welcome literal.
  // Validate the dictionary indices used below against the supported template.
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x03, "mBIsBeAPro"}, {0x0F, ""}, {0x8B, "UpdateBanner"}, {0x8C, "TITLE"},
           {0x8D, "MESSAGE"}, {0x9B, "objMessage.MESSAGE "},
           {0xD4, "BUTTON"}, {0xA2, "BUTTON_MC"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected menu notification dictionary");
  }
  const Bytes trace = {0xAE, 0x00, 0xA2, 0x8B, 0x47, 0x26,
                       0xA2, 0x99, 0xAE, 0x0D, 0x47, 0x26,
                       0xA2, 0x9A, 0xB9, 0x02, 0xAF, 0x8C, 0x47, 0x26,
                       0xA2, 0x9B, 0xB9, 0x02, 0xAF, 0x8D, 0x47, 0x26};
  const Bytes welcome = {
      0xAE, 0x03, 0x9D, 0x00, 0x00, 0x00, 0x00, 0x14, // Be a Pro: skip this patch
      0xB9, 0x02, 0x4C, 0xA2, 0x8D, 0xA2, 0x9B, 0x4F, // MESSAGE = welcome
      0x4C, 0xA2, 0xA2, 0x75, 0x4F,                   // BUTTON_MC = null (no link)
      0xA2, 0xD4, 0x75, 0x4F,                         // BUTTON = null: no hidden tuner action on Y
      0xB9, 0x02, 0x17};                              // balanced padding
  const auto found = std::search(actions.begin(), actions.end(), trace.begin(), trace.end());
  if (found == actions.end() || (found - actions.begin()) % 4 != 0 ||
      welcome.size() != trace.size() ||
      std::search(found + 1, actions.end(), trace.begin(), trace.end()) != actions.end())
    throw std::runtime_error("menu notification UpdateBanner not found");
  std::copy(welcome.begin(), welcome.end(), found);
  Store(pool, 32 + 0x9B * 8 + 4, uint32_t(pool.size()));
  pool.insert(pool.end(), text.begin(), text.end());
  pool.push_back(0);
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}

// Small APT assembler: labels and aligned branch / StoreRegister encodings,
// positioned at `base` in the action stream (alignment is absolute).
class Asm {
public:
  explicit Asm(size_t base) : base_(base) {}
  Asm &operator()(std::initializer_list<uint8_t> ops) {
    code_.insert(code_.end(), ops);
    return *this;
  }
  unsigned Label() {
    labels_.push_back(SIZE_MAX);
    return unsigned(labels_.size() - 1);
  }
  void Bind(unsigned label) { labels_.at(label) = code_.size(); }
  void BindAt(unsigned label, size_t offset) { labels_.at(label) = offset; }
  void Branch(uint8_t op, unsigned label) {  // 0x99 jump, 0x9D if (pops)
    code_.push_back(op);
    Align();
    fixups_.push_back({code_.size(), label});
    code_.insert(code_.end(), 4, 0);
  }
  void Store(unsigned reg) {  // StoreRegister then Pop
    code_.push_back(0x87);
    Align();
    for (int shift = 24; shift >= 0; shift -= 8) code_.push_back(uint8_t(reg >> shift));
    code_.push_back(0x17);
  }
  void Raw(std::span<const uint8_t> bytes) { code_.insert(code_.end(), bytes.begin(), bytes.end()); }
  void Align() {
    while ((base_ + code_.size()) % 4) code_.push_back(0);
  }
  Bytes Finish(size_t size) {
    if (code_.size() > size)
      throw std::runtime_error("team-select user display does not fit");
    for (const auto &[at, label] : fixups_) {
      if (labels_.at(label) == SIZE_MAX)
        throw std::runtime_error("unbound team-select label");
      const auto delta = uint32_t(int32_t(labels_[label]) - int32_t(at + 4));
      for (int i = 0; i < 4; ++i) code_[at + i] = uint8_t(delta >> (24 - 8 * i));
    }
    code_.resize(size, 0x17);  // unreachable padding
    return code_;
  }
  size_t size() const { return code_.size(); }

private:
  size_t base_;
  Bytes code_;
  std::vector<size_t> labels_;
  std::vector<std::pair<size_t, unsigned>> fixups_;
};

// The save system's boot flow shows the Xbox 360 autosave notice (localized
// SL_AutoSaveAlwaysOn, one "Okay" button) through Handle_DialogBox. Answer it as
// its Okay button does (saveload's own boot callbacks do the same), without
// showing it; every other dialog is shown as before. Room comes from the
// handler's entry traces and from building its popup object in one InitObject.
Bytes WithoutAutosaveNotice(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("save-load scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x00, "msgID"}, {0x01, "gGetLastUILevel"}, {0x05, "gSLM"}, {0x0E, "IsActive"},
           {0x0F, "WARNING! NOT EXPECTING DIALOG FOR SAVE/LOAD OPERATIONS"},
           {0x14, "strId"}, {0x15, "message"}, {0x16, "isMessageLocalize"},
           {0x18, "localizeButtons"}, {0x19, "nButtons"}, {0x1A, "defaultBtn"},
           {0x1D, "Handle_DialogBox::[text, options, defaultBtn] = "}, {0x1E, "options"},
           {0x1F, "Object"}, {0x20, "length"}, {0x24, "ION_SaveLoad"},
           {0x25, "NotifyUserSelection"}, {0x99, "GetActiveControllerID"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected save-load dictionary");
  }
  // Handle_DialogBox(text: r7, arrOptions: r5, defaultBtn: r8), _global in r1:
  //   trace("Handle_DialogBox::..." + [defaultBtn, options, text]);
  //   if (!gSLM.IsActive()) trace("WARNING! ...");
  //   r6 = gGetLastUILevel(); r3 = new Object(); r4 = arrOptions.length;
  //   r3.strId = msgID; r3.isMessageLocalize = true; r3.localizeButtons = false;
  //   r3.message = text; r3.nButtons = r4; r3.defaultBtn = defaultBtn;
  const Bytes entry = {
      0xA2, 0x1D, 0xB9, 0x08, 0xAE, 0x1E, 0xB9, 0x07, 0xB5, 0x03, 0x42, 0x47, 0x26,
      0x59, 0xB9, 0x01, 0xAF, 0x05, 0xA2, 0x0E, 0x52, 0x12, 0x12, 0x9D, 0, 0, 0, 3,
      0xA2, 0x0F, 0x26, 0x59, 0xB9, 0x01, 0xA2, 0x01, 0x52, 0x87, 0, 0, 0, 0, 0, 6,
      0x17, 0x59, 0xA2, 0x1F, 0x40, 0x87, 0, 0, 0, 0, 0, 3, 0x17, 0xB9, 0x05, 0xAF,
      0x20, 0x87, 0, 0, 0, 0, 0, 4, 0x17, 0xB9, 0x03, 0xA2, 0x14, 0xAE, 0x00, 0x4F,
      0xB9, 0x03, 0xA2, 0x16, 0x73, 0x4F, 0xB9, 0x03, 0xA2, 0x18, 0x74, 0x4F, 0xB9, 0x03,
      0xA2, 0x15, 0xB9, 0x07, 0x4F, 0xB9, 0x03, 0xA2, 0x19, 0xB9, 0x04, 0x4F, 0xB9, 0x03,
      0xA2, 0x1A, 0xB9, 0x08, 0x4F};
  const auto found = std::search(actions.begin(), actions.end(), entry.begin(), entry.end());
  if (found == actions.end() || (found - actions.begin()) % 4 != 0 ||
      std::search(found + 1, actions.end(), entry.begin(), entry.end()) != actions.end())
    throw std::runtime_error("save-load dialog handler not found");
  Asm a(found - actions.begin());
  const unsigned shown = a.Label();
  // if (text == ltxt("SL_AutoSaveAlwaysOn")) {
  //   ION_SaveLoad.NotifyUserSelection(0, gSLM.GetActiveControllerID()); return 0; }
  a({0xB9, 0x07, 0xA2, 0x1D, 0x5A, 0xB9, 0x01, 0xA2, 0x0F, 0x52, 0x49, 0x12});
  a.Branch(0x9D, shown);
  a({0x59, 0xB9, 0x01, 0xAF, 0x05, 0xA2, 0x99, 0x52,
     0x59, 0xB5, 0x02, 0xB9, 0x01, 0xAF, 0x24, 0xB2, 0x25, 0x59, 0x3E});
  a.Bind(shown);
  a({0x59, 0xB9, 0x01, 0xA2, 0x01, 0x52});  // r6 = gGetLastUILevel()
  a.Store(6);
  a({0xB9, 0x05, 0xAF, 0x20});  // r4 = arrOptions.length
  a.Store(4);
  // r3 = {strId: msgID, isMessageLocalize: true, localizeButtons: false,
  //       message: text, nButtons: r4, defaultBtn: defaultBtn}
  a({0xA2, 0x14, 0xAE, 0x00, 0xA2, 0x16, 0x73, 0xA2, 0x18, 0x74, 0xA2, 0x15, 0xB9, 0x07,
     0xA2, 0x19, 0xB9, 0x04, 0xA2, 0x1A, 0xB9, 0x08, 0xB5, 0x06, 0x43});
  a.Store(3);
  while (a.size() + 2 <= entry.size()) a({0x59, 0x17});  // executed: balanced no-ops
  if (a.size() != entry.size())
    throw std::runtime_error("save-load dialog patch does not fit");
  const Bytes code = a.Finish(entry.size());
  std::copy(code.begin(), code.end(), found);
  // The trace-only strings become the notice's key and the localizer's name.
  for (const auto &[index, text] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x1D, "SL_AutoSaveAlwaysOn"}, {0x0F, "ltxt"}}) {
    Store(pool, 32 + index * 8 + 4, uint32_t(pool.size()));
    pool.insert(pool.end(), text, text + std::strlen(text) + 1);
  }
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}

// "Apt Data:1:8" archives (team select) take no EA dictionary opcodes: values
// come only from Push (0x96), whose operands are records of the constant file
// that the loader hands out in stream order. A record is (kind, value): 3
// undefined, 4 register, 5 boolean, 6 zero, 7 integer, 8 the string record of
// that index.
struct Literal {
  uint32_t kind, value;
};
constexpr Literal Undef() { return {3, 0}; }
constexpr Literal Reg(uint32_t n) { return {4, n}; }
constexpr Literal Bool(bool b) { return {5, b}; }
constexpr Literal Int(uint32_t n) { return {n ? 7u : 6u, n}; }
constexpr Literal Str(uint32_t record) { return {8, record}; }

class PushAsm : public Asm {
public:
  using Asm::Asm;
  void Push(std::initializer_list<Literal> items) {
    (*this)({0x96});
    Align();
    sites_.push_back({size(), unsigned(literals_.size()), unsigned(items.size())});
    (*this)({0, 0, 0, 0, 0, 0, 0, 0});  // count, array: filled by Link
    literals_.insert(literals_.end(), items.begin(), items.end());
  }
  // Points each Push at consecutive records from `first`, its array words at
  // `arrays` (+4 per literal), and writes those arrays into `actions`.
  void Link(Bytes &code, Bytes &actions, uint32_t first, size_t arrays) const {
    for (const auto &[at, offset, count] : sites_) {
      nhl::branding::Store(code, at, count);  // the free Store, not Asm::Store
      nhl::branding::Store(code, at + 4, uint32_t(arrays + 4 * offset));
      for (unsigned i = 0; i < count; ++i)
        nhl::branding::Store(actions, arrays + 4 * (offset + i), first + offset + i);
    }
  }
  const std::vector<Literal> &literals() const { return literals_; }

private:
  struct Site {
    size_t at;
    unsigned offset, count;
  };
  std::vector<Site> sites_;
  std::vector<Literal> literals_;
};

// _UpdateUserDisplay in 1:8 form, with each team panel's name styled. Registers:
// 1 this, 2 _global, 3 side, 4 name / guest index, 5 group then name field,
// 6 guest total then server attributes, 7 user count. Both sides (versus has
// two) are always drawn. String record numbers are checked by
// WithRankedPlayerNames; 0xCE / 0x4E / 0x11A are renamed RS_displayName /
// RS_nameColor / textColor.
void UserDisplayV8(PushAsm &a, size_t size) {
  constexpr uint8_t kGetMember = 0x4E, kSetMember = 0x4F, kCallMethod = 0x52, kPop = 0x17,
                    kNot = 0x12, kLess = 0x48, kInc = 0x50, kAdd = 0x47, kDup = 0x4C,
                    kGetVar = 0x1C, kSub = 0x0B, kIf = 0x9D, kJump = 0x99;
  const unsigned loop = a.Label(), end = a.Label(), users = a.Label(), guests = a.Label(),
                 counted = a.Label(), style = a.Label(), label = a.Label(), next = a.Label();
  a.BindAt(end, size);
  a.Push({Int(0)});
  a.Store(3);
  a.Bind(loop);  // while (side < 2)
  a.Push({Reg(3), Int(2)});
  a({kLess, kNot});
  a.Branch(kIf, end);
  a.Push({Reg(3), Int(1), Reg(1), Str(0x44)});  // group = this.mSession.GetGroupAtIndex(side)
  a({kGetMember});
  a.Push({Str(0xBC)});
  a({kCallMethod});
  a.Store(5);
  a.Push({Int(0), Reg(5), Str(0xFF)});  // users = group.GetUserCount()
  a({kCallMethod});
  a.Store(7);
  a.Push({Int(0), Reg(7)});
  a({kLess});
  a.Branch(kIf, users);
  // Empty side: this._SetGuestVisibility(side, false); name = ltxt("OSDK_WAIT_FOR_OPP")
  a.Push({Bool(false), Reg(3), Int(2), Reg(1), Str(0x222)});
  a({kCallMethod, kPop});
  a.Push({Str(0x220), Int(1), Reg(2), Str(0xA3)});
  a({kCallMethod});
  a.Store(4);
  a.Branch(kJump, style);
  // Users: total their guests; _SetGuestText(side, total); _SetGuestVisibility(side, true);
  // name = group.GetUserAtIndex(0).GetName()
  a.Bind(users);
  a.Push({Int(0), Int(0)});
  a.Store(4);
  a.Store(6);
  a.Bind(guests);
  a.Push({Reg(4), Reg(7)});
  a({kLess, kNot});
  a.Branch(kIf, counted);
  a.Push({Reg(6), Int(0), Reg(4), Int(1), Reg(5), Str(0x19D)});
  a({kCallMethod});
  a.Push({Str(0x223)});
  a({kCallMethod, kAdd});
  a.Store(6);
  a.Push({Reg(4)});
  a({kInc});
  a.Store(4);
  a.Branch(kJump, guests);
  a.Bind(counted);
  a.Push({Reg(6), Reg(3), Int(2), Reg(1), Str(0x224)});
  a({kCallMethod, kPop});
  a.Push({Bool(true), Reg(3), Int(2), Reg(1), Str(0x222)});
  a({kCallMethod, kPop});
  a.Push({Int(0), Int(0), Int(1), Reg(5), Str(0x19D)});
  a({kCallMethod});
  a.Push({Str(0xC0)});
  a({kCallMethod});
  a.Store(4);
  // attributes = osdk.api.Adaptor.GetPreGame().GetServerPlayerAttributes(name)
  a.Bind(style);
  a.Push({Reg(4), Int(1), Int(0), Str(0x31)});
  a({kGetVar});
  a.Push({Str(0x32)});
  a({kGetMember});
  a.Push({Str(0x33)});
  a({kGetMember});
  a.Push({Str(0x34)});
  a({kCallMethod});
  a.Push({Str(0xC1)});
  a({kCallMethod});
  a.Store(6);
  a.Push({Reg(1), Str(0x91)});  // field = this.mTeamPanels[side].txtUserName
  a({kGetMember});
  a.Push({Reg(3)});
  a({kGetMember});
  a.Push({Str(0x236)});
  a({kGetMember});
  a.Store(5);
  // field.text = attributes.RS_displayName || name
  a.Push({Reg(5), Str(0xA1), Reg(6), Str(0xCE)});
  a({kGetMember, kDup});
  a.Branch(kIf, label);
  a({kPop});
  a.Push({Reg(4)});
  a.Bind(label);
  a({kSetMember});
  // if (attributes.RS_nameColor) field.textColor = attributes.RS_nameColor - 0
  a.Push({Reg(6), Str(0x4E)});
  a({kGetMember, kNot});
  a.Branch(kIf, next);
  a.Push({Reg(5), Str(0x11A), Reg(6), Str(0x4E)});
  a({kGetMember});
  a.Push({Int(0)});
  a({kSub, kSetMember});
  a.Bind(next);
  a.Push({Reg(3)});
  a({kInc});
  a.Store(3);
  a.Branch(kJump, loop);
}

// panel[side].txtUserName: the server's label (name and Elo or placement) and the
// rank / role text color published by the Blaze server (RankedPlayerDisplay).
Bytes WithRankedPlayerNames(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("team-select scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  if (actions.size() < 16 || std::memcmp(actions.data(), "Apt Data:1:8", 12) != 0)
    throw std::runtime_error("unexpected team-select APT version");
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x31, "osdk"}, {0x32, "api"}, {0x33, "Adaptor"}, {0x34, "GetPreGame"}, {0x44, "mSession"},
           {0x91, "mTeamPanels"}, {0xA1, "text"}, {0xA3, "ltxt"}, {0xBC, "GetGroupAtIndex"},
           {0xC0, "GetName"}, {0xC1, "GetServerPlayerAttributes"}, {0xFF, "GetUserCount"},
           {0x19D, "GetUserAtIndex"}, {0x220, "OSDK_WAIT_FOR_OPP"},
           {0x222, "_SetGuestVisibility"}, {0x223, "GetGuestCount"},
           {0x224, "_SetGuestText"}, {0x236, "txtUserName"},
           // Trace-only text, renamed to the tag keys.
           {0xCE, "Right side team: "}, {0x4E, ", hut game mode"},
           {0x11A, "menu is not active"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected team-select dictionary");
  }
  const Bytes update_start = {0x96, 0, 0, 0, 0, 0, 0, 3, 0, 1, 0xD8, 0xEC, 0x4E,
                              0x96, 0, 0, 0, 0, 0, 1, 0, 1, 0xD8, 0xF8, 0x52, 0x87};
  constexpr size_t update_size = 0x21C;
  const auto update = std::search(actions.begin(), actions.end(), update_start.begin(),
                                  update_start.end());
  const size_t user_display = update - actions.begin();
  if (update == actions.end() || user_display % 4 != 0 ||
      std::search(update + 1, actions.end(), update_start.begin(), update_start.end()) !=
          actions.end() ||
      Word(actions, user_display - 12) != update_size ||
      Word(actions, user_display - 20) != 0x00090129)
    throw std::runtime_error("team-select user display not found");
  constexpr unsigned update_first = 5468, update_count = 81;
  const unsigned count = Word(pool, 24);
  if (count != 7870 || 32 + size_t(count) * 8 > pool.size())
    throw std::runtime_error("unexpected team-select literal table");
  // Where every record is consumed (the position of its word in a Push array).
  std::vector<size_t> refs(count, actions.size());
  for (size_t p = 0; p + 12 < actions.size(); ++p) {
    if (actions[p] != 0x96 && actions[p] != 0x88) continue;
    const size_t header = (p + 4) & ~size_t(3);
    const unsigned n = Word(actions, header), array = Word(actions, header + 4);
    if (!n || n > count || array % 4 || array > actions.size() ||
        size_t(n) * 4 > actions.size() - array) continue;
    const unsigned first = Word(actions, array);
    if (first > count - n) continue;
    bool sequential = true;
    for (unsigned i = 0; i < n; ++i)
      if (Word(actions, array + i * 4) != first + i) { sequential = false; break; }
    if (!sequential) continue;
    for (unsigned i = 0; i < n; ++i) {
      const size_t at = array + i * 4;
      if (refs[first + i] != actions.size() && refs[first + i] != at)
        throw std::runtime_error("ambiguous team-select literal reference");
      refs[first + i] = at;
    }
  }
  if (std::find(refs.begin(), refs.end(), actions.size()) != refs.end())
    throw std::runtime_error("incomplete team-select literal references");
  // The routine's 81 literals sit in one array block after the code.
  const size_t arrays = refs[update_first];
  for (unsigned i = 0; i < update_count; ++i)
    if (refs[update_first + i] != arrays + 4 * i)
      throw std::runtime_error("unexpected team-select literal arrays");
  PushAsm a(user_display);
  UserDisplayV8(a, update_size);
  const auto &literals = a.literals();
  if (literals.size() > update_count)
    throw std::runtime_error("team-select user display uses too many literals");
  const unsigned removed = update_count - unsigned(literals.size());
  Bytes code = a.Finish(update_size);
  // Later Pushes take the records after ours; their numbers drop by `removed`.
  for (unsigned i = update_first + update_count; i < count; ++i)
    Store(actions, refs[i], i - removed);
  a.Link(code, actions, update_first, arrays);
  if (code.size() > actions.size() - user_display) // a _mods copy may cut the function short
    throw std::runtime_error("team-select user display runs past the script");
  std::copy(code.begin(), code.end(), actions.begin() + user_display);
  Bytes records;
  for (const auto &[kind, value] : literals) {
    records.resize(records.size() + 8);
    Store(records, records.size() - 8, kind);
    Store(records, records.size() - 4, value);
  }
  const auto at = pool.begin() + 32 + update_first * 8;
  pool.erase(at, at + update_count * 8);
  pool.insert(pool.begin() + 32 + update_first * 8, records.begin(), records.end());
  Store(pool, 24, count - removed);
  for (unsigned i = 0; i < count - removed; ++i) {
    const size_t record = 32 + i * 8;
    if (Word(pool, record) == 1) {
      const unsigned offset = Word(pool, record + 4);
      if (offset < 32 + count * 8)
        throw std::runtime_error("unexpected team-select string offset");
      Store(pool, record + 4, offset - removed * 8);
    }
  }
  for (const auto &[index, key] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0xCE, "RS_displayName"}, {0x4E, "RS_nameColor"}, {0x11A, "textColor"}}) {
    Store(pool, 32 + index * 8 + 4, uint32_t(pool.size()));
    pool.insert(pool.end(), key, key + std::strlen(key) + 1);
  }
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}

void Write(const std::filesystem::path &output, const Bytes &bytes);

// --- EA logos in menus and broadcast overlays --------------------------------
// Each slot is one XPR2 texture inside a frontend BIG. The EA art in it is
// erased and the RinkSide art is drawn into the same footprint (the opaque
// bounding box of the original), so animations built from several frames,
// like the spinning roundels, keep their motion.
struct Image {
  unsigned w = 0, h = 0;
  Bytes rgba; // straight alpha
  uint8_t *at(unsigned x, unsigned y) { return &rgba[(size_t(y) * w + x) * 4]; }
};
void Check(HRESULT hr) {
  if (FAILED(hr))
    throw std::runtime_error("RinkSide art decode failed");
}
class Art {
public:
  explicit Art(unsigned resource) {
    auto module = GetModuleHandleW(nullptr);
    const auto found =
        FindResourceW(module, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
    if (!found)
      throw std::runtime_error("RinkSide art resource missing");
    const DWORD length = SizeofResource(module, found);
    auto data = static_cast<BYTE *>(LockResource(LoadResource(module, found)));
    if (!data || !length)
      throw std::runtime_error("invalid RinkSide art resource");
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                           CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory_)));
    ComPtr<IWICStream> stream;
    Check(factory_->CreateStream(&stream));
    Check(stream->InitializeFromMemory(data, length));
    ComPtr<IWICBitmapDecoder> decoder;
    Check(factory_->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder));
    ComPtr<IWICBitmapFrameDecode> frame;
    Check(decoder->GetFrame(0, &frame));
    ComPtr<IWICFormatConverter> converter;
    Check(factory_->CreateFormatConverter(&converter));
    Check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPRGBA,
                                WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom));
    // The art carries a faint, nearly transparent haze around the logo that
    // would darken whatever it is drawn over: clear it. Then trim the
    // transparent margin so the art's own edges meet the footprint.
    UINT w, h;
    Check(converter->GetSize(&w, &h));
    pixels_.resize(size_t(w) * h * 4);
    Check(converter->CopyPixels(nullptr, w * 4, UINT(pixels_.size()), pixels_.data()));
    for (size_t i = 0; i < pixels_.size(); i += 4)
      if (pixels_[i + 3] <= 24)
        std::fill_n(&pixels_[i], 4, uint8_t(0));
    const auto &all = pixels_;
    WICRect box{INT(w), INT(h), 0, 0};
    for (UINT y = 0; y < h; ++y)
      for (UINT x = 0; x < w; ++x)
        if (all[(size_t(y) * w + x) * 4 + 3] > 24) {
          box.X = std::min(box.X, INT(x));
          box.Y = std::min(box.Y, INT(y));
          box.Width = std::max(box.Width, INT(x) + 1);
          box.Height = std::max(box.Height, INT(y) + 1);
        }
    if (box.Width <= box.X)
      throw std::runtime_error("RinkSide art is empty");
    box.Width -= box.X;
    box.Height -= box.Y;
    ComPtr<IWICBitmap> bitmap;
    Check(factory_->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPRGBA, w * 4,
                                           UINT(pixels_.size()), pixels_.data(),
                                           &bitmap));
    ComPtr<IWICBitmapClipper> clipper;
    Check(factory_->CreateBitmapClipper(&clipper));
    Check(clipper->Initialize(bitmap.Get(), &box));
    source_ = clipper;
    width_ = unsigned(box.Width);
    height_ = unsigned(box.Height);
  }
  double aspect() const { return double(width_) / height_; }
  Image Draw(unsigned w, unsigned h, bool white) const {
    ComPtr<IWICBitmapScaler> scaler;
    Check(factory_->CreateBitmapScaler(&scaler));
    Check(scaler->Initialize(source_.Get(), w, h, WICBitmapInterpolationModeFant));
    // The scaler may hand back its own channel order (BGRA); pin it to RGBA.
    ComPtr<IWICFormatConverter> rgba;
    Check(factory_->CreateFormatConverter(&rgba));
    Check(rgba->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPRGBA,
                           WICBitmapDitherTypeNone, nullptr, 0,
                           WICBitmapPaletteTypeCustom));
    Image out{w, h, Bytes(size_t(w) * h * 4)};
    Check(rgba->CopyPixels(nullptr, w * 4, UINT(out.rgba.size()), out.rgba.data()));
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
      const unsigned a = out.rgba[i + 3];
      for (unsigned c = 0; c < 3; ++c)
        out.rgba[i + c] =
            white ? 255 : uint8_t(a ? std::min(255u, out.rgba[i + c] * 255 / a) : 0);
    }
    return out;
  }

private:
  ComPtr<IWICImagingFactory> factory_;
  ComPtr<IWICBitmapSource> source_;
  Bytes pixels_; // premultiplied RGBA, haze cleared
  unsigned width_ = 0, height_ = 0;
};

// Xenos texture formats handled here (fetch constant dword 1, low 6 bits).
constexpr unsigned kDxt1 = 0x12, kDxt3 = 0x13, kDxt5 = 0x14, kArgb = 0x06;
struct Layout {
  unsigned format;
  size_t data;          // offset of the base level in the buffer
  unsigned w, h, pitch; // pitch in elements (4x4 blocks for DXT)
  unsigned pitch_div32 = 0, max_level = 0;
  bool packed = false;  // mips 16 texels and smaller share one packed tail
  size_t mips = 0;      // offset of mip level 1 in the buffer (0: no mips)
  size_t size = 0;      // .rx2 only: bytes of the base level plus mips
  unsigned bytes() const { return format == kDxt1 ? 8 : format == kArgb ? 4 : 16; }
  unsigned log2_bytes() const { return format == kDxt1 ? 3 : format == kArgb ? 2 : 4; }
  bool blocks() const { return format != kArgb; }
};
// From the texture fetch constant whose dword 0 is at `fetch`.
Layout FromFetch(const Bytes &t, size_t fetch, size_t data) {
  const uint32_t d0 = Word(t, fetch), d1 = Word(t, fetch + 4), d2 = Word(t, fetch + 8);
  const unsigned format = d1 & 0x3F, endian = (d1 >> 6) & 3;
  if (!(d0 >> 31) || !(((format == kDxt1 || format == kDxt3 || format == kDxt5) && endian == 1) ||
                       (format == kArgb && endian == 2)))
    throw std::runtime_error("unsupported texture format");
  Layout l{format, data, (d2 & 0x1FFF) + 1, ((d2 >> 13) & 0x1FFF) + 1, 0};
  const unsigned wide = l.blocks() ? (l.w + 3) / 4 : l.w;
  l.pitch_div32 = (d0 >> 22) & 0x1FF;
  l.pitch = std::max(l.pitch_div32 * 32 / (l.blocks() ? 4 : 1), (wide + 31) & ~31u);
  l.max_level = (Word(t, fetch + 16) >> 6) & 15;
  l.packed = (Word(t, fetch + 20) >> 11) & 1;
  return l;
}
Layout Describe(const Bytes &t) {
  if (t.size() < 96 || Word(t, 0) != 0x58505232 || Word(t, 4) != 84)
    throw std::runtime_error("not an XPR2 texture");
  return FromFetch(t, 0x48, 96);
}
// DXT blocks are stored with their 16-bit words byte-swapped (endian 8in16).
// `a` is the DXT5 alpha half (nullptr for DXT1), `c` the colour half.
void DecodeBlock(const uint8_t *a, const uint8_t *c, Image &img, unsigned bx,
                 unsigned by) {
  uint8_t alpha[8] = {255, 255, 255, 255, 255, 255, 255, 255};
  uint64_t ai = 0;
  if (a) {
    alpha[0] = a[0], alpha[1] = a[1];
    for (unsigned i = 2; i < 8; ++i)
      alpha[i] = alpha[0] > alpha[1]
                     ? uint8_t(((8 - i) * alpha[0] + (i - 1) * alpha[1]) / 7)
                     : i < 6 ? uint8_t(((6 - i) * alpha[0] + (i - 1) * alpha[1]) / 5)
                             : uint8_t(i == 6 ? 0 : 255);
    for (unsigned i = 0; i < 6; ++i)
      ai |= uint64_t(a[2 + i]) << (8 * i);
  }
  uint8_t color[4][3];
  unsigned ends[2];
  for (unsigned e = 0; e < 2; ++e) {
    const unsigned v = ends[e] = c[2 * e] | (c[1 + 2 * e] << 8);
    color[e][0] = uint8_t((v >> 11) * 255 / 31);
    color[e][1] = uint8_t(((v >> 5) & 63) * 255 / 63);
    color[e][2] = uint8_t((v & 31) * 255 / 31);
  }
  const bool three = !a && ends[0] <= ends[1]; // DXT1 3-colour + transparent mode
  for (unsigned k = 0; k < 3; ++k) {
    color[2][k] = uint8_t(three ? (color[0][k] + color[1][k]) / 2
                                : (2 * color[0][k] + color[1][k]) / 3);
    color[3][k] = uint8_t(three ? 0 : (color[0][k] + 2 * color[1][k]) / 3);
  }
  const uint32_t ci = c[4] | (c[5] << 8) | (c[6] << 16) | (uint32_t(c[7]) << 24);
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
    if (x >= img.w || y >= img.h)
      continue;
    auto p = img.at(x, y);
    const unsigned index = (ci >> (2 * i)) & 3;
    std::copy_n(color[index], 3, p);
    p[3] = three && index == 3 ? 0 : alpha[(ai >> (3 * i)) & 7];
  }
}
// Always the 4-colour mode, so DXT1 output is opaque.
void EncodeBlock(Image &img, unsigned bx, unsigned by, uint8_t *a, uint8_t *b) {
  float px[16][4] = {};
  float mean[3] = {}, weight = 0;
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = std::min(bx * 4 + (i & 3), img.w - 1),
                   y = std::min(by * 4 + (i >> 2), img.h - 1);
    const auto p = img.at(x, y);
    for (unsigned c = 0; c < 4; ++c)
      px[i][c] = p[c];
    const float w = p[3] ? 1.f : 0.f;
    for (unsigned c = 0; c < 3; ++c)
      mean[c] += px[i][c] * w;
    weight += w;
  }
  // Alpha: 8 interpolated levels between the block's extremes.
  if (a) {
    float amin = 255, amax = 0;
    for (auto &p : px)
      amin = std::min(amin, p[3]), amax = std::max(amax, p[3]);
    a[0] = uint8_t(amax);
    a[1] = uint8_t(amin);
    uint64_t ai = 0;
    for (unsigned i = 0; i < 16 && amax > amin; ++i) {
      const float t = (amax - px[i][3]) / (amax - amin) * 7;
      const unsigned step = unsigned(t + 0.5f);
      const unsigned index = step == 0 ? 0 : step == 7 ? 1 : step + 1;
      ai |= uint64_t(index) << (3 * i);
    }
    for (unsigned i = 0; i < 6; ++i)
      a[2 + i] = uint8_t(ai >> (8 * i));
  }
  // Colour: endpoints at the extremes along the principal axis.
  for (auto &m : mean)
    m = weight ? m / weight : 0;
  float axis[3] = {1, 1, 1}, cov[6] = {};
  for (auto &p : px)
    if (p[3]) {
      const float d[3] = {p[0] - mean[0], p[1] - mean[1], p[2] - mean[2]};
      cov[0] += d[0] * d[0], cov[1] += d[0] * d[1], cov[2] += d[0] * d[2];
      cov[3] += d[1] * d[1], cov[4] += d[1] * d[2], cov[5] += d[2] * d[2];
    }
  for (unsigned k = 0; k < 8; ++k) {
    const float n[3] = {cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                        cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                        cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
    const float len = std::max({std::abs(n[0]), std::abs(n[1]), std::abs(n[2])});
    if (len < 1e-3f)
      break;
    for (unsigned c = 0; c < 3; ++c)
      axis[c] = n[c] / len;
  }
  float lo = 1e9f, hi = -1e9f;
  for (auto &p : px)
    if (p[3]) {
      const float t = (p[0] - mean[0]) * axis[0] + (p[1] - mean[1]) * axis[1] +
                      (p[2] - mean[2]) * axis[2];
      lo = std::min(lo, t), hi = std::max(hi, t);
    }
  if (lo > hi)
    lo = hi = 0;
  auto pack = [&](float t) {
    unsigned v[3];
    for (unsigned c = 0; c < 3; ++c)
      v[c] = unsigned(std::clamp(mean[c] + axis[c] * t, 0.f, 255.f));
    return uint16_t(((v[0] * 31 + 127) / 255) << 11 | ((v[1] * 63 + 127) / 255) << 5 |
                    (v[2] * 31 + 127) / 255);
  };
  uint16_t c0 = pack(hi), c1 = pack(lo);
  if (c0 < c1)
    std::swap(c0, c1);
  b[0] = uint8_t(c0), b[1] = uint8_t(c0 >> 8), b[2] = uint8_t(c1), b[3] = uint8_t(c1 >> 8);
  uint8_t palette[4][3];
  const uint16_t ends[2] = {c0, c1};
  for (unsigned e = 0; e < 2; ++e) {
    palette[e][0] = uint8_t((ends[e] >> 11) * 255 / 31);
    palette[e][1] = uint8_t(((ends[e] >> 5) & 63) * 255 / 63);
    palette[e][2] = uint8_t((ends[e] & 31) * 255 / 31);
  }
  for (unsigned c = 0; c < 3; ++c) {
    palette[2][c] = uint8_t((2 * palette[0][c] + palette[1][c]) / 3);
    palette[3][c] = uint8_t((palette[0][c] + 2 * palette[1][c]) / 3);
  }
  uint32_t ci = 0;
  for (unsigned i = 0; i < 16 && c0 != c1; ++i) {
    unsigned best = 0;
    float best_d = 1e9f;
    for (unsigned k = 0; k < 4; ++k) {
      float d = 0;
      for (unsigned c = 0; c < 3; ++c)
        d += (px[i][c] - palette[k][c]) * (px[i][c] - palette[k][c]);
      if (d < best_d)
        best_d = d, best = k;
    }
    ci |= best << (2 * i);
  }
  for (unsigned i = 0; i < 4; ++i)
    b[4 + i] = uint8_t(ci >> (8 * i));
}
// One block of any DXT format (16-bit words already swapped to little endian).
// DXT3 is a 4-bit explicit alpha half followed by an always-4-colour half.
void DecodeAny(unsigned format, const uint8_t *block, Image &img, unsigned bx, unsigned by) {
  if (format == kDxt5)
    return DecodeBlock(block, block + 8, img, bx, by);
  if (format == kDxt1)
    return DecodeBlock(nullptr, block, img, bx, by);
  static const uint8_t opaque[8] = {255, 255};
  DecodeBlock(opaque, block + 8, img, bx, by);
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
    if (x < img.w && y < img.h)
      img.at(x, y)[3] = uint8_t(((block[i / 2] >> (4 * (i & 1))) & 15) * 17);
  }
}
void EncodeAny(unsigned format, Image &img, unsigned bx, unsigned by, uint8_t *block) {
  if (format == kDxt5)
    return EncodeBlock(img, bx, by, block, block + 8);
  if (format == kDxt1)
    return EncodeBlock(img, bx, by, nullptr, block);
  EncodeBlock(img, bx, by, nullptr, block + 8);
  std::fill_n(block, 8, uint8_t(0));
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = std::min(bx * 4 + (i & 3), img.w - 1),
                   y = std::min(by * 4 + (i >> 2), img.h - 1);
    block[i / 2] |= uint8_t(((img.at(x, y)[3] + 8) / 17) << (4 * (i & 1)));
  }
}
Image Decode(const Bytes &t, const Layout &l) {
  Image img{l.w, l.h, Bytes(size_t(l.w) * l.h * 4)};
  if (l.blocks()) {
    for (unsigned by = 0; by < (l.h + 3) / 4; ++by)
      for (unsigned bx = 0; bx < (l.w + 3) / 4; ++bx) {
        const size_t off = l.data + Tiled(bx, by, l.pitch, l.log2_bytes());
        uint8_t block[16];
        for (unsigned i = 0; i < l.bytes(); i += 2)
          block[i] = t.at(off + i + 1), block[i + 1] = t.at(off + i);
        DecodeAny(l.format, block, img, bx, by);
      }
  } else {
    for (unsigned y = 0; y < l.h; ++y)
      for (unsigned x = 0; x < l.w; ++x) {
        const size_t off = l.data + Tiled(x, y, l.pitch, 2);
        auto p = img.at(x, y);
        p[0] = t.at(off + 1), p[1] = t.at(off + 2), p[2] = t.at(off + 3);
        p[3] = t.at(off);
      }
  }
  return img;
}
// Re-encodes only the elements inside [x0, x1) x [y0, y1) (texels).
void Encode(Bytes &t, const Layout &l, Image &img, unsigned x0, unsigned y0,
            unsigned x1, unsigned y1) {
  if (l.blocks()) {
    for (unsigned by = y0 / 4; by < std::min((y1 + 3) / 4, (l.h + 3) / 4); ++by)
      for (unsigned bx = x0 / 4; bx < std::min((x1 + 3) / 4, (l.w + 3) / 4); ++bx) {
        const size_t off = l.data + Tiled(bx, by, l.pitch, l.log2_bytes());
        uint8_t block[16];
        EncodeAny(l.format, img, bx, by, block);
        for (unsigned i = 0; i < l.bytes(); i += 2)
          t.at(off + i) = block[i + 1], t.at(off + i + 1) = block[i];
      }
  } else {
    for (unsigned y = y0; y < std::min(y1, l.h); ++y)
      for (unsigned x = x0; x < std::min(x1, l.w); ++x) {
        const size_t off = l.data + Tiled(x, y, l.pitch, 2);
        const auto p = img.at(x, y);
        t.at(off) = p[3], t.at(off + 1) = p[0], t.at(off + 2) = p[1],
        t.at(off + 3) = p[2];
      }
  }
}

enum ArtId { kEmblem, kWordmark, kTitle, kZamboni, kGmConnected, kZamboniIcon };
enum class Fit {
  kStretch, // fill the EA art's footprint exactly (roundels, spin frames)
  kContain, // keep the art's proportions inside the footprint
  kPanel,   // keep the footprint's shape and colour, art inside it
  kBackdrop, // logo baked into an opaque picture: refill the clip from its
             // border, art inside it
  kTile,    // logo on a plain panel: repaint the clip in its border colour,
            // art inside it
  kErase,   // as kTile, without art
  kClear,   // fully transparent, without art
  kPlain,   // the clip filled with its outline's average colour, without art
  kDisc,    // centre-ice disc: the clip is the disc's inner square bound; the
            // disc is repainted (fill colour, or the colour just inside its
            // rim) and the art drawn inside
  kBareDisc, // as kDisc, without art: plain ice where the logo was
  kSplash,   // full-screen boot picture: rebuilt at twice its size (see Splash),
             // the clip refilled from its sides and the art centred on screen
};
struct Slot {
  const char *archive, *entry;
  ArtId art;
  Fit fit;
  bool white = false;   // single-colour art for single-colour originals
  unsigned clip[4] = {}; // x0, y0, x1, y1: only this part holds the logo
  unsigned area[4] = {}; // kBackdrop: the picture the clip sits in (default: all)
  uint32_t fill = 0;     // kDisc: 0xRRGGBB repaint colour (0: sample the rim)
  unsigned grow = 0;     // kContain: art at this % of the old logo's size (0: 100),
                         // left edge kept, within the clip
  bool lossless = false; // store the texture uncompressed (8888, no DXT blocks)
};
constexpr const char *kPause = "fe/ion/game/components/dataviz/pausemenuheader.big",
                     *kMatchup = "fe/ion/game/components/nhlmatchuppanel.big",
                     *kScore17 = "fe/ion/game/overlays/overlay_17.big",
                     *kScore27 = "fe/ion/game/overlays/overlay_27.big",
                     *kScore0 = "fe/ion/game/overlays/overlay_0.big",
                     *kScore1 = "fe/ion/game/overlays/overlay_1.big",
                     *kScore24 = "fe/ion/game/overlays/overlay_24.big",
                     *kScore28 = "fe/ion/game/overlays/overlay_28.big",
                     *kScore29 = "fe/ion/game/overlays/overlay_29.big",
                     *kScenario = "fe/ion/game/screens/playnow/loadingscreen/subscreens/"
                                  "subscreenscenariomodedescription.big",
                     *kSave = "rendering/boot/texlib_3.rx2";
const Slot kSlots[] = {
    // Main-menu title above the cup (independent of the press-start logo).
    {"fe/ion/game/components/menu.big", "118", kTitle, Fit::kClear},
    {"fe/ion/external/ion_sports07/components/ticker/logo/logo_ea.big", "3", kEmblem, Fit::kStretch},
    {"fe/ion/external/ion_sports07/components/ticker/logo/logo_ea.big", "7", kEmblem, Fit::kStretch},
    // Menu footer "EA SPORTS": the text fills the top 16 rows, a faded
    // reflection of it the rest. The RinkSide wordmark goes where the text
    // was, as tall as the menu shows (rows 0-17, 18 rows); the reflection is
    // cleared. (kErase smeared the text: it touches the texture's edges, which
    // kErase fills from.)
    {"fe/ion/external/ion_sports07/components/stdticker.big", "64", kWordmark, Fit::kContain,
     false, {0, 0, 128, 18}, {}, 0, 113, true},
    {"fe/ion/external/ion_sports07/components/stdticker.big", "64", kWordmark, Fit::kClear,
     false, {0, 18, 128, 32}},
    {kPause, "111", kEmblem, Fit::kStretch}, {kPause, "119", kEmblem, Fit::kStretch},
    {kPause, "123", kEmblem, Fit::kStretch}, {kPause, "127", kEmblem, Fit::kStretch},
    {kPause, "131", kEmblem, Fit::kStretch}, {kPause, "135", kEmblem, Fit::kStretch},
    {kPause, "139", kEmblem, Fit::kStretch}, {kPause, "141", kEmblem, Fit::kStretch},
    {kMatchup, "44", kEmblem, Fit::kStretch}, {kMatchup, "52", kEmblem, Fit::kStretch},
    {kMatchup, "56", kEmblem, Fit::kStretch}, {kMatchup, "60", kEmblem, Fit::kStretch},
    {kMatchup, "64", kEmblem, Fit::kStretch}, {kMatchup, "68", kEmblem, Fit::kStretch},
    {kMatchup, "72", kEmblem, Fit::kStretch}, {kMatchup, "74", kEmblem, Fit::kStretch},
    {kScore17, "42", kEmblem, Fit::kClear}, {kScore17, "45", kEmblem, Fit::kClear},
    {kScore17, "47", kEmblem, Fit::kClear}, {kScore17, "50", kEmblem, Fit::kClear},
    {kScore17, "54", kEmblem, Fit::kClear}, {kScore17, "58", kEmblem, Fit::kClear},
    {kScore17, "61", kEmblem, Fit::kClear}, {kScore17, "63", kEmblem, Fit::kClear},
    {"fe/ion/game/overlays/overlay_23.big", "22", kEmblem, Fit::kClear},
    {kScore27, "93", kEmblem, Fit::kClear}, {kScore27, "96", kEmblem, Fit::kClear},
    {kScore27, "98", kEmblem, Fit::kClear}, {kScore27, "101", kEmblem, Fit::kClear},
    {kScore27, "105", kEmblem, Fit::kClear}, {kScore27, "109", kEmblem, Fit::kClear},
    {kScore27, "112", kEmblem, Fit::kClear}, {kScore27, "114", kEmblem, Fit::kClear},
    {"fe/ion/game/overlays/overlay_33.big", "43", kWordmark, Fit::kPanel},
    {"fe/ion/game/screens/playnow/loadingscreen/loadingscreenhub.big", "59", kEmblem, Fit::kStretch},
    {"fe/ion/game/screens/playnow/loadingscreen/subscreens/subscreendynamicmsg.big", "15", kTitle, Fit::kContain},
    {"fe/ion/online/components/gameinfocomponent.big", "13", kEmblem, Fit::kContain, true, {0, 0, 95, 95}},
    // In-game scoreboards of the other broadcast styles: the same spinning
    // roundel, eight frames each.
    {kScore0, "124", kEmblem, Fit::kClear}, {kScore0, "127", kEmblem, Fit::kClear},
    {kScore0, "129", kEmblem, Fit::kClear}, {kScore0, "132", kEmblem, Fit::kClear},
    {kScore0, "136", kEmblem, Fit::kClear}, {kScore0, "140", kEmblem, Fit::kClear},
    {kScore0, "143", kEmblem, Fit::kClear}, {kScore0, "145", kEmblem, Fit::kClear},
    {kScore1, "86", kEmblem, Fit::kClear}, {kScore1, "94", kEmblem, Fit::kClear},
    {kScore1, "98", kEmblem, Fit::kClear}, {kScore1, "102", kEmblem, Fit::kClear},
    {kScore1, "106", kEmblem, Fit::kClear}, {kScore1, "110", kEmblem, Fit::kClear},
    {kScore1, "114", kEmblem, Fit::kClear}, {kScore1, "116", kEmblem, Fit::kClear},
    {kScore24, "49", kEmblem, Fit::kClear}, {kScore24, "52", kEmblem, Fit::kClear},
    {kScore24, "54", kEmblem, Fit::kClear}, {kScore24, "57", kEmblem, Fit::kClear},
    {kScore24, "61", kEmblem, Fit::kClear}, {kScore24, "65", kEmblem, Fit::kClear},
    {kScore24, "68", kEmblem, Fit::kClear}, {kScore24, "70", kEmblem, Fit::kClear},
    {kScore28, "34", kEmblem, Fit::kClear}, {kScore28, "37", kEmblem, Fit::kClear},
    {kScore28, "39", kEmblem, Fit::kClear}, {kScore28, "42", kEmblem, Fit::kClear},
    {kScore28, "46", kEmblem, Fit::kClear}, {kScore28, "50", kEmblem, Fit::kClear},
    {kScore28, "53", kEmblem, Fit::kClear}, {kScore28, "55", kEmblem, Fit::kClear},
    {kScore29, "54", kEmblem, Fit::kClear}, {kScore29, "57", kEmblem, Fit::kClear},
    {kScore29, "59", kEmblem, Fit::kClear}, {kScore29, "62", kEmblem, Fit::kClear},
    {kScore29, "66", kEmblem, Fit::kClear}, {kScore29, "70", kEmblem, Fit::kClear},
    {kScore29, "73", kEmblem, Fit::kClear}, {kScore29, "75", kEmblem, Fit::kClear},
    {"fe/ion/game/custom/leaderboardsummarycard/leaderboardplayercard.big", "26", kEmblem,
     Fit::kStretch},
    {kScenario, "17", kTitle, Fit::kContain}, {kScenario, "20", kTitle, Fit::kContain},
    {"fe/ion/ion/component/branded/carouselitemonlinetrophyimage.big", "92", kEmblem,
     Fit::kContain, true, {0, 0, 95, 95}},
    // EA SPORTS Hockey League: shields, badge, playoff titles ("EASHL" /
    // "LHEAS" line only; the trophy and "PLAYOFFS" / "SERIES" stay).
    {"fe/ion/artassets/onlineclubs/eashl_logo_eng.big", "6", kTitle, Fit::kContain},
    {"fe/ion/artassets/onlineclubs/eashl_logo_fre.big", "6", kTitle, Fit::kContain},
    {"fe/ion/artassets/onlineclubs/eashllogosmalleng.big", "4", kWordmark, Fit::kContain},
    {"fe/ion/artassets/onlineclubs/eashl_playoffs_eng.big", "4", kWordmark, Fit::kContain,
     false, {50, 36, 172, 70}},
    {"fe/ion/artassets/onlineclubs/eashl_playoffs_fre.big", "8", kWordmark, Fit::kContain,
     false, {50, 58, 172, 100}},
    {"fe/ion/artassets/onlineclubs/eashl_joincreateclub_eng.big", "2", kTitle, Fit::kContain,
     false, {80, 0, 800, 320}},
    {"fe/ion/artassets/onlineclubs/eashl_joincreateclub_fre.big", "2", kTitle, Fit::kContain,
     false, {80, 0, 800, 320}},
    // Boot splash shown before language select (16:9 and 4:3, two copies
    // each), and the save/load indicator. Entries of a .rx2 are its rasters
    // in dictionary order.
    {"rendering/boot/texlib_0.rx2", "0", kTitle, Fit::kSplash, false, {416, 148, 868, 476}},
    {"rendering/boot/texlib_5.rx2", "0", kTitle, Fit::kSplash, false, {416, 148, 868, 476}},
    {"rendering/boot/texlib_1.rx2", "0", kTitle, Fit::kSplash, false, {152, 92, 488, 336}},
    {"rendering/boot/texlib_6.rx2", "0", kTitle, Fit::kSplash, false, {152, 92, 488, 336}},
    {kSave, "0", kTitle, Fit::kBackdrop, false, {0, 0, 160, 176}},
    {kSave, "1", kEmblem, Fit::kStretch, true}, {kSave, "2", kEmblem, Fit::kStretch, true},
    {kSave, "3", kEmblem, Fit::kStretch, true}, {kSave, "4", kEmblem, Fit::kStretch, true},
    {kSave, "5", kEmblem, Fit::kStretch, true}, {kSave, "6", kEmblem, Fit::kStretch, true},
};

void Over(Image &dst, const Image &src, unsigned x0, unsigned y0) {
  for (unsigned y = 0; y < src.h && y0 + y < dst.h; ++y)
    for (unsigned x = 0; x < src.w && x0 + x < dst.w; ++x) {
      const auto s = &src.rgba[(size_t(y) * src.w + x) * 4];
      auto d = dst.at(x0 + x, y0 + y);
      const unsigned sa = s[3], da = d[3] * (255 - sa) / 255, a = sa + da;
      for (unsigned c = 0; c < 3; ++c)
        d[c] = uint8_t(a ? (s[c] * sa + d[c] * da) / a : 0);
      d[3] = uint8_t(a);
    }
}
// Reflects i into [lo, hi) (bouncing off both ends).
unsigned Fold(int i, int lo, int hi) {
  const int n = hi - lo, period = 2 * n;
  int k = ((i - lo) % period + period) % period;
  return unsigned(lo + (k < n ? k : period - 1 - k));
}
// Erases the rectangle of a soft picture (clouds): fills it with the picture
// mirrored in from its left and right, cross-faded, then adds a Coons patch
// of the edge mismatch so the fill meets the surrounding pixels exactly on all
// four edges while keeping their texture. Only columns [ax0, ax1) of the
// picture are mirrored in (the part of an atlas the rectangle belongs to).
void FillFromSides(Image &img, unsigned x0, unsigned y0, unsigned x1, unsigned y1,
                   unsigned ax0, unsigned ax1) {
  if (x0 <= ax0 || x1 >= ax1)
    throw std::runtime_error("backdrop rectangle touches the edge");
  const unsigned w = x1 - x0, h = y1 - y0;
  std::vector<float> fill(size_t(w) * h * 4);
  for (unsigned y = y0; y < y1; ++y)
    for (unsigned x = x0; x < x1; ++x) {
      const float u = (x - x0 + 0.5f) / w;
      const auto l = img.at(Fold(int(2 * x0) - 1 - int(x), int(ax0), int(x0)), y),
                 r = img.at(Fold(int(2 * x1) - 1 - int(x), int(x1), int(ax1)), y);
      for (unsigned c = 0; c < 4; ++c)
        fill[((y - y0) * w + x - x0) * 4 + c] = (1 - u) * l[c] + u * r[c];
    }
  // Mismatch along each edge, taken before any correction is applied.
  auto miss = [&](unsigned x, unsigned y, unsigned c) {
    return float(img.at(x, y)[c]) - fill[((y - y0) * w + x - x0) * 4 + c];
  };
  std::vector<float> top(w * 4), bottom(w * 4), left(h * 4), right(h * 4);
  for (unsigned i = 0; i < w; ++i)
    for (unsigned c = 0; c < 4; ++c)
      top[i * 4 + c] = miss(x0 + i, y0, c), bottom[i * 4 + c] = miss(x0 + i, y1 - 1, c);
  for (unsigned i = 0; i < h; ++i)
    for (unsigned c = 0; c < 4; ++c)
      left[i * 4 + c] = miss(x0, y0 + i, c), right[i * 4 + c] = miss(x1 - 1, y0 + i, c);
  const float W = float(w - 1), H = float(h - 1);
  for (unsigned j = 0; j < h; ++j)
    for (unsigned i = 0; i < w; ++i) {
      const float u = i / W, v = j / H;
      for (unsigned c = 0; c < 4; ++c) {
        const float edges = (1 - v) * top[i * 4 + c] + v * bottom[i * 4 + c] +
                            (1 - u) * left[j * 4 + c] + u * right[j * 4 + c];
        const float corners = (1 - u) * (1 - v) * top[c] + u * (1 - v) * top[(w - 1) * 4 + c] +
                              (1 - u) * v * bottom[c] + u * v * bottom[(w - 1) * 4 + c];
        fill[(size_t(j) * w + i) * 4 + c] += edges - corners;
      }
    }
  for (unsigned y = y0; y < y1; ++y)
    for (unsigned x = x0; x < x1; ++x)
      for (unsigned c = 0; c < 4; ++c)
        img.at(x, y)[c] =
            uint8_t(std::clamp(fill[((y - y0) * w + x - x0) * 4 + c] + 0.5f, 0.f, 255.f));
}
// Draws the slot's art into img; returns the redrawn region {x0, y0, x1, y1}.
std::array<unsigned, 4> Paint(Image &img, const Slot &slot, const Art &art) {
  if (slot.clip[2] > img.w || slot.clip[3] > img.h)
    throw std::runtime_error("texture smaller than expected");
  const unsigned rx0 = slot.clip[2] ? slot.clip[0] : 0, ry0 = slot.clip[2] ? slot.clip[1] : 0,
                 rx1 = slot.clip[2] ? slot.clip[2] : img.w,
                 ry1 = slot.clip[2] ? slot.clip[3] : img.h;
  if (slot.fit == Fit::kClear) {
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; ++x)
        std::fill_n(img.at(x, y), 4, uint8_t(0));
    return {rx0, ry0, rx1, ry1};
  }
  unsigned x0 = rx1, y0 = ry1, x1 = 0, y1 = 0;
  for (unsigned y = ry0; y < ry1; ++y)
    for (unsigned x = rx0; x < rx1; ++x)
      if (img.at(x, y)[3] > 40)
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1),
        y1 = std::max(y1, y + 1);
  if (x1 <= x0 && slot.fit != Fit::kErase && slot.fit != Fit::kPlain)
    throw std::runtime_error("texture holds no logo");
  if (slot.fit == Fit::kPlain) {
    unsigned sum[4] = {}, n = 0;
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; x += (y == ry0 || y + 1 == ry1) ? 1 : rx1 - rx0 - 1, ++n)
        for (unsigned c = 0; c < 4; ++c)
          sum[c] += img.at(x, y)[c];
    if (slot.fill)
      sum[0] = (slot.fill >> 16 & 255) * n, sum[1] = (slot.fill >> 8 & 255) * n,
      sum[2] = (slot.fill & 255) * n, sum[3] = 255 * n;
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; ++x)
        for (unsigned c = 0; c < 4; ++c)
          img.at(x, y)[c] = uint8_t(sum[c] / n);
    return {rx0, ry0, rx1, ry1};
  }
  if (slot.fit == Fit::kDisc || slot.fit == Fit::kBareDisc) {
    const float cx = (rx0 + rx1) / 2.f, cy = (ry0 + ry1) / 2.f, r = (rx1 - rx0) / 2.f;
    uint8_t colour[3] = {uint8_t(slot.fill >> 16), uint8_t(slot.fill >> 8), uint8_t(slot.fill)};
    if (!slot.fill)
      std::copy_n(img.at(rx0 + 2, unsigned(cy)), 3, colour);
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; ++x) {
        const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
        if (dx * dx + dy * dy <= r * r)
          std::copy_n(colour, 3, img.at(x, y));
      }
    if (slot.fit == Fit::kBareDisc)
      return {rx0, ry0, rx1, ry1};
    // The art in the disc's inscribed square, slightly inset.
    const unsigned half = unsigned(r * 0.68f);
    x0 = unsigned(cx) - half, x1 = unsigned(cx) + half;
    y0 = unsigned(cy) - half, y1 = unsigned(cy) + half;
  } else if (slot.fit == Fit::kTile || slot.fit == Fit::kErase) {
    // Repaint with the smooth surface (Coons patch) spanned by the clip's
    // outline, so a panel's gradient continues through it.
    x0 = rx0, y0 = ry0, x1 = rx1, y1 = ry1;
    const unsigned w = x1 - x0, h = y1 - y0;
    std::vector<float> top(w * 4), bottom(w * 4), left(h * 4), right(h * 4);
    for (unsigned i = 0; i < w; ++i)
      for (unsigned c = 0; c < 4; ++c)
        top[i * 4 + c] = img.at(x0 + i, y0)[c], bottom[i * 4 + c] = img.at(x0 + i, y1 - 1)[c];
    for (unsigned i = 0; i < h; ++i)
      for (unsigned c = 0; c < 4; ++c)
        left[i * 4 + c] = img.at(x0, y0 + i)[c], right[i * 4 + c] = img.at(x1 - 1, y0 + i)[c];
    for (unsigned j = 0; j < h; ++j)
      for (unsigned i = 0; i < w; ++i) {
        const float u = float(i) / (w - 1), v = float(j) / (h - 1);
        for (unsigned c = 0; c < 4; ++c) {
          const float edges = (1 - v) * top[i * 4 + c] + v * bottom[i * 4 + c] +
                              (1 - u) * left[j * 4 + c] + u * right[j * 4 + c];
          const float corners = (1 - u) * (1 - v) * top[c] + u * (1 - v) * top[(w - 1) * 4 + c] +
                                (1 - u) * v * bottom[c] + u * v * bottom[(w - 1) * 4 + c];
          img.at(x0 + i, y0 + j)[c] = uint8_t(std::clamp(edges - corners + 0.5f, 0.f, 255.f));
        }
      }
    if (slot.fit == Fit::kErase)
      return {rx0, ry0, rx1, ry1};
    const unsigned margin = std::min(x1 - x0, y1 - y0) / 10;
    x0 += margin, y0 += margin, x1 -= margin, y1 -= margin;
  } else if (slot.fit == Fit::kBackdrop) {
    x0 = rx0, y0 = ry0, x1 = rx1, y1 = ry1;
    const unsigned ax0 = slot.area[2] ? slot.area[0] : 0,
                   ax1 = slot.area[2] ? slot.area[2] : img.w;
    if (x0 > ax0 && x1 < ax1)
      FillFromSides(img, x0, y0, x1, y1, ax0, ax1);
    else // whole picture: the art goes on its own background colour
      for (unsigned y = y0; y < y1; ++y)
        for (unsigned x = x0; x < x1; ++x)
          std::copy_n(img.at(0, 0), 4, img.at(x, y));
  } else if (slot.fit == Fit::kPanel) {
    // Repaint the panel in its dominant colour, then inset by its height so
    // slanted ends stay clear.
    std::vector<unsigned> votes(1 << 15);
    for (unsigned y = y0; y < y1; ++y)
      for (unsigned x = x0; x < x1; ++x)
        if (const auto p = img.at(x, y); p[3] > 200)
          ++votes[(p[0] >> 3) << 10 | (p[1] >> 3) << 5 | p[2] >> 3];
    const unsigned key = unsigned(std::max_element(votes.begin(), votes.end()) - votes.begin());
    const uint8_t colour[3] = {uint8_t((key >> 10) << 3 | 4), uint8_t(((key >> 5) & 31) << 3 | 4),
                               uint8_t((key & 31) << 3 | 4)};
    for (unsigned y = y0; y < y1; ++y)
      for (unsigned x = x0; x < x1; ++x)
        std::copy_n(colour, 3, img.at(x, y));
    const unsigned inset = (y1 - y0) / 6;
    if (x1 - x0 <= 3 * (y1 - y0))
      throw std::runtime_error("panel too narrow");
    x0 += (y1 - y0), x1 -= (y1 - y0), y0 += inset, y1 -= inset;
  } else {
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; ++x)
        std::fill_n(img.at(x, y), 4, uint8_t(0));
  }
  unsigned w = x1 - x0, h = y1 - y0;
  if (slot.fit != Fit::kStretch) {
    if (w > h * art.aspect())
      w = std::max(1u, unsigned(h * art.aspect() + 0.5));
    else
      h = std::max(1u, unsigned(w / art.aspect() + 0.5));
  }
  if (slot.grow) {
    // Scaled from the old logo's left edge and vertical centre, kept in the clip.
    const unsigned cy = (ry0 + ry1) / 2;
    h = std::min({h * slot.grow / 100, 2 * (cy - ry0), 2 * (ry1 - cy)});
    w = std::min(unsigned(h * art.aspect() + 0.5), rx1 - x0);
    h = std::min(h, unsigned(w / art.aspect() + 0.5));
    x1 = x0 + w, y0 = cy - h / 2, y1 = y0 + h;
  }
  Over(img, art.Draw(w, h, slot.white), x0 + (x1 - x0 - w) / 2, y0 + (y1 - y0 - h) / 2);
  return {rx0, ry0, rx1, ry1};
}
// Rebuilds mip levels 1.. inside the region [x0, x1) x [y0, y1) (base-level
// texels) from the redrawn base level, so the old art does not return at a
// distance. Addresses follow the SDK's own guest layout (packed mip tail
// included).
void EncodeMips(Bytes &t, const Layout &l, const Image &base, unsigned x0, unsigned y0,
                unsigned x1, unsigned y1) {
  namespace tu = rex::graphics::texture_util;
  namespace xe = rex::graphics::xenos;
  if (!l.mips || !l.max_level)
    return;
  const auto format = static_cast<xe::TextureFormat>(l.format);
  const auto guest = tu::GetGuestTextureLayout(xe::DataDimension::k2DOrStacked, l.pitch_div32,
                                               l.w, l.h, 1, true, format, l.packed, false,
                                               l.max_level);
  Image prev = base;
  for (unsigned level = 1; level <= guest.max_level; ++level) {
    // 2x2 box filter of the previous level.
    Image img{std::max(l.w >> level, 1u), std::max(l.h >> level, 1u), {}};
    img.rgba.resize(size_t(img.w) * img.h * 4);
    for (unsigned y = 0; y < img.h; ++y)
      for (unsigned x = 0; x < img.w; ++x)
        for (unsigned c = 0; c < 4; ++c) {
          const unsigned sx = std::min(2 * x + 1, prev.w - 1), sy = std::min(2 * y + 1, prev.h - 1);
          img.at(x, y)[c] = uint8_t((prev.at(2 * x, 2 * y)[c] + prev.at(sx, 2 * y)[c] +
                                     prev.at(2 * x, sy)[c] + prev.at(sx, sy)[c] + 2) / 4);
        }
    const unsigned stored = std::min(level, guest.packed_level);
    const unsigned pitch = guest.mips[stored].row_pitch_bytes / l.bytes();
    uint32_t ox = 0, oy = 0, oz = 0;
    const bool tail = level >= guest.packed_level;
    if (tail)
      tu::GetPackedMipOffset(l.w, l.h, 1, format, level, ox, oy, oz);
    // The region at this level, whole blocks; the packed tail is redone whole.
    const unsigned qx0 = tail ? 0 : (x0 >> level) & ~3u, qy0 = tail ? 0 : (y0 >> level) & ~3u,
                   qx1 = tail ? img.w : std::min(img.w, ((x1 >> level) + 4) & ~3u),
                   qy1 = tail ? img.h : std::min(img.h, ((y1 >> level) + 4) & ~3u);
    Layout at = l;
    at.data = l.mips + guest.mip_offsets_bytes[stored];
    at.pitch = pitch;
    at.w = img.w, at.h = img.h;
    if (l.blocks()) {
      for (unsigned by = qy0 / 4; by < (qy1 + 3) / 4; ++by)
        for (unsigned bx = qx0 / 4; bx < (qx1 + 3) / 4; ++bx) {
          const size_t off = at.data + Tiled(bx + ox, by + oy, pitch, l.log2_bytes());
          uint8_t block[16];
          EncodeAny(l.format, img, bx, by, block);
          for (unsigned i = 0; i < l.bytes(); i += 2)
            t.at(off + i) = block[i + 1], t.at(off + i + 1) = block[i];
        }
    } else {
      for (unsigned y = qy0; y < qy1; ++y)
        for (unsigned x = qx0; x < qx1; ++x) {
          const size_t off = at.data + Tiled(x + ox, y + oy, pitch, 2);
          const auto p = img.at(x, y);
          t.at(off) = p[3], t.at(off + 1) = p[0], t.at(off + 2) = p[1], t.at(off + 3) = p[2];
        }
    }
    prev = std::move(img);
  }
}
// Rewrites a whole DXT XPR2 texture (no mips) as tiled 8888 holding `img`: small
// art shows DXT's 4x4 block artifacts (fetch format and endianness, data size).
void StoreLossless(Bytes &texture, const Layout &layout, Image img) {
  if (layout.mips || layout.data != 96)
    throw std::runtime_error("lossless: unsupported texture layout");
  // The texels' own pitch: a DXT texture's is in 32-block steps (128 texels for a 64-texel
  // icon), which the fetch constant would otherwise keep for the 8888 one.
  Layout argb = layout;
  argb.format = kArgb;
  argb.pitch = (layout.w + 31) & ~31u;
  const size_t size = size_t(argb.pitch) * ((layout.h + 31) & ~31u) * 4;
  texture.resize(std::max(texture.size(), 96 + size), 0);
  Store(texture, 8, uint32_t(std::max<size_t>(Word(texture, 8), size)));
  Store(texture, 0x48, (Word(texture, 0x48) & ~(0x1FFu << 22)) | (argb.pitch / 32) << 22);
  Store(texture, 0x48 + 4, (Word(texture, 0x48 + 4) & ~0xFFu) | kArgb | 2u << 6);
  // The fetch constant's swizzle (kept from the DXT texture) reads 8888 texels
  // with red and blue the other way round from Encode's order.
  for (size_t i = 0; i < img.rgba.size(); i += 4)
    std::swap(img.rgba[i], img.rgba[i + 2]);
  Encode(texture, argb, img, 0, 0, img.w, img.h);
}
void Redraw(Bytes &texture, const Layout &layout, const Slot &slot, const Art &art) {
  auto img = Decode(texture, layout);
  const auto r = Paint(img, slot, art);
  if (slot.lossless && layout.blocks())
    return StoreLossless(texture, layout, std::move(img));
  Encode(texture, layout, img, r[0], r[1], r[2], r[3]);
  EncodeMips(texture, layout, img, r[0], r[1], r[2], r[3]);
}
// The n-th raster of a RenderWare 4 (.rx2) texture library: its arena
// dictionary pairs each raster (0x00020003) with the base resource
// (0x00010031) listed just before it, which holds the texels.
// Rasters in a format this file can't redraw come back with size 0.
std::vector<Layout> Rx2Rasters(const Bytes &rx2) {
  if (rx2.size() < 0x48 || Word(rx2, 0) != 0x89525734)
    throw std::runtime_error("not an RW4 file");
  const uint32_t count = Word(rx2, 0x20), dict = Word(rx2, 0x30), base = Word(rx2, 0x44);
  if (count > 4096)
    throw std::runtime_error("invalid RW4 dictionary");
  std::vector<Layout> rasters;
  for (uint32_t i = 1; i < count; ++i) {
    const size_t e = dict + size_t(i) * 24, prev = e - 24;
    if (Word(rx2, e + 20) != 0x00020003 || Word(rx2, prev + 20) != 0x00010031)
      continue;
    const size_t raster = Word(rx2, e), texels = base + size_t(Word(rx2, prev)),
                 size = Word(rx2, prev + 8);
    // D3D texture header: the fetch constant follows ff ff 00 00 ff ff 00 00.
    if (Word(rx2, raster + 0x14) != 0xFFFF0000 || Word(rx2, raster + 0x18) != 0xFFFF0000)
      throw std::runtime_error("unexpected RW4 raster layout");
    if (texels > rx2.size() || size > rx2.size() - texels)
      throw std::runtime_error("RW4 texels out of bounds");
    Layout l{};
    try {
      l = FromFetch(rx2, raster + 0x1C, texels);
    } catch (const std::runtime_error &) {
      rasters.push_back(l);
      continue;
    }
    l.size = size;
    // The fetch constant's mip address is relative to the texel resource.
    if (const size_t mips = Word(rx2, raster + 0x1C + 20) & ~0xFFFu; l.max_level && mips) {
      if (mips >= size)
        throw std::runtime_error("RW4 mips out of bounds");
      l.mips = texels + mips;
    }
    rasters.push_back(l);
  }
  return rasters;
}
Layout Rx2Raster(const Bytes &rx2, unsigned index) {
  const auto rasters = Rx2Rasters(rx2);
  if (index >= rasters.size() || !rasters[index].size)
    throw std::runtime_error("RW4 raster missing");
  return rasters[index];
}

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

// Community > Leaderboards: the player card left of the board shows the row the
// cursor is on. The screen's PlayerSummaryDataWrapper hands the card the row's
// cells in column order ({property, value} per column, the Blaze server's
// StatsComponent: # Player Status Rank Elo W L GP); the card's own lookup by
// property (EA's stat ids) finds none of ours. _loadUserAttributes is
// rewritten in its own body to read the cells by position: gamertag, record
// W-L, rank "All-Star (#2)", Elo, games played (in the skill row), no DNF
// row or versus level, and the rank badge (artAssets/ranks/<rank>.swf, see
// WriteRankIcons) loaded into a clip in the empty bottom right of the card
// (card coordinates: centred, 302 x 380). Its new strings take
// the records of trace texts and of the stat-id names only the old body read
// (the class statics keep being assigned, under the new names, unused).
// Push byte (B5) is signed: each below 128. The 256 px art at 38%.
constexpr uint8_t kBadgeX = 40, kBadgeY = 72, kBadgeScale = 38;
Bytes WithRankCard(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("player card scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x06, "Constructor()"}, {0x09, "_visible"}, {0x0A, "mcPlayerData"},
           {0x0B, "mcVersus"}, {0x10, "_initLabels()"}, {0x12, "text"},
           {0x1A, "rank_points_txt"}, {0x1C, "skill_txt"}, {0x1E, "didNotFinish_txt"},
           {0x23, "mData"}, {0x28, "_loadUserAttributes() 3"}, {0x29, "currentLevel_txt"},
           {0x2A, "ENUM_SKILL"}, {0x2B, "maxLevel_txt"}, {0x2C, "/"}, {0x2D, "MAX_SKILL_VALUE"},
           {0x2F, "gamerTag_txt"}, {0x30, "recordData_txt"}, {0x31, "ENUM_WINS"}, {0x32, "-"},
           {0x33, "ENUM_LOSSES"}, {0x34, "ENUM_OT_LOSSES"}, {0x36, "rankData_txt"},
           {0x38, "rpointsData_txt"}, {0x3A, "skillData_txt"}, {0x3B, "notfinishData_txt"},
           {0x3F, "value"}, {0x41, "Shutdown()"}, {0x42, "Shutdown() no more reference"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected player card dictionary");
  }
  // The body starts with trace("_loadUserAttributes() 3"); before it, the
  // function's header (register count, flags, body size) and marker.
  const Bytes head = {0x98, 0x76, 0x54, 0x32, 0x12, 0x34, 0x56, 0x78,
                      0xA2, 0x28, 0x5A, 0xB9, 0x01, 0xB2, 0x07};
  const auto found = std::search(actions.begin(), actions.end(), head.begin(), head.end());
  if (found == actions.end() ||
      std::search(found + 1, actions.end(), head.begin(), head.end()) != actions.end())
    throw std::runtime_error("player card _loadUserAttributes not found");
  const size_t body = size_t(found - actions.begin()) + 8, header = body - 28;
  constexpr size_t kSize = 0x129;
  if (body % 4 || body < 28 || Word(actions, header + 16) != kSize || actions[header + 9] != 2 ||
      actions[header + 11] != 0x29)
    throw std::runtime_error("unexpected player card _loadUserAttributes");
  // Registers: 1 this (preloaded), 2 mData, 3 the badge clip.
  Asm a(body);
  const auto cell = [&](uint8_t column) { // mData[column].value
    a({0xB9, 0x02});
    if (column < 2)
      a({uint8_t(0x59 + column)});
    else
      a({0xB5, column});
    a({0x4E, 0xAF, 0x3F});
  };
  const auto text = [&](uint8_t field) { // this.mcPlayerData[field], "text"
    a({0xB9, 0x01, 0xAF, 0x0A, 0xAF, field, 0xA2, 0x12});
  };
  a({0xB9, 0x01, 0xAF, 0x23});
  a.Store(2);
  text(0x2F), cell(1), a({0x4F});
  text(0x30), cell(5), a({0xA2, 0x32, 0x47}), cell(6), a({0x47, 0x4F});
  text(0x36), cell(3), a({0xA2, 0x10, 0x47}), cell(0), a({0x47, 0xA2, 0x41, 0x47, 0x4F});
  text(0x1A), a({0xA2, 0x34, 0x4F});
  text(0x38), cell(4), a({0x4F});
  text(0x1C), a({0xA2, 0x42, 0x4F});
  text(0x3A), cell(7), a({0x4F});
  for (const uint8_t hidden : {uint8_t(0x1E), uint8_t(0x3B)})
    a({0xB9, 0x01, 0xAF, 0x0A, 0xAF, hidden, 0xA2, 0x09, 0x74, 0x4F});
  a({0xB9, 0x01, 0xAF, 0x0B, 0xA2, 0x09, 0x74, 0x4F});
  // r3 = this.createEmptyMovieClip("mcRankIcon", 50) (a new one replaces the
  // last, as ImageLoader does); at (kBadgeX, kBadgeY), scaled;
  // r3.loadMovie("artAssets/ranks/" + rank + ".swf"); return.
  a({0xB5, 50, 0xA2, 0x2C, 0xB5, 0x02, 0xB9, 0x01, 0xA2, 0x29, 0x52});
  a.Store(3);
  a({0xB9, 0x03, 0xA2, 0x2A, 0xB5, kBadgeX, 0x4F,
     0xB9, 0x03, 0xA2, 0x2D, 0xB5, kBadgeY, 0x4F,
     0xB9, 0x03, 0xA2, 0x31, 0xB5, kBadgeScale, 0x4F,
     0xB9, 0x03, 0xA2, 0x33, 0xB5, kBadgeScale, 0x4F, 0xA2, 0x28});
  cell(3);
  a({0x47, 0xA2, 0x06, 0x47, 0x5A, 0xB9, 0x03, 0xB2, 0x2B, 0x76, 0x3E});
  const Bytes code = a.Finish(kSize);
  if (code.size() > actions.size() - body) // a _mods copy may cut the function short
    throw std::runtime_error("player card function runs past the script");
  std::copy(code.begin(), code.end(), actions.begin() + body);
  actions[header + 9] = 4;
  // customlibrary defines the same class first, and the card only defines it
  // `if (!game.custom.leaderboardSummaryCard.LeaderboardPlayerCard)`: always
  // (pop, push false in place of not, not), so this version is the one in use.
  const Bytes guard = {0xAF, 0x04, 0xAF, 0x05, 0x12, 0x12, 0x9D};
  const auto test = std::search(actions.begin(), actions.end(), guard.begin(), guard.end());
  if (test == actions.end() ||
      std::search(test + 1, actions.end(), guard.begin(), guard.end()) != actions.end())
    throw std::runtime_error("player card class guard not found");
  test[4] = 0x17, test[5] = 0x74;
  for (const auto &[index, value] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x28, "artAssets/ranks/"}, {0x06, ".swf"}, {0x10, " (#"}, {0x41, ")"},
           {0x34, "Elo Rating:"}, {0x42, "Games Played:"}, {0x29, "createEmptyMovieClip"},
           {0x2B, "loadMovie"}, {0x2C, "mcRankIcon"}, {0x2A, "_x"}, {0x2D, "_y"},
           {0x31, "_xscale"}, {0x33, "_yscale"}}) {
    Store(pool, 32 + index * 8 + 4, uint32_t(pool.size()));
    pool.insert(pool.end(), value, value + std::strlen(value) + 1);
  }
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}

// The online player card (Team Play lobby header, the lobby's selected player,
// View Sessions): online/client/profile/otp_card.cpp answers its stat attributes with the
// player's Team Play line, points in the rank attribute and the player level
// (1..100) in the skill level one. Its _Initialize labels those two with
// ltxt("OSDK_CLUBS_COL_RANK") ("Rank") and ltxt("TXT_ONLINE_VS_LVL") ("LVL"):
// the ltxt calls become no-ops (push 0, pop) and the two keys, read nowhere
// else, become the labels themselves.
// The EASHL post-game progress screen (proprogressreportscreen.big; covered by the overlay's level card,
// online/client/profile/level_card.h) goes on to the post-game menu instead of the seasons progress screen: that screen
// asks for season data no server keeps and only ever shows POPUP_SEASONS_DATA_FAILED ("failed to load
// season data", OK -> the post-game menu). The close callback it sets, mOnCloseComplete =
// Delegate.Create(this, _AdvanceToSeasonProgress, "::_AdvanceToSeasonProgress"), takes the screen's own
// _AdvanceToPauseMenu (clearStack, push blank, changeMainScreen(SCREEN.PAUSE.MENU)) and its name instead:
// two constant indexes, same length.
Bytes WithoutSeasonProgress(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(), [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(), [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end()) throw std::runtime_error("progress report scripts missing");
  auto actions = Unpack(apt->bytes);
  const auto pool = Unpack(constants->bytes);
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x15e, "::_AdvanceToPauseMenu"}, {0x15f, "_AdvanceToPauseMenu"},
           {0x160, "::_AdvanceToSeasonProgress"}, {0x161, "_AdvanceToSeasonProgress"}}) {
    const size_t record = 32 + index * 8;
    if (record + 8 > pool.size()) throw std::runtime_error("unexpected progress report dictionary");
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() || length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected progress report dictionary");
  }
  // PushConstW 'mOnCloseComplete' #0x14e, PushConstW '::_AdvanceToSeasonProgress' #0x160,
  // PushRegister r1, PushConstW '_AdvanceToSeasonProgress' #0x161
  static const uint8_t kFrom[] = {0xA3, 0x01, 0x4E, 0xA3, 0x01, 0x60, 0xB9, 0x01, 0xA3, 0x01, 0x61};
  const auto at = std::search(actions.begin(), actions.end(), std::begin(kFrom), std::end(kFrom));
  if (at == actions.end() || std::search(at + 1, actions.end(), std::begin(kFrom), std::end(kFrom)) != actions.end())
    throw std::runtime_error("season progress delegate not found once");
  at[5] = 0x5E;   // '::_AdvanceToPauseMenu' #0x15e
  at[10] = 0x5F;  // '_AdvanceToPauseMenu' #0x15f
  apt->bytes = Pack(actions);
  return Repack(original, entries);
}

Bytes WithOtpPlayerCard(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("online player card scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x11, "ltxt"}, {0x14, "TXT_ONLINE_VS_LVL"}, {0x15, "OSDK_CLUBS_COL_RANK"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected online player card dictionary");
  }
  // push key; ltxt(key) is: push 1, push r2 (this screen's library), push
  // "ltxt", call method.
  for (const uint8_t key : {uint8_t(0x14), uint8_t(0x15)}) {
    const Bytes call = {0xA2, key, 0x5A, 0xB9, 0x02, 0xA2, 0x11, 0x52};
    const auto found = std::search(actions.begin(), actions.end(), call.begin(), call.end());
    if (found == actions.end() ||
        std::search(found + 1, actions.end(), call.begin(), call.end()) != actions.end())
      throw std::runtime_error("online player card label not found");
    const Bytes none = {0x59, 0x17, 0x59, 0x17, 0x59, 0x17};
    std::copy(none.begin(), none.end(), found + 2);
  }
  for (const auto &[index, value] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x14, "LVL"}, {0x15, "PTS"}}) {
    Store(pool, 32 + index * 8 + 4, uint32_t(pool.size()));
    pool.insert(pool.end(), value, value + std::strlen(value) + 1);
  }
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}

// The team logo template movie (teamlogos/t0.big, entry "2": 256x256 ARGB) with the
// RinkSide art `resource` centred in it as its picture.
Bytes LogoMovie(const Bytes &logo, unsigned resource) {
  const Art art(resource);
  auto entries = Parse(logo);
  auto entry = std::find_if(entries.begin(), entries.end(),
                            [](const Entry &e) { return e.name == "2" && !e.marker; });
  if (entry == entries.end())
    throw std::runtime_error("team logo template texture missing");
  auto texture = Unpack(entry->bytes);
  const auto layout = Describe(texture);
  Image img{layout.w, layout.h, Bytes(size_t(layout.w) * layout.h * 4)};
  unsigned w = layout.w, h = layout.h;
  if (w > h * art.aspect())
    w = std::max(1u, unsigned(h * art.aspect() + 0.5));
  else
    h = std::max(1u, unsigned(w / art.aspect() + 0.5));
  Over(img, art.Draw(w, h, false), (layout.w - w) / 2, (layout.h - h) / 2);
  Encode(texture, layout, img, 0, 0, layout.w, layout.h);
  EncodeMips(texture, layout, img, 0, 0, layout.w, layout.h);
  entry->bytes = std::move(texture);
  return Repack(logo, entries);
}

// The rank badges the player card loads: fe/ion/artassets/ranks/<rank>.big, a
// team logo's art movie (256 x 256 ARGB) with the badge as its picture; the
// RinkSide emblem for players still in placement.
void WriteRankIcons(const std::filesystem::path &root, const std::filesystem::path &cache) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(com) && com != RPC_E_CHANGED_MODE)
    throw std::runtime_error("COM unavailable");
  const Bytes logo = Source(root, "fe/ion/artassets/teamlogos/t0.big");
  for (const auto &[resource, rank] : std::initializer_list<std::pair<unsigned, const char *>>{
           {10206, "rookie"}, {10207, "prospect"}, {10208, "starter"}, {10209, "all-star"},
           {10210, "hall of fame"}, {10203, "unranked"}})
    Write(cache / "fe/ion/artassets/ranks" / (std::string(rank) + ".big"), LogoMovie(logo, resource));
}

// The RinkSide mark alone (fe/ion/artassets/rinkside/mark.big, loadMovie
// "artAssets/rinkside/mark.swf"): the login welcome screen's logo.
void WriteMarkMovie(const std::filesystem::path &root, const std::filesystem::path &cache) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(com) && com != RPC_E_CHANGED_MODE)
    throw std::runtime_error("COM unavailable");
  Write(cache / "fe/ion/artassets/rinkside/mark.big",
        LogoMovie(Source(root, "fe/ion/artassets/teamlogos/t0.big"), 10211));
}

void Write(const std::filesystem::path &output, const Bytes &bytes) {
  if (g_inputs)
    g_inputs->push_back(output); // stamped too: a deleted or changed one is remade
  std::filesystem::create_directories(output.parent_path());
  auto temp = output;
  temp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  file.close();
  if (!file || !MoveFileExW(temp.c_str(), output.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code ec;
    std::filesystem::remove(temp, ec);
    throw std::runtime_error("title overlay write failed");
  }
}

#include "online/client/spectating/spectate_ui_assets.inc"
#include "shared/frontend/menu_speed_assets.inc"
#include "online/client/lobby/coop_versus_assets.inc"
#include "shared/frontend/welcome_screen_assets.inc"

// Keep room permissions, validation and network callbacks in the original screens.
// Only ask the overlay for text on submit. No credentials in trace messages.
Bytes WithLobbyForm(const Bytes &original, bool create) {
  AptFile file(original);
  if (create) Require(file, {"onCreateRoom","ref_txtRoomName","ref_txtPassword","onSetLogo"}, "create room");
  else Require(file, {"showPasswordKeyboard","onJoinRoomSelected","updateRoomListRow"}, "room list");
  const size_t at = file.Aligned();
  Script a(file, at);
  auto query = [&](const char* key) { a.S(key).Op({0x26}); CoopAllowed(a); };
  auto stop = [&] {
    const auto done = a.Label();
    a.Reg(2).Mem("rsFormTimer").Op({K::kUndefined,K::kEquals});
    a.Branch(K::kIf,done);
    a.Reg(2).Mem("rsFormTimer").Int(1).CallFn("clearInterval").Op({K::kPop});
    a.Reg(2).S("rsFormTimer").Op({K::kUndefined,K::kSetMember});
    a.Reg(2).S("rsFormOwner").Op({K::kUndefined,K::kSetMember});
    a.S("RSgrid:dismiss").Op({0x26});
    a.Bind(done);
  };
  auto start = [&](int owner) {
    stop();
    a.Reg(2).S("rsFormOwner").Reg(owner).Op({K::kSetMember});
    a.S(create ? "RSgrid:create" : "RSgrid:password").Op({0x26});
    a.Reg(2).S("rsFormTimer").Int(75);
    const auto tick = a.Begin({},4);
    const auto cancel = a.Label(), send = a.Label(), done = a.Label();
    a.Reg(2).Mem("rsFormOwner").Set(3);
    query("RSgrid:?cancel");
    a.Branch(K::kIf,cancel);
    query("RSgrid:?submit");
    a.Branch(K::kIf,send);
    a.Branch(K::kJump,done);
    a.Bind(cancel);
    stop();
    if (create) a.Int(0).Reg(2).Mem("gSM").S("goBackScreen").Op({K::kCallMethodPop});
    else a.Int(0).Reg(3).S("abortJoinRoom").Op({K::kCallMethodPop});
    a.Branch(K::kJump,done);
    a.Bind(send);
    if (create) {
      query("RSgrid:?name");
      a.Int(1).Reg(3).Mem("ref_txtRoomName").S("setText").Op({K::kCallMethodPop});
      query("RSgrid:?secret");
      a.Int(1).Reg(3).Mem("ref_txtPassword").S("setText").Op({K::kCallMethodPop});
      a.Int(0).Int(1).Reg(3).S("onSetLogo").Op({K::kCallMethodPop});
      a.Int(0).Reg(3).S("onCreateRoom").Op({K::kCallMethodPop});
    } else {
      query("RSgrid:?secret");
      a.Int(1).Reg(3).S("attemptJoinSelectedRoomWithPassword").Op({K::kCallMethodPop});
    }
    stop();
    a.Bind(done);
    a.End(tick);
    a.Int(2).CallFn("setInterval").Op({K::kSetMember});
  };
  RunOnce(a, create, 4, [&] {
    const auto done = a.Label();
    if (create) {
      query("RSgrid:?full");
      a.Op({K::kNot});
      a.Branch(K::kIf,done);
      a.Reg(3).S("custom_PostOnExitScreen");
      const auto exit = a.Begin({},3);
      stop();
      a.End(exit);
      a.Op({K::kSetMember});
      start(3);
    } else {
      a.Var("online").Mem("screens").Mem("rooms").Mem("RoomListScreen").Mem("prototype").Set(3);
      a.Reg(3).Op({K::kNot});
      a.Branch(K::kIf,done);
      a.Reg(3).Mem("rsKeyboard").Op({K::kUndefined,K::kEquals,K::kNot});
      a.Branch(K::kIf,done);
      auto wrap = [&](const char* method,const char* saved) {
        a.Reg(3).S(saved).Reg(3).Mem(method).Op({K::kSetMember});
        a.Reg(3).S(method);
      };
      wrap("showPasswordKeyboard","rsKeyboard");
      const auto password = a.Begin({},3);
      const auto stock = a.Label();
      query("RSgrid:?full");
      a.Op({K::kNot});
      a.Branch(K::kIf,stock);
      start(1);
      a.Op({K::kUndefined,K::kReturn});
      a.Bind(stock);
      a.Int(0).Reg(1).S("rsKeyboard").Op({K::kCallMethodPop});
      a.End(password);
      a.Op({K::kSetMember});

      wrap("updateRoomListRow","rsRow");
      const auto row = a.Begin({"mcRow","index"},6);
      a.Reg(4).Reg(3).Int(2).Reg(1).S("rsRow").Op({K::kCallMethodPop});
      a.Reg(4).Int(1).Reg(1).Mem("mRoomList").S("GetRoomByIndex").Op({K::kCallMethod}).Set(5);
      a.S("RSgrid:row ").Reg(4).Op({K::kAdd}).S(" ").Op({K::kAdd}).Reg(5).Mem("IsLocked").Op({K::kAdd});
      a.S(" ").Op({K::kAdd}).Reg(5).Mem("Name").Op({K::kAdd,0x26});
      a.End(row);
      a.Op({K::kSetMember});

      wrap("onJoinRoomSelected","rsJoin");
      const auto join = a.Begin({},4);
      const auto normal = a.Label();
      query("RSgrid:?mouse");
      a.Op({K::kNot});
      a.Branch(K::kIf,normal);
      query("RSgrid:?index");
      a.Op({K::kToNumber}).Set(3);
      a.Reg(3).Int(1).Reg(1).Mem("mcRoomList").S("setSelectedIndex").Op({K::kCallMethodPop});
      a.Reg(3).Int(1).Reg(1).S("refreshRoomDataList").Op({K::kCallMethodPop});
      a.Bind(normal);
      a.Int(0).Reg(1).S("rsJoin").Op({K::kCallMethodPop});
      a.End(join);
      a.Op({K::kSetMember});
    }
    a.Bind(done);
  });
  return FinishScript(file,at,a);
}

// Publish only metadata for distinct games in the room subscription.
Bytes WithSessionGrid(const Bytes &original) {
  AptFile file(original);
  Require(file, {"custom_LocalEventHandler","m_arrUsers","GetLobbyGame","onJoinSelected",
                 "getSelectedUser","custom_PostOnExitScreen","m_iSelectedUser"}, "lobby room");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, true, 4, [&] {
    // r3 is the room timeline. Its timer dies on exit, also on repeat visits.
    auto stop = [&] {
      const auto skip = a.Label();
      a.Reg(2).Mem("rsRoomsTimer").Op({K::kUndefined,K::kEquals});
      a.Branch(K::kIf,skip);
      a.Reg(2).Mem("rsRoomsTimer").Int(1).CallFn("clearInterval").Op({K::kPop});
      a.Reg(2).S("rsRoomsTimer").Op({K::kUndefined,K::kSetMember});
      a.Bind(skip);
    };
    stop();
    a.S("RSgrid:open").Op({0x26});
    a.Reg(2).S("rsRooms").Reg(3).Op({K::kSetMember});
    a.Reg(3).S("custom_PostOnExitScreen");
    const auto exit = a.Begin({},3);
    stop();
    a.Reg(2).S("rsRooms").Op({K::kUndefined,K::kSetMember});
    a.S("RSgrid:close").Op({0x26});
    a.End(exit);
    a.Op({K::kSetMember});

    a.Reg(2).S("rsRoomsTimer").Int(500);
    const auto tick = a.Begin({},9);
    const auto loop = a.Label(), next = a.Label(), done = a.Label();
    const auto skipPoll = a.Label();
    a.S("RSgrid:?poll").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,skipPoll);
    a.S("RSgrid:begin").Op({0x26});
    a.Reg(2).Mem("rsRooms").Mem("m_arrUsers").Set(3);
    a.Int(0).S("Object").Op({K::kNewObject}).Set(4);
    a.Int(0).Set(5);
    a.Bind(loop);
    a.Reg(5).Reg(3).Mem("length").Op({K::kLess,K::kNot});
    a.Branch(K::kIf,done);
    a.Reg(3).Reg(5).Op({K::kGetMember}).Mem("gameid").Set(6);
    a.Reg(6).Int(0).Op({K::kGreater,K::kNot});
    a.Branch(K::kIf,next);
    a.Reg(4).Reg(6).Op({K::kGetMember});
    a.Branch(K::kIf,next);
    a.Reg(4).Reg(6).Op({K::kTrue,K::kSetMember});
    a.Reg(6).Int(1).Int(0).Var("osdk").Mem("api").Mem("Adaptor").S("GetLobbyRoom").Op({K::kCallMethod});
    a.S("GetLobbyGame").Op({K::kCallMethod}).Int(0).Op({K::kGetMember}).Set(7);
    a.Reg(7).Op({K::kNot});
    a.Branch(K::kIf,next);
    a.Reg(7).Mem("bPrivate");
    a.Branch(K::kIf,next);
    a.Reg(7).Mem("RSLIVE").S("1").Op({K::kEquals});
    a.Branch(K::kIf,next);
    a.S("RSgrid:game ").Reg(6).Op({K::kAdd});
    for (const char* field : {"band","iNumPlayers","iMaxPlayers"})
      a.S(" ").Op({K::kAdd}).Reg(7).Mem(field).Op({K::kAdd});
    a.Op({0x26});
    a.Bind(next);
    a.Reg(5).Op({K::kIncrement}).Set(5);
    a.Branch(K::kJump,loop);
    a.Bind(done);
    a.S("RSgrid:end").Op({0x26});
    a.Bind(skipPoll);
    a.End(tick);
    a.Int(2).CallFn("setInterval").Op({K::kSetMember});

    // The room installs a custom input callback ahead of the member list.
    // X, B and chat keep their native handlers. No member-menu key presses.
    a.Reg(3).S("custom_LocalEventHandler");
    const auto key = a.Begin({"keyCode","controllerID"},9);
    const auto stock = a.Label(), handled = a.Label(), join = a.Label(), scan = a.Label(), advance = a.Label();
    a.Reg(2).Mem("rsRooms").Set(5);
    a.Reg(5).Mem("m_bTransitioning");
    a.Branch(K::kIf,handled);
    for (const char* name : {"LEFT","RIGHT","UP","DOWN","ADVANCE","L2"}) {
      const auto other = a.Label();
      a.Reg(3).Reg(2).Mem("INPUTCODE").Mem(name).Op({K::kEquals,K::kNot});
      a.Branch(K::kIf,other);
      a.S(std::string("RSgrid:?")+name).Op({0x26});
      CoopAllowed(a);
      a.Branch(K::kIf,std::string_view(name) == "ADVANCE" ? join : handled);
      a.Branch(K::kJump,stock);
      a.Bind(other);
    }
    a.Bind(stock);
    a.Op({K::kFalse,K::kReturn});
    a.Bind(join);
    a.Reg(5).Mem("m_arrUsers").Set(6);
    a.Int(0).Set(7);
    a.Bind(scan);
    a.Reg(7).Reg(6).Mem("length").Op({K::kLess,K::kNot});
    a.Branch(K::kIf,handled);
    a.Reg(6).Reg(7).Op({K::kGetMember}).Set(8);
    a.S("RSgrid:?id ").Reg(8).Mem("gameid").Op({K::kAdd,0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,advance);
    a.Reg(5).S("m_iSelectedUser").Reg(7).Op({K::kSetMember});
    a.Reg(5).S("rsJoin").S("gameid").Reg(8).Mem("gameid").S("name").Reg(8).Mem("name");
    a.Int(2).Op({K::kInitObject,K::kSetMember});
    a.Reg(8).Mem("name").Int(1).Reg(5).CallPop("onJoinSelected");
    a.Branch(K::kJump,handled);
    a.Bind(advance);
    a.Reg(7).Op({K::kIncrement}).Set(7);
    a.Branch(K::kJump,scan);
    a.Bind(handled);
    a.Op({K::kTrue,K::kReturn});
    a.End(key);
    a.Op({K::kSetMember});

    // Roster downloads are asynchronous. Keep the same game if the member
    // list changes order while the confirmation or download is open.
    a.Reg(3).S("getSelectedUser");
    const auto user = a.Begin({},4);
    const auto normal = a.Label();
    a.Reg(2).Mem("rsRooms").Set(3);
    a.Reg(3).Mem("m_bJoinSessionInProgress").Op({K::kNot});
    a.Branch(K::kIf,normal);
    a.Reg(3).Mem("rsJoin").Op({K::kNot});
    a.Branch(K::kIf,normal);
    a.Reg(3).Mem("rsJoin").Op({K::kReturn});
    a.Bind(normal);
    a.Reg(3).Mem("m_arrUsers").Reg(3).Mem("m_iSelectedUser").Op({K::kGetMember,K::kReturn});
    a.End(user);
    a.Op({K::kSetMember});
  });
  return FinishScript(file,at,a);
}

// Point directly at the clicked row before the game's normal handler runs.
// Both controls own their validation, confirm sound and navigation state.
Bytes WithPointerRows(const Bytes& original, bool popup) {
  AptFile file(original);
  const char* control = popup ? "rcButtons" : "rcSettings";
  Require(file, {"localEventHandler",control}, "row selection");
  const size_t at = file.Aligned();
  Script a(file,at);
  RunOnce(a,popup,4,[&] {
    const auto done = a.Label();
    if (!popup)
      a.Var("online").Mem("screens").Mem("matchmaking").Mem("CreateSessionScreen").Mem("prototype").Set(3);
    a.Reg(3).Mem("rsRowEvent").Op({K::kUndefined,K::kEquals,K::kNot});
    a.Branch(K::kIf,done);
    a.Reg(3).S("rsRowEvent").Reg(3).Mem("localEventHandler").Op({K::kSetMember});
    if (popup) a.Reg(2).S("rsPopupOwner").Reg(3).Op({K::kSetMember});
    a.Reg(3).S("localEventHandler");
    const auto fn = a.Begin({"keyCode","controllerId"},6);
    const auto stock = a.Label();
    if (popup) a.Reg(2).Mem("rsPopupOwner").Set(5);
    else a.Reg(1).Set(5);
    a.S(popup ? "RSgrid:?dialog" : "RSgrid:?setting").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,stock);
    a.S("RSgrid:?index").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kToNumber}).Int(1).Reg(5).Mem(control).CallPop("setSelectedIndex");
    a.Bind(stock);
    a.Reg(4).Reg(3).Int(2).Reg(5).S("rsRowEvent").Op({K::kCallMethod,K::kReturn});
    a.End(fn);
    a.Op({K::kSetMember});
    a.Bind(done);
  });
  return FinishScript(file,at,a);
}

// Interpose before the main menu is handed to the data manager. Preserve
// the installed menu pack and delegate every non-Y key to its own handler.
Bytes WithDirectLobby(const Bytes &original) {
  AptFile file(original);
  Require(file, {"objMainMenu", "handleEvent", "gMenuLoadedCb", "gLoadRoomListCb",
                 "gLoginMenuAction", "selectedFilterId"}, "main menu");
  auto &data = file.data();
  // Replace the final gMenuLoadedCb(objMainMenu) with a handoff to the
  // appended action. Borrow the diagnostic string as a temporary key,
  // preserving the original handler's trace for navigation diagnostics.
  constexpr auto pending = "mainMenuItems::handleEvent()";
  const Bytes trace{0xA3,0x01,0xEB,0x26,0xB9,0x02};
  const Bytes end{0xAE,0x2C,0x5A,0x71,0xA3,0x03,0xDF,0x5D,0x00};
  // The last one: a script patched by appending a changed copy of itself (the PWHL update's main menu holds five,
  // its header pointing at the last) runs the last copy; the stock one has one.
  auto it = std::find_end(data.begin(),data.end(),end.begin(),end.end());
  if (it == data.end() ||
      !file.Has(pending) || std::search(data.begin(),data.end(),trace.begin(),trace.end()) == data.end())
    throw std::runtime_error("unknown main menu handoff");
  const Bytes save{0x71,0xA3,0x01,0xEB,0xAE,0x2C,0x4F,0x00};
  std::copy(save.begin(),save.end(),it);
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 4, [&] {
    a.Reg(2).Mem(pending).Set(3);
    a.Reg(2).S(pending).Op({K::kUndefined,K::kSetMember});
    a.Reg(3).S("rsOriginalEvent").Reg(3).Mem("handleEvent").Op({K::kSetMember});
    a.Reg(3).S("handleEvent");
    const auto fn = a.Begin({"keyCode"},12);
    const auto other = a.Label();
    a.Reg(3).Reg(2).Mem("INPUTCODE").Mem("OPTION_TOP").Op({K::kEquals,K::kNot});
    a.Branch(K::kIf,other);
    // Direct entry has no menu item to supply the controller ID.
    a.Int(0).Reg(2).Mem("gSLM").S("GetLeadControllerID").Op({K::kCallMethod}).Set(4);
    const auto lobby = a.Label();
    a.S("RSgrid:?tile").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,lobby);
    a.S("RSgrid:?index").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kToNumber}).Set(5);
    a.Reg(2).Mem("EA_ZONE").Mem("gMainMenu").Mem("mMenuDataManagerInstance").Set(6);
    // The manager counts hidden entries and header clips. The rail only
    // counts visible options, so map that ordinal before activating.
    const auto skip = a.Label(), loop = a.Label(), next = a.Label(), found = a.Label();
    a.Int(0).Reg(6).S("GetNumMenuItemsInCurrentMenu").Op({K::kCallMethod}).Set(7);
    a.Int(0).Set(8);
    a.Int(0).Set(9);
    a.Reg(2).Mem("EA_ZONE").Mem("gMainMenu").Mem("mCurrentMenuHolder").Set(10);
    a.Bind(loop);
    a.Reg(8).Reg(7).Op({K::kLess,K::kNot});
    a.Branch(K::kIf,skip);
    a.Reg(10).S("mcMenuItem").Reg(8).Op({K::kAdd,K::kGetMember}).Set(11);
    a.Int(0).Reg(11).S("IsVisible").Op({K::kCallMethod,K::kNot});
    a.Branch(K::kIf,next);
    a.Int(0).Reg(11).S("IsHeader").Op({K::kCallMethod});
    a.Branch(K::kIf,next);
    a.Reg(9).Reg(5).Op({K::kEquals});
    a.Branch(K::kIf,found);
    a.Reg(9).Op({K::kIncrement}).Set(9);
    a.Bind(next);
    a.Reg(8).Op({K::kIncrement}).Set(8);
    a.Branch(K::kJump,loop);
    a.Bind(found);
    a.Reg(8).Int(1).Reg(6).CallPop("SetCurrentMenuItemByIndex");
    a.Int(0).Reg(2).Mem("EA_ZONE").Mem("gMainMenu").CallPop("UpdateHighighlight");
    // A direction or hover the overlay mapped (menu_kbm::TakeSelectRequest) only moves the
    // selection: one move in place of stepping through the items between.
    a.S("RSgrid:?select").Op({0x26});
    CoopAllowed(a);
    a.Branch(K::kIf,skip);
    a.Reg(4).Int(1).Reg(6).CallPop("ActivateCurrentMenuItem");
    a.Bind(skip);
    a.Op({K::kUndefined,K::kReturn});
    a.Bind(lobby);
    // Release focus and play the normal single screen-link selection cue.
    for (const char* method : {"OnPreActivateMenuWithScreenLink", "OnActivateMenuWithScreenLink"})
      a.Reg(4).Int(1).Reg(2).Mem("EA_ZONE").Mem("gMainMenu").CallPop(method);
    // Same login gate and arguments as OSDK_LOBBY in mainmenuitems.
    a.S("selectedFilterId").S("default").Int(1).Op({K::kInitObject});
    a.Reg(2).Mem("gLoadRoomListCb").Reg(4);
    a.Int(3).Reg(2).CallPop("gLoginMenuAction").Op({K::kUndefined,K::kReturn});
    a.Bind(other);
    a.Reg(3).Int(1).Reg(1).S("rsOriginalEvent").Op({K::kCallMethod,K::kReturn});
    a.End(fn);
    a.Op({K::kSetMember});
    a.Reg(3).Int(1).Reg(2).CallPop("gMenuLoadedCb");
  });
  return FinishScript(file,at,a);
}


} // namespace

// The base of the state movies; also on launches that reuse the generated files.
static void LoadSpectateStateBase(const std::filesystem::path &root) {
  try {
    auto base = std::make_shared<const Bytes>(Source(root, "fe/ion/game/menus/onlinepauselimited.big"));
    std::lock_guard lock(g_state_mutex);
    g_state_base = std::move(base);
  } catch (const std::exception &e) {
    REXLOG_WARN("[spectate-ui] state movies unavailable: {}", e.what());
  }
}

void PrepareSpectateAssets(const std::filesystem::path &root, const std::filesystem::path &cache) {
  // Dev: NHL_SPECTATE_UI=0 serves the stock movies (a run's leftovers are removed).
  const char *off = std::getenv("NHL_SPECTATE_UI");
  const bool enabled = !(off && std::string_view(off) == "0");
  // The scorebugs' cached copies are the logo pass's output (RedrawMenuLogos), so they are
  // patched in place; the others come from the game files each launch.
  struct Patch {
    const char *rel;
    Bytes (*apply)(const Bytes &);
    bool from_cache;
  };
  static const Patch kPatches[] = {
      {"fe/ion/online/screens/matchmaking/gamebrowser.big", WithLiveGames, false},
      {"fe/ion/game/overlays/overlay_0.big", [](const Bytes &b) { return WithSpectatingTag(b, true); }, true},
      // The shootout scorebug has no drop-down message: the overlay card shows notices there.
      {"fe/ion/game/overlays/overlay_27.big", [](const Bytes &b) { return WithSpectatingTag(b, false); }, true},
      {"fe/ion/game/menus/onlinepauselimited.big",
       [](const Bytes &b) { return WithSpectatorMenu(b, "objOnlineLimitedPauseMenu"); }, false},
      {"fe/ion/game/menus/offlinepause.big",
       [](const Bytes &b) { return WithSpectatorMenu(b, "objOfflinePauseMenu"); }, false},
      {"fe/ion/external/ion_online/main/zoneonlinemain.big", WithWatchRequests, false},
  };
  for (const auto &p : kPatches) {
    const auto out = cache / p.rel;
    try {
      std::error_code ec;
      if (!enabled) {
        if (!p.from_cache) std::filesystem::remove(out, ec);
        continue;
      }
      const bool cached = p.from_cache && std::filesystem::exists(out, ec);
      const Bytes input = cached ? Read(out) : Source(root, p.rel);
      // A cached scorebug may still be the last run's patched copy (the logo pass failed).
      if (cached && std::search(input.begin(), input.end(), kMarker, kMarker + std::strlen(kMarker)) !=
                        input.end())
        continue;
      Write(out, p.apply(input));
      REXLOG_INFO("[spectate-ui] {} patched", p.rel);
    } catch (const std::exception &e) {
      std::error_code ec;
      if (!p.from_cache) std::filesystem::remove(out, ec);
      REXLOG_WARN("[spectate-ui] {} left stock: {}", p.rel, e.what());
    }
  }
  try {
    const Bytes base = Source(root, "fe/ion/game/menus/onlinepauselimited.big");
    const auto dir = cache / "fe/ion/game/rinkside";
    const SpectateState none;
    Write(dir / "rsstate.big", StateMovie(base, &none));
    Write(dir / "rshud.big", StateMovie(base, &none));
    for (const char *cmd : {"cam0", "cam1", "cam2", "next", "prev", "leave", "notice", "forfeit"})
      Write(dir / (std::string("rscmd_") + cmd + ".big"), StateMovie(base, nullptr));
  } catch (const std::exception &e) {
    REXLOG_WARN("[spectate-ui] state movies unavailable: {}", e.what());
  }
}

std::shared_ptr<const std::vector<uint8_t>> SpectateStateMovie(const SpectateState &state) {
  std::shared_ptr<const Bytes> base;
  {
    std::lock_guard lock(g_state_mutex);
    base = g_state_base;
  }
  if (!base) return nullptr;
  try {
    return std::make_shared<const Bytes>(StateMovie(*base, &state));
  } catch (const std::exception &e) {
    REXLOG_WARN("[spectate-ui] state movie failed: {}", e.what());
    return nullptr;
  }
}

namespace {
// What the generated files were made from and what was made: this exe (its code
// and art), the dev switches below, every game file read and every file written,
// by size and write time. A launch whose stamp matches the stored one reuses the
// files instead of redrawing them (~2 s).
std::string InputsStamp(const std::vector<std::filesystem::path> &inputs) {
  const auto line = [](const std::filesystem::path &p) {
    const auto u8 = p.u8string();
    std::string name(reinterpret_cast<const char *>(u8.data()), u8.size());
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec)
      return name + "\t-\n";
    const auto time = std::filesystem::last_write_time(p, ec).time_since_epoch().count();
    return name + "\t" + std::to_string(size) + "\t" + std::to_string(time) + "\n";
  };
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const char *skip = std::getenv("NHL_BRANDING_SKIP");
  const char *spectate = std::getenv("NHL_SPECTATE_UI");
  const char *menu_speed = std::getenv("NHL_MENU_SPEED");
  std::string stamp = "skip\t" + std::string(skip ? skip : "") + "\tspectate_ui\t" +
                      std::string(spectate ? spectate : "") + "\tmenu_speed\t" +
                      std::string(menu_speed ? menu_speed : "") + "\tmods\t" + nhl::mods::StampKey() +
                      "\n" + line(exe);
  for (const auto &p : inputs)
    stamp += line(p);
  return stamp;
}
// The input list of a stored stamp (its lines after the first two).
std::vector<std::filesystem::path> StampInputs(const std::string &stamp) {
  std::vector<std::filesystem::path> inputs;
  size_t at = 0;
  for (int skipped = 0; at < stamp.size(); ++skipped) {
    const size_t end = stamp.find('\n', at);
    if (end == std::string::npos)
      break;
    if (skipped >= 2) {
      const auto *name = reinterpret_cast<const char8_t *>(stamp.data() + at);
      inputs.emplace_back(std::u8string(name, stamp.find('\t', at) - at));
    }
    at = end + 1;
  }
  return inputs;
}
// Every generated file but the menu notification, which follows the last
// ranked game. True when all of them were made.
bool Generate(const std::filesystem::path &root, const std::filesystem::path &cache) {
  bool complete = true;
  try {
    const std::filesystem::path title =
        "fe/ion/game/screens/bootflow/03_pressstart.big";
    const std::filesystem::path secondary =
        "fe/ion/artassets/pressstart/pressstartlogo.big";
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
      throw std::runtime_error("COM unavailable");
    // PRESS START's title and logo: a mod's own are served as the mod made them.
    if (nhl::mods::Provides(RelText(title)))
      REXLOG_INFO("[branding] {} left to a mod", RelText(title));
    else
      Write(cache / title, WithTitle(Source(root, title), Art(10205)));
    if (nhl::mods::Provides(RelText(secondary)))
      REXLOG_INFO("[branding] {} left to a mod", RelText(secondary));
    else
      Write(cache / secondary, Replace(Source(root, secondary), Resource(10202), "2", 256));
    REXLOG_INFO("[branding] Rinkside title overlays ready");
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] title overlay unavailable: {}", e.what());
  }
  {
    const std::filesystem::path framework = "fe/ion/external/ion_sports07/fw/main.big";
    const std::filesystem::path intro = "fe/movies/ntsc/ealogo.vp6";
    try {
      // The script first: the replay wipe shows the EA SPORTS logo if played visibly.
      Write(cache / framework, WithInvisibleBootMovie(Source(root, framework)));
      Write(cache / intro, Source(root, "fe/movies/ntsc/replaywipe.vp6"));
      REXLOG_INFO("[branding] EA intro movie hidden (menus' music starts at launch)");
    } catch (const std::exception &e) {
      complete = false;
      std::error_code ec;
      std::filesystem::remove(cache / framework, ec);
      std::filesystem::remove(cache / intro, ec);
      REXLOG_WARN("[branding] EA intro movie kept: {}", e.what());
    }
  }
  try {
    const unsigned redrawn = RedrawMenuLogos(root, cache);
    complete = complete && redrawn == std::size(kSlots);
    REXLOG_INFO("[branding] {} of {} menu EA logos redrawn", redrawn, std::size(kSlots));
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] menu EA logos kept: {}", e.what());
  }
  // After the menu logos: the scorebugs' logos were redrawn into the generated copies.
  PrepareSpectateAssets(root, cache);
  PrepareMenuSpeedAssets(root, cache);
  PrepareCoopVersusAssets(root, cache);
  try {
    // After the menu logos: the card's emblem was redrawn into the generated copy.
    const std::filesystem::path card =
        "fe/ion/game/custom/leaderboardsummarycard/leaderboardplayercard.big";
    WriteRankIcons(root, cache);
    Write(cache / card, WithRankCard(std::filesystem::exists(cache / card) ? Read(cache / card)
                                                                            : Source(root, card)));
    REXLOG_INFO("[branding] leaderboard player card shows record, rank and badge");
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] leaderboard player card unchanged: {}", e.what());
  }
  try {
    const std::filesystem::path card = "fe/ion/game/custom/playermodule/playermodulecomponent.big";
    Write(cache / card, WithOtpPlayerCard(std::filesystem::exists(cache / card) ? Read(cache / card)
                                                                                : Source(root, card)));
    REXLOG_INFO("[branding] online player card labels PTS and LVL");
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] online player card unchanged: {}", e.what());
  }
  {
    const std::filesystem::path report = "fe/ion/game/screens/online/proprogressreportscreen.big";
    try {
      Write(cache / report, WithoutSeasonProgress(Source(root, report)));
      REXLOG_INFO("[branding] EASHL progress report goes to the post-game menu (no season data pop-up)");
    } catch (const std::exception &e) {
      complete = false;
      std::error_code ec;
      std::filesystem::remove(cache / report, ec);
      REXLOG_WARN("[branding] EASHL progress report unchanged: {}", e.what());
    }
  }
  {
    const std::filesystem::path room = "fe/ion/external/ion_online/screens/online/lobby/room.big";
    try {
      Write(cache / room, WithSessionGrid(Source(root, room)));
      const auto create = room.parent_path() / "createroom.big";
      const std::filesystem::path list = "fe/ion/online/screens/rooms/roomlistscreen.big";
      Write(cache / create, WithLobbyForm(Source(root, create),true));
      Write(cache / list, WithLobbyForm(Source(root, list),false));
    } catch (const std::exception &e) {
      complete = false;
      std::error_code ec;
      std::filesystem::remove(cache / room, ec);
      REXLOG_WARN("[branding] room unchanged: {}", e.what());
    }
  }
  {
    for (bool popup : {true,false}) {
      const std::filesystem::path path = popup ? "fe/ion/external/ion_sports07/components/stdpopup.big" :
                                                "fe/ion/online/screens/matchmaking/createsessionscreen.big";
      try {
        Write(cache / path, WithPointerRows(Source(root,path),popup));
      } catch (const std::exception& e) {
        complete = false;
        REXLOG_WARN("[branding] pointer selection unavailable for {}: {}",path.string(),e.what());
      }
    }
    const std::filesystem::path menu = "fe/ion/game/menus/mainmenuitems.big";
    try {
      Write(cache / menu, WithDirectLobby(Source(root, menu)));
      REXLOG_INFO("[branding] direct Lobby action installed");
    } catch (const std::exception &e) {
      complete = false;
      REXLOG_WARN("[branding] main menu left unchanged: {}", e.what());
    }
  }
  {
    const std::filesystem::path welcome = "fe/ion/online/screens/login/welcomebackscreen.big";
    try {
      WriteMarkMovie(root, cache);
      Write(cache / welcome, WithWelcomeScreen(Source(root, welcome)));
      REXLOG_INFO("[branding] login welcome screen auto-continues");
    } catch (const std::exception &e) {
      complete = false;
      std::error_code ec;
      std::filesystem::remove(cache / welcome, ec);
      REXLOG_WARN("[branding] login welcome screen unchanged: {}", e.what());
    }
  }
  // Dev: NHL_BRANDING_SKIP=teamselect,autosave leaves those archives unpatched.
  const auto skipped = [](std::string_view name) {
    const char *skip = std::getenv("NHL_BRANDING_SKIP");
    return skip && std::string_view(skip).find(name) != std::string_view::npos;
  };
  try {
    const std::filesystem::path team_select =
        "fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big";
    if (skipped("teamselect")) {
      std::filesystem::remove(cache / team_select);
      REXLOG_INFO("[branding] ranked team-select display skipped (NHL_BRANDING_SKIP)");
    } else {
      Write(cache / team_select, WithRankedPlayerNames(Source(root, team_select)));
      REXLOG_INFO("[branding] ranked team-select display binding ready");
    }
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] ranked team-select display unavailable: {}", e.what());
  }
  try {
    const std::filesystem::path save_load =
        "fe/ion/external/fesaveload/main/saveloadmain.big";
    if (skipped("autosave")) {
      std::filesystem::remove(cache / save_load);
    } else {
      Write(cache / save_load, WithoutAutosaveNotice(Read(root / save_load)));
      REXLOG_INFO("[branding] autosave notice skipped");
    }
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[branding] autosave notice kept: {}", e.what());
  }
  return complete;
}
void WriteNotification(const std::filesystem::path &root, const std::filesystem::path &cache) {
  try {
    const std::filesystem::path notification =
        "fe/ion/game/components/nhl_proshopnotification.big";
    // A recent ranked game replaces the welcome: a promotion, or the rating change.
    // Only an answer already in: the loose tree records every file's size when it
    // mounts, right after this, so the file must not change later.
    std::string text = "Welcome to rinkside!";
    if (g_ranked_message.valid() &&
        g_ranked_message.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      if (auto ranked = g_ranked_message.get()) text = *ranked;
    } else if (g_ranked_message.valid()) {
      REXLOG_INFO("[branding] last ranked game not fetched yet: the welcome is shown");
    }
    Write(cache / notification, WithWelcomeMessage(Source(root, notification), text));
    REXLOG_INFO("[branding] menu notification: {}", text);
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] menu welcome message unavailable: {}", e.what());
  }
}

} // namespace
void StartWelcomeFetch() {
  const char *name = std::getenv("NHL_PROFILE_NAME");
  if (!name || !*name)
    return;
  std::packaged_task<std::optional<std::string>()> task(
      [user = std::string(name)] { return nhl::name_tags::LastRankedMessage(user); });
  g_ranked_message = task.get_future();
  std::thread(std::move(task)).detach();
}
void PrepareAssets(const std::filesystem::path &root,
                   const std::filesystem::path &cache) {
  g_menu_root = root;
  auto stamp_path = cache;
  stamp_path += ".inputs";
  std::string stored;
  {
    std::ifstream f(stamp_path, std::ios::binary);
    stored.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  std::error_code ec;
  // A copy of the game already running on this install mounted these files with their
  // sizes, so they are left as they are. The mutex lives as long as the process (its
  // handle is never closed) and is owned while the files are made: a copy started
  // meanwhile waits for them.
  const auto key = std::hash<std::wstring>{}(std::filesystem::absolute(cache, ec).wstring());
  const HANDLE instance =
      CreateMutexW(nullptr, TRUE, (L"Local\\RinkSide-generated-" + std::to_wstring(key)).c_str());
  const bool other_copy = instance && GetLastError() == ERROR_ALREADY_EXISTS;
  if (other_copy) {
    WaitForSingleObject(instance, 60000);
    REXLOG_INFO("[branding] another copy of the game is running: its generated files are used");
  } else if (!stored.empty() && std::filesystem::is_directory(cache, ec) &&
             InputsStamp(StampInputs(stored)) == stored) {
    REXLOG_INFO("[branding] generated files reused (inputs unchanged)");
  } else {
    std::filesystem::remove(stamp_path, ec);
    std::filesystem::remove_all(cache, ec);
    std::vector<std::filesystem::path> inputs;
    g_inputs = &inputs;
    const bool complete = Generate(root, cache);
    g_inputs = nullptr;
    std::sort(inputs.begin(), inputs.end());
    inputs.erase(std::unique(inputs.begin(), inputs.end()), inputs.end());
    // Stamped even when a patch failed: the failing archive was read, so it is in the
    // inputs and is tried again once it (or the exe) changes, not at every launch.
    if (!complete)
      REXLOG_INFO("[branding] some files left stock: retried when their inputs change");
    try {
      Write(stamp_path, [&] {
        const auto stamp = InputsStamp(inputs);
        return Bytes(stamp.begin(), stamp.end());
      }());
    } catch (const std::exception &e) {
      REXLOG_WARN("[branding] input stamp not saved: {}", e.what());
    }
  }
  if (!other_copy)
    WriteNotification(root, cache);
  if (instance)
    ReleaseMutex(instance); // fails harmlessly when the wait above timed out
  LoadSpectateStateBase(root);
  // Dev: NHL_BRANDING_DUMP=<dir> writes every arena file the game would serve
  // redrawn (see PatchArenaTextures) under <dir>, for inspection.
  if (const char *dump = std::getenv("NHL_BRANDING_DUMP"); dump && *dump) {
    unsigned files = 0, logos = 0;
    for (const char *dir : {"rendering/stadium", "rendering/jumbotron", "rendering/icesurface",
                            "rendering/puck", "rendering/banner"}) {
      std::error_code ec;
      for (const auto &entry : std::filesystem::directory_iterator(root / dir, ec)) {
        if (entry.path().extension() != ".rx2")
          continue;
        unsigned redrawn = 0;
        try {
          if (const auto data = PatchArenaTextures(Read(entry.path()), &redrawn)) {
            Write(std::filesystem::path(dump) / dir / entry.path().filename(), *data);
            ++files, logos += redrawn;
          }
        } catch (const std::exception &e) {
          REXLOG_WARN("[branding] dump of {} failed: {}", entry.path().string(), e.what());
        }
      }
    }
    REXLOG_INFO("[branding] dumped {} arena files ({} EA logos) to {}", files, logos, dump);
  }
}
std::shared_ptr<const std::vector<uint8_t>> PatchArenaTextures(const std::vector<uint8_t> &rx2,
                                                               unsigned *redrawn) {
  if (redrawn)
    *redrawn = 0;
  try {
    const auto rasters = Rx2Rasters(rx2);
    std::shared_ptr<std::vector<uint8_t>> out;
    for (const auto &layout : rasters) {
      if (!layout.size)
        continue;
      const uint64_t hash = Fnv1a(rx2.data() + layout.data, layout.size);
      Image img;
      unsigned x0 = layout.w, y0 = layout.h, x1 = 0, y1 = 0;
      std::vector<ArenaSlot> slots;
      for (const auto &entry : kArenaSlots)
        if (entry.hash == hash)
          slots.push_back(entry);
      if (std::find(std::begin(kBoardStrips), std::end(kBoardStrips), hash) !=
          std::end(kBoardStrips)) {
        auto &art = SharedArt();
        std::lock_guard<std::mutex> guard(art.draw);
        if (!out)
          out = std::make_shared<std::vector<uint8_t>>(rx2);
        img = Decode(*out, layout);
        PaintBoardStrip(img, art);
        Encode(*out, layout, img, 0, 0, layout.w, layout.h);
        EncodeMips(*out, layout, img, 0, 0, layout.w, layout.h);
        if (redrawn)
          *redrawn += unsigned(1 + std::size(kBoardLogoTiles) + std::size(kBoardPartnerTiles));
        continue;
      }
      if (std::find(std::begin(kBoardTrims), std::end(kBoardTrims), hash) !=
          std::end(kBoardTrims)) {
        if (!out)
          out = std::make_shared<std::vector<uint8_t>>(rx2);
        img = Decode(*out, layout);
        WarmBoardTrim(img);
        Encode(*out, layout, img, 0, 0, layout.w, layout.h);
        EncodeMips(*out, layout, img, 0, 0, layout.w, layout.h);
        if (redrawn)
          ++*redrawn;
        continue;
      }
      for (const auto &entry : slots) {
        auto &art = SharedArt();
        std::lock_guard<std::mutex> guard(art.draw);
        if (!out)
          out = std::make_shared<std::vector<uint8_t>>(rx2);
        if (img.rgba.empty())
          img = Decode(*out, layout);
        const auto r = Paint(img, entry.slot, *art.art[entry.slot.art]);
        Encode(*out, layout, img, r[0], r[1], r[2], r[3]);
        x0 = std::min(x0, r[0]), y0 = std::min(y0, r[1]);
        x1 = std::max(x1, r[2]), y1 = std::max(y1, r[3]);
        if (redrawn)
          ++*redrawn;
      }
      if (x1 > x0)
        EncodeMips(*out, layout, img, x0, y0, x1, y1);
    }
    return out;
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] arena textures kept: {}", e.what());
    if (redrawn)
      *redrawn = 0;
    return nullptr;
  }
}
// --- PlayStation button icons (shared/input/ps_buttons.cpp) ----------------------------
// The menus' button icons are fe/ion/external/ion_sports07/platform/proxy/art/<button>.big,
// each one XPR2 texture (DXT5, 32 or 64 texels a side) drawn 1:1 from its top-left corner:
// the visible part is a smaller rectangle there, the rest is edge padding. Face buttons,
// Start, Back and Guide get RinkSide's own PlayStation pictures (tools/content/ps_button_art.py,
// shared/assets/branding/ps); the shoulder, trigger and stick icons keep the game's white
// shapes and get new lettering (LB -> L1, LS -> L, ...).
namespace {
enum PsArt : unsigned {
  kCross, kCircle, kSquare, kTriangle, kOptions, kCreate, kPs,
  kLabelL, kLabelR, kLabelL1, kLabelR1, kLabelL2, kLabelR2, kLabelL3, kLabelR3, kPsArtCount
};
constexpr unsigned kPsArtResource = 10220;  // shared/assets/branding/branding.rc.in, in PsArt order
struct PsButton {
  const char *stem;
  PsArt art;
  unsigned w, h;             // the visible rectangle of a replaced picture (0: lettering only)
  PsArt second = kPsArtCount;  // the lettering of a second texture (LB/RB, LT/RT pairs)
};
constexpr PsButton kPsButtons[] = {
    {"a", kCross, 22, 22},     {"b", kCircle, 22, 22},     {"x", kSquare, 22, 22},
    {"y", kTriangle, 22, 22},  {"start", kOptions, 26, 22}, {"select", kCreate, 26, 22},
    {"hud", kPs, 29, 29},      {"lb", kLabelL1, 0, 0},      {"rb", kLabelR1, 0, 0},
    {"lbrb", kLabelL1, 0, 0, kLabelR1}, {"lt", kLabelL2, 0, 0}, {"rt", kLabelR2, 0, 0},
    {"ltrt", kLabelL2, 0, 0, kLabelR2},  {"l3", kLabelL3, 0, 0},      {"r3", kLabelR3, 0, 0},
    {"las", kLabelL, 0, 0},    {"las_all", kLabelL, 0, 0},  {"las_d", kLabelL, 0, 0},
    {"las_l", kLabelL, 0, 0},  {"las_lr", kLabelL, 0, 0},   {"las_none", kLabelL, 0, 0},
    {"las_r", kLabelL, 0, 0},  {"las_u", kLabelL, 0, 0},    {"las_ud", kLabelL, 0, 0},
    {"ras", kLabelR, 0, 0},    {"ras_all", kLabelR, 0, 0},  {"ras_d", kLabelR, 0, 0},
    {"ras_l", kLabelR, 0, 0},  {"ras_lr", kLabelR, 0, 0},   {"ras_none", kLabelR, 0, 0},
    {"ras_r", kLabelR, 0, 0},  {"ras_u", kLabelR, 0, 0},    {"ras_ud", kLabelR, 0, 0},
};
struct PsArtSet {
  std::mutex draw;
  std::unique_ptr<Art> art[kPsArtCount];
};
PsArtSet &PsArts() {
  static PsArtSet set;
  static std::once_flag once;
  std::call_once(once, [] {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
      throw std::runtime_error("COM unavailable");
    for (unsigned i = 0; i < kPsArtCount; ++i)
      set.art[i] = std::make_unique<Art>(kPsArtResource + i);
  });
  return set;
}
unsigned Luma(const uint8_t *p) { return (p[0] * 299u + p[1] * 587u + p[2] * 114u) / 1000u; }
// The game's dark lettering on a white button shape replaced by `label`: the opaque dark
// texels with light opaque texels on both sides on their row are the letters; their
// rectangle (and its anti-aliased rim) is refilled from the light texels around it, row by
// row, and the label is drawn into it at the letters' height. False when no letters are found.
bool Reletter(Image &img, const Art &label) {
  const unsigned w = img.w, h = img.h;
  auto light = [&](unsigned x, unsigned y) {
    const auto p = img.at(x, y);
    return p[3] >= 200 && Luma(p) >= 170;
  };
  auto dark = [&](unsigned x, unsigned y) {
    const auto p = img.at(x, y);
    return p[3] >= 32 && Luma(p) < 170;
  };
  unsigned x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      const auto p = img.at(x, y);
      if (p[3] < 200 || Luma(p) >= 110)
        continue;
      bool left = false, right = false;
      for (unsigned k = 1; k <= 7 && !left; ++k)
        left = x >= k && light(x - k, y);
      for (unsigned k = 1; k <= 7 && !right; ++k)
        right = x + k < w && light(x + k, y);
      if (left && right)
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
  if (x1 < x0 || y1 < y0)
    return false;
  // The letters: dark texels grown from the detected ones, except the shape's own outline
  // (texels within two of a see-through one), so its notches and edges stay. A flood from
  // the see-through texels would also take letters that touch the outline.
  const unsigned bx0 = x0 > 2 ? x0 - 2 : 0, by0 = y0 ? y0 - 1 : 0;
  const unsigned bx1 = std::min(x1 + 2, w - 1), by1 = std::min(y1 + 1, h - 1);
  const size_t count = size_t(w) * h;
  std::vector<uint8_t> outside(count), mask(count);
  std::vector<size_t> queue;
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      if (img.at(x, y)[3] >= 32)
        continue;
      for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
          const int nx = int(x) + dx, ny = int(y) + dy;
          if (nx >= 0 && ny >= 0 && nx < int(w) && ny < int(h))
            outside[size_t(ny) * w + unsigned(nx)] = 1;
        }
    }
  for (unsigned y = y0; y <= y1; ++y)
    for (unsigned x = x0; x <= x1; ++x) {
      const auto p = img.at(x, y);
      if (p[3] >= 200 && Luma(p) < 110) {
        bool left = false, right = false;
        for (unsigned k = 1; k <= 7 && !left; ++k) left = x >= k && light(x - k, y);
        for (unsigned k = 1; k <= 7 && !right; ++k) right = x + k < w && light(x + k, y);
        const size_t i = size_t(y) * w + x;
        if (left && right && !outside[i]) mask[i] = 1, queue.push_back(i);
      }
    }
  for (size_t i = 0; i < queue.size(); ++i) {
    const unsigned x = unsigned(queue[i] % w), y = unsigned(queue[i] / w);
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx) {
        const int nx = int(x) + dx, ny = int(y) + dy;
        if (nx < int(bx0) || nx > int(bx1) || ny < int(by0) || ny > int(by1)) continue;
        const size_t j = size_t(ny) * w + unsigned(nx);
        if (!mask[j] && !outside[j] && dark(unsigned(nx), unsigned(ny)))
          mask[j] = 1, queue.push_back(j);
      }
  }
  // Plus a texel all round: the letters' light anti-aliased rim, else left as grey specks.
  for (size_t i : queue) {
    const unsigned x = unsigned(i % w), y = unsigned(i / w);
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx) {
        const int nx = int(x) + dx, ny = int(y) + dy;
        if (nx < int(bx0) || nx > int(bx1) || ny < int(by0) || ny > int(by1)) continue;
        const size_t j = size_t(ny) * w + unsigned(nx);
        if (!mask[j] && !outside[j] && img.at(unsigned(nx), unsigned(ny))[3] >= 200)
          mask[j] = 2;
      }
  }
  std::vector<std::array<double, 3>> rows(h);
  std::vector<unsigned> samples(h);
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      const size_t i = size_t(y) * w + x;
      if (!mask[i] && light(x, y)) {
        const auto p = img.at(x, y);
        for (unsigned c = 0; c < 3; ++c) rows[y][c] += p[c];
        ++samples[y];
      }
    }
  for (unsigned y = 0; y < h; ++y)
    if (samples[y]) for (double &c : rows[y]) c /= samples[y];
  for (unsigned y = 0; y < h; ++y) {
    if (samples[y]) continue;
    unsigned from = h;
    for (unsigned d = 1; d < h && from == h; ++d) {
      if (y >= d && samples[y - d]) from = y - d;
      else if (y + d < h && samples[y + d]) from = y + d;
    }
    if (from < h) rows[y] = rows[from];
  }
  for (unsigned y = by0; y <= by1; ++y)
    for (unsigned x = bx0; x <= bx1; ++x) {
      if (!mask[size_t(y) * w + x]) continue;
      auto p = img.at(x, y);
      for (unsigned c = 0; c < 3; ++c) p[c] = uint8_t(std::lround(rows[y][c]));
      p[3] = 255;
    }
  // The new letters, as tall as the old ones (narrower when they would not fit the shape).
  unsigned th = y1 - y0 + 1, tw = unsigned(std::lround(th * label.aspect()));
  const unsigned room = bx1 - bx0 + 1;
  if (tw > room)
    tw = room, th = std::max(1u, unsigned(std::lround(tw / label.aspect())));
  if (!th || !tw)
    return false;
  const Image text = label.Draw(tw, th, false);
  const int cx = int(x0 + x1 + 1) / 2, cy = int(y0 + y1 + 1) / 2;
  Over(img, text, unsigned(std::max(0, cx - int(tw) / 2)), unsigned(std::max(0, cy - int(th) / 2)));
  return true;
}
} // namespace

MenuImage LoadClubPortrait(int club, unsigned index) {
  if (g_menu_root.empty() || unsigned(club) >= 32) return {};
  // Built once on the image worker. A 30-team database can have farm
  // teams in slots 30 and 31, so require the expanded league for those.
  static const auto portraits = [] {
    try {
      return roster_upgrade::ClubPortraits(Source(g_menu_root, "db/nhlng.db"));
    } catch (const std::exception& e) {
      REXLOG_WARN("[menu-art] roster: {}", e.what());
      return roster_upgrade::MenuPortraits{};
    }
  }();
  const auto& ids = portraits[club];
  for (size_t i = index; i < ids.size(); ++i) {
    const auto id = ids[i];
    const auto low = ((id - 1) / 4000) * 4000;
    const std::string file = "artassets/playerheads/p" + std::to_string(low ? low + 1 : 0) +
        "_" + std::to_string(low + 4000) + "/p" + std::to_string(id) + ".big";
    std::error_code ec;
    const auto path = std::filesystem::path("fe/ion") / file;
    if (!nhl::mods::Find(RelText(path)) &&
        !std::filesystem::is_regular_file(g_menu_root.parent_path() / "_mods" / path, ec) &&
        !std::filesystem::is_regular_file(g_menu_root / path, ec)) continue;
    auto photo = LoadMenuImage(file, false);
    if (!photo.rgba.empty()) return photo;
  }
  return {};
}

MenuImage LoadMenuImage(const std::string &relative, bool playstation) {
  try {
    if (relative == "rinkside/player" || relative == "rinkside/ice-logo") {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      if (FAILED(com) && com != RPC_E_CHANGED_MODE) return {};
      struct Apartment {
        bool owns;
        ~Apartment() { if (owns) CoUninitialize(); }
      } apartment{SUCCEEDED(com)};
      const Art artwork(relative == "rinkside/player" ? 10235 : 10236);
      constexpr unsigned width = 1100;
      auto photo = artwork.Draw(width, unsigned(width / artwork.aspect()), false);
      return {photo.w, photo.h, std::move(photo.rgba)};
    }
    if (g_menu_root.empty()) return {};
    const auto big = Source(g_menu_root, "fe/ion/" + relative);
    const bool button = relative.starts_with("external/ion_sports07/platform/proxy/art/");
    // Texture entry IDs differ across jerseys. Identify the XPR2, not its ID.
    for (const auto &entry : Parse(big)) {
      if (entry.marker) continue;
      auto bytes = Unpack(entry.bytes);
      if (bytes.size() < 96 || Word(bytes, 0) != 0x58505232) continue;
      const auto layout = Describe(bytes);
      if (layout.w > 1024 || layout.h > 1024) continue;
      auto image = Decode(bytes, layout);
      // Both controller atlases and player headshots have transparent padding.
      if (button || relative.starts_with("artassets/playerheads/")) {
        unsigned visibleW = image.w, visibleH = image.h;
        if (button) {
          // Draw straight to RGBA. StoreLossless swaps red and blue for the
          // guest texture fetch, which ImGui never performs.
          const auto stem = std::filesystem::path(relative).stem().string();
          for (const auto &b : kPsButtons) {
            if (stem != b.stem) continue;
            // Atlas edge padding can be opaque. Restrict Xbox glyphs to
            // the same visible rectangle the original movie samples.
            if (b.w && b.h) {
              visibleW = std::min(visibleW, b.w);
              visibleH = std::min(visibleH, b.h);
            }
            if (!playstation) break;
            auto &arts = PsArts();
            std::lock_guard<std::mutex> guard(arts.draw);
            const auto &art = *arts.art[b.art];
            if (b.w) {
              auto icon = art.Draw(unsigned(std::lround(96 * art.aspect())), 96, false);
              return {icon.w, icon.h, std::move(icon.rgba)};
            }
            Reletter(image, art);
            break;
          }
        }
        // DXT edge extrusion can extend a translucent row down to the
        // end of the atlas. Bound controller art by its solid pixels first.
        const unsigned threshold = button ? 64 : 16;
        unsigned left = image.w, top = image.h, right = 0, bottom = 0;
        for (unsigned y = 0; y < visibleH; ++y)
          for (unsigned x = 0; x < visibleW; ++x)
            if (image.at(x, y)[3] >= threshold) {
              left = std::min(left, x);
              top = std::min(top, y);
              right = std::max(right, x + 1);
              bottom = std::max(bottom, y + 1);
            }
        if (right <= left || bottom <= top) return {};
        if (button) {
          if (left) --left;
          if (top) --top;
          right = std::min(right + 1, visibleW);
          bottom = std::min(bottom + 1, visibleH);
        }
        MenuImage out{right - left, bottom - top, {}};
        for (unsigned y = top; y < bottom; ++y) {
          const auto *row = image.at(left, y);
          out.rgba.insert(out.rgba.end(), row, row + 4 * out.width);
        }
        return out;
      }
      return {image.w, image.h, std::move(image.rgba)};
    }
  } catch (const std::exception &e) {
    REXLOG_WARN("[menu-art] {}: {}", relative, e.what());
  }
  return {};
}

std::shared_ptr<const std::vector<uint8_t>> PlayStationButton(const std::vector<uint8_t> &big,
                                                              std::string_view stem) {
  const PsButton *button = nullptr;
  for (const auto &b : kPsButtons)
    if (stem.size() == std::strlen(b.stem) &&
        std::equal(stem.begin(), stem.end(), b.stem,
                   [](char x, char y) { return char(std::tolower(uint8_t(x))) == y; }))
      button = &b;
  if (!button)
    return nullptr;
  try {
    auto entries = Parse(Bytes(big.begin(), big.end()));
    unsigned textures = 0;
    for (auto &entry : entries) {
      if (entry.marker || entry.bytes.size() < 2 || entry.bytes[0] != 0x10 || entry.bytes[1] != 0xFB)
        continue;
      Bytes texture = Unpack(entry.bytes);
      if (texture.size() < 4 || Word(texture, 0) != 0x58505232)
        continue;
      const Layout layout = Describe(texture);
      Image img = Decode(texture, layout);
      auto &arts = PsArts();
      {
        std::lock_guard<std::mutex> guard(arts.draw);
        const PsArt which = textures && button->second != kPsArtCount ? button->second : button->art;
        const Art &art = *arts.art[which];
        if (button->w) {
          // A new picture: everything else cleared, the picture inside the visible
          // rectangle less a texel all round, its proportions kept, centred.
          std::fill(img.rgba.begin(), img.rgba.end(), uint8_t(0));
          const unsigned bw = std::min(button->w, layout.w) - 2, bh = std::min(button->h, layout.h) - 2;
          unsigned dw = bw, dh = unsigned(std::lround(bw / art.aspect()));
          if (dh > bh)
            dh = bh, dw = unsigned(std::lround(bh * art.aspect()));
          Over(img, art.Draw(dw, dh, false), 1 + (bw - dw) / 2, 1 + (bh - dh) / 2);
        } else if (!Reletter(img, art)) {
          REXLOG_WARN("[ps-buttons] {}: no lettering found, kept", stem);
          return nullptr;
        }
      }
      // Lossless: re-encoding as DXT5 left block noise on the coloured glyphs' edges and
      // on the relettered shapes. An icon with mips keeps DXT5.
      if (layout.blocks() && !layout.mips) {
        StoreLossless(texture, layout, std::move(img));
      } else {
        Encode(texture, layout, img, 0, 0, layout.w, layout.h);
        EncodeMips(texture, layout, img, 0, 0, layout.w, layout.h);
      }
      entry.bytes = std::move(texture);  // stored as it is, as WithTitle does
      ++textures;
    }
    if (!textures)
      throw std::runtime_error("no texture");
    return std::make_shared<std::vector<uint8_t>>(Repack(Bytes(big.begin(), big.end()), entries));
  } catch (const std::exception &e) {
    REXLOG_WARN("[ps-buttons] {}: kept ({})", stem, e.what());
    return nullptr;
  }
}

std::shared_ptr<const std::vector<uint8_t>> OntoOutdoorIce(const std::vector<uint8_t> &rx2) {
  // The ice white of the ice decals' see-through texels (ice_hotspot_*, centerlogo_*).
  constexpr uint8_t kIce[3] = {231, 233, 231};
  try {
    auto out = std::make_shared<std::vector<uint8_t>>(rx2);
    for (const auto &layout : Rx2Rasters(rx2)) {
      if (!layout.size)
        continue;
      Image img = Decode(*out, layout);
      for (size_t i = 0; i < img.rgba.size(); i += 4) {
        const unsigned a = img.rgba[i + 3];
        for (unsigned c = 0; c < 3; ++c)
          img.rgba[i + c] = uint8_t((img.rgba[i + c] * a + kIce[c] * (255 - a) + 127) / 255);
        img.rgba[i + 3] = 255;
      }
      Encode(*out, layout, img, 0, 0, layout.w, layout.h);
      EncodeMips(*out, layout, img, 0, 0, layout.w, layout.h);
    }
    return out;
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] outdoor ice decal kept: {}", e.what());
    return nullptr;
  }
}

std::shared_ptr<const std::vector<uint8_t>> GmcIceLogo(const std::vector<uint8_t> &rx2) {
  try {
    auto out = std::make_shared<std::vector<uint8_t>>(rx2);
    auto &arts = SharedArt();
    std::lock_guard<std::mutex> guard(arts.draw);
    const Art &art = *arts.art[kGmConnected];
    for (const auto &layout : Rx2Rasters(rx2)) {
      if (!layout.size)
        continue;
      Image img = Decode(*out, layout);
      std::fill(img.rgba.begin(), img.rgba.end(), uint8_t(0));
      // as wide as the playoffs logo it replaces (a margin of 1/16 a side), in proportion
      const unsigned w = layout.w - layout.w / 8, h = std::max(1u, unsigned(w / art.aspect() + 0.5));
      Over(img, art.Draw(w, std::min(h, layout.h), false), (layout.w - w) / 2, (layout.h - std::min(h, layout.h)) / 2);
      Encode(*out, layout, img, 0, 0, layout.w, layout.h);
      EncodeMips(*out, layout, img, 0, 0, layout.w, layout.h);
    }
    return out;
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] GM Connected ice logo not drawn: {}", e.what());
    return nullptr;
  }
}
std::shared_ptr<const std::vector<uint8_t>> IcePartnerLogo(const std::vector<uint8_t> &rx2, IcePartner partner) {
  try {
    auto out = std::make_shared<std::vector<uint8_t>>(rx2);
    auto &arts = SharedArt();
    std::lock_guard<std::mutex> guard(arts.draw);
    const Art &art = *arts.art[partner == IcePartner::kZamboni ? kZamboniIcon : kTitle];
    for (const auto &layout : Rx2Rasters(rx2)) {
      if (!layout.size)
        continue;
      Image img = Decode(*out, layout);
      std::fill(img.rgba.begin(), img.rgba.end(), uint8_t(0));
      // about the size of the sponsor logos these ads held (Honda's: 3/4 of the decal's width)
      const unsigned box_w = layout.w * 3 / 4, box_h = layout.h * 3 / 4;
      unsigned w = box_w, h = std::max(1u, unsigned(w / art.aspect() + 0.5));
      if (h > box_h)
        h = box_h, w = std::max(1u, unsigned(h * art.aspect() + 0.5));
      Over(img, art.Draw(w, h, false), (layout.w - w) / 2, (layout.h - h) / 2);
      Encode(*out, layout, img, 0, 0, layout.w, layout.h);
      EncodeMips(*out, layout, img, 0, 0, layout.w, layout.h);
    }
    return out;
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] centre-ice partner logo not drawn: {}", e.what());
    return nullptr;
  }
}
} // namespace nhl::branding
