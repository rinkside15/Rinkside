// Included by shared/frontend/branding_assets.cpp with the private asset helpers in scope.

// _UpdateUserDisplay in 1:8 form, with each team panel's name styled. Registers:
// 1 this, 2 _global, 3 side, 4 name / guest index, 5 group then name field,
// 6 guest total then server attributes, 7 user count. Both sides (versus has
// two) are always drawn. String record numbers are checked by
// WithRankedPlayerNames; 0xCE / 0x4E / 0x11A are renamed RS_displayName /
// RS_nameColor / textColor.
void UserDisplayV8(PushAsm &a, size_t size) {
  constexpr uint8_t kGetMember = 0x4E, kSetMember = 0x4F, kCallMethod = 0x52, kPop = 0x17,
                    kNot = 0x12, kLess = 0x48, kInc = 0x50, kAdd = 0x47, kDup = 0x4C,
                    kGetVar = 0x1C, kSub = 0x0B, kIf = 0x9D, kJump = 0x99;
  const unsigned loop = a.Label(), end = a.Label(), users = a.Label(), guests = a.Label(),
                 counted = a.Label(), style = a.Label(), label = a.Label(), next = a.Label();
  a.BindAt(end, size);
  a.Push({Int(0)});
  a.Store(3);
  a.Bind(loop);  // while (side < 2)
  a.Push({Reg(3), Int(2)});
  a({kLess, kNot});
  a.Branch(kIf, end);
  a.Push({Reg(3), Int(1), Reg(1), Str(0x44)});  // group = this.mSession.GetGroupAtIndex(side)
  a({kGetMember});
  a.Push({Str(0xBC)});
  a({kCallMethod});
  a.Store(5);
  a.Push({Int(0), Reg(5), Str(0xFF)});  // users = group.GetUserCount()
  a({kCallMethod});
  a.Store(7);
  a.Push({Int(0), Reg(7)});
  a({kLess});
  a.Branch(kIf, users);
  // Empty side: this._SetGuestVisibility(side, false); name = ltxt("OSDK_WAIT_FOR_OPP")
  a.Push({Bool(false), Reg(3), Int(2), Reg(1), Str(0x222)});
  a({kCallMethod, kPop});
  a.Push({Str(0x220), Int(1), Reg(2), Str(0xA3)});
  a({kCallMethod});
  a.Store(4);
  a.Branch(kJump, style);
  // Users: total their guests; _SetGuestText(side, total); _SetGuestVisibility(side, true);
  // name = group.GetUserAtIndex(0).GetName()
  a.Bind(users);
  a.Push({Int(0), Int(0)});
  a.Store(4);
  a.Store(6);
  a.Bind(guests);
  a.Push({Reg(4), Reg(7)});
  a({kLess, kNot});
  a.Branch(kIf, counted);
  a.Push({Reg(6), Int(0), Reg(4), Int(1), Reg(5), Str(0x19D)});
  a({kCallMethod});
  a.Push({Str(0x223)});
  a({kCallMethod, kAdd});
  a.Store(6);
  a.Push({Reg(4)});
  a({kInc});
  a.Store(4);
  a.Branch(kJump, guests);
  a.Bind(counted);
  a.Push({Reg(6), Reg(3), Int(2), Reg(1), Str(0x224)});
  a({kCallMethod, kPop});
  a.Push({Bool(true), Reg(3), Int(2), Reg(1), Str(0x222)});
  a({kCallMethod, kPop});
  a.Push({Int(0), Int(0), Int(1), Reg(5), Str(0x19D)});
  a({kCallMethod});
  a.Push({Str(0xC0)});
  a({kCallMethod});
  a.Store(4);
  // attributes = osdk.api.Adaptor.GetPreGame().GetServerPlayerAttributes(name)
  a.Bind(style);
  a.Push({Reg(4), Int(1), Int(0), Str(0x31)});
  a({kGetVar});
  a.Push({Str(0x32)});
  a({kGetMember});
  a.Push({Str(0x33)});
  a({kGetMember});
  a.Push({Str(0x34)});
  a({kCallMethod});
  a.Push({Str(0xC1)});
  a({kCallMethod});
  a.Store(6);
  a.Push({Reg(1), Str(0x91)});  // field = this.mTeamPanels[side].txtUserName
  a({kGetMember});
  a.Push({Reg(3)});
  a({kGetMember});
  a.Push({Str(0x236)});
  a({kGetMember});
  a.Store(5);
  // field.text = attributes.RS_displayName || name
  a.Push({Reg(5), Str(0xA1), Reg(6), Str(0xCE)});
  a({kGetMember, kDup});
  a.Branch(kIf, label);
  a({kPop});
  a.Push({Reg(4)});
  a.Bind(label);
  a({kSetMember});
  // if (attributes.RS_nameColor) field.textColor = attributes.RS_nameColor - 0
  a.Push({Reg(6), Str(0x4E)});
  a({kGetMember, kNot});
  a.Branch(kIf, next);
  a.Push({Reg(5), Str(0x11A), Reg(6), Str(0x4E)});
  a({kGetMember});
  a.Push({Int(0)});
  a({kSub, kSetMember});
  a.Bind(next);
  a.Push({Reg(3)});
  a({kInc});
  a.Store(3);
  a.Branch(kJump, loop);
}

// panel[side].txtUserName: the server's label (name and Elo or placement) and the
// rank / role text color published by the Blaze server (RankedPlayerDisplay).
Bytes WithRankedPlayerNames(const Bytes &original) {
  auto entries = Parse(original);
  auto apt = std::find_if(entries.begin(), entries.end(),
                          [](const Entry &e) { return e.name == "0"; });
  auto constants = std::find_if(entries.begin(), entries.end(),
                               [](const Entry &e) { return e.name == "1"; });
  if (apt == entries.end() || constants == entries.end())
    throw std::runtime_error("team-select scripts missing");
  auto actions = Unpack(apt->bytes), pool = Unpack(constants->bytes);
  if (actions.size() < 16 || std::memcmp(actions.data(), "Apt Data:1:8", 12) != 0)
    throw std::runtime_error("unexpected team-select APT version");
  for (const auto &[index, name] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0x31, "osdk"}, {0x32, "api"}, {0x33, "Adaptor"}, {0x34, "GetPreGame"}, {0x44, "mSession"},
           {0x91, "mTeamPanels"}, {0xA1, "text"}, {0xA3, "ltxt"}, {0xBC, "GetGroupAtIndex"},
           {0xC0, "GetName"}, {0xC1, "GetServerPlayerAttributes"}, {0xFF, "GetUserCount"},
           {0x19D, "GetUserAtIndex"}, {0x220, "OSDK_WAIT_FOR_OPP"},
           {0x222, "_SetGuestVisibility"}, {0x223, "GetGuestCount"},
           {0x224, "_SetGuestText"}, {0x236, "txtUserName"},
           // Trace-only text, renamed to the tag keys.
           {0xCE, "Right side team: "}, {0x4E, ", hut game mode"},
           {0x11A, "menu is not active"}}) {
    const size_t record = 32 + index * 8;
    const size_t offset = Word(pool, record + 4), length = std::strlen(name);
    if (Word(pool, record) != 1 || offset >= pool.size() ||
        length >= pool.size() - offset ||
        !std::equal(name, name + length + 1, pool.begin() + offset))
      throw std::runtime_error("unexpected team-select dictionary");
  }
  const Bytes update_start = {0x96, 0, 0, 0, 0, 0, 0, 3, 0, 1, 0xD8, 0xEC, 0x4E,
                              0x96, 0, 0, 0, 0, 0, 1, 0, 1, 0xD8, 0xF8, 0x52, 0x87};
  constexpr size_t update_size = 0x21C;
  const auto update = std::search(actions.begin(), actions.end(), update_start.begin(),
                                  update_start.end());
  const size_t user_display = update - actions.begin();
  if (update == actions.end() || user_display % 4 != 0 ||
      std::search(update + 1, actions.end(), update_start.begin(), update_start.end()) !=
          actions.end() ||
      Word(actions, user_display - 12) != update_size ||
      Word(actions, user_display - 20) != 0x00090129)
    throw std::runtime_error("team-select user display not found");
  constexpr unsigned update_first = 5468, update_count = 81;
  const unsigned count = Word(pool, 24);
  if (count != 7870 || 32 + size_t(count) * 8 > pool.size())
    throw std::runtime_error("unexpected team-select literal table");
  // Where every record is consumed (the position of its word in a Push array).
  std::vector<size_t> refs(count, actions.size());
  for (size_t p = 0; p + 12 < actions.size(); ++p) {
    if (actions[p] != 0x96 && actions[p] != 0x88) continue;
    const size_t header = (p + 4) & ~size_t(3);
    const unsigned n = Word(actions, header), array = Word(actions, header + 4);
    if (!n || n > count || array % 4 || array > actions.size() ||
        size_t(n) * 4 > actions.size() - array) continue;
    const unsigned first = Word(actions, array);
    if (first > count - n) continue;
    bool sequential = true;
    for (unsigned i = 0; i < n; ++i)
      if (Word(actions, array + i * 4) != first + i) { sequential = false; break; }
    if (!sequential) continue;
    for (unsigned i = 0; i < n; ++i) {
      const size_t at = array + i * 4;
      if (refs[first + i] != actions.size() && refs[first + i] != at)
        throw std::runtime_error("ambiguous team-select literal reference");
      refs[first + i] = at;
    }
  }
  if (std::find(refs.begin(), refs.end(), actions.size()) != refs.end())
    throw std::runtime_error("incomplete team-select literal references");
  // The routine's 81 literals sit in one array block after the code.
  const size_t arrays = refs[update_first];
  for (unsigned i = 0; i < update_count; ++i)
    if (refs[update_first + i] != arrays + 4 * i)
      throw std::runtime_error("unexpected team-select literal arrays");
  PushAsm a(user_display);
  UserDisplayV8(a, update_size);
  const auto &literals = a.literals();
  if (literals.size() > update_count)
    throw std::runtime_error("team-select user display uses too many literals");
  const unsigned removed = update_count - unsigned(literals.size());
  Bytes code = a.Finish(update_size);
  // Later Pushes take the records after ours; their numbers drop by `removed`.
  for (unsigned i = update_first + update_count; i < count; ++i)
    Store(actions, refs[i], i - removed);
  a.Link(code, actions, update_first, arrays);
  if (code.size() > actions.size() - user_display) // a _mods copy may cut the function short
    throw std::runtime_error("team-select user display runs past the script");
  std::copy(code.begin(), code.end(), actions.begin() + user_display);
  Bytes records;
  for (const auto &[kind, value] : literals) {
    records.resize(records.size() + 8);
    Store(records, records.size() - 8, kind);
    Store(records, records.size() - 4, value);
  }
  const auto at = pool.begin() + 32 + update_first * 8;
  pool.erase(at, at + update_count * 8);
  pool.insert(pool.begin() + 32 + update_first * 8, records.begin(), records.end());
  Store(pool, 24, count - removed);
  for (unsigned i = 0; i < count - removed; ++i) {
    const size_t record = 32 + i * 8;
    if (Word(pool, record) == 1) {
      const unsigned offset = Word(pool, record + 4);
      if (offset < 32 + count * 8)
        throw std::runtime_error("unexpected team-select string offset");
      Store(pool, record + 4, offset - removed * 8);
    }
  }
  for (const auto &[index, key] : std::initializer_list<std::pair<unsigned, const char *>>{
           {0xCE, "RS_displayName"}, {0x4E, "RS_nameColor"}, {0x11A, "textColor"}}) {
    Store(pool, 32 + index * 8 + 4, uint32_t(pool.size()));
    pool.insert(pool.end(), key, key + std::strlen(key) + 1);
  }
  apt->bytes = Pack(actions);
  constants->bytes = Pack(pool);
  return Repack(original, entries);
}
