#include "src/chat_filter.h"

#include <cctype>
#include <fstream>
#include <mutex>
#include <utility>
#include <vector>

#ifndef NHL_CHAT_FILTER_TEST  // tools/tests/test_chat_filter.cpp builds this without the SDK
#include <rex/filesystem.h>
#endif

namespace nhl::chat {
namespace {

// A word as runs of letters: "fuuuck" = f1 u3 c1 k1. A banned word matches when
// the letters are the same and each run is at least as long as the banned
// word's, so repeats are caught ("fuuuck", "asssss") but "as" isn't "ass".
using Runs = std::vector<std::pair<char, int>>;

Runs ToRuns(std::string_view letters) {
  Runs runs;
  for (char c : letters) {
    if (!runs.empty() && runs.back().first == c) ++runs.back().second;
    else runs.push_back({c, 1});
  }
  return runs;
}

bool RunsMatchAt(const Runs& word, size_t at, const Runs& banned) {
  if (at + banned.size() > word.size()) return false;
  for (size_t i = 0; i < banned.size(); ++i)
    if (word[at + i].first != banned[i].first || word[at + i].second < banned[i].second) return false;
  return true;
}

enum class Match { kExact, kPrefix, kAnywhere };
struct Banned {
  Runs runs;
  Match match;
};

// "word" matches only the whole word, "word*" also words starting with it
// ("cunts" but not "Scunthorpe"), "word**" anywhere inside a word ("bullshit",
// "motherfucker"). Short or common-substring words stay exact so "class",
// "assist", "cocktail", "grape" and "Dickson" are not touched.
constexpr const char* kDefaultWords[] = {
    "fuck**", "shit**", "bitch**", "nigg**", "faggot**", "whore**", "slut**", "asshole**", "dickhead**",
    "cunt*", "retard*", "wank*", "bastard*", "pussy*", "twat*", "kike*",
    "spic", "chink", "tranny", "fag", "ass", "arse", "dick", "cock", "piss", "prick", "douche",
    "bollocks", "kys", "nazi", "rape", "raped", "raping", "rapist",
};

// Look-alike characters typed in place of letters.
char Letter(char c) {
  switch (c) {
    case '0': return 'o';
    case '1': case '!': case '|': return 'i';
    case '3': return 'e';
    case '4': case '@': return 'a';
    case '5': case '$': return 's';
    case '7': case '+': return 't';
    case '9': return 'g';
    default:
      return std::isalpha(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : 0;
  }
}

std::string Letters(std::string_view token) {
  std::string out;
  for (char c : token)
    if (char l = Letter(c)) out += l;
  return out;
}

void Add(std::vector<Banned>& list, std::string_view word) {
  Match match = Match::kExact;
  if (word.ends_with("**")) match = Match::kAnywhere, word.remove_suffix(2);
  else if (word.ends_with('*')) match = Match::kPrefix, word.remove_suffix(1);
  const std::string letters = Letters(word);
  if (!letters.empty()) list.push_back({ToRuns(letters), match});
}

const std::vector<Banned>& BannedWords() {
  static const std::vector<Banned> list = [] {
    std::vector<Banned> words;
    for (const char* w : kDefaultWords) Add(words, w);
#ifndef NHL_CHAT_FILTER_TEST
    std::ifstream extra(rex::filesystem::GetExecutableFolder() / "chat_filter.txt");
    for (std::string line; std::getline(extra, line);) {
      while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
      if (!line.empty() && line[0] != '#') Add(words, line);
    }
#endif
    return words;
  }();
  return list;
}

bool IsBanned(std::string_view token) {
  const std::string letters = Letters(token);
  if (letters.empty()) return false;
  const Runs runs = ToRuns(letters);
  for (const Banned& b : BannedWords()) {
    switch (b.match) {
      case Match::kExact:
        if (runs.size() == b.runs.size() && RunsMatchAt(runs, 0, b.runs)) return true;
        break;
      case Match::kPrefix:
        if (RunsMatchAt(runs, 0, b.runs)) return true;
        break;
      case Match::kAnywhere:
        for (size_t at = 0; at + b.runs.size() <= runs.size(); ++at)
          if (RunsMatchAt(runs, at, b.runs)) return true;
        break;
    }
  }
  return false;
}

// Punctuation at the edges of a word ("shit!", "(fuck)") isn't part of it.
bool Edge(char c) { return !std::isalnum(static_cast<unsigned char>(c)) && c != '@' && c != '$'; }

}  // namespace

std::string Censor(std::string_view text) {
  std::string out(text);
  struct Token {
    size_t begin, end;  // the word without edge punctuation
  };
  std::vector<Token> tokens;
  for (size_t i = 0; i < text.size();) {
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    size_t end = i;
    while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end]))) ++end;
    size_t b = i, e = end;
    while (b < e && Edge(text[b])) ++b;
    while (e > b && Edge(text[e - 1])) --e;
    if (b < e) tokens.push_back({b, e});
    i = end;
  }
  const auto blank = [&](size_t b, size_t e) {
    for (size_t k = b; k < e; ++k)
      if (!std::isspace(static_cast<unsigned char>(out[k]))) out[k] = '*';
  };
  for (size_t t = 0; t < tokens.size(); ++t) {
    // Letters typed one by one with spaces between ("f u c k"): try the run joined.
    size_t run = t;
    std::string joined;
    while (run < tokens.size() && tokens[run].end - tokens[run].begin == 1) {
      joined += text[tokens[run].begin];
      ++run;
    }
    if (run - t >= 3 && IsBanned(joined)) {
      blank(tokens[t].begin, tokens[run - 1].end);
      t = run - 1;
      continue;
    }
    if (IsBanned(text.substr(tokens[t].begin, tokens[t].end - tokens[t].begin)))
      blank(tokens[t].begin, tokens[t].end);
  }
  return out;
}

}  // namespace nhl::chat
