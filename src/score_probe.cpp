// Score-location finder (NHL_SCORE_PROBE=1). The host must report a match's
// final score to the match server, so we need to know where the game keeps it.
// This scans guest memory every 2 s against the previous snapshot and tracks
// bytes that behave like a hockey score: they only ever step up by exactly one,
// return only to 0 (a new game), and stay <= 30. Every 30 s it writes
// score_candidates.txt (address, value, frames at which it stepped) plus a
// capture of the game's frame (score_frame_<n>.png) so the steps can be
// matched against the on-screen scoreboard.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/graphics/graphics_system.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/ui/presenter.h>

#include "tools/replay/src/image_dump.h"

namespace {

constexpr uint32_t kPage = 64 * 1024;
constexpr uint8_t kMaxScore = 30;

struct Candidate {
  uint8_t value = 0;
  std::vector<uint32_t> steps;  // frame numbers of each +1 step since the last reset
};

std::atomic<uint32_t> g_frame{0};
std::atomic<bool> g_shot_requested{false};

// NHL_SCORE_PROBE=1: log candidate pointer paths only (cheap).
// NHL_SCORE_PROBE=2: also the full memory scan + pointer scan (slow).
int Level() {
  static const int level = [] {
    const char* v = std::getenv("NHL_SCORE_PROBE");
    return v && *v ? std::atoi(v) : 0;
  }();
  return level;
}
bool Enabled() { return Level() > 0; }

// Committed, readable 64 KiB pages in the heaps game data can live in.
std::vector<uint32_t> ScanPages(rex::memory::Memory* mem) {
  std::vector<uint32_t> pages;
  const std::pair<uint64_t, uint64_t> ranges[] = {{0x40000000, 0x70000000},
                                                  {0xA0000000, 0xC0000000}};
  for (auto [begin, end] : ranges) {
    uint64_t addr = begin;
    while (addr < end) {
      auto* heap = mem->LookupHeap(uint32_t(addr));
      rex::memory::HeapAllocationInfo info{};
      if (!heap || !heap->QueryRegionInfo(uint32_t(addr), &info) || !info.region_size) {
        addr += kPage;
        continue;
      }
      uint64_t region_end = std::max<uint64_t>(uint64_t(info.base_address) + info.region_size,
                                               addr + kPage);
      if ((info.state & rex::memory::kMemoryAllocationCommit) &&
          (info.protect & rex::memory::kMemoryProtectRead)) {
        for (uint64_t a = addr & ~uint64_t(kPage - 1); a < region_end && a < end; a += kPage) {
          pages.push_back(uint32_t(a));
        }
      }
      addr = region_end;
    }
  }
  return pages;
}

// Lightweight: every 2 s, log the score pair read through each candidate
// pointer path (global -> object, + offset), with the resolved addresses, so a
// new session shows which path still lands on the live score.
void ChainThread() {
  auto* mem = REX_KERNEL_STATE()->memory();
  uint8_t* base = mem->virtual_membase();
  struct Chain {
    uint32_t global, offset;
  };
  constexpr Chain kChains[] = {
      {0x83B6DDD8, 0x2C38}, {0x83B75184, 0x2C38}, {0x83BDC7C4, 0x2C38}, {0x83BC7290, 0x1D88},
      {0x83BC7294, 0x39F8}, {0x83BD8338, 0x2FC8}, {0x83BD8464, 0x2E78},
  };
  auto read_be = [&](uint32_t a) -> uint32_t {
    auto* heap = mem->LookupHeap(a);
    uint32_t protect = 0;
    if (!heap || !heap->QueryProtect(a, &protect) || !(protect & rex::memory::kMemoryProtectRead)) {
      return 0xFFFFFFFF;
    }
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  };
  FILE* log = std::fopen("score_chains.txt", "w");
  if (!log) return;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(2));
    std::fprintf(log, "frame %u:", g_frame.load());
    for (const Chain& c : kChains) {
      uint32_t obj = read_be(c.global);
      if (obj == 0xFFFFFFFF || !obj) {
        std::fprintf(log, "  %08X:-", c.global);
        continue;
      }
      const uint32_t pair = obj + c.offset;
      std::fprintf(log, "  %08X->%08X:%u/%u", c.global, pair, read_be(pair), read_be(pair + 4));
    }
    std::fprintf(log, "\n");
    std::fflush(log);
  }
}

// The guest can free a page between ScanPages and the read: copy it under SEH
// (no C++ objects here, so __try is allowed).
bool CopyPage(uint8_t* dst, const uint8_t* src) {
  __try {
    std::memcpy(dst, src, kPage);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

void ProbeThread() {
  auto* mem = REX_KERNEL_STATE()->memory();
  uint8_t* base = mem->virtual_membase();
  struct Snapshot {
    std::vector<uint8_t> bytes;  // the page at the last scan
    std::vector<bool> rejected;  // per byte: changed the way no score does
  };
  std::unordered_map<uint32_t, Snapshot> prev;  // page -> last snapshot
  std::unordered_map<uint32_t, Candidate> cands;
  std::vector<uint8_t> live(kPage);
  auto last_report = std::chrono::steady_clock::now();
  uint32_t report_no = 0;

  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(2));
    const uint32_t frame = g_frame.load();
    const std::vector<uint32_t> pages = ScanPages(mem);  // ascending
    for (uint32_t page : pages) {
      if (!CopyPage(live.data(), base + page)) continue;
      auto [it, fresh] = prev.try_emplace(page);
      Snapshot& snap = it->second;
      if (fresh) {
        snap.bytes = live;
        snap.rejected.assign(kPage, false);
        continue;
      }
      const std::vector<uint8_t>& old = snap.bytes;
      for (uint32_t off = 0; off < kPage; off += 8) {
        uint64_t a, b;
        std::memcpy(&a, old.data() + off, 8);
        std::memcpy(&b, live.data() + off, 8);
        if (a == b) continue;
        for (uint32_t k = 0; k < 8; ++k) {
          const uint8_t ov = old[off + k], nv = live[off + k];
          if (ov == nv) continue;
          const uint32_t addr = page + off + k;
          if (snap.rejected[off + k]) continue;
          if (nv == ov + 1 && nv <= kMaxScore) {
            Candidate& c = cands[addr];
            c.value = nv;
            c.steps.push_back(frame);
            if (c.steps.size() > 15) {  // a score doesn't climb this often
              cands.erase(addr);
              snap.rejected[off + k] = true;
            }
          } else if (nv == 0) {
            if (auto c = cands.find(addr); c != cands.end()) {
              c->second.value = 0;
              c->second.steps.clear();
            }
          } else {
            cands.erase(addr);
            snap.rejected[off + k] = true;
          }
        }
      }
      snap.bytes.swap(live);
    }
    // Pages the guest freed: drop their snapshots.
    std::erase_if(prev, [&](const auto& kv) {
      return !std::binary_search(pages.begin(), pages.end(), kv.first);
    });

    if (std::chrono::steady_clock::now() - last_report < std::chrono::seconds(30)) continue;
    last_report = std::chrono::steady_clock::now();
    ++report_no;
    if (FILE* f = std::fopen("score_candidates.txt", "w")) {
      std::fprintf(f, "# report %u at frame %u: address value steps(frame...)\n", report_no,
                   g_frame.load());
      for (const auto& [addr, c] : cands) {
        if (c.steps.empty()) continue;
        std::fprintf(f, "%08X %u", addr, c.value);
        for (uint32_t s : c.steps) std::fprintf(f, " %u", s);
        std::fprintf(f, "\n");
      }
      std::fclose(f);
    }
    g_shot_requested = true;
    REXLOG_INFO("[score-probe] report {}: {} candidates, {} pages tracked", report_no,
                cands.size(), prev.size());

    // Team scores are two adjacent big-endian u32s (seen: away at +0, home at +4),
    // so their low bytes are 4 apart at addresses = 3 mod 4. Report each such
    // pair that has changed, and where the game points at it from: pointers in
    // the image's data section to within 16 KiB before it, and one level up
    // (image pointer -> heap object -> pointer into that range).
    std::vector<uint32_t> pairs;
    for (const auto& [addr, c] : cands) {
      if (addr % 4 != 3 || c.steps.empty() || c.value != c.steps.size()) continue;
      auto other = cands.find(addr + 4);
      if (other == cands.end() || other->second.steps.empty() ||
          other->second.value != other->second.steps.size()) {
        continue;
      }
      pairs.push_back(addr - 3);
    }
    if (pairs.empty()) continue;
    FILE* f = std::fopen("ptr_candidates.txt", "w");
    if (!f) continue;
    auto load_be = [&](uint32_t a) {
      uint32_t v;
      std::memcpy(&v, base + a, 4);
      return _byteswap_ulong(v);
    };
    // Committed pages of the image (0x82000000-0x84000000), whose data section
    // holds the game's globals.
    std::vector<uint32_t> image_pages;
    for (uint32_t a = 0x82000000; a < 0x84000000; a += kPage) {
      auto* heap = mem->LookupHeap(a);
      uint32_t protect = 0;
      if (heap && heap->QueryProtect(a, &protect) &&
          (protect & rex::memory::kMemoryProtectRead)) {
        image_pages.push_back(a);
      }
    }
    for (uint32_t pair : pairs) {
      std::fprintf(f, "pair %08X: away=%u home=%u\n", pair, load_be(pair), load_be(pair + 4));
      // Heap words pointing into [pair - 16K, pair]: (holder address, value).
      std::vector<std::pair<uint32_t, uint32_t>> holders;
      for (uint32_t page : ScanPages(mem)) {
        if (!CopyPage(live.data(), base + page)) continue;
        for (uint32_t off = 0; off < kPage; off += 4) {
          uint32_t v;
          std::memcpy(&v, live.data() + off, 4);
          v = _byteswap_ulong(v);
          if (v <= pair && pair - v < 0x4000) holders.push_back({page + off, v});
        }
      }
      std::sort(holders.begin(), holders.end());
      std::fprintf(f, "  %zu heap pointers into the range\n", holders.size());
      // One pass over the image: direct pointers (level 1) and pointers to
      // within 4 KiB before a holder (level 2: global -> object -> struct).
      for (uint32_t page : image_pages) {
        for (uint32_t off = 0; off < kPage; off += 4) {
          const uint32_t a = page + off;
          const uint32_t w = load_be(a);
          if (w <= pair && pair - w < 0x4000) {
            std::fprintf(f, "  L1 [%08X] = %08X  (+%X to pair)\n", a, w, pair - w);
          }
          auto it = std::lower_bound(holders.begin(), holders.end(),
                                     std::pair<uint32_t, uint32_t>{w, 0});
          for (; it != holders.end() && it->first - w < 0x1000; ++it) {
            std::fprintf(f, "  L2 [[%08X] + %X] = %08X  (+%X to pair)\n", a, it->first - w,
                         it->second, pair - it->second);
          }
        }
      }
    }
    std::fclose(f);
  }
}

}  // namespace

namespace nhl {

// Called from the VdSwap hook (game thread, once per presented frame).
void ScoreProbeOnFrame() {
  if (!Enabled()) return;
  static std::once_flag started;
  std::call_once(started, [] {
    std::thread(ChainThread).detach();
    if (Level() >= 2) std::thread(ProbeThread).detach();
    REXLOG_INFO("[score-probe] scanning guest memory every 2 s");
  });
  const uint32_t frame = ++g_frame;
  if (!g_shot_requested.exchange(false)) return;
  auto* gs = static_cast<rex::graphics::GraphicsSystem*>(
      REX_KERNEL_STATE()->emulator()->graphics_system());
  auto* presenter = gs ? gs->presenter() : nullptr;
  rex::ui::RawImage img;
  if (!presenter || !presenter->CaptureGuestOutput(img) || !img.width) return;
  std::vector<uint8_t> rgba(size_t(img.width) * img.height * 4);
  for (uint32_t y = 0; y < img.height; ++y) {
    std::memcpy(rgba.data() + size_t(y) * img.width * 4, img.data.data() + size_t(y) * img.stride,
                size_t(img.width) * 4);
  }
  for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
  char name[64];
  std::snprintf(name, sizeof(name), "score_frame_%06u.png", frame);
  nhl::replay::WritePng(name, img.width, img.height, rgba.data());
}

}  // namespace nhl
