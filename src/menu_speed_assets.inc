// Menu waits the front end times itself, shortened in the menu movies.
// Included in branding_assets.cpp's anonymous namespace (Parse, Unpack, Pack, Repack).
//
// Apt runs about 30 frames a second here: setInterval callbacks and onEnterFrame advance once
// per Apt frame, so these frame counts are wall time.
//   fe/ion/main.big: BACKGROUND_ANIMATION_PARAMS.speedMove 30 -> 10. The background's pan on
//     every mode change (main menu to an online screen and back, Play, ...) ran speed / 2 =
//     15 Apt frames (~0.5 s) before the next screen could load; now 5 (~0.17 s).
//   fe/ion/game/screens/blank.big: gDelayMgr.exec(updateDynamicRatings, 15) -> 1. Going back
//     to the main menu waited 16 Apt frames (~0.53 s) between the rivalry and the dynamic
//     ratings tuner checks before the main menu began loading; both checks still run, in order.

struct ScriptEdit {
  Bytes from, to;  // same length; `from` must occur exactly once in the movie's actions
};

Bytes WithScriptEdits(const Bytes &original, const std::vector<ScriptEdit> &edits) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(), [](const Entry &e) { return e.name == "0"; });
  if (apt == entries.end()) throw std::runtime_error("movie actions missing");
  auto actions = Unpack(apt->bytes);
  for (const auto &e : edits) {
    const auto at = std::search(actions.begin(), actions.end(), e.from.begin(), e.from.end());
    if (e.to.size() != e.from.size() || at == actions.end() ||
        std::search(at + 1, actions.end(), e.from.begin(), e.from.end()) != actions.end())
      throw std::runtime_error("script not the expected version");
    std::copy(e.to.begin(), e.to.end(), at);
  }
  apt->bytes = Pack(actions);
  return Repack(original, entries);
}

void PrepareMenuSpeedAssets(const std::filesystem::path &root, const std::filesystem::path &cache) {
  // Dev: NHL_MENU_SPEED=0 serves the stock movies.
  const char *off = std::getenv("NHL_MENU_SPEED");
  if (off && std::string_view(off) == "0") return;
  struct Patch {
    const char *rel;
    std::vector<ScriptEdit> edits;
  };
  // Constant-pool indices are part of each pattern, so another version of a movie fails the
  // search and is served stock.
  const Patch patches[] = {
      // ... easeMove: "in", speedMove: 30 (PushByte 0x1E), 8 members, InitObject, SetMember
      {"fe/ion/main.big",
       {{{0xA2, 0x0F, 0xA2, 0x0E, 0xA2, 0x10, 0xA2, 0x0E, 0xA2, 0x11, 0xB5, 0x1E, 0xB5, 0x08, 0x43, 0x4F},
         {0xA2, 0x0F, 0xA2, 0x0E, 0xA2, 0x10, 0xA2, 0x0E, 0xA2, 0x11, 0xB5, 0x0A, 0xB5, 0x08, 0x43, 0x4F}}}},
      // tunerSetCheckComplete: PushByte 15, 2 args, _global.gDelayMgr.exec(...)
      {"fe/ion/game/screens/blank.big",
       {{{0xB5, 0x0F, 0xB5, 0x02, 0xB9, 0x02, 0xAF, 0x60, 0xB2, 0x61},
         {0xB5, 0x01, 0xB5, 0x02, 0xB9, 0x02, 0xAF, 0x60, 0xB2, 0x61}}}},
  };
  for (const auto &p : patches) {
    try {
      Write(cache / p.rel, WithScriptEdits(Source(root, p.rel), p.edits));
      REXLOG_INFO("[menu-speed] {} patched", p.rel);
    } catch (const std::exception &e) {
      REXLOG_WARN("[menu-speed] {} left stock: {}", p.rel, e.what());
    }
  }
}
