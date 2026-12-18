#include "online/client/social/chat_filter.h"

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

// Latin-1's accented letters, U+00C0-U+00FF but the signs U+00D7 and U+00F7.
bool IsAccented(char32_t c) { return c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7; }

// The plain letters an accented one is read as by the filter, from U+00C0.
constexpr const char* kPlain[64] = {
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",   // C0-CF
    "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "ss",  // D0-DF
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",   // E0-EF
    "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "y",   // F0-FF
};

// The accent key's cycles: a letter, then its accented forms (French first).
constexpr char32_t kCycles[][7] = {
    {'a', 0xE0, 0xE2, 0xE1, 0xE4, 0xE3, 0xE5}, {'e', 0xE9, 0xE8, 0xEA, 0xEB}, {'i', 0xEE, 0xEF, 0xED, 0xEC},
    {'o', 0xF4, 0xF6, 0xF3, 0xF2, 0xF5, 0xF8}, {'u', 0xF9, 0xFB, 0xFC, 0xFA}, {'c', 0xE7},
    {'n', 0xF1},                               {'y', 0xFD, 0xFF},             {'s', 0xDF},
    {'A', 0xC0, 0xC2, 0xC1, 0xC4, 0xC3, 0xC5}, {'E', 0xC9, 0xC8, 0xCA, 0xCB}, {'I', 0xCE, 0xCF, 0xCD, 0xCC},
    {'O', 0xD4, 0xD6, 0xD3, 0xD2, 0xD5, 0xD8}, {'U', 0xD9, 0xDB, 0xDC, 0xDA}, {'C', 0xC7},
    {'N', 0xD1},                               {'Y', 0xDD},
};

// One character of sanitized text: its bytes and code point.
struct Unit {
  size_t begin, size;
  char32_t c;
};

// Sanitized text (only ASCII and two-byte accented letters) as characters.
std::vector<Unit> Units(std::string_view text) {
  std::vector<Unit> units;
  for (size_t i = 0; i < text.size();) {
    const unsigned char b = static_cast<unsigned char>(text[i]);
    if (b < 0x80) {
      units.push_back({i, 1, b});
      ++i;
    } else {
      units.push_back({i, 2, char32_t(((b & 0x1F) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3F))});
      i += 2;
    }
  }
  return units;
}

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

// The letters a word is read as: look-alikes mapped, accented letters plain, the rest dropped.
std::string Letters(const Unit* units, size_t count) {
  std::string out;
  for (size_t k = 0; k < count; ++k) {
    const char32_t c = units[k].c;
    if (c < 0x80) {
      if (char l = Letter(char(c))) out += l;
    } else if (IsAccented(c)) {
      out += kPlain[c - 0xC0];
    }
  }
  return out;
}

std::string Letters(std::string_view word) {
  const std::string clean = Sanitize(word, word.size());
  const std::vector<Unit> units = Units(clean);
  return Letters(units.data(), units.size());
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

bool IsBanned(const std::string& letters) {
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

// Punctuation at the edges of a word ("shit!", "(fuck)") isn't part of it; letters,
// accented ones too, digits and the look-alikes @ and $ are.
bool Edge(char32_t c) {
  if (c >= 0x80) return !IsAccented(c);
  return !std::isalnum(static_cast<int>(c)) && c != '@' && c != '$';
}

}  // namespace

std::string Sanitize(std::string_view text, size_t max_bytes) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char b = static_cast<unsigned char>(text[i]);
    if (b >= 0x20 && b < 0x7F) {
      if (out.size() + 1 > max_bytes) break;
      out += char(b);
    } else if (b == 0xC3 && i + 1 < text.size()) {
      // U+00C0-U+00FF is C3 80-C3 BF: the only multi-byte characters kept. Any other
      // byte at or above 0x80 (other lead bytes, continuations, overlong forms) is dropped.
      const unsigned char next = static_cast<unsigned char>(text[i + 1]);
      if ((next & 0xC0) != 0x80) continue;
      ++i;
      if (!IsAccented(0xC0 + (next & 0x3F))) continue;
      if (out.size() + 2 > max_bytes) break;
      out += char(b);
      out += char(next);
    }
  }
  return out;
}

std::string Censor(std::string_view raw) {
  const std::string text = Sanitize(raw, raw.size());
  const std::vector<Unit> units = Units(text);
  struct Token {
    size_t begin, end;  // the word without edge punctuation, in units
  };
  std::vector<Token> tokens;
  const auto space = [&](size_t k) { return units[k].c < 0x80 && std::isspace(static_cast<int>(units[k].c)); };
  for (size_t i = 0; i < units.size();) {
    while (i < units.size() && space(i)) ++i;
    size_t end = i;
    while (end < units.size() && !space(end)) ++end;
    size_t b = i, e = end;
    while (b < e && Edge(units[b].c)) ++b;
    while (e > b && Edge(units[e - 1].c)) --e;
    if (b < e) tokens.push_back({b, e});
    i = end;
  }
  std::vector<bool> masked(units.size(), false);
  const auto blank = [&](size_t b, size_t e) {
    for (size_t k = b; k < e; ++k)
      if (!space(k)) masked[k] = true;
  };
  for (size_t t = 0; t < tokens.size(); ++t) {
    // Letters typed one by one with spaces between ("f u c k"): try the run joined.
    size_t run = t;
    std::string joined;
    while (run < tokens.size() && tokens[run].end - tokens[run].begin == 1) {
      joined += Letters(&units[tokens[run].begin], 1);
      ++run;
    }
    if (run - t >= 3 && IsBanned(joined)) {
      blank(tokens[t].begin, tokens[run - 1].end);
      t = run - 1;
      continue;
    }
    if (IsBanned(Letters(&units[tokens[t].begin], tokens[t].end - tokens[t].begin)))
      blank(tokens[t].begin, tokens[t].end);
  }
  // One star per masked character, so a masked accented letter is a whole "*".
  std::string out;
  out.reserve(text.size());
  for (size_t k = 0; k < units.size(); ++k) {
    if (masked[k]) out += '*';
    else out.append(text, units[k].begin, units[k].size);
  }
  return out;
}

char32_t NextAccent(char32_t c, bool back) {
  for (const auto& cycle : kCycles) {
    size_t n = 0;
    while (n < 7 && cycle[n]) ++n;
    for (size_t i = 0; i < n; ++i)
      if (cycle[i] == c) return cycle[back ? (i + n - 1) % n : (i + 1) % n];
  }
  return 0;
}

}  // namespace nhl::chat
