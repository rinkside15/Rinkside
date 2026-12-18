// Test events for the rigs (see shared/diagnostics/test_events.h).
#include "shared/diagnostics/test_events.h"

#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/diagnostics/trajectory_body.h"
#include "online/client/netplay/sim_pass.h"

namespace nhl {
namespace test_events {
namespace {

constexpr uint32_t kPuck = 0x83C1D274;     // u32: the puck object
constexpr uint32_t kObjects = 0x83C1D318;  // u32[40]: players by object index; 18, 38 the starting goalies
constexpr uint32_t kBodyOffset = 0x20;     // object: u32 trajectory body
// The game state (sub_8335EC80 writes it from the game time): +426 i16 the seconds left in the period.
constexpr uint32_t kGameState = 0x83C87508;
constexpr uint32_t kClockLeft = kGameState + 426;
// The rink's length runs along z: the goalies stand at z = +-26.4, the goal lines are at +-27.1 m.
constexpr float kGoalLine = 27.13f;

enum class Op { kGoalHome, kGoalAway, kEnd, kLog };
struct Event {
  uint32_t tick;
  Op op;
};

std::vector<Event> Parse() {
  std::vector<Event> v;
  const char* e = std::getenv("NHL_TEST_EVENTS");
  std::string s = e ? e : "";
  size_t at = 0;
  while (at < s.size()) {
    size_t end = s.find_first_of(",;", at);  // ';' too: rig -Env lists split on ','
    if (end == std::string::npos) end = s.size();
    const std::string item = s.substr(at, end - at);
    at = end + 1;
    const size_t colon = item.find(':');
    if (colon == std::string::npos) continue;
    const uint32_t tick = uint32_t(std::strtoul(item.c_str(), nullptr, 10));
    const std::string op = item.substr(colon + 1);
    if (op == "goal:home") v.push_back({tick, Op::kGoalHome});
    else if (op == "goal:away") v.push_back({tick, Op::kGoalAway});
    else if (op == "end") v.push_back({tick, Op::kEnd});
    else if (op == "log") v.push_back({tick, Op::kLog});
    else REXLOG_WARN("[test-events] unknown op '{}'", op);
  }
  if (!v.empty()) REXLOG_INFO("[test-events] {} event(s) from NHL_TEST_EVENTS={}", v.size(), s);
  return v;
}

const std::vector<Event>& Events() {
  static const std::vector<Event> v = Parse();
  return v;
}

int g_period_cap = 0;
bool g_goal_seen = false;

float F(uint8_t* base, uint32_t va) { return std::bit_cast<float>(REX_LOAD_U32(va)); }
void SetF(uint8_t* base, uint32_t va, float f) { REX_STORE_U32(va, std::bit_cast<uint32_t>(f)); }

uint32_t Body(uint8_t* base, uint32_t object) {
  if (!object) return 0;
  const uint32_t body = REX_LOAD_U32(object + kBodyOffset);
  return body && nhl::trajectory::BodySize(REX_LOAD_U32(body)) ? body : 0;
}

bool Pos(uint8_t* base, uint32_t object, float out[3]) {
  const uint32_t body = Body(base, object);
  if (!body) return false;
  for (uint32_t i = 0; i < 3; ++i) out[i] = F(base, body + nhl::trajectory::kPosition + 4 * i);
  return std::isfinite(out[0]) && std::isfinite(out[2]);
}

void LogPositions(uint8_t* base, uint32_t tick) {
  float p[3], g0[3], g1[3];
  const bool puck = Pos(base, REX_LOAD_U32(kPuck), p), a = Pos(base, REX_LOAD_U32(kObjects + 4 * 18), g0),
             b = Pos(base, REX_LOAD_U32(kObjects + 4 * 38), g1);
  REXLOG_INFO("[test-events] tick {}: puck {} ({:.2f},{:.2f},{:.2f}) home G {} ({:.2f},{:.2f}) away G {} ({:.2f},{:.2f})",
              tick, puck, p[0], p[1], p[2], a, g0[0], g0[2], b, g1[0], g1[2]);
}

// The team scores: a shot. The puck is put 0.25 m in front of the other team's goal line (the end its
// goalie stands at), 0.6 m off centre beside him and 0.4 m up, moving into the net at 20 m/s, so the
// next physics step carries it over the line and the game's own goal check counts it (a puck put
// already over the line is not a goal: the check looks for the crossing).
bool PlaceGoal(uint8_t* base, int team) {
  const uint32_t puck_body = Body(base, REX_LOAD_U32(kPuck));
  float g[3];
  if (!puck_body || !Pos(base, REX_LOAD_U32(kObjects + 4 * (team == 0 ? 38 : 18)), g)) return false;
  const float sign = g[2] < 0 ? -1.0f : 1.0f;
  const uint32_t pos = puck_body + nhl::trajectory::kPosition, prev = puck_body + 0x40,
                 vel = puck_body + nhl::trajectory::kVelocity;
  const float x = g[0] > 0 ? -0.6f : 0.6f, z = sign * (kGoalLine - 0.25f);
  SetF(base, prev + 0, x);
  SetF(base, prev + 4, 0.4f);
  SetF(base, prev + 8, z - sign * 0.3f);
  SetF(base, pos + 0, x);
  SetF(base, pos + 4, 0.4f);
  SetF(base, pos + 8, z);
  SetF(base, vel + 0, 0.0f);
  SetF(base, vel + 4, 0.0f);
  SetF(base, vel + 8, sign * 20.0f);
  return true;
}

}  // namespace

void AfterATick(PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  const auto& events = Events();
  if (events.empty()) return;
  static uint32_t puck_object = 0, tick = 0;
  static size_t next = 0;
  static uint32_t tries = 0;
  const uint32_t puck = REX_LOAD_U32(kPuck);
  if (puck != puck_object) {  // a new match (or none): the schedule starts over
    puck_object = puck;
    tick = 0;
    next = 0;
    tries = 0;
    g_period_cap = 0;
    if (puck) REXLOG_INFO("[test-events] match start: schedule armed");
  }
  if (!puck) return;
  // The schedule runs on live-play A ticks: the play state is sim state, so every copy of an online
  // match counts the same ticks (A ticks from the puck's creation differed by a few between copies).
  const bool live = ReadPlayState(base).live();
  if (live) ++tick;
  // "end": every period from then on has 1 s left (also each new one: PeriodCap caps its length).
  if (g_period_cap > 0 && int16_t(REX_LOAD_U16(kClockLeft)) > g_period_cap) REX_STORE_U16(kClockLeft, uint16_t(g_period_cap));
  while (next < events.size() && tick >= events[next].tick) {
    const Event& e = events[next];
    if (e.op == Op::kLog) {
      LogPositions(base, tick);
      ++next;
      continue;
    }
    if (e.op == Op::kEnd) {
      g_period_cap = 1;
      REXLOG_INFO("[test-events] tick {}: end: {} s left in the period, every period 1 s from now",
                  tick, int16_t(REX_LOAD_U16(kClockLeft)));
      ++next;
      continue;
    }
    // A goal: only in live play; put the puck in each tick until the goal handler runs.
    const int team = e.op == Op::kGoalHome ? 0 : 1;
    if (tries == 0) g_goal_seen = false;
    if (g_goal_seen) {
      REXLOG_INFO("[test-events] tick {}: goal by {} counted after {} tick(s)", tick, team ? "away" : "home", tries);
      ++next;
      tries = 0;
      continue;
    }
    if (!live) break;
    if (tries == 0) LogPositions(base, tick);
    if (++tries > 200) {
      REXLOG_WARN("[test-events] tick {}: goal by {} not counted after 10 shots; skipped", tick,
                  team ? "away" : "home");
      LogPositions(base, tick);
      ++next;
      tries = 0;
      continue;
    }
    // One shot every 20 ticks (the shot needs a few ticks to cross and be counted).
    if ((tries - 1) % 20 != 0) break;
    if (!PlaceGoal(base, team)) REXLOG_WARN("[test-events] tick {}: no puck or goalie to place a goal", tick);
    break;
  }
}

void OnGoalHandler() { g_goal_seen = true; }

int PeriodCap() { return g_period_cap; }

}  // namespace test_events
}  // namespace nhl
