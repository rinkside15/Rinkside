// Observer v1 (NHL_OBSERVER=1; docs/netcode-research/observer-spec.md): a copy that joins a
// relay-hosted Team Play match as an '@' member, sends nothing, and plays every slot's
// confirmed input from the relay's observer stream.
//   NHL_OBSERVER=1                 this copy is an observer (off: every hook only calls through)
//   NHL_OBSERVER_TOKEN=<token>     from Blaze's mint call
//   NHL_OBSERVER_STREAM=<ip:port>  the relay's observer TCP port
// observer.cpp holds the role hooks, observer_feed.cpp the stream client and the feeder.
// The frame parser and the per-slot input rules are here, free of guest state, so
// tools/test_observer_feed.cpp can check them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

struct PPCContext;

namespace nhl::observer {

bool On();
// Stops the observer role for the rest of the run (logged); every hook then calls through.
void Abort(const char* why);

// Feeder (observer_feed.cpp).
void StartStream();
// StartMatch prep: forget every slot's state and queued record.
void ResetFeed();
// Relay slot -> game index (-1: none), from the multi comm's ConnApi table.
void SetSlotMap(const std::array<int32_t, 12>& map);
// Replaces the stock merge (QueueManager `qm`): pushes every finished record into the OCUQ.
void FeedMerge(PPCContext& ctx, uint8_t* base, uint32_t qm);

// Camera rule (a8): the requested camera id, from src/sim_camera_gate.cpp's vfn 0x1E8 hook.
void NoteCamera(uint32_t id, bool camgate);

// One relay TICK frame (spec 5.2).
enum Kind : uint8_t { kEmpty = 1, kGuaranteed = 2, kSupersedable = 3, kDisconnected = 4 };
struct TickEntry {
  uint8_t slot = 0, kind = 0;
  std::vector<uint8_t> bytes;
};
struct TickFrame {
  uint32_t n = 0;
  uint8_t flags = 0, roster = 0;
  std::vector<TickEntry> entries;
};

// `p` holds the bytes after the frame's u32 length: u8 type, then the body (little-endian).
// False for another frame type or a malformed frame.
inline bool ParseTick(const uint8_t* p, size_t size, TickFrame& out) {
  auto u16 = [&](size_t i) { return uint32_t(p[i]) | uint32_t(p[i + 1]) << 8; };
  if (size < 8 || p[0] != 1) return false;
  out.n = u16(1) | u16(3) << 16;
  out.flags = p[5];
  out.roster = p[6];
  const uint32_t count = p[7];
  out.entries.clear();
  size_t i = 8;
  for (uint32_t k = 0; k < count; ++k) {
    if (i + 4 > size) return false;
    TickEntry e;
    e.slot = p[i];
    e.kind = p[i + 1];
    const size_t len = u16(i + 2);
    i += 4;
    if (i + len > size) return false;
    e.bytes.assign(p + i, p + i + len);
    i += len;
    out.entries.push_back(std::move(e));
  }
  return i == size;
}

// What one relay slot puts in for one frame: its wire bytes, or its drop.
struct Contribution {
  uint8_t slot = 0;
  bool drop = false;
  std::vector<uint8_t> bytes;
};

// The multi comm's per-slot input rules (r8 findings 2 and 15), with the start gate per slot
// (spec 6.3): nothing until the slot first sends a real input, then Empty repeats its last
// bytes. A slot that shows Disconnected, or is missing after it appeared, drops once and
// stays gone.
class SlotRules {
 public:
  void Reset() { slots_ = {}; }
  std::vector<Contribution> Apply(const TickFrame& f) {
    std::vector<Contribution> out;
    std::array<bool, 256> seen{};
    for (const TickEntry& e : f.entries) {
      Slot& s = slots_[e.slot];
      seen[e.slot] = true;
      if (s.gone) continue;
      if (e.kind == kDisconnected) {
        if (s.present) Drop(e.slot, out);
        continue;
      }
      s.present = true;
      if ((e.kind == kGuaranteed || e.kind == kSupersedable) && !e.bytes.empty()) {
        s.saved = e.bytes;
        s.delivered = true;
      }
      if (s.delivered) out.push_back({e.slot, false, s.saved});
    }
    for (size_t k = 0; k < slots_.size(); ++k)
      if (slots_[k].present && !seen[k]) Drop(uint8_t(k), out);
    return out;
  }

 private:
  struct Slot {
    bool present = false, delivered = false, gone = false;
    std::vector<uint8_t> saved;
  };
  void Drop(uint8_t slot, std::vector<Contribution>& out) {
    slots_[slot].present = false;
    slots_[slot].gone = true;
    out.push_back({slot, true, {}});
  }
  std::array<Slot, 256> slots_{};
};

}  // namespace nhl::observer
