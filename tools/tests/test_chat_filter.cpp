// Checks for the chat word filter and the accents chat accepts (online/client/social/chat_filter.cpp). Build and run:
//   clang-cl /std:c++20 /utf-8 /EHsc /DNHL_CHAT_FILTER_TEST /I. tools\tests\test_chat_filter.cpp online\client\social\chat_filter.cpp
//
// Ways accents could break the filter, each covered below:
//   1. an accented letter inside a banned word isn't read as its letter ("fück", "shït", "àss")
//   2. letters that fold to two ("aß" = "ass")
//   3. accented letters typed one by one with spaces ("f ü c k")
//   4. masking cuts a UTF-8 sequence in two, or masks one letter with two stars
//   5. letters from other scripts that look Latin (Cyrillic "с" in "fuсk")
//   6. invisible or combining characters splitting a word (zero-width space, soft hyphen,
//      combining acute, no-break space)
//   7. malformed UTF-8: an overlong encoding of an ASCII letter, a lone lead byte
//   8. an accented letter at a word's edge taken for punctuation
//   9. the length clamp cutting an accented letter in half
//  10. the accent key producing a character the filter or the chat then drops
// and that ordinary accented words are left alone.
#include <cstdio>
#include <string>

#include "online/client/social/chat_filter.h"

namespace {
int g_failed = 0, g_checks = 0;

void Expect(const char* what, const std::string& got, const std::string& want) {
  ++g_checks;
  if (got != want) {
    std::printf("FAIL %s: \"%s\" (want \"%s\")\n", what, got.c_str(), want.c_str());
    ++g_failed;
  }
}

std::string Utf8(char32_t c) {
  std::string s;
  if (c < 0x80) s += char(c);
  else s += char(0xC0 | (c >> 6)), s += char(0x80 | (c & 0x3F));
  return s;
}
}  // namespace

int main() {
  struct Case {
    const char* in;
    const char* out;
  };
  const Case cases[] = {
      // caught
      {"fuck", "****"},
      {"FuUuCK you", "****** you"},
      {"what the f.u.c.k", "what the *******"},
      {"sh1t", "****"},
      {"$hit happens", "**** happens"},
      {"f u c k off", "* * * * off"},
      {"you're a b1tch!", "you're a *****!"},
      {"motherfucker", "************"},
      {"bullshit call ref", "******** call ref"},
      {"(fucking) lag", "(*******) lag"},
      {"asssss", "******"},
      {"you dick", "you ****"},
      {"cunts", "*****"},
      {"kys", "***"},
      // 1, 4: accented letters read as theirs, one star each
      {"fück", "****"},
      {"FÜÜCK you", "***** you"},
      {"shït happens", "**** happens"},
      {"bîtçh", "*****"},
      {"àss", "***"},
      {"ÀSS", "***"},
      {"dîck", "****"},
      {"mötherfücker", "************"},
      {"nïgg", "****"},
      {"ćunt", "unt"},  // ć is Latin Extended-A: not accepted, dropped
      // 2: two-letter folds
      {"aß", "**"},
      {"you aß", "you **"},
      // 3: spaced accented letters
      {"f ü c k off", "* * * * off"},
      {"s h î t", "* * * *"},
      // 5: look-alikes from other scripts are dropped
      {"fuсk", "fuk"},  // Cyrillic es
      {"оk", "k"},      // Cyrillic o
      {"ѕhit", "hit"},  // Cyrillic dze
      // 6: invisible and combining characters are dropped, the word is whole again
      {"fu​ck", "****"},
      {"fu­ck", "****"},
      {"fúck", "****"},
      {"sh it", "****"},
      {"f‍u⁠c﻿k", "****"},
      // 7: malformed UTF-8
      {"fu\xC1\xA3k", "fuk"},  // overlong 'c'
      {"fu\xC3" "ck", "****"},  // lone lead byte
      {"fu\xE2\x80" "ck", "****"},
      {"\xC3", ""},
      // 8: accented letters at a word's edge
      {"(fück)", "(****)"},
      {"fucké", "*****"},
      // left alone
      {"gg wp", "gg wp"},
      {"nice pass", "nice pass"},
      {"world class assist", "world class assist"},
      {"Scunthorpe United", "Scunthorpe United"},
      {"Dickson scores", "Dickson scores"},
      {"grape juice", "grape juice"},
      {"therapist", "therapist"},
      {"as if", "as if"},
      {"cocktail", "cocktail"},
      {"1-0 lead", "1-0 lead"},
      {"a b c", "a b c"},
      {"", ""},
      {"café", "café"},
      {"Québec, très bien joué!", "Québec, très bien joué!"},
      {"Señor Müller, naïve façade", "Señor Müller, naïve façade"},
      {"À la prochaine, Ève", "À la prochaine, Ève"},
      {"Straße Øresund Æsir", "Straße Øresund Æsir"},
      {"passé classé", "passé classé"},
      {"é è ê", "é è ê"},
  };
  for (const Case& c : cases) Expect(c.in, nhl::chat::Censor(c.in), c.out);

  // 9: the clamp keeps whole letters (95 'a' + "é" is 97 bytes: the é doesn't fit in 96)
  Expect("clamp", nhl::chat::Sanitize(std::string(95, 'a') + "é", 96), std::string(95, 'a'));
  Expect("clamp fits", nhl::chat::Sanitize(std::string(94, 'a') + "é", 96), std::string(94, 'a') + "é");
  Expect("controls", nhl::chat::Sanitize("a\tb\nc\x7f" "d", 96), "abcd");

  // 10: the accent key cycles through letters the chat keeps, and back
  const char32_t e_cycle[] = {'e', 0xE9, 0xE8, 0xEA, 0xEB, 'e'};
  for (int i = 0; i + 1 < 6; ++i) {
    Expect("cycle e", Utf8(nhl::chat::NextAccent(e_cycle[i], false)), Utf8(e_cycle[i + 1]));
    Expect("cycle e back", Utf8(nhl::chat::NextAccent(e_cycle[i + 1], true)), Utf8(e_cycle[i]));
  }
  Expect("cycle E", Utf8(nhl::chat::NextAccent('E', false)), "É");
  Expect("cycle c", Utf8(nhl::chat::NextAccent('c', false)), "ç");
  Expect("cycle ç", Utf8(nhl::chat::NextAccent(0xE7, false)), "c");
  ++g_checks;
  if (nhl::chat::NextAccent('k', false) || nhl::chat::NextAccent('!', false) || nhl::chat::NextAccent(0x441, false)) {
    std::printf("FAIL: a letter without accents cycled\n");
    ++g_failed;
  }
  for (char32_t base : U"aeiouycnAEIOUYCN") {
    if (!base) break;
    char32_t c = base;
    for (int i = 0; i < 10; ++i) {
      c = nhl::chat::NextAccent(c, false);
      const std::string s = Utf8(c);
      Expect("cycle kept", nhl::chat::Sanitize(s, 96), s);
      Expect("cycle letter", nhl::chat::Censor("x" + s + "x"), "x" + s + "x");
      if (c == base) break;
    }
    Expect("cycle closes", Utf8(c), Utf8(base));
  }

  if (g_failed) return 1;
  std::printf("PASS: %d chat filter checks\n", g_checks);
  return 0;
}
