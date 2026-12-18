#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Gamertag tag styles (rank or role colors) from the match server, for the
// in-game player indicators. Lookups never block: an unknown gamertag returns
// nothing and is fetched on a worker thread; later frames pick up the result.
//
//   NHL_MATCH_SERVER=<url>      match server base URL (the launcher passes its
//                               configured server); default https://<NHL_ONLINE_SERVER>
//   NHL_NAME_TAG_TEST=<rrggbb>[,<rrggbb>]
//                               style every indicator label with this color and
//                               optional glow (offline check of the rendering)
namespace nhl::name_tags {
struct Style {
  uint32_t color = 0xFFFFFF;           // 0xRRGGBB
  std::optional<uint32_t> glow;        // 0xRRGGBB
};
// Online indicators: the server's tag for this gamertag, once fetched.
std::optional<Style> ForGamertag(std::string_view gamertag);
// The player card background this gamertag equipped (the profile's card_bg, kept by the
// match server), once fetched: "" until then or for an unknown player. Same lookup as
// ForGamertag (never blocks); asked again each minute, as the tag.
std::string CardBackground(std::string_view gamertag);
// Fetch this gamertag's profile again at its next lookup (after equipping a background).
void Forget(std::string_view gamertag);
// NHL_NAME_TAG_TEST, applied to every label (gamertags and player names).
std::optional<Style> TestStyle();
// The player's latest counted ranked game (/api/players/<name>/last-ranked),
// plus placement progress while still unranked.
struct RankedResult {
  std::string match_id;
  int64_t time = 0;  // unix seconds
  int rating = 0, change = 0;
  std::string rank, rank_before, next_rank;  // next_rank empty at the top / unranked
  std::optional<int> to_next;
  bool promoted = false, forfeit = false;
  int placement_played = 0, placement_required = 0;  // 0/0 once placed
};
// Blocking, timeout_ms per request.
std::optional<RankedResult> LastRanked(const std::string &username, int timeout_ms = 2000);
// Blocking (2 s timeout): a line about the player's ranked game of the past week
// for the main-menu notification panel - a promotion, or the rating change.
std::optional<std::string> LastRankedMessage(const std::string &username);
// The player's Team Play line (/api/players/<name>/otp) for the online player
// card (online/client/profile/otp_card.cpp). Blocking, timeout_ms per request; nothing for an
// unknown player or no answer.
struct OtpLine {
  int games = 0, wins = 0, losses = 0, otl = 0, points = 0;
  // Goals and assists apart (the scorer banner); -1 from a server that does not send them yet.
  int goals = -1, assists = -1;
  // The player level (1..100; one for skater and goalie, Blaze EashlStats.Level): XP into it and
  // what it takes (0 at 100). -1 from a server that does not send them yet.
  int level = -1, level_xp = -1, level_next = -1;
  long long xp = -1;  // the total since levels began
  // The latest game that gave XP (the post-match level card, online/client/profile/level_card.h): its id (0 none, -1
  // not sent) and its XP for playing, winning, the grade and the stats.
  long long last_game = -1;
  int last_xp_game = 0, last_xp_win = 0, last_xp_grade = 0, last_xp_stats = 0;
};
// fresh: ask past the match server's one-minute cache (?fresh=1; it keeps 3 s).
std::optional<OtpLine> FetchOtpLine(const std::string &username, int timeout_ms = 3000, bool fresh = false);
// The scorer card backgrounds granted to the player (/api/players/<name>, "scorer_cards"; see
// online/client/ui/nhl_scorer_backgrounds.h). Blocking; nothing when the server gave no answer.
std::optional<std::vector<std::string>> FetchGrantedCards(const std::string &username, int timeout_ms = 3000);
}  // namespace nhl::name_tags
