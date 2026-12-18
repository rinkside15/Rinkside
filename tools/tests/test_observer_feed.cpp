// Checks the observer's TICK frame parser and per-slot input rules (online/client/spectating/observer.h)
// against the spec's test vector (documentation/archive/netcode-research/observer-spec.md, section 2/5.2).
// Run: clang++ -std=c++20 -I. tools/tests/test_observer_feed.cpp -o test_observer_feed.exe && ./test_observer_feed.exe
#include <cassert>
#include <cstdio>

#include "online/client/spectating/observer.h"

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

  // LIVE frame (contract C3): type 2, u32 n little-endian.
  uint32_t live = 0;
  const uint8_t lv[] = {2, 0x10, 0x27, 0, 0};
  assert(ParseLive(lv, sizeof lv, live) && live == 10000);
  assert(!ParseLive(lv, 4, live) && !ParseLive(v + 4, sizeof v - 4, live));
  assert(!ParseTick(lv, sizeof lv, f));

  // LOBBY frame (contract C3b): type 3, u32 n, u8 sender slot, u16 len, payload.
  const uint8_t lb[] = {3, 0x2A, 0x01, 0, 0, 1, 3, 0, 'g', 'a', 'm'};
  LobbyFrame lobby;
  assert(ParseLobby(lb, sizeof lb, lobby) && lobby.n == 0x12A && lobby.slot == 1);
  assert((lobby.bytes == std::vector<uint8_t>{'g', 'a', 'm'}));
  assert(!ParseLobby(lb, sizeof lb - 1, lobby));  // length disagrees
  assert(!ParseLobby(lv, sizeof lv, lobby) && !ParseTick(lb, sizeof lb, f) && !ParseLive(lb, sizeof lb, live));

  // Catch-up: x8 from more than 60 ticks behind, back to x1 within 30.
  assert(!FastForward(false, 1000, 940) && FastForward(false, 1000, 939));
  assert(FastForward(true, 1000, 969) && !FastForward(true, 1000, 970));
  assert(!FastForward(true, 0, 500));  // no LIVE yet

  // Self-check: by game time, either order, each (slot, time) once.
  SyncCheck sync;
  assert(sync.Player(0, {1, 0xAA, 100}).empty());
  assert(sync.Player(0, {1, 0xAA, 100}).empty());  // repeated until acknowledged
  assert(sync.Player(1, {1, 0xBB, 100}).empty());
  auto m = sync.Own({1, 0xAA, 100});
  assert(m.size() == 1 && m[0].slot == 1 && m[0].theirs.state == 0xBB && sync.Compared() == 2);
  assert(sync.Player(1, {1, 0xBB, 100}).empty() && sync.Compared() == 2);
  assert(sync.Own({2, 0xCC, 200}).empty());
  m = sync.Player(0, {3, 0xCC, 200});  // the tag differs
  assert(m.size() == 1 && m[0].mine.tag == 2 && sync.Compared() == 3);
  assert(sync.Player(0, {2, 0xCC, 300}).empty() && sync.Compared() == 3);

  // Session (C8): a token starts it, leaving stops it, the same game never restarts it.
  SpectateSession in_game(false);
  assert(in_game.Update(0, false) == SpectateSession::kNothing);
  assert(in_game.Update(7, false) == SpectateSession::kNothing && !in_game.Active());  // a normal game
  assert(in_game.Update(0, false) == SpectateSession::kNothing);
  assert(in_game.Update(9, true) == SpectateSession::kStart && in_game.Active());
  assert(in_game.Update(9, true) == SpectateSession::kNothing);
  assert(in_game.Update(0, false) == SpectateSession::kStop && !in_game.Active());
  assert(in_game.Update(9, true) == SpectateSession::kNothing);  // the game it left
  assert(in_game.Update(11, true) == SpectateSession::kStart);
  assert(in_game.Update(12, true) == SpectateSession::kStop);    // straight into another game
  assert(in_game.Update(12, true) == SpectateSession::kStart);
  in_game.Stopped();                                              // an abort
  assert(!in_game.Active() && in_game.Update(12, true) == SpectateSession::kNothing);
  assert(in_game.Update(0, false) == SpectateSession::kNothing);  // left it
  assert(in_game.Update(12, true) == SpectateSession::kStart);    // joined again: spectates
  // NHL_OBSERVER=1: on from the start, the first game is its own, with or without a token.
  SpectateSession launcher(true);
  assert(launcher.Update(0, false) == SpectateSession::kNothing && launcher.Active());
  assert(launcher.Update(5, false) == SpectateSession::kNothing && launcher.Active());
  assert(launcher.Update(0, false) == SpectateSession::kStop && !launcher.Active());

  std::puts("test_observer_feed: ok");
  return 0;
}
