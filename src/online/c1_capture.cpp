// Faceoff checkpoint capture (docs/spectating-live-join.md section 1, phase 1, step A).
//
// NHL_C1_DIR=<dir>: at every faceoff restore this copy writes the checkpoint it is about to
// load (C1) to <dir>\c1_<X>_s<slot>.bin, X being its record index (NHL_PROBE's) at FACEOFF
// enter. Two players' files for the same X must hold the same archive: then one copy's C1 is
// the match's. Off unless set.
//
// Capture point: the restore sub_83426430(mgr) calls sub_8341C8C8(mgr, archive) at 0x834264A8,
// after its archive swap, so r4 there is exactly the archive about to be read. An archive is
// +4 the buffer and +8 the cursor, which a take or a read leaves at the end: used = +8 - +4.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/probe.h"

REX_EXTERN(__imp__sub_8331E8A8);
REX_EXTERN(__imp__sub_8341C8C8);

namespace {

constexpr uint32_t kRestoreCallReturn = 0x834264AC;  // sub_83426430's call of sub_8341C8C8
constexpr uint32_t kArchiveCapacity = 0x55F0;
constexpr uint32_t kSitcom = 0x83C1D220;             // SitcomData: +0x00..+0x47 (+0x48 is a pointer)
constexpr uint32_t kTeamSides = 0x83C1D26C;          // two team pointers: +0x148 the line-path byte
constexpr uint32_t kFightMachine = 0x83C716D4;       // u32 -> 16 bytes
constexpr uint32_t kSyncCounterBase = 0x83C19FD8;    // u32 -> +0x3C0C, +0x3C0D
constexpr uint32_t kLocalSlot = 0x83D18BF1;          // u8

const std::string g_dir = [] {
  const char* v = std::getenv("NHL_C1_DIR");
  return std::string(v ? v : "");
}();

uint32_t g_x = 0;  // record index at the last FACEOFF enter (sim thread)

uint64_t Fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

void Put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}

void PutGuest(std::vector<uint8_t>& out, uint8_t* base, uint32_t addr, uint32_t n) {
  if (!addr) {
    out.insert(out.end(), n, 0);
    return;
  }
  const uint8_t* p = REX_RAW_ADDR(addr);
  out.insert(out.end(), p, p + n);
}

}  // namespace

// FACEOFF enter (on X's A tick): the record index of X.
extern "C" REX_FUNC(sub_8331E8A8) {
  if (!g_dir.empty()) g_x = nhl::probe::StreamIndex();
  __imp__sub_8331E8A8(ctx, base);
}

// The restore's load (r3 mgr, r4 archive): capture first.
extern "C" REX_FUNC(sub_8341C8C8) {
  if (g_dir.empty() || uint32_t(ctx.lr) != kRestoreCallReturn) return __imp__sub_8341C8C8(ctx, base);
  const uint32_t mgr = ctx.r3.u32, archive = ctx.r4.u32;
  const uint32_t buffer = REX_LOAD_U32(archive + 4);
  uint32_t used = REX_LOAD_U32(archive + 8) - buffer;
  if (used > kArchiveCapacity) used = kArchiveCapacity;
  const uint32_t r = nhl::probe::StreamIndex();
  const uint32_t slot = REX_LOAD_U8(kLocalSlot);

  // Layout: "RSC1", version 1, X, R, take tick, faceoff ordinal (S+0x44), used, then the
  // archive, SitcomData 0x48, line bytes 2, FightMachine 16, sync counter 2. (PlayerAI
  // +0x34..+0x4B, which the design listed, are heap pointers: they differ between players.)
  std::vector<uint8_t> out = {'R', 'S', 'C', '1'};
  Put32(out, 1);
  Put32(out, g_x);
  Put32(out, r);
  Put32(out, REX_LOAD_U32(mgr + 0xC));
  Put32(out, REX_LOAD_U32(kSitcom + 0x44));
  Put32(out, used);
  PutGuest(out, base, buffer, used);
  PutGuest(out, base, kSitcom, 0x48);
  for (uint32_t t = 0; t < 2; ++t) {
    const uint32_t team = REX_LOAD_U32(kTeamSides + 4 * t);
    out.push_back(team ? REX_LOAD_U8(team + 0x148) : 0);
  }
  PutGuest(out, base, REX_LOAD_U32(kFightMachine), 16);
  const uint32_t counter = REX_LOAD_U32(kSyncCounterBase);
  PutGuest(out, base, counter ? counter + 0x3C0C : 0, 2);

  const uint64_t hash = Fnv(REX_RAW_ADDR(buffer), used);
  REXLOG_INFO("[c1] captured: X {} R {} slot {} ordinal {} take tick {} archive {} bytes, hash {:016x}, file {} bytes",
              g_x, r, slot, REX_LOAD_U32(kSitcom + 0x44), REX_LOAD_U32(mgr + 0xC), used, hash, out.size());
  const std::string path = g_dir + "\\c1_" + std::to_string(g_x) + "_s" + std::to_string(slot) + ".bin";
  std::thread([path, out = std::move(out)] {
    // Written then renamed, so a reader never sees half a file.
    const std::string tmp = path + ".tmp";
    if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
      std::fwrite(out.data(), 1, out.size(), f);
      std::fclose(f);
      std::error_code ec;
      std::filesystem::rename(tmp, path, ec);
    }
  }).detach();
  __imp__sub_8341C8C8(ctx, base);
}
