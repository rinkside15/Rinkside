// Word filter for in-game text chat.
//
// Each word is normalized before it is compared: lowercase, common look-alike
// characters mapped to letters (0 -> o, 1/! -> i, 3 -> e, 4/@ -> a, 5/$ -> s,
// 7 -> t), everything else dropped and repeated letters collapsed, so "FuUuCK",
// "f.u.c.k" and "sh1t" all match. Single letters typed with spaces between them
// ("f u c k") are joined first. A matched word is replaced by asterisks of the
// same length; words that merely contain a banned one ("class", "Scunthorpe")
// are left alone unless the banned word is listed as a stem (see the .cpp).
//
// Extra words can be added one per line in chat_filter.txt next to the exe:
// "word" whole word only, "word*" words starting with it, "word**" anywhere.
#pragma once

#include <string>
#include <string_view>

namespace nhl::chat {

std::string Censor(std::string_view text);

}  // namespace nhl::chat
