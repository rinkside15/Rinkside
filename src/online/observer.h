// Observer v1 (NHL_OBSERVER=1; docs/netcode-research/observer-spec.md): a copy that joins a
// relay-hosted Team Play match as an '@' member, sends nothing, and plays every slot's
// confirmed input from the relay's observer stream.
//   NHL_OBSERVER=1                 this copy is an observer (off: every hook only calls through)
//   NHL_OBSERVER_TOKEN=<token>     from Blaze's mint call
//   NHL_OBSERVER_STREAM=<ip:port>  the relay's observer TCP port
//   NHL_OBSERVER_MODE=teamplay|versus|hut  the menu path the copy walks (default teamplay)
// observer.cpp holds the role hooks, observer_feed.cpp the stream client, the feeder, the
// catch-up and the self-check, observer_walk.cpp the menu walk, observer_camera.cpp the
// spectator camera. The frame parsers, the per-slot input rules and the sync self-check are
// here, free of guest state, so tools/test_observer_feed.cpp can check them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>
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
// Guest clock back to x1 (catch-up over, or the role stopped).
void NormalSpeed();

// The input driver's slot (sub_8313A930, P5 and after each tick): after the end-of-match
// switch, keeps the sim ticking with empty records, as the players' own pushes do.
void FeedIdle(PPCContext& ctx, uint8_t* base);
// A sync record this copy's sim made (sub_8320EDB0, hooked in desync_trace.cpp).
void NoteOwnSync(uint8_t* base, uint32_t record);

// Camera rule (a8): the requested camera id, from src/sim_camera_gate.cpp's vfn 0x1E8 hook.
void NoteCamera(uint32_t id, bool camgate);

// Menu walk (observer_walk.cpp): every loose asset the guest opens (src/loose_tree_device.cpp),
// and the StartMatch prep.
void OnAssetOpen(std::string_view path);
void OnStartMatch();

// LIVE frame (type 2, contract C3): the newest relay tick the stream may send.
inline bool ParseLive(const uint8_t* p, size_t size, uint32_t& n) {
  if (size != 5 || p[0] != 2) return false;
  n = uint32_t(p[1]) | uint32_t(p[2]) << 8 | uint32_t(p[3]) << 16 | uint32_t(p[4]) << 24;
  return true;
}

// LOBBY frame (type 3, contract C3b): a lobby message the relay forwarded after the match's
// first TICK round, at relay tick n, from relay slot `slot`; `bytes` is the payload exactly as
// players got it over DirtySDK.
struct LobbyFrame {
  uint32_t n = 0;
  uint8_t slot = 0;
  std::vector<uint8_t> bytes;
};
inline bool ParseLobby(const uint8_t* p, size_t size, LobbyFrame& out) {
  if (size < 8 || p[0] != 3) return false;
  const size_t len = size_t(p[6]) | size_t(p[7]) << 8;
  if (size != 8 + len) return false;
  out.n = uint32_t(p[1]) | uint32_t(p[2]) << 8 | uint32_t(p[3]) << 16 | uint32_t(p[4]) << 24;
  out.slot = p[5];
  out.bytes.assign(p + 8, p + 8 + len);
  return true;
}
// Feeder -> role hooks: a C3b lobby message whose tick the sim has reached joins the
// held-message queue that the net pump hook drains (observer.cpp).
void InjectLobby(std::vector<uint8_t> msg);

// Catch-up (plan 6.1 fallback): the guest clock runs x8 from more than 2 s (60 relay ticks
// at 30 records a second) behind LIVE until within 1 s.
constexpr uint32_t kFastFrom = 60, kFastUntil = 30;
inline bool FastForward(bool fast, uint32_t live, uint32_t sim) {
  const uint32_t behind = live > sim ? live - sim : 0;
  return fast ? behind > kFastUntil : behind > kFastFrom;
}

// Self-check (spec 6.3): sync records {u8 tag, u8 flag, 2 unused, u32 state, u32 game time}.
// Players' records ride their Guaranteed inputs; this copy's sim makes its own. Records are
// matched by game time; a player's record repeats until acknowledged, so a (slot, time) pair
// is compared once.
struct SyncRecord {
  uint8_t tag = 0;
  uint32_t state = 0, time = 0;
};
struct SyncMismatch {
  uint8_t slot = 0;
  SyncRecord mine, theirs;
};
class SyncCheck {
 public:
  void Reset() { times_.clear(); compared_ = 0; }
  std::vector<SyncMismatch> Own(const SyncRecord& r) {
    Entry& e = At(r.time);
    e.own = true;
    e.mine = r;
    std::vector<SyncMismatch> out;
    for (const auto& [slot, theirs] : e.theirs) Compare(e, slot, theirs, out);
    e.theirs.clear();
    return out;
  }
  std::vector<SyncMismatch> Player(uint8_t slot, const SyncRecord& r) {
    Entry& e = At(r.time);
    std::vector<SyncMismatch> out;
    if (slot >= 32 || e.done & (1u << slot)) return out;
    if (e.own) {
      Compare(e, slot, r, out);
    } else {
      for (const auto& t : e.theirs)
        if (t.first == slot) return out;
      e.theirs.push_back({slot, r});
    }
    return out;
  }
  uint64_t Compared() const { return compared_; }

 private:
  struct Entry {
    bool own = false;
    SyncRecord mine;
    uint32_t done = 0;  // slots compared
    std::vector<std::pair<uint8_t, SyncRecord>> theirs;
  };
  static constexpr size_t kKeep = 4096;  // game times kept (records come ~3 a second)
  Entry& At(uint32_t time) {
    if (times_.size() >= kKeep && !times_.count(time)) times_.erase(times_.begin());
    return times_[time];
  }
  void Compare(Entry& e, uint8_t slot, const SyncRecord& theirs, std::vector<SyncMismatch>& out) {
    e.done |= 1u << slot;
    ++compared_;
    if (theirs.tag != e.mine.tag || theirs.state != e.mine.state) out.push_back({slot, e.mine, theirs});
  }
  std::map<uint32_t, Entry> times_;
  uint64_t compared_ = 0;
};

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
