// Standalone Windows test: compile with the same json.hpp as the game and
// a no-op rex/logging.h shim. Includes the production implementation so the
// parser, worker, cache and HTTP path are exercised without starting the game.
#include "../../shared/frontend/favorite_schedule.cpp"
#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
  using namespace nhl::schedule;
  const int64_t now = ParseTime("2026-10-24T00:00:00Z");
  assert(now > 0);
  assert(ParseTime("2026-02-31T00:00:00Z") == 0);
  assert(ParseTime("2026-10-24T24:00:00Z") == 0);
  assert(ParseTime("2026-10-24T00:00:00+01:00") == 0);
  assert(Club("TOR") == 27 && Club("ANA") == 0 && Club("UTA") == 22);
  assert(Club("SEA") == 30 && Club("VGK") == 31);
  SetExtraFavorite(30);
  assert(ExtraFavorite() == 30);
  SetExtraFavorite(31);
  assert(ExtraFavorite() == 31);
  SetExtraFavorite(999);
  assert(ExtraFavorite() == -1);
  Json first = {{"gameState", "FUT"},
                {"gameScheduleState", "OK"},
                {"startTimeUTC", "2026-10-25T23:00:00Z"},
                {"homeTeam", {{"abbrev", "TOR"}}},
                {"awayTeam", {{"abbrev", "MTL"}}}};
  auto later = first;
  later["startTimeUTC"] = "2026-11-25T23:00:00Z";
  auto past = first;
  past["startTimeUTC"] = "2025-10-25T23:00:00Z";
  Json json = {{"games", Json::array({later, past, first})}};
  auto game = Select(json, 27, now);
  assert(game && game->home == 27 && game->away == 15);
  assert(game->start == ParseTime("2026-10-25T23:00:00Z"));
  assert(!Select(json, 0, now));
  first["gameState"] = "FINAL";
  assert(!Select(Json{{"games", Json::array({first})}}, 27, now));
  first["gameState"] = "FUT";
  first["gameScheduleState"] = "PPD";
  assert(!Select(Json{{"games", Json::array({first})}}, 27, now));
  first["gameScheduleState"] = "OK";
  first["awayTeam"]["abbrev"] = "SEA";
  game = Select(Json{{"games", Json::array({later, first})}}, 27, now);
  assert(game && game->away == 30);
  first["awayTeam"]["abbrev"] = "VGK";
  game = Select(Json{{"games", Json::array({later, first})}}, 27, now);
  assert(game && game->away == 31);
  first["awayTeam"]["abbrev"] = "UTA";
  game = Select(Json{{"games", Json::array({later, first})}}, 27, now);
  assert(game && game->away == 22);
  first["awayTeam"]["abbrev"] = "XXX";
  game = Select(Json{{"games", Json::array({later, first})}}, 27, now);
  assert(game && game->away == -1); // Do not silently skip an unknown opponent.
  assert(!Select(Json{{"games", Json::array({Json{{"bad", true}}})}}, 27, now));
  std::cout << "Parser checks passed\n";
  if (argc == 3) {
    Initialize(std::filesystem::path(argv[1]));
    const int favorite = Club(argv[2]);
    assert(favorite >= 0);
    Request(favorite);
    for (int i = 0; i < 300; ++i) {
      if (const auto current = Current(favorite)) {
        const int other = (favorite + 1) % int(kClubs.size());
        const auto other_game = Current(other);
        assert(!other_game || other_game->favorite == other);
        assert(!Current(-1) && !Current(32));
        std::cout << "Worker result: " << current->favorite
                  << " home=" << current->home << " away=" << current->away
                  << " date=" << current->date.data() << '\n';
        return 0;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::cerr << "No worker result within 30 seconds\n";
    return 1;
  }
}
