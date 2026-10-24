// Roster packs (tools/roster_pack.py): updated rosters and team names as patches
// against the player's own game files, applied into <install>/game/_mods, which
// the game serves in place of _compiled (src/loose_tree_device.cpp). Every
// original and result is checked by SHA-256, so everyone who applies a pack
// has identical files (and the same roster version online).

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "http.h"

#pragma comment(lib, "bcrypt.lib")

namespace launcher {

inline std::string Sha256Hex(const std::string& data) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  unsigned char digest[32] = {};
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
      BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
    BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), ULONG(data.size()), 0);
    BCryptFinishHash(hash, digest, sizeof(digest), 0);
  }
  if (hash) BCryptDestroyHash(hash);
  if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  static const char* hex = "0123456789abcdef";
  std::string out;
  for (unsigned char b : digest) {
    out += hex[b >> 4];
    out += hex[b & 15];
  }
  return out;
}

inline bool ReadAll(const std::filesystem::path& p, std::string* out) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

// Where the installed game keeps its data: <install>/game/_compiled and _mods.
inline std::filesystem::path GameDataDir(const std::filesystem::path& install) { return install / L"game"; }

// The pack the launcher last applied (name, sha256 of the pack), or empty (none:
// the game's own rosters).
inline json InstalledPackInfo(const std::filesystem::path& install) {
  std::string raw;
  if (!ReadAll(GameDataDir(install) / L"_mods" / L"rosterpack.json", &raw)) return json::object();
  json j = json::parse(raw, nullptr, false);
  return j.is_object() ? j : json::object();
}

inline std::string InstalledPack(const std::filesystem::path& install) {
  return InstalledPackInfo(install).value("name", "");
}

inline void RemoveRosterPack(const std::filesystem::path& install);

// Applies `pack`; returns "" or what went wrong. Nothing is written unless every
// file rebuilds and checks out.
inline std::string ApplyRosterPack(const std::string& pack, const std::filesystem::path& install) {
  auto bad = [] { return std::string("the roster pack is damaged"); };
  if (pack.size() < 12 || pack.compare(0, 8, "NHLRPAK1") != 0) return bad();
  uint32_t hlen;
  std::memcpy(&hlen, pack.data() + 8, 4);
  if (12 + uint64_t(hlen) > pack.size()) return bad();
  json header = json::parse(pack.substr(12, hlen), nullptr, false);
  if (!header.is_object() || !header["files"].is_array()) return bad();
  const auto data_dir = GameDataDir(install);
  size_t pos = 12 + hlen;
  std::vector<std::pair<std::filesystem::path, std::string>> outputs;
  for (const auto& f : header["files"]) {
    const std::string rel = f.value("path", "");
    if (rel.empty() || rel.find("..") != std::string::npos) return bad();
    std::string old;
    if (!ReadAll(data_dir / L"_compiled" / Widen(rel), &old)) return "the game is missing " + rel;
    if (Sha256Hex(old) != f.value("source_sha256", "")) {
      return rel + " is not the file this pack was made for (a different game version?)";
    }
    std::string out;
    out.reserve(f.value("target_size", size_t(0)));
    for (;;) {
      if (pos >= pack.size()) return bad();
      const uint8_t op = uint8_t(pack[pos++]);
      if (op == 2) break;
      if (op == 0) {
        uint64_t off;
        uint32_t len;
        if (pos + 12 > pack.size()) return bad();
        std::memcpy(&off, pack.data() + pos, 8);
        std::memcpy(&len, pack.data() + pos + 8, 4);
        pos += 12;
        if (off + len > old.size()) return bad();
        out.append(old, size_t(off), len);
      } else if (op == 1) {
        uint32_t len;
        if (pos + 4 > pack.size()) return bad();
        std::memcpy(&len, pack.data() + pos, 4);
        pos += 4;
        if (pos + len > pack.size()) return bad();
        out.append(pack, pos, len);
        pos += len;
      } else {
        return bad();
      }
    }
    if (Sha256Hex(out) != f.value("target_sha256", "")) return bad();
    outputs.emplace_back(data_dir / L"_mods" / Widen(rel), std::move(out));
  }
  RemoveRosterPack(install);
  for (const auto& [path, bytes] : outputs) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
  }
  json files = json::array();
  for (const auto& f : header["files"]) files.push_back(f.value("path", ""));
  std::ofstream(data_dir / L"_mods" / L"rosterpack.json")
      << json{{"name", header.value("name", "rosters")}, {"sha256", Sha256Hex(pack)}, {"files", files}}.dump(2);
  return {};
}

// Brings the install up to the server's current pack: a small check
// (/rosters/latest.json), and a download only when the pack changed. Returns ""
// (up to date, updated, or the server offers none) or what went wrong.
inline std::string SyncRosterPack(const std::string& server, const std::filesystem::path& install,
                                  bool* updated = nullptr) {
  if (updated) *updated = false;
  HttpResult info = Request("GET", server, "/rosters/latest.json");
  if (info.status == 404) return {};
  if (!info.ok() || !info.body.is_object()) return info.error.empty() ? "no roster info" : info.error;
  if (info.body.value("sha256", "") == InstalledPackInfo(install).value("sha256", "")) return {};
  HttpResult pack = Request("GET", server, "/rosters/latest.nhlpack");
  if (!pack.ok()) return pack.error;
  std::string err = ApplyRosterPack(pack.raw, install);
  if (err.empty() && updated) *updated = true;
  return err;
}

// Back to the game's own rosters: removes what the last pack wrote.
inline void RemoveRosterPack(const std::filesystem::path& install) {
  const auto mods = GameDataDir(install) / L"_mods";
  std::string raw;
  if (!ReadAll(mods / L"rosterpack.json", &raw)) return;
  json j = json::parse(raw, nullptr, false);
  std::error_code ec;
  if (j.is_object() && j["files"].is_array()) {
    for (const auto& rel : j["files"]) {
      if (rel.is_string()) std::filesystem::remove(mods / Widen(rel.get<std::string>()), ec);
    }
  }
  std::filesystem::remove(mods / L"rosterpack.json", ec);
}

}  // namespace launcher
