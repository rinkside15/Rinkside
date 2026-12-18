// Checks the Versus/HUT observer's 2-player comm rules (PairRules, online/client/spectating/observer_modes.h)
// against versus_repeat.cpp's and the stock query's behaviour (l5 findings 3 and 7).
// Run: clang++ -std=c++20 -I. tools/tests/test_observer_pair.cpp -o test_observer_pair.exe && ./test_observer_pair.exe
#include <cassert>
#include <cstdio>

#include "online/client/spectating/observer_modes.h"

using namespace nhl::observer;

static TickFrame Frame(uint32_t n, std::vector<TickEntry> entries) {
  TickFrame f;
  f.n = n;
  f.entries = std::move(entries);
  return f;
}

int main() {
  const std::vector<uint8_t> a{0xA1, 0xA2}, b{0xB1, 0xB2, 0xB3}, one{0x01};

  // Stock: real inputs only; Empty, 1-byte and Disconnected post nothing; slots map by rank.
  PairRules stock;
  auto c = stock.Apply(Frame(1, {{3, kGuaranteed, a}, {5, kEmpty, {}}}));
  assert(stock.Count() == 2 && stock.Map()[3] == 0 && stock.Map()[5] == 1 && stock.Map()[0] == -1);
  assert(c.size() == 1 && c[0].slot == 3 && c[0].bytes == a && !c[0].drop);
  c = stock.Apply(Frame(2, {{3, kEmpty, {}}, {5, kGuaranteed, one}}));
  assert(c.empty());
  c = stock.Apply(Frame(3, {{3, kDisconnected, {}}, {5, kSupersedable, b}}));
  assert(c.size() == 1 && c[0].slot == 5 && c[0].bytes == b);
  c = stock.Apply(Frame(4, {{5, kGuaranteed, b}}));  // slot 3 gone: no drop on the 2-player comm
  assert(c.size() == 1 && c[0].slot == 5);

  // Repeat: one gate for the pair; inputs before it are saved but not posted.
  PairRules rep(true);
  c = rep.Apply(Frame(1, {{0, kGuaranteed, a}, {1, kEmpty, {}}}));
  assert(c.empty());
  c = rep.Apply(Frame(2, {{0, kEmpty, {}}, {1, kGuaranteed, b}}));  // gate opens: slot 0 repeats a
  assert(c.size() == 2 && c[0].slot == 0 && c[0].bytes == a && c[1].slot == 1 && c[1].bytes == b);
  c = rep.Apply(Frame(3, {{0, kGuaranteed, {}}, {1, kEmpty, {}}}));  // empty Guaranteed = Empty
  assert(c.size() == 2 && c[0].bytes == a && c[1].bytes == b);
  c = rep.Apply(Frame(4, {{0, kDisconnected, {}}, {1, kGuaranteed, a}}));
  assert(c.size() == 1 && c[0].slot == 1 && c[0].bytes == a);
  c = rep.Apply(Frame(5, {{1, kEmpty, {}}}));  // slot 0 missing: kind 5, nothing
  assert(c.size() == 1 && c[0].slot == 1 && c[0].bytes == a);

  // Repeat: a slot missing from the frame counts as latched (kind 5, versus_repeat.cpp's
  // "anything but Empty"), so the gate opens on the one slot's first real input.
  PairRules late(true);
  c = late.Apply(Frame(1, {{0, kGuaranteed, a}}));
  assert(late.Count() == 1 && c.size() == 1 && c[0].bytes == a);
  c = late.Apply(Frame(2, {{0, kEmpty, {}}}));
  assert(c.size() == 1 && c[0].bytes == a);

  std::puts("test_observer_pair: ok");
  return 0;
}
