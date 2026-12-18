#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rinkside {
using Byte = std::uint8_t;
using Buffer = std::vector<Byte>;
enum class Result { unrelated, unchanged, converted, invalid };
// Input is a complete, already-read game payload. Never edits the input.
// The caller owns output. Publish it only for Result::converted.
Result upgrade(const Byte* source, std::size_t bytes, Buffer& output) noexcept;
}
