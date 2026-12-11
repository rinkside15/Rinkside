// Word filter for in-game text chat, and the characters chat accepts.
//
// Chat text is UTF-8 of printable ASCII and Latin-1's accented letters
// (U+00C0-U+00FF but the signs x and /: e acute, a grave, c cedilla, n tilde, eszett...),
// the ones the chat font draws. Everything else is dropped by Sanitize: other
// scripts (a Cyrillic "c" standing in for a Latin one), combining accents,
// invisible characters (zero-width, soft hyphen, no-break space) and malformed
// or overlong UTF-8, so none of them can split or disguise a word.
//
// Each word is normalized before it is compared: lowercase, accented letters
// read as their plain ones ("u" for u umlaut, "ss" for eszett), common
// look-alike characters mapped to letters (0 -> o, 1/! -> i, 3 -> e, 4/@ -> a,
// 5/$ -> s, 7 -> t), everything else dropped and repeated letters collapsed, so
// "FuUuCK", "f.u.c.k", "sh1t" and an accented "fuck" all match. Single letters
// typed with spaces between them ("f u c k") are joined first. A matched word is
// replaced by asterisks, one per letter; words that merely contain a banned one
// ("class", "Scunthorpe") are left alone unless the banned word is listed as a
// stem (see the .cpp).
//
// Extra words can be added one per line in chat_filter.txt next to the exe:
// "word" whole word only, "word*" words starting with it, "word**" anywhere.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace nhl::chat {

// The text with only what chat accepts (see above), at most max_bytes bytes of
// whole characters. Not trimmed.
std::string Sanitize(std::string_view text, size_t max_bytes);

// Sanitize (no length limit), then the banned words masked.
std::string Censor(std::string_view text);

// The accent key: the next form of a letter through its accents and back to it
// (e, e acute, e grave, e circumflex, e umlaut, e; back = the other way). 0 for a
// character without accented forms. Every form is one Sanitize keeps.
char32_t NextAccent(char32_t c, bool back);

}  // namespace nhl::chat
