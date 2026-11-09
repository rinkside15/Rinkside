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
// On Vulkan the port runs readback_resolve = "some" (src/nhllegacy_app.h, for speed):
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
// Same approach as NHL 13's port (github.com/megarohas/nhl-legacy-remaster,
// docs/graphics-settings.md, section (e)).
//
// NHL_COMPOSITE_READBACK=0 turns it off (for comparison).

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REXCVAR_DECLARE(std::string, readback_resolve);

REX_EXTERN(__imp__sub_836214A8);  // composite step 2: resolve into the TargetTexture
REX_EXTERN(__imp__sub_836213E0);  // composite step 4: Linearizer (CPU reads the resolve)

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kWatchdog = std::chrono::seconds(5);

std::mutex g_mutex;
bool g_forced = false;       // readback_resolve is "full" because of us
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

// Caller holds g_mutex.
void RestoreLocked(const char* why) {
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
        if (g_forced && Clock::now() >= g_deadline) {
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
  if (g_forced) return;
  const std::string current = REXCVAR_GET(readback_resolve);
  // "full" already copies every resolve; "none" means readback is off on purpose.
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

extern "C" REX_FUNC(sub_836214A8) {
  ForceFullReadback();
  __imp__sub_836214A8(ctx, base);
}

extern "C" REX_FUNC(sub_836213E0) {
  // The game only gets here after the resolve's fence, which the command
  // processor writes after it has copied the resolve (full mode) to guest memory.
  RestoreReadback();
  __imp__sub_836213E0(ctx, base);
}
