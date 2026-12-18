// Remembers the language picked at the boot language picker (shared/app/language.cpp).
#pragma once

#include <filesystem>

namespace nhl::language {

// Reads <user_root>\language.txt, the language picked last.
void Initialize(const std::filesystem::path& user_root);

// True when a picked language is stored: launches use it and skip the picker.
bool Remembered();

// Off: forget the stored language, so the picker shows at the next launch.
// On: store the language in use now.
void Remember(bool on);

}  // namespace nhl::language
