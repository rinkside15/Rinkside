// Included by shared/frontend/branding_assets.cpp with the private asset helpers in scope.

// Keep room permissions, validation and network callbacks in the original screens.
// Only ask the overlay for text on submit. No credentials in trace messages.
Bytes WithLobbyForm(const Bytes &original, bool create) {
  AptFile file(original);
  if (create) Require(file, {"onCreateRoom","ref_txtRoomName","ref_txtPassword","onSetLogo"}, "create room");
  else Require(file, {"showPasswordKeyboard","onJoinRoomSelected","updateRoomListRow"}, "room list");
  const size_t at = file.Aligned();
  Script a(file, at);
  auto query = [&](const char* key) { a.S(key).Op({0x26}); CoopAllowed(a); };
  auto stop = [&] {
    const auto done = a.Label();
    a.Reg(2).Mem("rsFormTimer").Op({K::kUndefined,K::kEquals});
    a.Branch(K::kIf,done);
    a.Reg(2).Mem("rsFormTimer").Int(1).CallFn("clearInterval").Op({K::kPop});
    a.Reg(2).S("rsFormTimer").Op({K::kUndefined,K::kSetMember});
    a.Reg(2).S("rsFormOwner").Op({K::kUndefined,K::kSetMember});
    a.S("RSgrid:dismiss").Op({0x26});
    a.Bind(done);
  };
  auto start = [&](int owner) {
    stop();
    a.Reg(2).S("rsFormOwner").Reg(owner).Op({K::kSetMember});
    a.S(create ? "RSgrid:create" : "RSgrid:password").Op({0x26});
    a.Reg(2).S("rsFormTimer").Int(75);
    const auto tick = a.Begin({},4);
    const auto cancel = a.Label(), send = a.Label(), done = a.Label();
    a.Reg(2).Mem("rsFormOwner").Set(3);
    query("RSgrid:?cancel");
    a.Branch(K::kIf,cancel);
    query("RSgrid:?submit");
    a.Branch(K::kIf,send);
    a.Branch(K::kJump,done);
    a.Bind(cancel);
    stop();
    if (create) a.Int(0).Reg(2).Mem("gSM").S("goBackScreen").Op({K::kCallMethodPop});
    else a.Int(0).Reg(3).S("abortJoinRoom").Op({K::kCallMethodPop});
    a.Branch(K::kJump,done);
    a.Bind(send);
    if (create) {
      query("RSgrid:?name");
      a.Int(1).Reg(3).Mem("ref_txtRoomName").S("setText").Op({K::kCallMethodPop});
      query("RSgrid:?secret");
      a.Int(1).Reg(3).Mem("ref_txtPassword").S("setText").Op({K::kCallMethodPop});
      a.Int(0).Int(1).Reg(3).S("onSetLogo").Op({K::kCallMethodPop});
      a.Int(0).Reg(3).S("onCreateRoom").Op({K::kCallMethodPop});
    } else {
      query("RSgrid:?secret");
      a.Int(1).Reg(3).S("attemptJoinSelectedRoomWithPassword").Op({K::kCallMethodPop});
    }
    stop();
    a.Bind(done);
    a.End(tick);
    a.Int(2).CallFn("setInterval").Op({K::kSetMember});
  };
  RunOnce(a, create, 4, [&] {
    const auto done = a.Label();
    if (create) {
      query("RSgrid:?full");
      a.Op({K::kNot});
      a.Branch(K::kIf,done);
      a.Reg(3).S("custom_PostOnExitScreen");
      const auto exit = a.Begin({},3);
      stop();
      a.End(exit);
      a.Op({K::kSetMember});
      start(3);
    } else {
      a.Var("online").Mem("screens").Mem("rooms").Mem("RoomListScreen").Mem("prototype").Set(3);
      a.Reg(3).Op({K::kNot});
      a.Branch(K::kIf,done);
      a.Reg(3).Mem("rsKeyboard").Op({K::kUndefined,K::kEquals,K::kNot});
      a.Branch(K::kIf,done);
      auto wrap = [&](const char* method,const char* saved) {
        a.Reg(3).S(saved).Reg(3).Mem(method).Op({K::kSetMember});
        a.Reg(3).S(method);
      };
      wrap("showPasswordKeyboard","rsKeyboard");
      const auto password = a.Begin({},3);
      const auto stock = a.Label();
      query("RSgrid:?full");
      a.Op({K::kNot});
      a.Branch(K::kIf,stock);
      start(1);
      a.Op({K::kUndefined,K::kReturn});
      a.Bind(stock);
      a.Int(0).Reg(1).S("rsKeyboard").Op({K::kCallMethodPop});
      a.End(password);
      a.Op({K::kSetMember});

      wrap("updateRoomListRow","rsRow");
      const auto row = a.Begin({"mcRow","index"},6);
      a.Reg(4).Reg(3).Int(2).Reg(1).S("rsRow").Op({K::kCallMethodPop});
      a.Reg(4).Int(1).Reg(1).Mem("mRoomList").S("GetRoomByIndex").Op({K::kCallMethod}).Set(5);
      a.S("RSgrid:row ").Reg(4).Op({K::kAdd}).S(" ").Op({K::kAdd}).Reg(5).Mem("IsLocked").Op({K::kAdd});
      a.S(" ").Op({K::kAdd}).Reg(5).Mem("Name").Op({K::kAdd,0x26});
      a.End(row);
      a.Op({K::kSetMember});

      wrap("onJoinRoomSelected","rsJoin");
      const auto join = a.Begin({},4);
      const auto normal = a.Label();
      query("RSgrid:?mouse");
      a.Op({K::kNot});
      a.Branch(K::kIf,normal);
      query("RSgrid:?index");
      a.Op({K::kToNumber}).Set(3);
      a.Reg(3).Int(1).Reg(1).Mem("mcRoomList").S("setSelectedIndex").Op({K::kCallMethodPop});
      a.Reg(3).Int(1).Reg(1).S("refreshRoomDataList").Op({K::kCallMethodPop});
      a.Bind(normal);
      a.Int(0).Reg(1).S("rsJoin").Op({K::kCallMethodPop});
      a.End(join);
      a.Op({K::kSetMember});
    }
    a.Bind(done);
  });
  return FinishScript(file,at,a);
}

// Publish only metadata for distinct games in the room subscription.
Bytes WithSessionGrid(const Bytes &original) {
  AptFile file(original);
  Require(file, {"custom_LocalEventHandler","m_arrUsers","GetLobbyGame","onJoinSelected",
                 "getSelectedUser","custom_PostOnExitScreen","m_iSelectedUser"}, "lobby room");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, true, 4, [&] {
    // r3 is the room timeline. Its timer dies on exit, also on repeat visits.
    auto stop = [&] {
      const auto skip = a.Label();
      a.Reg(2).Mem("rsRoomsTimer").Op({K::kUndefined,K::kEquals});
      a.Branch(K::kIf,skip);
      a.Reg(2).Mem("rsRoomsTimer").Int(1).CallFn("clearInterval").Op({K::kPop});
      a.Reg(2).S("rsRoomsTimer").Op({K::kUndefined,K::kSetMember});
      a.Bind(skip);
    };
    stop();
    a.S("RSgrid:open").Op({0x26});
    a.Reg(2).S("rsRooms").Reg(3).Op({K::kSetMember});
    a.Reg(3).S("custom_PostOnExitScreen");
    const auto exit = a.Begin({},3);
    stop();
    a.Reg(2).S("rsRooms").Op({K::kUndefined,K::kSetMember});
    a.S("RSgrid:close").Op({0x26});
    a.End(exit);
    a.Op({K::kSetMember});

    a.Reg(2).S("rsRoomsTimer").Int(500);
    const auto tick = a.Begin({},9);
    const auto loop = a.Label(), next = a.Label(), done = a.Label();
    const auto skipPoll = a.Label();
    a.S("RSgrid:?poll").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,skipPoll);
    a.S("RSgrid:begin").Op({0x26});
    a.Reg(2).Mem("rsRooms").Mem("m_arrUsers").Set(3);
    a.Int(0).S("Object").Op({K::kNewObject}).Set(4);
    a.Int(0).Set(5);
    a.Bind(loop);
    a.Reg(5).Reg(3).Mem("length").Op({K::kLess,K::kNot});
    a.Branch(K::kIf,done);
    a.Reg(3).Reg(5).Op({K::kGetMember}).Mem("gameid").Set(6);
    a.Reg(6).Int(0).Op({K::kGreater,K::kNot});
    a.Branch(K::kIf,next);
    a.Reg(4).Reg(6).Op({K::kGetMember});
    a.Branch(K::kIf,next);
    a.Reg(4).Reg(6).Op({K::kTrue,K::kSetMember});
    a.Reg(6).Int(1).Int(0).Var("osdk").Mem("api").Mem("Adaptor").S("GetLobbyRoom").Op({K::kCallMethod});
    a.S("GetLobbyGame").Op({K::kCallMethod}).Int(0).Op({K::kGetMember}).Set(7);
    a.Reg(7).Op({K::kNot});
    a.Branch(K::kIf,next);
    a.Reg(7).Mem("bPrivate");
    a.Branch(K::kIf,next);
    a.Reg(7).Mem("RSLIVE").S("1").Op({K::kEquals});
    a.Branch(K::kIf,next);
    a.S("RSgrid:game ").Reg(6).Op({K::kAdd});
    for (const char* field : {"band","iNumPlayers","iMaxPlayers"})
      a.S(" ").Op({K::kAdd}).Reg(7).Mem(field).Op({K::kAdd});
    a.Op({0x26});
    a.Bind(next);
    a.Reg(5).Op({K::kIncrement}).Set(5);
    a.Branch(K::kJump,loop);
    a.Bind(done);
    a.S("RSgrid:end").Op({0x26});
    a.Bind(skipPoll);
    a.End(tick);
    a.Int(2).CallFn("setInterval").Op({K::kSetMember});

    // The room installs a custom input callback ahead of the member list.
    // X, B and chat keep their native handlers. No member-menu key presses.
    a.Reg(3).S("custom_LocalEventHandler");
    const auto key = a.Begin({"keyCode","controllerID"},9);
    const auto stock = a.Label(), handled = a.Label(), join = a.Label(), scan = a.Label(), advance = a.Label();
    a.Reg(2).Mem("rsRooms").Set(5);
    a.Reg(5).Mem("m_bTransitioning");
    a.Branch(K::kIf,handled);
    for (const char* name : {"LEFT","RIGHT","UP","DOWN","ADVANCE","L2"}) {
      const auto other = a.Label();
      a.Reg(3).Reg(2).Mem("INPUTCODE").Mem(name).Op({K::kEquals,K::kNot});
      a.Branch(K::kIf,other);
      a.S(std::string("RSgrid:?")+name).Op({0x26});
      CoopAllowed(a);
      a.Branch(K::kIf,std::string_view(name) == "ADVANCE" ? join : handled);
      a.Branch(K::kJump,stock);
      a.Bind(other);
    }
    a.Bind(stock);
    a.Op({K::kFalse,K::kReturn});
    a.Bind(join);
    a.Reg(5).Mem("m_arrUsers").Set(6);
    a.Int(0).Set(7);
    a.Bind(scan);
    a.Reg(7).Reg(6).Mem("length").Op({K::kLess,K::kNot});
    a.Branch(K::kIf,handled);
    a.Reg(6).Reg(7).Op({K::kGetMember}).Set(8);
    a.S("RSgrid:?id ").Reg(8).Mem("gameid").Op({K::kAdd,0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,advance);
    a.Reg(5).S("m_iSelectedUser").Reg(7).Op({K::kSetMember});
    a.Reg(5).S("rsJoin").S("gameid").Reg(8).Mem("gameid").S("name").Reg(8).Mem("name");
    a.Int(2).Op({K::kInitObject,K::kSetMember});
    a.Reg(8).Mem("name").Int(1).Reg(5).CallPop("onJoinSelected");
    a.Branch(K::kJump,handled);
    a.Bind(advance);
    a.Reg(7).Op({K::kIncrement}).Set(7);
    a.Branch(K::kJump,scan);
    a.Bind(handled);
    a.Op({K::kTrue,K::kReturn});
    a.End(key);
    a.Op({K::kSetMember});

    // Roster downloads are asynchronous. Keep the same game if the member
    // list changes order while the confirmation or download is open.
    a.Reg(3).S("getSelectedUser");
    const auto user = a.Begin({},4);
    const auto normal = a.Label();
    a.Reg(2).Mem("rsRooms").Set(3);
    a.Reg(3).Mem("m_bJoinSessionInProgress").Op({K::kNot});
    a.Branch(K::kIf,normal);
    a.Reg(3).Mem("rsJoin").Op({K::kNot});
    a.Branch(K::kIf,normal);
    a.Reg(3).Mem("rsJoin").Op({K::kReturn});
    a.Bind(normal);
    a.Reg(3).Mem("m_arrUsers").Reg(3).Mem("m_iSelectedUser").Op({K::kGetMember,K::kReturn});
    a.End(user);
    a.Op({K::kSetMember});
  });
  return FinishScript(file,at,a);
}

// Point directly at the clicked row before the game's normal handler runs.
// Both controls own their validation, confirm sound and navigation state.
Bytes WithPointerRows(const Bytes& original, bool popup) {
  AptFile file(original);
  const char* control = popup ? "rcButtons" : "rcSettings";
  Require(file, {"localEventHandler",control}, "row selection");
  const size_t at = file.Aligned();
  Script a(file,at);
  RunOnce(a,popup,4,[&] {
    const auto done = a.Label();
    if (!popup)
      a.Var("online").Mem("screens").Mem("matchmaking").Mem("CreateSessionScreen").Mem("prototype").Set(3);
    a.Reg(3).Mem("rsRowEvent").Op({K::kUndefined,K::kEquals,K::kNot});
    a.Branch(K::kIf,done);
    a.Reg(3).S("rsRowEvent").Reg(3).Mem("localEventHandler").Op({K::kSetMember});
    if (popup) a.Reg(2).S("rsPopupOwner").Reg(3).Op({K::kSetMember});
    a.Reg(3).S("localEventHandler");
    const auto fn = a.Begin({"keyCode","controllerId"},6);
    const auto stock = a.Label();
    if (popup) a.Reg(2).Mem("rsPopupOwner").Set(5);
    else a.Reg(1).Set(5);
    a.S(popup ? "RSgrid:?dialog" : "RSgrid:?setting").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,stock);
    a.S("RSgrid:?index").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kToNumber}).Int(1).Reg(5).Mem(control).CallPop("setSelectedIndex");
    a.Bind(stock);
    a.Reg(4).Reg(3).Int(2).Reg(5).S("rsRowEvent").Op({K::kCallMethod,K::kReturn});
    a.End(fn);
    a.Op({K::kSetMember});
    a.Bind(done);
  });
  return FinishScript(file,at,a);
}

// Interpose before the main menu is handed to the data manager. Preserve
// the installed menu pack and delegate every non-Y key to its own handler.
Bytes WithDirectLobby(const Bytes &original) {
  AptFile file(original);
  Require(file, {"objMainMenu", "handleEvent", "gMenuLoadedCb", "gLoadRoomListCb",
                 "gLoginMenuAction", "selectedFilterId"}, "main menu");
  auto &data = file.data();
  // Replace the final gMenuLoadedCb(objMainMenu) with a handoff to the
  // appended action. Borrow the diagnostic string as a temporary key,
  // preserving the original handler's trace for navigation diagnostics.
  constexpr auto pending = "mainMenuItems::handleEvent()";
  const Bytes trace{0xA3,0x01,0xEB,0x26,0xB9,0x02};
  const Bytes end{0xAE,0x2C,0x5A,0x71,0xA3,0x03,0xDF,0x5D,0x00};
  // The last one: a script patched by appending a changed copy of itself (the PWHL update's main menu holds five,
  // its header pointing at the last) runs the last copy; the stock one has one.
  auto it = std::find_end(data.begin(),data.end(),end.begin(),end.end());
  if (it == data.end() ||
      !file.Has(pending) || std::search(data.begin(),data.end(),trace.begin(),trace.end()) == data.end())
    throw std::runtime_error("unknown main menu handoff");
  const Bytes save{0x71,0xA3,0x01,0xEB,0xAE,0x2C,0x4F,0x00};
  std::copy(save.begin(),save.end(),it);
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 4, [&] {
    a.Reg(2).Mem(pending).Set(3);
    a.Reg(2).S(pending).Op({K::kUndefined,K::kSetMember});
    a.Reg(3).S("rsOriginalEvent").Reg(3).Mem("handleEvent").Op({K::kSetMember});
    a.Reg(3).S("handleEvent");
    const auto fn = a.Begin({"keyCode"},12);
    const auto other = a.Label();
    a.Reg(3).Reg(2).Mem("INPUTCODE").Mem("OPTION_TOP").Op({K::kEquals,K::kNot});
    a.Branch(K::kIf,other);
    // Direct entry has no menu item to supply the controller ID.
    a.Int(0).Reg(2).Mem("gSLM").S("GetLeadControllerID").Op({K::kCallMethod}).Set(4);
    const auto lobby = a.Label();
    a.S("RSgrid:?tile").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kNot});
    a.Branch(K::kIf,lobby);
    a.S("RSgrid:?index").Op({0x26});
    CoopAllowed(a);
    a.Op({K::kToNumber}).Set(5);
    a.Reg(2).Mem("EA_ZONE").Mem("gMainMenu").Mem("mMenuDataManagerInstance").Set(6);
    // The manager counts hidden entries and header clips. The rail only
    // counts visible options, so map that ordinal before activating.
    const auto skip = a.Label(), loop = a.Label(), next = a.Label(), found = a.Label();
    a.Int(0).Reg(6).S("GetNumMenuItemsInCurrentMenu").Op({K::kCallMethod}).Set(7);
    a.Int(0).Set(8);
    a.Int(0).Set(9);
    a.Reg(2).Mem("EA_ZONE").Mem("gMainMenu").Mem("mCurrentMenuHolder").Set(10);
    a.Bind(loop);
    a.Reg(8).Reg(7).Op({K::kLess,K::kNot});
    a.Branch(K::kIf,skip);
    a.Reg(10).S("mcMenuItem").Reg(8).Op({K::kAdd,K::kGetMember}).Set(11);
    a.Int(0).Reg(11).S("IsVisible").Op({K::kCallMethod,K::kNot});
    a.Branch(K::kIf,next);
    a.Int(0).Reg(11).S("IsHeader").Op({K::kCallMethod});
    a.Branch(K::kIf,next);
    a.Reg(9).Reg(5).Op({K::kEquals});
    a.Branch(K::kIf,found);
    a.Reg(9).Op({K::kIncrement}).Set(9);
    a.Bind(next);
    a.Reg(8).Op({K::kIncrement}).Set(8);
    a.Branch(K::kJump,loop);
    a.Bind(found);
    a.Reg(8).Int(1).Reg(6).CallPop("SetCurrentMenuItemByIndex");
    a.Int(0).Reg(2).Mem("EA_ZONE").Mem("gMainMenu").CallPop("UpdateHighighlight");
    // A direction or hover the overlay mapped (menu_kbm::TakeSelectRequest) only moves the
    // selection: one move in place of stepping through the items between.
    a.S("RSgrid:?select").Op({0x26});
    CoopAllowed(a);
    a.Branch(K::kIf,skip);
    a.Reg(4).Int(1).Reg(6).CallPop("ActivateCurrentMenuItem");
    a.Bind(skip);
    a.Op({K::kUndefined,K::kReturn});
    a.Bind(lobby);
    // Release focus and play the normal single screen-link selection cue.
    for (const char* method : {"OnPreActivateMenuWithScreenLink", "OnActivateMenuWithScreenLink"})
      a.Reg(4).Int(1).Reg(2).Mem("EA_ZONE").Mem("gMainMenu").CallPop(method);
    // Same login gate and arguments as OSDK_LOBBY in mainmenuitems.
    a.S("selectedFilterId").S("default").Int(1).Op({K::kInitObject});
    a.Reg(2).Mem("gLoadRoomListCb").Reg(4);
    a.Int(3).Reg(2).CallPop("gLoginMenuAction").Op({K::kUndefined,K::kReturn});
    a.Bind(other);
    a.Reg(3).Int(1).Reg(1).S("rsOriginalEvent").Op({K::kCallMethod,K::kReturn});
    a.End(fn);
    a.Op({K::kSetMember});
    a.Reg(3).Int(1).Reg(2).CallPop("gMenuLoadedCb");
  });
  return FinishScript(file,at,a);
}
