// The three zlib calls offline/pwhl/rinksave/upgrade.cpp makes, for a build without zlib (offline/pwhl/save_convert.cpp).
// crc32 is computed here; uncompress2 / compress2 go to the inflate / deflate the caller set (the game's own).
#pragma once

#include <cstdint>

using uInt = unsigned int;
using uLong = unsigned long;
using uLongf = unsigned long;
constexpr int Z_OK = 0;
constexpr int Z_DATA_ERROR = -3;

namespace rinkside {
uLong Crc32(uLong crc, const unsigned char* data, uInt size);
// *source_len is left as it is: the game's inflate does not say how much it read (upgrade.cpp's check that the
// stream ended at its recorded length then passes; the zeros after it are checked separately).
int Uncompress(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong* source_len);
int Compress(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong source_len, int level);
}  // namespace rinkside

inline uLong crc32(uLong crc, const unsigned char* data, uInt size) { return rinkside::Crc32(crc, data, size); }
inline int uncompress2(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong* source_len) {
  return rinkside::Uncompress(dest, dest_len, source, source_len);
}
inline int compress2(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong source_len, int level) {
  return rinkside::Compress(dest, dest_len, source, source_len, level);
}
