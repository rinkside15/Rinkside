#include "installer.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cli.h"
#include "errors.h"
#include "folder_source.h"
#include "game_source.h"
#include "input_check.h"
#include "iso_source.h"
#include "manifest.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace packager {

namespace fs = std::filesystem;

namespace {

// Headroom on top of the exact byte total so the extract does not land the
// destination volume at 0 bytes free.
constexpr uint64_t kDiskSlack = 256ull * 1024 * 1024;

int Fail(const Error& err) {
  fprintf(stderr, "\nERROR: %s\n", Describe(err).c_str());
  return 1;
}

// Payload entries that are documentation/metadata, not part of the install.
bool IsPayloadMetadata(const fs::path& name) {
  const std::string n = name.filename().string();
  if (n == "manifest.toml") return true;
  if (n.size() >= 3 && n.compare(n.size() - 3, 3, ".md") == 0) return true;
  if (n.rfind("README", 0) == 0) return true;
  return false;
}

uint64_t DirSize(const fs::path& dir) {
  uint64_t total = 0;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(dir, ec);
       !ec && it != fs::recursive_directory_iterator(); ++it) {
    if (it->is_regular_file(ec) && !ec) total += it->file_size(ec);
  }
  return total;
}

bool IsInsideOf(const fs::path& inner, const fs::path& outer) {
  std::error_code ec;
  const fs::path a = fs::weakly_canonical(inner, ec);
  const fs::path b = fs::weakly_canonical(outer, ec);
  if (ec) return false;
  auto bi = b.begin();
  for (auto ai = a.begin(); bi != b.end(); ++ai, ++bi) {
    if (ai == a.end() || *ai != *bi) return false;
  }
  return true;
}

// The launcher (tools/launcher/main.cpp) shows "[stage] <n>/<count> <text>" lines
// as the install's current step; ProgressRenderer lines are that step's progress.
constexpr int kStageCount = 3;
void Stage(int n, const char* text) {
  fprintf(stdout, "[stage] %d/%d %s\n", n, kStageCount, text);
  fflush(stdout);
}

// Launch a child process and block until it exits; returns its exit code, or -1
// if it could not be launched. Each argv element is wrapped in quotes (our paths
// never contain quotes), which is sufficient for spaced install/game paths.
// on_line, if set, gets each line the child writes to stdout (instead of it going
// to our console), and on_tick runs about twice a second while the child runs;
// both on this thread.
int RunProcessWait(const std::vector<std::wstring>& argv,
                   const std::function<void(const std::string&)>& on_line = nullptr,
                   const std::function<void()>& on_tick = nullptr) {
#ifdef _WIN32
  std::wstring cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd += L' ';
    cmd += L'"';
    cmd += argv[i];
    cmd += L'"';
  }
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(L'\0');
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  HANDLE out_read = nullptr, out_write = nullptr;
  if (on_line) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    if (!CreatePipe(&out_read, &out_write, &sa, 1 << 16)) return -1;
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_write;
    si.hStdError = out_write;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  }
  PROCESS_INFORMATION pi{};
  const BOOL started = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, on_line ? TRUE : FALSE,
                                      0, nullptr, nullptr, &si, &pi);
  if (out_write) CloseHandle(out_write);  // the child holds its own copy
  if (!started) {
    if (out_read) CloseHandle(out_read);
    return -1;
  }
  // A reader thread so the pipe never fills while we wait.
  std::mutex lines_mutex;
  std::vector<std::string> lines;
  std::thread reader;
  if (out_read) {
    reader = std::thread([&] {
      std::string line;
      char bytes[4096];
      DWORD n = 0;
      while (ReadFile(out_read, bytes, sizeof(bytes), &n, nullptr) && n) {
        for (DWORD i = 0; i < n; ++i) {
          if (bytes[i] == '\n' || bytes[i] == '\r') {
            if (!line.empty()) {
              std::lock_guard lock(lines_mutex);
              lines.push_back(std::move(line));
            }
            line.clear();
          } else {
            line += bytes[i];
          }
        }
      }
      if (!line.empty()) {
        std::lock_guard lock(lines_mutex);
        lines.push_back(std::move(line));
      }
    });
  }
  auto drain = [&] {
    std::vector<std::string> ready;
    {
      std::lock_guard lock(lines_mutex);
      ready.swap(lines);
    }
    for (const std::string& line : ready) on_line(line);
  };
  const bool poll = on_line || on_tick;
  while (WaitForSingleObject(pi.hProcess, poll ? 500 : INFINITE) == WAIT_TIMEOUT) {
    if (on_line) drain();
    if (on_tick) on_tick();
  }
  if (reader.joinable()) reader.join();
  if (on_line) drain();
  if (out_read) CloseHandle(out_read);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return static_cast<int>(code);
#else
  (void)argv;
  return -1;
#endif
}

}  // namespace

int RunInstall(const InstallOptions& opts) {
  // --- Load the payload manifest (pins the supported game build) ---
  PayloadManifest manifest;
  Error err;
  if (!LoadPayloadManifest(opts.payload_dir / "manifest.toml", manifest,
                           err)) {
    return Fail(err);
  }

  // --- Work out what the player picked, then open and validate it ---
  // Either flag takes either kind: the launcher always passes --iso, and players
  // pick folders, default.xex, archives... (input_check.cpp).
  ResolvedInput input;
  if (!ResolveInput(opts.input, input, err)) return Fail(err);
  if (!input.note.empty()) fprintf(stdout, "%s\n", input.note.c_str());

  std::unique_ptr<GameSource> source;
  if (input.is_folder) {
    source = std::make_unique<FolderSource>();
  } else {
    source = std::make_unique<IsoSource>();
  }
  fprintf(stdout, "Opening %s ...\n", PathText(input.path).c_str());
  if (!source->Open(input.path, err)) {
    if (err.code == ErrorCode::kNotXdvdfs) err = DiagnoseImage(input.path);
    return Fail(err);
  }
  fprintf(stdout, "  Detected: %s\n", source->Describe().c_str());

  fprintf(stdout, "Checking default.xex against the supported build ...\n");
  std::string xex_hash;
  uint64_t xex_size = 0;
  if (!source->HashDefaultXex(xex_hash, xex_size, err)) {
    if (err.code == ErrorCode::kNoDefaultXex && source->HasRootFile("default.xbe"))
      err = {ErrorCode::kOriginalXboxDump};
    return Fail(err);
  }

  // Not the supported build: say whether it is another game or another version.
  const auto mismatch = [&](std::string detail) {
    std::string head;
    const XexIdentity id = source->ReadDefaultXexHead(head, kXexHeadBytes)
                               ? ReadXexIdentity(head)
                               : XexIdentity{};
    char ident[96] = "";
    if (id.ok) {
      std::snprintf(ident, sizeof(ident), "title ID %08X, version %u.%u.%u.%u; ", id.title_id,
                    id.version >> 28, (id.version >> 24) & 0xF, (id.version >> 8) & 0xFFFF,
                    id.version & 0xFF);
    }
    ErrorCode code = ErrorCode::kHashMismatch;
    if (id.ok) code = id.title_id == kNhlLegacyTitleId ? ErrorCode::kWrongVersion : ErrorCode::kWrongGame;
    return Fail({code, ident + detail});
  };
  if (manifest.xex_size_bytes && xex_size != manifest.xex_size_bytes) {
    return mismatch("default.xex size " + std::to_string(xex_size) +
                    " differs from the supported build's " +
                    std::to_string(manifest.xex_size_bytes));
  }
  if (xex_hash != manifest.xex_sha256) {
    return mismatch("expected SHA-256 " + manifest.xex_sha256 + ", got " + xex_hash);
  }
  fprintf(stdout, "  OK: default.xex matches %s (SHA-256 %s)\n",
          manifest.xex_title.empty() ? "the supported build"
                                     : manifest.xex_title.c_str(),
          xex_hash.c_str());

  if (opts.verify_only) {
    fprintf(stdout,
            "\nVerification passed. This dump is supported - run 'install' "
            "to build the port.\n");
    return 0;
  }

  // --- Preflight the destination ---
  const fs::path game_dir = opts.out_dir / "game";
  if (input.is_folder && IsInsideOf(game_dir, input.path)) {
    err = {ErrorCode::kOutDirUnwritable,
           "the install destination is inside the input folder"};
    return Fail(err);
  }

  std::error_code ec;
  fs::create_directories(game_dir, ec);
  if (ec) {
    err = {ErrorCode::kOutDirUnwritable, opts.out_dir.string()};
    return Fail(err);
  }
  {
    // Writability probe before committing to a multi-GB extract.
    const fs::path probe = opts.out_dir / ".write_probe";
    std::ofstream f(probe, std::ios::binary | std::ios::trunc);
    if (!f) {
      err = {ErrorCode::kOutDirUnwritable, opts.out_dir.string()};
      return Fail(err);
    }
    f.close();
    fs::remove(probe, ec);
  }

  std::vector<GameFile> files;
  if (!source->List(files, err)) return Fail(err);
  uint64_t total_bytes = 0;
  for (const auto& f : files) total_bytes += f.size;
  const uint64_t payload_bytes = DirSize(opts.payload_dir);

  const auto space = fs::space(opts.out_dir, ec);
  if (!ec && space.available < total_bytes + payload_bytes + kDiskSlack) {
    err = {ErrorCode::kDiskFull,
           "need ~" +
               std::to_string(
                   (total_bytes + payload_bytes + kDiskSlack) >> 30) +
               " GB free at " + opts.out_dir.string() + ", only " +
               std::to_string(space.available >> 30) + " GB available"};
    return Fail(err);
  }

  // Marker so an aborted run is detectable; removed on success.
  const fs::path marker = opts.out_dir / ".nhl-legacy-install.incomplete";
  std::ofstream(marker, std::ios::binary | std::ios::trunc).flush();

  // --- Extract game files ---
  Stage(1, "Copying the game from your disc");
  fprintf(stdout, "Extracting %zu game files (%.2f GB) to %s ...\n",
          files.size(), total_bytes / (1024.0 * 1024.0 * 1024.0),
          game_dir.string().c_str());
  ProgressRenderer progress;
  const bool extracted = source->ExtractAll(
      game_dir,
      [&](uint64_t done, uint64_t total, std::string_view current) {
        progress.Update(done, total, current);
      },
      err);
  progress.Finish();
  if (!extracted) return Fail(err);

  // --- Lay down the prebuilt port binaries ---
  Stage(2, "Installing RinkSide");
  fprintf(stdout, "Installing the port binaries ...\n");
  for (const auto& de : fs::directory_iterator(opts.payload_dir, ec)) {
    if (!de.is_regular_file() || IsPayloadMetadata(de.path())) continue;
    fs::copy_file(de.path(), opts.out_dir / de.path().filename(),
                  fs::copy_options::overwrite_existing, ec);
    if (ec) {
      err = {ErrorCode::kExtractFailed,
             "copying " + de.path().filename().string() + ": " +
                 ec.message()};
      return Fail(err);
    }
  }

  const fs::path exe = opts.out_dir / manifest.port_exe;
  if (!fs::is_regular_file(exe, ec)) {
    err = {ErrorCode::kBadPayload,
           manifest.port_exe + " missing from the payload"};
    return Fail(err);
  }

  // --- Unpack the .big archives into their loose file structure ---
  // The port runs from the .big directly; this loose tree (game/_compiled) is the
  // overlay the engine reads FIRST, so modders can browse/replace assets. Needs
  // the QuickBMS-based extractor bundled in the payload under extractor/; if it
  // isn't present (older payloads) we skip cleanly. Non-fatal either way — the
  // game still runs from the archives if unpacking fails.
  {
    const fs::path extractor_dir = opts.payload_dir / "extractor";
    const fs::path big_cli = extractor_dir / "extract_big_cli.exe";
    const fs::path quickbms = extractor_dir / "quickbms.exe";
    const fs::path bms = extractor_dir / "fightnight.bms";
    if (fs::is_regular_file(big_cli, ec) && fs::is_regular_file(quickbms, ec) &&
        fs::is_regular_file(bms, ec)) {
      const fs::path compiled = game_dir / "_compiled";
      Stage(3, "Unpacking the game's archives (a few minutes)");
      fprintf(stdout,
              "Unpacking .big archives into their file structure "
              "(this enables loose-file modding) ...\n");
      // Progress: the extractor names each archive as it starts ("[extract-big]
      // [k/n] extracting <name>.big"); archives are weighted by size, and the one
      // in progress by how much the unpacked tree has grown since it started.
      std::map<std::string, uint64_t> big_sizes;
      uint64_t big_bytes = 0;
      for (auto it = fs::recursive_directory_iterator(game_dir, ec);
           !ec && it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_regular_file(ec) && it->path().extension() == ".big") {
          big_sizes[it->path().filename().string()] = it->file_size(ec);
          big_bytes += it->file_size(ec);
        }
      }
      ProgressRenderer unpack_progress;
      uint64_t done_bytes = 0, current_size = 0, tree_at_start = 0;
      std::string current;
      const int rc = RunProcessWait(
          {
              big_cli.wstring(),
              L"--quickbms", quickbms.wstring(),
              L"--script", bms.wstring(),
              L"--source", game_dir.wstring(),
              L"--target", compiled.wstring(),
          },
          [&](const std::string& line) {
            fprintf(stdout, "%s\n", line.c_str());
            const auto at = line.find(" extracting ");
            if (at == std::string::npos) return;
            done_bytes += current_size;
            current = line.substr(at + 12);
            const auto size = big_sizes.find(current);
            current_size = size != big_sizes.end() ? size->second : 0;
            tree_at_start = DirSize(compiled);
          },
          [&] {
            if (!big_bytes) return;
            const uint64_t tree = DirSize(compiled);
            const uint64_t grown = tree - std::min(tree, tree_at_start);
            // Archives unpack to several times their size (they're compressed):
            // expect the ratio the finished ones had (2x before any finished).
            const double ratio = done_bytes ? std::max(1.0, double(tree_at_start) / double(done_bytes))
                                            : 2.0;
            const uint64_t partial = std::min(uint64_t(double(grown) / ratio), current_size * 97 / 100);
            unpack_progress.Update(std::min(done_bytes + partial, big_bytes), big_bytes,
                                   current.empty() ? "archives" : current);
          });
      if (big_bytes) unpack_progress.Update(big_bytes, big_bytes, "archives");
      unpack_progress.Finish();
      if (rc != 0) {
        fprintf(stdout,
                "  (note: .big unpacking returned %d; the game still runs from the "
                "archives, but the loose modding tree under game\\_compiled was not "
                "produced)\n",
                rc);
      }
    }
  }

  fs::remove(marker, ec);

  fprintf(stdout,
          "\nDone! Your NHL Legacy port is ready:\n"
          "  %s\n"
          "Launch it directly - no arguments needed.\n",
          exe.string().c_str());
  return 0;
}

}  // namespace packager
