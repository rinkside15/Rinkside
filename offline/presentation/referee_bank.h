#pragma once
// A replacement referee voice from a mod: a mono 16 kHz PCM WAV and a text file with one
// "name|first sample|end sample" line per cue (documentation/game/referee-announcements.md).
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace nhl::referee {
struct VoiceCue {
  std::string name;
  int first, end;
};
struct VoiceBank {
  std::vector<int16_t> pcm;
  std::vector<VoiceCue> cues;

  bool Has(std::string_view name) const {
    return std::any_of(cues.begin(), cues.end(), [&](const auto& cue) { return cue.name == name; });
  }
  // The "clubs|first|last" line: the team IDs this voice is for. Without it, every club.
  int first_club = -1, last_club = -1;
  bool Covers(int club) const { return first_club < 0 || (club >= first_club && club <= last_club); }
};

// Ten minutes is three times the built-in recording.
inline constexpr size_t kMaxVoiceBytes = 10 * 60 * 16000 * 2;

// Walks the RIFF chunks, so tags before or after the sound do no harm.
inline bool ReadVoiceWav(const std::vector<uint8_t>& file, std::vector<int16_t>& pcm) {
  auto u16 = [&](size_t at) { return uint32_t(file[at] | file[at + 1] << 8); };
  auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
  if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) || std::memcmp(file.data() + 8, "WAVE", 4))
    return false;
  bool format = false;
  for (size_t at = 12; at + 8 <= file.size();) {
    const size_t size = u32(at + 4), body = at + 8;
    if (size > file.size() - body) return false;
    if (!std::memcmp(file.data() + at, "fmt ", 4)) {
      format = size >= 16 && u16(body) == 1 && u16(body + 2) == 1 && u32(body + 4) == 16000 && u16(body + 14) == 16;
      if (!format) return false;
    } else if (!std::memcmp(file.data() + at, "data", 4)) {
      if (!format || !size || size % 2 || size > kMaxVoiceBytes) return false;
      pcm.resize(size / 2);
      for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(u16(body + 2 * i));
      return true;
    }
    at = body + size + size % 2;
  }
  return false;
}

// Blank lines and lines starting with # are skipped. One bad line rejects the file.
inline bool ReadVoiceCues(std::string_view text, VoiceBank& bank) {
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  while (!text.empty()) {
    const auto stop = text.find('\n');
    auto line = text.substr(0, stop);
    text.remove_prefix(stop == text.npos ? text.size() : stop + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (line.empty() || line.front() == '#') continue;
    const auto a = line.find('|'), b = a == line.npos ? a : line.find('|', a + 1);
    if (!a || b == line.npos) return false;
    auto number = [](std::string_view s, int& out) {
      const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), out);
      return error == std::errc{} && end == s.data() + s.size();
    };
    VoiceCue cue{std::string(line.substr(0, a)), 0, 0};
    if (!number(line.substr(a + 1, b - a - 1), cue.first) || !number(line.substr(b + 1), cue.end) ||
        cue.first < 0)
      return false;
    if (cue.name == "clubs") {
      if (cue.end < cue.first) return false;
      bank.first_club = cue.first;
      bank.last_club = cue.end;
      continue;
    }
    if (cue.end <= cue.first || size_t(cue.end) > bank.pcm.size()) return false;
    bank.cues.push_back(std::move(cue));
  }
  return !bank.cues.empty();
}

inline bool ReadVoice(std::istream& wav, std::istream& text, VoiceBank& out) {
  auto all = [](std::istream& in) { return std::string(std::istreambuf_iterator<char>(in), {}); };
  const auto sound = all(wav), lines = all(text);
  VoiceBank bank;
  if (!ReadVoiceWav({sound.begin(), sound.end()}, bank.pcm) ||
      !ReadVoiceCues(lines, bank))
    return false;
  // Without these a call could come out empty or without its subject.
  for (const char* name : {"Home team", "Visiting team", "Minor penalty", "Four minutes", "Major penalty"})
    if (!bank.Has(name)) return false;
  out = std::move(bank);
  return true;
}
}  // namespace nhl::referee
