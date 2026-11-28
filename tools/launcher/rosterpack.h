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

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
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

// A server-supplied relative path that stays under whatever folder it is joined to:
// path::operator/ drops the left side for "C:/x" or "/x", and ".." climbs out.
inline bool SafeRel(const std::string& s) {
  if (s.empty() || s.find(':') != std::string::npos) return false;
  const std::filesystem::path p(Widen(s));
  if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false;
  for (const auto& part : p) {
    if (part == L"..") return false;
  }
  return true;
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

using PackOutputs = std::vector<std::pair<std::filesystem::path, std::string>>;

// Rebuilds every file of `pack` from the game's own files (nothing is written):
// the files to write and the pack's header, or what went wrong.
inline std::string ReadPack(const std::string& pack, const std::filesystem::path& install, PackOutputs* outputs,
                            json* header_out) {
  auto bad = [] { return std::string("the roster pack is damaged"); };
  if (pack.size() < 12 || pack.compare(0, 8, "NHLRPAK1") != 0) return bad();
  uint32_t hlen;
  std::memcpy(&hlen, pack.data() + 8, 4);
  if (12 + uint64_t(hlen) > pack.size()) return bad();
  json header = json::parse(pack.substr(12, hlen), nullptr, false);
  if (!header.is_object() || !header["files"].is_array()) return bad();
  const auto data_dir = GameDataDir(install);
  size_t pos = 12 + hlen;
  for (const auto& f : header["files"]) {
    const std::string rel = f.value("path", "");
    // A file the game does not have (a new player's photo) is made from one it has
    // ("source", e.g. another portrait); otherwise from the game's own file.
    const std::string src = f.value("source", rel);
    if (!SafeRel(rel) || !SafeRel(src)) return bad();
    std::string old;
    if (!ReadAll(data_dir / L"_compiled" / Widen(src), &old)) return "the game is missing " + src;
    if (Sha256Hex(old) != f.value("source_sha256", "")) {
      return src + " is not the file this pack was made for (a different game version?)";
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
        if (off > old.size() || len > old.size() - off) return bad();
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
    outputs->emplace_back(data_dir / L"_mods" / Widen(rel), std::move(out));
  }
  *header_out = std::move(header);
  return {};
}

inline void WritePackOutputs(const PackOutputs& outputs) {
  for (const auto& [path, bytes] : outputs) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
  }
}

// Applies `pack`; returns "" or what went wrong. Nothing is written unless every
// file rebuilds and checks out.
inline std::string ApplyRosterPack(const std::string& pack, const std::filesystem::path& install) {
  PackOutputs outputs;
  json header;
  if (std::string err = ReadPack(pack, install, &outputs, &header); !err.empty()) return err;
  const auto data_dir = GameDataDir(install);
  RemoveRosterPack(install);
  WritePackOutputs(outputs);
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
      if (rel.is_string() && SafeRel(rel.get<std::string>()))
        std::filesystem::remove(mods / Widen(rel.get<std::string>()), ec);
    }
  }
  std::filesystem::remove(mods / L"rosterpack.json", ec);
}

// The menu pictures (players' photos, team logos): picture packs in chunks
// (tools/art_pack.py) at /updates/art/, listed in index.json {"chunks": [{"name",
// "file", "sha256"}]}. The chunks applied are kept in _mods/artpacks.json {name:
// {"sha256", "files"}}; only new or changed ones are downloaded, and the files of
// a chunk the server no longer lists are removed. `done` / `total` count chunks.
inline std::string SyncArtPacks(const std::string& server, const std::filesystem::path& install,
                                std::atomic<int>* done = nullptr, std::atomic<int>* total = nullptr) {
  HttpResult index = Request("GET", server, "/updates/art/index.json");
  if (index.status == 404) return {};
  if (!index.ok() || !index.body.is_object()) return index.error.empty() ? "no picture list" : index.error;
  const auto mods = GameDataDir(install) / L"_mods";
  const auto state_file = mods / L"artpacks.json";
  std::string raw;
  json state = ReadAll(state_file, &raw) ? json::parse(raw, nullptr, false) : json::object();
  if (!state.is_object()) state = json::object();
  auto save = [&] {
    std::filesystem::create_directories(mods);
    std::ofstream(state_file) << state.dump(1);
  };
  std::error_code ec;
  auto remove_chunk = [&](const std::string& name) {
    for (const auto& rel : state[name].value("files", json::array()))
      if (rel.is_string() && SafeRel(rel.get<std::string>()))
        std::filesystem::remove(mods / Widen(rel.get<std::string>()), ec);
    state.erase(name);
  };
  const json chunks = index.body.value("chunks", json::array());
  std::vector<json> wanted;
  std::set<std::string> listed;
  for (const auto& c : chunks) {
    const std::string name = c.value("name", "");
    listed.insert(name);
    if (state.contains(name) && state[name].value("sha256", "") == c.value("sha256", "")) continue;
    wanted.push_back(c);
  }
  for (auto it = state.begin(); it != state.end();) {
    const std::string name = it.key();
    ++it;
    if (!listed.count(name)) remove_chunk(name);
  }
  if (total) *total = int(wanted.size());
  int n = 0;
  for (const auto& c : wanted) {
    const std::string name = c.value("name", ""), file = c.value("file", "");
    if (file.empty() || file.find('/') != std::string::npos || file.find("..") != std::string::npos) continue;
    HttpResult pack = Request("GET", server, "/updates/art/" + file);
    if (!pack.ok()) {
      save();
      return "downloading pictures: " + pack.error;
    }
    if (Sha256Hex(pack.raw) != c.value("sha256", "")) {
      save();
      return "a picture pack arrived damaged; try again";
    }
    PackOutputs outputs;
    json header;
    if (std::string err = ReadPack(pack.raw, install, &outputs, &header); !err.empty()) {
      save();
      return err;
    }
    if (state.contains(name)) remove_chunk(name);
    WritePackOutputs(outputs);
    json files = json::array();
    for (const auto& f : header["files"]) files.push_back(f.value("path", ""));
    state[name] = {{"sha256", c.value("sha256", "")}, {"files", files}};
    if (done) *done = ++n;
    if (n % 10 == 0) save();
  }
  save();
  return {};
}

}  // namespace launcher
