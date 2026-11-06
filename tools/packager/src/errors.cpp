#include "errors.h"

namespace packager {

std::string Describe(const Error& err) {
  std::string msg;
  switch (err.code) {
    case ErrorCode::kNone:
      return "";
    case ErrorCode::kInputMissing:
      msg =
          "That file or folder doesn't exist (or can't be read). Check the "
          "path - the ISO may have been moved, renamed or still be on a "
          "drive that isn't plugged in.";
      break;
    case ErrorCode::kNotXdvdfs:
      msg =
          "This file is not an Xbox 360 disc image (no Xbox 360 game "
          "partition found). Pick the raw .iso dump of your NHL Legacy "
          "Xbox 360 disc.";
      break;
    case ErrorCode::kFolderNoGame:
      msg =
          "You picked a folder, but there is no NHL Legacy ISO or game in "
          "it. Pick the .iso file itself (or a folder that has the game's "
          "default.xex in it).";
      break;
    case ErrorCode::kFolderManyIsos:
      msg =
          "That folder has more than one game or disc image in it - pick "
          "the NHL Legacy .iso file (or game folder) itself.";
      break;
    case ErrorCode::kInstalledPort:
      msg =
          "That's a RinkSide / NHL Legacy PC install, not your game disc. "
          "Pick the .iso dump of your Xbox 360 disc instead.";
      break;
    case ErrorCode::kArchive:
      msg =
          "That's a compressed archive (.zip/.7z/.rar), not the ISO itself. "
          "Extract it first (right-click > Extract All, or 7-Zip), then pick "
          "the .iso that comes out.";
      break;
    case ErrorCode::kPartialDownload:
      msg =
          "That file is an unfinished download. Let the download complete, "
          "then pick the finished .iso.";
      break;
    case ErrorCode::kPs3Dump:
      msg =
          "This is a PlayStation 3 dump. RinkSide only works with the Xbox "
          "360 version of NHL Legacy - you need an Xbox 360 disc dump.";
      break;
    case ErrorCode::kPlayStationDump:
      msg =
          "This is a PlayStation disc image, not Xbox 360. RinkSide needs a "
          "dump of the Xbox 360 NHL Legacy disc.";
      break;
    case ErrorCode::kNintendoDump:
      msg =
          "This is a Wii / GameCube disc image, not Xbox 360. RinkSide "
          "needs a dump of the Xbox 360 NHL Legacy disc.";
      break;
    case ErrorCode::kOriginalXboxDump:
      msg =
          "This is an original Xbox game (default.xbe), not Xbox 360. "
          "RinkSide needs a dump of the Xbox 360 NHL Legacy disc.";
      break;
    case ErrorCode::kGodPackage:
      msg =
          "This is an Xbox 360 Games on Demand / console package (the kind "
          "copied off a console hard drive), not a disc ISO. Convert it to "
          "an .iso first (e.g. with a GOD-to-ISO tool), or use a disc dump.";
      break;
    case ErrorCode::kOtherImageFormat:
      msg =
          "This disc image is in a compressed or non-ISO format. Convert it "
          "to a plain .iso first, then pick that.";
      break;
    case ErrorCode::kPlainDvdImage:
      msg =
          "This is a regular DVD/PC disc image, not an Xbox 360 game disc. "
          "Pick the dump of your Xbox 360 NHL Legacy disc.";
      break;
    case ErrorCode::kWrongGame:
      msg =
          "This is an Xbox 360 game, but not NHL Legacy. Pick the NHL "
          "Legacy Edition disc dump.";
      break;
    case ErrorCode::kWrongVersion:
      msg =
          "This is NHL Legacy, but not the version RinkSide supports - most "
          "likely a title update was applied, or it is a modified or "
          "different-region dump. Use an untouched dump of the disc.";
      break;
    case ErrorCode::kTruncated:
      msg =
          "The disc image appears incomplete or damaged. Re-dump the disc "
          "and try again.";
      break;
    case ErrorCode::kNoDefaultXex:
      msg =
          "No default.xex was found at the root of this image - it does not "
          "look like an Xbox 360 game disc for NHL Legacy.";
      break;
    case ErrorCode::kHashMismatch:
      msg =
          "The game executable (default.xex) does not match the supported "
          "vanilla NHL Legacy build. Common causes: a different "
          "region/version of the game, a modified dump, or a disc with a "
          "title update applied. This port only supports the vanilla "
          "image it was recompiled from.";
      break;
    case ErrorCode::kBadPayload:
      msg =
          "The builder's payload directory is missing or damaged "
          "(payload/manifest.toml not readable). Re-extract the release "
          "zip and run the builder from inside that folder.";
      break;
    case ErrorCode::kDiskFull:
      msg = "Not enough free disk space at the install destination.";
      break;
    case ErrorCode::kOutDirUnwritable:
      msg =
          "Cannot write to the install destination (permission denied or "
          "the folder is in use).";
      break;
    case ErrorCode::kExtractFailed:
      msg =
          "Copying game files failed partway through. The install is "
          "incomplete - re-run the builder to retry.";
      break;
  }
  if (!err.detail.empty()) {
    msg += "\n  (";
    msg += err.detail;
    msg += ")";
  }
  return msg;
}

}  // namespace packager
