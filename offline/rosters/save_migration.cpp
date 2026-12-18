#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

#include "offline/rosters/roster_upgrade.h"
#include "offline/rosters/save_migration.h"
#include "shared/runtime/guest_memory.h"
#include "shared/rosters/guest_roster.h"

using nhl::guest::GuestAlloc;

// Roster saves made before the 32-team roster (offline/rosters/roster_upgrade.h): the game reads a roster
// save only when it is exactly as big as its own (the roster in memory + 4, after the 0x2C
// header), so each one on an older layout is rebuilt on the game's roster and written back,
// before a profile signs in and loads one. The original goes to <user data>/roster-backups.
// NHL_ROSTER_UPGRADE_DUMP=<folder>: <save>.old.db, current.db and <save>.upgraded.db there.
REX_EXTERN(sub_82BB6EE0);  // (source, size, out, out size) -> bytes inflated (Load Roster's)
REX_EXTERN(sub_82BB6E18);  // (source, size, out, out size) -> bytes deflated (the roster save's)
namespace nhl::saves {
void UpgradeOldRosterSaves(PPCContext& ctx, uint8_t* base) {
  namespace ru = nhl::roster_upgrade;
  const auto saves = ru::RosterSaves();
  if (saves.empty()) return;
  constexpr uint32_t kBuffer = 16u << 20;
  const uint32_t in = GuestAlloc(kBuffer), out = GuestAlloc(kBuffer);
  struct Free {  // both go back to the guest heap however this returns: it runs once, at boot
    uint32_t block;
    ~Free() {
      if (block) REX_KERNEL_MEMORY()->SystemHeapFree(block);
    }
  } free_in{in}, free_out{out};
  if (!in || !out) return;
  const char* dump_dir = std::getenv("NHL_ROSTER_UPGRADE_DUMP");
  auto dump = [&](const std::filesystem::path& name, const std::vector<uint8_t>& data) {
    if (!dump_dir || !*dump_dir) return;
    std::ofstream(std::filesystem::path(dump_dir) / name, std::ios::binary)
        .write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  };
  auto guest = [&](auto fn, uint32_t src, uint32_t size, uint32_t dst, uint32_t cap) {
    rex::CallFrame call(ctx);
    nhl::rosters::SideFrame(call);
    call.ctx.r3.u64 = src;
    call.ctx.r4.u64 = size;
    call.ctx.r5.u64 = dst;
    call.ctx.r6.u64 = cap;
    fn(call.ctx, base);
    return call.ctx.r3.u32;
  };
  std::vector<uint8_t> current;
  uint32_t section = 0;
  // UTF-8 for the log: path::string() converts to the ANSI code page and throws on a name it
  // can't hold, which would end the game at boot. File names stay paths.
  auto utf8 = [](const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
  };
  for (const auto& path : saves) {
    const std::filesystem::path leaf = path.filename();
    const std::string name = utf8(leaf);
    std::vector<uint8_t> file;
    {
      std::ifstream f(path, std::ios::binary);
      file.assign(std::istreambuf_iterator<char>(f), {});
    }
    const auto parts = ru::ReadSave(file);
    if (!parts || parts->zlib.size() > kBuffer) continue;
    if (current.empty()) {
      current = nhl::rosters::ExportRosterSave(ctx, base);
      if (current.empty() || current.size() + 4 > kBuffer) {
        REXLOG_WARN("[roster] the game's roster could not be exported: old roster saves are not upgraded");
        return;
      }
      section = uint32_t(current.size()) + 4;
      dump("current.db", current);
    }
    if (parts->section_size == section) continue;  // saved by this game
    std::memcpy(base + in, parts->zlib.data(), parts->zlib.size());
    const uint32_t inflated = guest(sub_82BB6EE0, in, uint32_t(parts->zlib.size()), out, kBuffer);
    if (!inflated || inflated >= kBuffer) continue;
    const std::vector<uint8_t> old(base + out, base + out + inflated);
    if (!ru::IsOlderLayout(old, current)) {
      REXLOG_INFO("[roster] {}: a roster save of another size ({} bytes), left as it is", name, file.size());
      continue;
    }
    dump(std::filesystem::path(leaf).concat(".old.db"), old);
    std::string why;
    auto upgraded = ru::UpgradeRoster(old, current, &why);
    if (!upgraded) {
      REXLOG_WARN("[roster] {}: saved before the 32-team roster, could not be upgraded: {}", name, why);
      continue;
    }
    dump(std::filesystem::path(leaf).concat(".upgraded.db"), *upgraded);
    upgraded->resize(section, 0xDB);  // the 4 bytes after the roster: DB DB DB DB, as the game writes them
    std::memcpy(base + in, upgraded->data(), section);
    const uint32_t deflated = guest(sub_82BB6E18, in, section, out, section - 4);
    const auto rewrapped = deflated && deflated <= section - 4
                               ? ru::Rewrap(file, std::vector<uint8_t>(base + out, base + out + deflated), section)
                               : std::nullopt;
    if (!rewrapped) {
      REXLOG_WARN("[roster] {}: saved before the 32-team roster, could not be compressed", name);
      continue;
    }
    std::error_code ec;
    const auto backups = ru::UserRoot() / "roster-backups" / path.parent_path().parent_path().parent_path()
                                                                 .parent_path().filename();
    std::filesystem::create_directories(backups, ec);
    auto backup = backups / leaf;  // a different file of that name kept already: name.2, .3, ...
    for (int n = 2; std::filesystem::exists(backup, ec) && std::filesystem::file_size(backup, ec) != file.size(); ++n)
      backup = backups / std::filesystem::path(leaf).concat("." + std::to_string(n));
    if (!std::filesystem::exists(backup, ec)) std::filesystem::copy_file(path, backup, ec);
    if (ec) {
      REXLOG_WARN("[roster] {}: no backup could be made ({}), left as it is", name, ec.message());
      continue;
    }
    const auto temp = std::filesystem::path(path).concat(".new");
    std::ofstream(temp, std::ios::binary)
        .write(reinterpret_cast<const char*>(rewrapped->data()), std::streamsize(rewrapped->size()));
    std::filesystem::rename(temp, path, ec);
    if (ec) {
      REXLOG_WARN("[roster] {}: the upgraded save could not be written ({})", name, ec.message());
      std::filesystem::remove(temp, ec);
      continue;
    }
    REXLOG_INFO("[roster] {}: saved before the 32-team roster, upgraded ({} -> {} bytes; {}; the original is in {})",
                name, file.size(), rewrapped->size(), why, utf8(backup));
  }
}
}  // namespace nhl::saves
