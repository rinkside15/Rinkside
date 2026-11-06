// nhl-legacy-builder - typed errors with end-user-facing descriptions.
//
// Describe() puts the whole human message on its first line: the launcher shows the
// line after "ERROR: " as the reason the install failed (tools/launcher/main.cpp).

#pragma once

#include <string>

namespace packager {

enum class ErrorCode {
  kNone = 0,
  kInputMissing,      // input path does not exist / not readable
  kNotXdvdfs,         // no XDVDFS magic at any known base offset
  kTruncated,         // image readable but damaged/short
  kNoDefaultXex,      // no default.xex in the source
  kHashMismatch,      // default.xex does not match the supported build
  kBadPayload,        // payload/manifest.toml missing or unreadable
  kDiskFull,          // not enough space at the destination
  kOutDirUnwritable,  // cannot create/write the destination
  kExtractFailed,     // IO error mid-copy; install left incomplete
  // What the player picked instead of an NHL Legacy Xbox 360 dump (input_check.cpp).
  kFolderNoGame,        // a folder with neither default.xex nor a disc image in it
  kFolderManyIsos,      // a folder with several disc images: which one?
  kInstalledPort,       // the RinkSide install itself (nhllegacy.exe), not the disc
  kArchive,             // .zip / .7z / .rar: not extracted yet
  kPartialDownload,     // .crdownload / .part / ...: the download hasn't finished
  kPs3Dump,             // a PlayStation 3 disc image or folder
  kPlayStationDump,     // a PlayStation 1/2 disc image
  kNintendoDump,        // a Wii / GameCube disc image
  kOriginalXboxDump,    // an original Xbox game (default.xbe)
  kGodPackage,          // Xbox 360 Games on Demand / STFS package (CON/LIVE/PIRS)
  kOtherImageFormat,    // a disc image format other than a plain .iso (cso, chd, nrg, ...)
  kPlainDvdImage,       // a regular ISO 9660 / UDF image, not an Xbox 360 game disc
  kWrongGame,           // an Xbox 360 game, but not NHL Legacy
  kWrongVersion,        // NHL Legacy, but another version (title update applied, ...)
};

struct Error {
  ErrorCode code = ErrorCode::kNone;
  std::string detail;  // extra context appended to the human message

  explicit operator bool() const { return code != ErrorCode::kNone; }
};

// One-paragraph human message for an error, including remediation hints.
std::string Describe(const Error& err);

}  // namespace packager
