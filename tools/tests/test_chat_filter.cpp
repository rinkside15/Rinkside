// Checks for the chat word filter (src/chat_filter.cpp). Build and run:
//   clang-cl /std:c++20 /EHsc /DNHL_CHAT_FILTER_TEST /I. tools\tests\test_chat_filter.cpp src\chat_filter.cpp
#include <cstdio>
#include <string>

#include "src/chat_filter.h"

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
  };
  int failed = 0;
  for (const Case& c : cases) {
    const std::string got = nhl::chat::Censor(c.in);
    if (got != c.out) {
      std::printf("FAIL: \"%s\" -> \"%s\" (want \"%s\")\n", c.in, got.c_str(), c.out);
      ++failed;
    }
  }
  if (failed) return 1;
  std::printf("PASS: %zu chat filter checks\n", sizeof(cases) / sizeof(cases[0]));
  return 0;
}
