// Checks the observer's TICK frame parser and per-slot input rules (src/online/observer.h)
// against the spec's test vector (docs/netcode-research/observer-spec.md, section 2/5.2).
// Run: clang++ -std=c++20 -I. tools/test_observer_feed.cpp -o test_observer_feed.exe && ./test_observer_feed.exe
#include <cassert>
#include <cstdio>

#include "src/online/observer.h"

using namespace nhl::observer;

static TickFrame Frame(uint32_t n, std::vector<TickEntry> entries) {
  TickFrame f;
  f.n = n;
  f.entries = std::move(entries);
  return f;
}

int main() {
  // Spec vector: n = 7, no catch-up, rv = 2, slot 0 Guaranteed AA BB, slot 1 Empty.
  const uint8_t v[] = {0x12, 0x00, 0x00, 0x00, 0x01, 0x07, 0x00, 0x00, 0x00, 0x00, 0x02,
                       0x02, 0x00, 0x02, 0x02, 0x00, 0xAA, 0xBB, 0x01, 0x01, 0x00, 0x00};
  assert(v[0] == sizeof v - 4);
  TickFrame f;
  assert(ParseTick(v + 4, sizeof v - 4, f));
  assert(f.n == 7 && f.flags == 0 && f.roster == 2 && f.entries.size() == 2);
  assert(f.entries[0].slot == 0 && f.entries[0].kind == kGuaranteed);
  assert((f.entries[0].bytes == std::vector<uint8_t>{0xAA, 0xBB}));
  assert(f.entries[1].slot == 1 && f.entries[1].kind == kEmpty && f.entries[1].bytes.empty());
  assert(!ParseTick(v + 4, sizeof v - 5, f));  // truncated
  const uint8_t other[] = {2, 0, 0, 0, 0, 0, 0, 0};
  assert(!ParseTick(other, sizeof other, f));

  SlotRules rules;
  // Frame 7: slot 1 has never sent a real input, so it contributes nothing yet.
  assert(ParseTick(v + 4, sizeof v - 4, f));
  auto c = rules.Apply(f);
  assert(c.size() == 1 && c[0].slot == 0 && !c[0].drop && c[0].bytes.size() == 2);
  // Empty repeats the last bytes; a zero-length Guaranteed counts as Empty.
  c = rules.Apply(Frame(8, {{0, kEmpty, {}}, {1, kSupersedable, {0xCC}}}));
  assert(c.size() == 2 && (c[0].bytes == std::vector<uint8_t>{0xAA, 0xBB}) && c[1].bytes[0] == 0xCC);
  c = rules.Apply(Frame(9, {{0, kGuaranteed, {}}, {1, kGuaranteed, {0xDD}}}));
  assert(c.size() == 2 && c[0].bytes[0] == 0xAA && c[1].bytes[0] == 0xDD);
  // Slot 0 disconnects and slot 1 goes missing: one drop each, then nothing from either.
  c = rules.Apply(Frame(10, {{0, kDisconnected, {}}}));
  assert(c.size() == 2 && c[0].slot == 0 && c[0].drop && c[1].slot == 1 && c[1].drop);
  c = rules.Apply(Frame(11, {{0, kGuaranteed, {1}}, {1, kGuaranteed, {2}}}));
  assert(c.empty());
  // A slot that never appeared does not drop.
  rules.Reset();
  c = rules.Apply(Frame(1, {{3, kDisconnected, {}}}));
  assert(c.empty());

  std::puts("test_observer_feed: ok");
  return 0;
}
