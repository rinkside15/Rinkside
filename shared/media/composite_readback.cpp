// Helmets (and gloves, goalie gear) built from the wrong texture: a player shows
// pieces of another player's helmet, so two helmet shapes seem to clip through
// each other.
//
// The game does not tint equipment in a shader. When a match or a menu with player
// models loads, it builds each texture once (the "composite" state machine
// sub_836A3088, target texture cache sub_836A2F28, string "CompositeOp:TargetTexture"):
//   step 2  draw the zone template in the team colours into EDRAM, then resolve it
//           into the shared TargetTexture (sub_836214A8, "EndTiling:AsyncOp");
//   step 3  wait for the resolve fence;
//   step 4  Linearizer (sub_836213E0, "Linearizer:QueJobs"): the CPU reads the
//           resolved pixels from guest memory, then mips and DXT-compresses them
//           into the final texture.
// The TargetTexture is freed and allocated again for each composite, at the same
// address with the same length.
//
// On Vulkan the port runs readback_resolve = "some" (shared/app/nhllegacy_app.h, for speed):
// a resolve is copied back to guest memory only the first time its address and
// length are seen. Every later composite of the same size skips the copy, so the
// Linearizer reads what was left at that address: the previous player's helmet
// (another model, another UV layout) or bytes the CPU wrote there meanwhile.
//
// Fix: while a composite's resolve is in flight (entry of sub_836214A8 to entry of
// sub_836213E0) readback_resolve is "full", so the command processor copies the
// resolve to guest memory before the game sees its fence. The previous value comes
// back when the Linearizer starts, or after 5 s if the composite never gets there.
// Composites only run while equipment loads, so gameplay keeps "some".
//
// EASHL custom jerseys are composites too, and bigger: a 1024x1024 32bpp target is
// 4,194,304 bytes, over the ~3 MB readback size gate (NHL_VK_READBACK_MAX_LEN,
// shared/app/nhllegacy_app.h) that keeps the 1280x720 framebuffer resolves from draining
// the GPU. The gate skipped the jersey's readback even in "full" mode, so the
// Linearizer turned whatever was left in that memory (pieces of other textures)
// into the jersey. The same window therefore also sets the SDK's
// readback_resolve_ignore_size_gate (tools/sdk/rexglue-composite-size-gate.patch).
// Same approach as NHL 13's port (github.com/megarohas/nhl-legacy-remaster,
// docs/graphics-settings.md, section (e)).
//
// The EASHL pro's photo is a CPU read too. Saving the pro in Edit Pro makes the
// screenshot manager resolve the whole frame (1280x720 32bpp, 3,686,400 bytes, also
// over the gate) into a capture texture through another entry, sub_83621610 (from
// sub_8363D750, LR 0x8363DFF4), wait for its fence, run the same Linearizer, crop a
// 256x256 head (and a 268x375 body shot) and PNG-encode them into the PROFILE save
// (PROFILETRACKER_MGR_CHUNK). The post-game summary and player cards (UI controls
// playerhead0/1/2) decode that saved PNG. Without the readback the PNG held whatever
// was in that memory: transparent, or white with coloured noise and blocky rows, and
// it stays broken in the save until the pro is saved again. Every caller of
// sub_83621610 (also sub_836244A0, sub_836380B0) runs the Linearizer after its fence,
// so the same window opens at its entry. E2E: tools/e2e/pro_head_test.ps1.
//
// NHL_COMPOSITE_READBACK=0 turns it off (for comparison); NHL_COMPOSITE_SIZE_GATE=1
// keeps only the size gate (jerseys as before the jersey fix).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <set>
#include <thread>
#include <utility>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REXCVAR_DECLARE(std::string, readback_resolve);
REXCVAR_DECLARE(bool, readback_resolve_ignore_size_gate);

REX_EXTERN(__imp__sub_836A2F28);  // composite target texture cache (r4: descriptor)
REX_EXTERN(__imp__sub_836214A8);  // composite step 2: resolve into the TargetTexture
REX_EXTERN(__imp__sub_83621610);  // screenshot resolve (frame -> capture texture, CPU-read)
REX_EXTERN(__imp__sub_836213E0);  // composite step 4: Linearizer (CPU reads the resolve)

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kWatchdog = std::chrono::seconds(5);

std::mutex g_mutex;
bool g_forced = false;       // readback_resolve is "full" because of us
bool g_gate = false;         // readback_resolve_ignore_size_gate is on because of us
std::string g_previous;      // value to put back
Clock::time_point g_deadline;
uint64_t g_count = 0;

bool Enabled() {
  static const bool enabled = [] {
    const char* e = std::getenv("NHL_COMPOSITE_READBACK");
    return !(e && e[0] == '0');
  }();
  return enabled;
}

bool BypassSizeGate() {
  static const bool bypass = [] {
    const char* e = std::getenv("NHL_COMPOSITE_SIZE_GATE");
    return !(e && e[0] == '1');
  }();
  return bypass;
}

// Caller holds g_mutex.
void RestoreLocked(const char* why) {
  if (g_gate) {
    g_gate = false;
    REXCVAR_SET(readback_resolve_ignore_size_gate, false);
  }
  if (!g_forced) return;
  g_forced = false;
  // Leave a value someone else changed meanwhile (console, F4) alone.
  if (REXCVAR_GET(readback_resolve) == "full") REXCVAR_SET(readback_resolve, g_previous);
  if (g_count <= 8) {
    REXLOG_INFO("[composite-readback] #{} {}, readback_resolve back to '{}'", g_count, why, g_previous);
  }
}

void StartWatchdog() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::thread([] {
      for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::lock_guard lock(g_mutex);
        if ((g_forced || g_gate) && Clock::now() >= g_deadline) {
          REXLOG_WARN("[composite-readback] no Linearizer within 5 s");
          RestoreLocked("timed out");
        }
      }
    }).detach();
  });
}

void ForceFullReadback() {
  if (!Enabled()) return;
  std::lock_guard lock(g_mutex);
  g_deadline = Clock::now() + kWatchdog;
  if (g_forced || g_gate) return;
  const std::string current = REXCVAR_GET(readback_resolve);
  // "none" means readback is off on purpose.
  if (current == "none") return;
  // The size gate applies in every mode, "full" too.
  if (BypassSizeGate()) {
    g_gate = true;
    REXCVAR_SET(readback_resolve_ignore_size_gate, true);
    StartWatchdog();
  }
  // "full" already copies every resolve.
  if (current != "some" && current != "fast") return;
  g_previous = current;
  g_forced = true;
  REXCVAR_SET(readback_resolve, std::string("full"));
  if (++g_count <= 8) {
    REXLOG_INFO("[composite-readback] #{} composite resolve, readback_resolve '{}' -> full", g_count, current);
  }
  StartWatchdog();
}

void RestoreReadback() {
  if (!Enabled()) return;
  std::lock_guard lock(g_mutex);
  RestoreLocked("resolve fenced");
}

}  // namespace

// Each distinct composite target size once (descriptor +4 width, +8 height), so a
// log shows which composites are over the readback size gate.
extern "C" REX_FUNC(sub_836A2F28) {
  const uint32_t width = REX_LOAD_U32(ctx.r4.u32 + 4), height = REX_LOAD_U32(ctx.r4.u32 + 8);
  {
    static std::mutex sizes_mutex;
    static std::set<std::pair<uint32_t, uint32_t>> sizes;
    std::lock_guard lock(sizes_mutex);
    if (sizes.size() < 32 && sizes.emplace(width, height).second) {
      REXLOG_INFO("[composite-readback] target {}x{} ({} B at 32 bpp)", width, height,
                  uint64_t(width) * height * 4);
    }
  }
  __imp__sub_836A2F28(ctx, base);
}

extern "C" REX_FUNC(sub_836214A8) {
  ForceFullReadback();
  __imp__sub_836214A8(ctx, base);
}

extern "C" REX_FUNC(sub_83621610) {
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
    REXLOG_INFO("[composite-readback] screenshot resolve (caller {:08X})", uint32_t(ctx.lr));
  }
  ForceFullReadback();
  __imp__sub_83621610(ctx, base);
}

extern "C" REX_FUNC(sub_836213E0) {
  // The game only gets here after the resolve's fence, which the command
  // processor writes after it has copied the resolve (full mode) to guest memory.
  RestoreReadback();
  __imp__sub_836213E0(ctx, base);
}
