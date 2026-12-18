// Faceoff checkpoints, C1 (documentation/online/spectating-live-join.md): what a player's copy is about to load
// at a faceoff restore (online/client/diagnostics/c1_capture.cpp), which a spectator that joins at that faceoff
// loads instead of simulating the match (online/client/spectating/observer_join.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

struct PPCContext;

namespace nhl::c1 {

// One NHLInputSystem controller (list *(*0x83D18BE8), +4 next): +0x54 its lineup code, and
// +0x10..+0x5B (pad index, current pad +0x14, previous pad +0x34, heading +0x58).
struct Controller {
  uint32_t code = 0;
  std::array<uint8_t, 0x4C> bytes{};
};

struct Checkpoint {
  uint32_t x = 0, r = 0;        // the capturing copy's record indices of X and R (NHL_PROBE's)
  uint32_t take_tick = 0;       // mgr+0xC
  uint32_t ordinal = 0;         // SitcomData+0x44 after FACEOFF enter
  uint32_t seq_x = 0;           // byte 2 of record X (the first present slot's sequence)
  uint32_t skip_counter = 0;    // the frame-skip counter (+0x1C of sub_828A0360's object) at X's first frame
  std::array<uint8_t, 96> staged{};  // NHLInputSystem+0x14 (12 x {u32 flags, u8 valid, pad}) at X's first frame
  std::vector<uint8_t> archive;      // the milestone archive, its used bytes
  std::array<uint8_t, 0x48> sitcom{};
  std::array<uint8_t, 2> line{};     // the two teams' +0x148
  std::array<uint8_t, 16> fight{};
  std::array<uint8_t, 2> sync_counter{};
  std::vector<Controller> controllers;
  // Each skater's faceoff-placement scale from his height, as {object index, float bits}. Sent after
  // the controllers behind the tag "HGT1": an older relay or game reads up to the controllers and
  // ignores it, and a checkpoint without it agrees on no scales.
  std::vector<std::pair<uint32_t, uint32_t>> scales;
};

std::vector<uint8_t> Serialize(const Checkpoint& c);
std::optional<Checkpoint> Parse(const std::vector<uint8_t>& bytes);

// The per-frame skip check sub_828A0360 (its hook is online/client/netplay/det_clock.cpp's), before it runs.
void OnSkipCheck(PPCContext& ctx, uint8_t* base);
// After it ran: r3 is its result (1 = this frame's gameplay modules are skipped).
void AfterSkipCheck(PPCContext& ctx, uint32_t object, uint8_t* base);

// Object `object` (0-39 of the table at 0x83C1D318)'s faceoff-placement scale from his height (the
// player's own height getter: who is behind the object), as float bits; false for a goalie or no
// skater. Sim thread (it calls guest code). The desync trace records it (online/client/diagnostics/desync_trace.cpp).
bool SkaterHeightScale(PPCContext& ctx, uint8_t* base, uint32_t object, uint32_t& bits);

}  // namespace nhl::c1
