// Co-op Play a Friend: two friends on one side of an Online Versus game against the CPU
// (documentation/online/client-online.md, "Co-op Play a Friend"). Included by
// shared/frontend/branding_assets.cpp after online/client/spectating/spectate_ui_assets.inc, whose AptFile and Script it uses.
//
// Versus team select puts each user in a group (Home or Away) and the host's arbitrator refuses a
// move into a group that IsGroupFull(): GetUserCount() >= the session class's GetMaxUsersPerGroup(),
// which NHLVersusSession answers 1, and starts only with GetMinUsersPerGroup() (1) in every group.
// The screen has no key that moves a user between groups. Two blocks, both gated by the native
// ION_GameSetup.IsSelectPlayNowOnBoot(), which in an Online Versus game reached through a friend invite
// answers "co-op allowed" (nhl::online::CoopVersus, online/client/lobby/three_on_three.cpp), so ranked and
// lobby Versus, HUT (its own session class) and Team Play are as before:
// - customlibrary.big: NHLVersusSession's room is 2 a side and an empty side may start (the CPU plays it), and
//   Starting Lineups' Advance readies only this console's users (else the friend is left out of the lineup);
// - framework.big: on a game-setup screen that is Versus team select, LEFT asks the arbitrator to put
//   the local user in the Away group (GROUP_LEFT, the left panel) and RIGHT in the Home group; the legend shows
//   "Change Sides" (left stick left/right).
// The game itself plays such a match as it is: both humans in one team's lineup, the other team all
// CPU, every copy alike (rig: scripts/e2e/coop_friend_versus.ps1).

constexpr const char *kCoopMarker = "rsCoopPatched";

// _global.ION_GameSetup.IsSelectPlayNowOnBoot() (r2 = _global in a function, see Script::kFlags).
void CoopAllowed(Script &a) { a.Int(0).Reg(2).Mem("ION_GameSetup").S("IsSelectPlayNowOnBoot").Op({K::kCallMethod}); }

//   var P = game.screens.online.gamesetup.versus.NHLVersusSession.prototype;
//   if (P && P.rsCoopMax0 == undefined) {
//     P.rsCoopMax0 = P.GetMaxUsersPerGroup;
//     P.GetMaxUsersPerGroup = function () { return coopAllowed() ? 2 : this.rsCoopMax0(); };
//     P.rsCoopMin0 = P.GetMinUsersPerGroup;
//     P.GetMinUsersPerGroup = function () { return coopAllowed() ? 0 : this.rsCoopMin0(); };
//   }
//   // Starting Lineups' Advance readies every user of the presser's group (made for local guests): in
//   // co-op that is the friend too, and the match then starts before the friend's lineup record is
//   // committed, so the friend gets no player (rig: host pressed first). Co-op readies only this console's.
//   var G = game.screens.online.gamesetup.versus.NHLVersusGroup.prototype;
//   if (G && G.rsCoopReady0 == undefined) {
//     G.rsCoopReady0 = G.RequestReadyAllPlayers_Async;
//     G.RequestReadyAllPlayers_Async = function () {
//       if (!coopAllowed()) return this.rsCoopReady0();
//       for (var i = 0, n = this.GetUserCount(); i < n; i++) {
//         var u = this.GetUserAtIndex(i);
//         if (u.IsLocal()) u.RequestReady_Async();
//       }
//     };
//   }
Bytes WithCoopVersusRoom(const Bytes &original) {
  AptFile file(original);
  // The classes and methods replaced must be there; names only called (IsLocal...) are added as needed.
  Require(file, {"NHLVersusSession", "GetMaxUsersPerGroup", "GetMinUsersPerGroup", "ION_GameSetup", "NHLVersusGroup",
                 "RequestReadyAllPlayers_Async"},
          "custom library");
  if (file.Has(kCoopMarker)) throw std::runtime_error("custom library is patched already");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 4, [&] {
    const unsigned done = a.Label();
    a.Var("game").Mem("screens").Mem("online").Mem("gamesetup").Mem("versus").Mem("NHLVersusSession");
    a.Mem("prototype").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("rsCoopMax0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    a.S(kCoopMarker).Op({K::kPop});
    struct Room {
      const char *name, *kept;
      int coop;
    };
    for (const Room &r : {Room{"GetMaxUsersPerGroup", "rsCoopMax0", 2}, Room{"GetMinUsersPerGroup", "rsCoopMin0", 0}}) {
      const char *name = r.name, *kept = r.kept;
      const int coop = r.coop;
      a.Reg(3).S(kept).Reg(3).Mem(name).Op({K::kSetMember});
      a.Reg(3).S(name);
      const size_t f = a.Begin({}, 3);
      const unsigned stock = a.Label();
      CoopAllowed(a);
      a.Op({K::kNot});
      a.Branch(K::kIf, stock);
      a.Int(coop).Op({K::kReturn});
      a.Bind(stock);
      a.Int(0).Reg(1).S(kept).Op({K::kCallMethod, K::kReturn});
      a.End(f);
      a.Op({K::kSetMember});
    }
    a.Var("game").Mem("screens").Mem("online").Mem("gamesetup").Mem("versus").Mem("NHLVersusGroup");
    a.Mem("prototype").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("rsCoopReady0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).S("rsCoopReady0").Reg(3).Mem("RequestReadyAllPlayers_Async").Op({K::kSetMember});
    a.Reg(3).S("RequestReadyAllPlayers_Async");
    {
      const size_t f = a.Begin({}, 6);  // r3 i, r4 n, r5 user
      const unsigned coop = a.Label(), loop = a.Label(), next = a.Label(), out = a.Label();
      CoopAllowed(a);
      a.Branch(K::kIf, coop);
      a.Int(0).Reg(1).S("rsCoopReady0").Op({K::kCallMethod, K::kReturn});
      a.Bind(coop);
      a.Int(0).Set(3);
      a.Int(0).Reg(1).S("GetUserCount").Op({K::kCallMethod}).Set(4);
      a.Bind(loop);
      a.Reg(3).Reg(4).Op({K::kLess, K::kNot});
      a.Branch(K::kIf, out);
      a.Reg(3).Int(1).Reg(1).S("GetUserAtIndex").Op({K::kCallMethod}).Set(5);
      a.Int(0).Reg(5).S("IsLocal").Op({K::kCallMethod, K::kNot});
      a.Branch(K::kIf, next);
      a.Int(0).Reg(5).CallPop("RequestReady_Async");
      a.Bind(next);
      a.Reg(3).Op({K::kIncrement}).Set(3);
      a.Branch(K::kJump, loop);
      a.Bind(out);
      a.End(f);
    }
    a.Op({K::kSetMember});
    a.Bind(done);
  });
  return FinishScript(file, at, a);
}

//   var P = online.core.gamesetup.GameSetupBaseScreen.prototype;
//   if (P && P.rsCoopKey0 == undefined) {
//     P.rsCoopKey0 = P.localEventHandlerBase;   // the screens bind it when they are made
//     P.localEventHandlerBase = function (keyCode, controllerId) {
//       if ((keyCode == 37 || keyCode == 39) &&
//           this instanceof game.screens.online.gamesetup.versus.NHLTeamSelectScreen &&
//           coopAllowed() && this.mSession.IsAcceptingChanges() && !this.mSession.IsRanked()) {
//         var u = this.mSession.GetLocalUser();
//         if (u.GetControllerId() == controllerId && !u.IsReady()) {
//           var g = keyCode == 37 ? online.core.gamesetup.versus.VersusSession.GROUP_LEFT
//                                 : online.core.gamesetup.versus.VersusSession.GROUP_RIGHT;
//           if (u.GetGroup().GetIndexInSession() != g) u.RequestGroup_Async(g);
//           return;
//         }
//       }
//       this.rsCoopKey0(keyCode, controllerId);
//     };
//   }
Bytes WithCoopVersusSwitch(const Bytes &original) {
  AptFile file(original);
  Require(file, {"GameSetupBaseScreen", "localEventHandlerBase", "GetLocalUser", "GetControllerId",
                 "IsReady", "GetGroup", "GetIndexInSession", "RequestGroup_Async", "IsAcceptingChanges", "IsRanked",
                 "VersusSession", "GROUP_LEFT", "GROUP_RIGHT"},
          "game setup framework");
  if (file.Has(kCoopMarker)) throw std::runtime_error("game setup framework is patched already");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 4, [&] {
    const unsigned done = a.Label();
    a.Var("online").Mem("core").Mem("gamesetup").Mem("GameSetupBaseScreen").Mem("prototype").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("rsCoopKey0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    a.S(kCoopMarker).Op({K::kPop});
    a.Reg(3).S("rsCoopKey0").Reg(3).Mem("localEventHandlerBase").Op({K::kSetMember});
    a.Reg(3).S("localEventHandlerBase");
    {
      // r3 keyCode, r4 controllerId, r5 the local user, r6 the group asked for
      const size_t f = a.Begin({"keyCode", "controllerId"}, 7);
      const unsigned stock = a.Label(), side = a.Label(), right = a.Label(), ask = a.Label(), out = a.Label();
      a.Reg(3).Int(37).Op({K::kEquals});
      a.Branch(K::kIf, side);
      a.Reg(3).Int(39).Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, stock);
      a.Bind(side);
      a.Reg(1).Var("game").Mem("screens").Mem("online").Mem("gamesetup").Mem("versus").Mem("NHLTeamSelectScreen");
      a.Op({0x54, K::kNot});  // InstanceOf (false when the class is not loaded)
      a.Branch(K::kIf, stock);
      CoopAllowed(a);
      a.Op({K::kNot});
      a.Branch(K::kIf, stock);
      a.Int(0).Reg(1).Mem("mSession").S("IsAcceptingChanges").Op({K::kCallMethod, K::kNot});
      a.Branch(K::kIf, stock);
      // never in a ranked game (a friend invite marks the next game joined within minutes too)
      a.Int(0).Reg(1).Mem("mSession").S("IsRanked").Op({K::kCallMethod});
      a.Branch(K::kIf, stock);
      a.Int(0).Reg(1).Mem("mSession").S("GetLocalUser").Op({K::kCallMethod}).Set(5);
      a.Int(0).Reg(5).S("GetControllerId").Op({K::kCallMethod}).Reg(4).Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, stock);
      a.Int(0).Reg(5).S("IsReady").Op({K::kCallMethod});
      a.Branch(K::kIf, stock);
      a.Var("online").Mem("core").Mem("gamesetup").Mem("versus").Mem("VersusSession").Mem("GROUP_RIGHT").Set(6);
      a.Reg(3).Int(37).Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, right);
      a.Var("online").Mem("core").Mem("gamesetup").Mem("versus").Mem("VersusSession").Mem("GROUP_LEFT").Set(6);
      a.Bind(right);
      a.Int(0).Int(0).Reg(5).S("GetGroup").Op({K::kCallMethod}).S("GetIndexInSession").Op({K::kCallMethod});
      a.Reg(6).Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, ask);
      a.Branch(K::kJump, out);
      a.Bind(ask);
      a.Reg(6).Int(1).Reg(5).CallPop("RequestGroup_Async");
      a.Bind(out);
      a.Op({K::kUndefined, K::kReturn});
      a.Bind(stock);
      a.Reg(4).Reg(3).Int(2).Reg(1).CallPop("rsCoopKey0");
      a.End(f);
    }
    a.Op({K::kSetMember});

    // The legend: team select hands the help manager
    // cafe.utility.Delegate.Create(this, this.getCurrentHelpItemsNormal) at each state change.
    //   var D = cafe.utility.Delegate;
    //   if (D && D.rsCoopCreate0 == undefined) {
    //     D.rsCoopCreate0 = D.Create;
    //     D.rsCoopHelp = function () {   // this: the team select screen
    //       var items = this.getCurrentHelpItemsNormal();
    //       if (coopAllowed() && !this.mSession.IsRanked() &&
    //           this.mCurrentState == game.screens.online.gamesetup.versus.NHLTeamSelectScreen.STATE_TEAM_SELECT)
    //         items.push(ion.manager.HelpItem.CreateHelpItem("LAS_LR", "Change Sides", "Change Sides"));
    //       return items;
    //     };
    //     D.Create = function (o, f) {
    //       if (f != undefined && o instanceof game.screens.online.gamesetup.versus.NHLTeamSelectScreen &&
    //           f == o.getCurrentHelpItemsNormal) return this.rsCoopCreate0(o, this.rsCoopHelp);
    //       return this.rsCoopCreate0(o, f);
    //     };
    //   }
    const auto team_select = [&] {
      a.Var("game").Mem("screens").Mem("online").Mem("gamesetup").Mem("versus").Mem("NHLTeamSelectScreen");
    };
    a.Var("cafe").Mem("utility").Mem("Delegate").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("rsCoopCreate0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).S("rsCoopCreate0").Reg(3).Mem("Create").Op({K::kSetMember});
    a.Reg(3).S("rsCoopHelp");
    {
      const size_t f = a.Begin({}, 4);  // r3 items
      const unsigned out = a.Label();
      a.Int(0).Reg(1).S("getCurrentHelpItemsNormal").Op({K::kCallMethod}).Set(3);
      CoopAllowed(a);
      a.Op({K::kNot});
      a.Branch(K::kIf, out);
      a.Int(0).Reg(1).Mem("mSession").S("IsRanked").Op({K::kCallMethod});
      a.Branch(K::kIf, out);
      a.Reg(1).Mem("mCurrentState");
      team_select();
      a.Mem("STATE_TEAM_SELECT").Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, out);
      a.S("Change Sides").S("Change Sides").S("LAS_LR").Int(3).Var("ion").Mem("manager").Mem("HelpItem");
      a.S("CreateHelpItem").Op({K::kCallMethod});
      a.Int(1).Reg(3).CallPop("push");
      a.Bind(out);
      a.Reg(3).Op({K::kReturn});
      a.End(f);
    }
    a.Op({K::kSetMember});
    a.Reg(3).S("Create");
    {
      const size_t f = a.Begin({"o", "f"}, 5);  // r3 o, r4 f
      const unsigned stock = a.Label();
      a.Reg(4).Op({K::kUndefined, K::kEquals});
      a.Branch(K::kIf, stock);
      a.Reg(3);
      team_select();
      a.Op({0x54, K::kNot});  // InstanceOf
      a.Branch(K::kIf, stock);
      a.Reg(4).Reg(3).Mem("getCurrentHelpItemsNormal").Op({K::kEquals, K::kNot});
      a.Branch(K::kIf, stock);
      a.Reg(1).Mem("rsCoopHelp").Reg(3).Int(2).Reg(1).S("rsCoopCreate0").Op({K::kCallMethod, K::kReturn});
      a.Bind(stock);
      a.Reg(4).Reg(3).Int(2).Reg(1).S("rsCoopCreate0").Op({K::kCallMethod, K::kReturn});
      a.End(f);
    }
    a.Op({K::kSetMember});
    a.Bind(done);
  });
  return FinishScript(file, at, a);
}

// A format change reaches all copies as the game's Skaters attribute.
// Use the local user's own asynchronous requests, never edit roster entries.
// Poll separately from the ready countdown (it can stop while users wait).
Bytes WithLiveFormat(const Bytes &original) {
  AptFile file(original);
  Require(file, {"NHLSideSelectScreen", "_AnimateInComplete", "_OnExitScreen", "GetLocalUser",
                 "RequestGroup_Async", "RequestUnready_Async"}, "side select");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 4, [&] {
    const unsigned done = a.Label();
    a.Var("game").Mem("screens").Mem("online").Mem("gamesetup").Mem("otp").Mem("NHLSideSelectScreen");
    a.Mem("prototype").Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("rsStart0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    // A pointer pick enters the same group/position checks as pad movement.
    for (bool entering : {true,false}) {
      const char* method = entering ? "GetNextFreePositionIdx" : "_RowNavigation";
      const char* saved = entering ? "rsFreePosition" : "rsNavigateRow";
      a.Reg(3).S(saved).Reg(3).Mem(method).Op({K::kSetMember});
      a.Reg(3).S(method);
      const auto handler = a.Begin({"stepOrGroup","group"},7);
      const auto stock = a.Label(), ignore = a.Label();
      a.S(entering ? "RSgrid:?enter" : "RSgrid:?position").Op({0x26});
      CoopAllowed(a);
      a.Op({K::kNot});
      a.Branch(K::kIf,stock);
      a.S("RSgrid:?index").Op({0x26});
      CoopAllowed(a);
      a.Op({K::kToNumber}).Set(5);
      a.Reg(5).Int(1).Reg(entering ? 3 : 4).Int(1).Reg(1).Mem("mSession").S("GetGroupAtIndex").Op({K::kCallMethod});
      a.S("IsPositionAvailable").Op({K::kCallMethod,K::kNot});
      a.Branch(K::kIf,ignore);
      if (entering) a.Reg(5).Op({K::kReturn});
      else {
        a.Reg(5).Int(0).Reg(1).Mem("mRowControlClips").Reg(4).Op({K::kGetMember});
        a.S("getSelectedIndex").Op({K::kCallMethod,0x0B}).Set(3); // target minus current
      }
      a.Bind(stock);
      if (!entering) a.Reg(4);
      a.Reg(3).Int(entering ? 1 : 2).Reg(1).S(saved).Op({K::kCallMethod,K::kReturn});
      a.Bind(ignore);
      if (entering) a.Int(-1).Op({K::kReturn});
      a.End(handler);
      a.Op({K::kSetMember});
    }
    for (bool start : {true, false}) {
      const char *method = start ? "_AnimateInComplete" : "_OnExitScreen";
      const char *saved = start ? "rsStart0" : "rsExit0";
      a.Reg(3).S(saved).Reg(3).Mem(method).Op({K::kSetMember});
      a.Reg(3).S(method);
      const auto f = a.Begin({}, 4);
      const unsigned clean = a.Label();
      a.Reg(2).Mem("rsFormatTimer").Op({K::kUndefined, K::kEquals});
      a.Branch(K::kIf, clean);
      a.Reg(2).Mem("rsFormatTimer").Int(1).CallFn("clearInterval").Op({K::kPop});
      a.Bind(clean);
      a.Reg(2).S("rsFormatTimer").Op({K::kUndefined, K::kSetMember});
      a.Reg(2).S("rsBoard").Op({K::kUndefined, K::kSetMember});
      if (start) {
        a.Reg(2).S("rsBoard").Reg(1).Op({K::kSetMember});
        a.Reg(1).S("rsThree");
        CoopAllowed(a); // In OTP the native answers whether this session is 3v3.
        a.Op({K::kSetMember});
        const auto normal = a.Label();
        a.Reg(1).Mem("rsThree").Op({K::kNot});
        a.Branch(K::kIf, normal);
        a.Reg(1).Mem("mSession").Mem("mMaxUsersPerGroup").Int(4).Op({K::kGreater, K::kNot});
        a.Branch(K::kIf, normal);
        a.Reg(1).Mem("mSession").S("mMaxUsersPerGroup").Int(4).Op({K::kSetMember});
        a.Bind(normal);
        a.Reg(2).S("rsFormatTimer").Int(250);
        const auto tick = a.Begin({}, 7);
        const unsigned out = a.Label(), check = a.Label(), shrink = a.Label(), reset = a.Label(), move = a.Label();
        a.Reg(2).Mem("rsBoard").Set(3);
        a.Reg(3).Mem("mSession").Set(4);
        a.Reg(4).Op({K::kNot});
        a.Branch(K::kIf, out);
        CoopAllowed(a);
        a.Set(5);
        a.Reg(3).Mem("rsThree").Reg(5).Op({K::kEquals});
        a.Branch(K::kIf, check);
        a.Reg(3).S("rsThree").Reg(5).Op({K::kSetMember});
        a.Reg(3).S("rsReset").Reg(5).Op({K::kSetMember});
        a.Reg(5);
        a.Branch(K::kIf, shrink);
        a.Reg(4).S("mMaxUsersPerGroup").Int(6).Op({K::kSetMember});
        a.Branch(K::kJump, reset);
        a.Bind(shrink);
        a.Reg(4).S("mMaxUsersPerGroup").Int(4).Op({K::kSetMember});
        a.Bind(reset);
        a.Int(0).Reg(3).CallPop("_RefreshAllGroupUserLists");
        a.Bind(check);
        a.Reg(3).Mem("rsReset").Op({K::kNot});
        a.Branch(K::kIf, out);
        a.Int(0).Reg(4).S("GetLocalUser").Op({K::kCallMethod}).Set(6);
        a.Reg(6).Op({K::kNot});
        a.Branch(K::kIf, out);
        a.Int(0).Reg(6).S("IsReady").Op({K::kCallMethod, K::kNot});
        a.Branch(K::kIf, move);
        // Clear the committed position before ungrouping. The screen's
        // attribute callbacks then unready the player and request GROUP_NONE.
        a.Reg(3).S("rsReset").Op({K::kFalse, K::kSetMember});
        a.Int(0).Reg(6).CallPop("RequestClearPosition_Async");
        a.Branch(K::kJump, out);
        a.Bind(move);
        a.Reg(3).S("rsReset").Op({K::kFalse, K::kSetMember});
        a.Int(0).Reg(6).S("GetGroup").Op({K::kCallMethod, K::kNot});
        a.Branch(K::kIf, out);
        a.Var("online").Mem("core").Mem("gamesetup").Mem("Session").Mem("GROUP_NONE");
        a.Int(1).Reg(6).CallPop("RequestGroup_Async");
        a.Bind(out);
        a.End(tick);
        a.Int(2).CallFn("setInterval").Op({K::kSetMember});
      }
      a.Int(0).Reg(1).S(saved).Op({K::kCallMethod, K::kReturn});
      a.End(f);
      a.Op({K::kSetMember});
    }
    a.Bind(done);
  });
  return FinishScript(file, at, a);
}

void PrepareCoopVersusAssets(const std::filesystem::path &root, const std::filesystem::path &cache) {
  struct Patch {
    const char *rel;
    Bytes (*apply)(const Bytes &);
  };
  static const Patch kPatches[] = {
      {"fe/ion/game/custom/customlibrary.big", WithCoopVersusRoom},
      {"fe/ion/online/core/gamesetup/framework.big", WithCoopVersusSwitch},
  };
  const char *board = "fe/ion/game/screens/online/gamesetup/otp/nhlsideselectscreen.big";
  try {
    Write(cache / board, WithLiveFormat(Source(root, board)));
    nhl::online::EnableFormatBoard();
  } catch (const std::exception &e) {
    REXLOG_WARN("[format] live switch unavailable: {}", e.what());
  }
  // Both or neither: a side switch the arbitrator refuses, or room nobody can move into, helps nobody.
  std::vector<std::pair<std::filesystem::path, Bytes>> out;
  try {
    for (const auto &p : kPatches) out.emplace_back(cache / p.rel, p.apply(Source(root, p.rel)));
    for (const auto &[path, bytes] : out) Write(path, bytes);
  } catch (const std::exception &e) {
    for (const auto &p : kPatches) {
      std::error_code ec;
      std::filesystem::remove(cache / p.rel, ec);
    }
    REXLOG_WARN("[coop-versus] Play a Friend stays one a side: {}", e.what());
    return;
  }
  REXLOG_INFO("[coop-versus] Play a Friend co-op ready (Versus team select: LEFT / RIGHT changes sides)");
}
