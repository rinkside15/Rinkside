// The login's "Welcome back" screen (online/screens/login/welcomebackscreen.big), the first
// screen after signing in online. Included by shared/frontend/branding_assets.cpp after
// online/client/spectating/spectate_ui_assets.inc, whose AptFile and Script it uses.
//
// Stock, the screen shows the server's welcome text (UtilComponent's
// SDB_*_WELCOME_BACK_BODY strings) in a tall grey box, the account e-mail under it, and two
// buttons: Continue and "update e-mail / password". RinkSide has no EA account, so the server
// leaves that button's label and the e-mail label blank: an invisible button under Continue
// that opened the change-e-mail screen. The block below restyles the screen:
// - Continue is the only button;
// - the RinkSide mark (fe/ion/artassets/rinkside/mark.big, WriteMarkMovie) fills the left of
//   the text box; the text, in white, sits right of it, centred
//   vertically;
// - under the box, in place of the e-mail line, three rows: a glowing ice-blue keyword, then
//   white text (kWelcomeRows): DISCORD with the link from the text's last sentence
//   "Join us on Discord: <link>" (the box leaves that sentence out; a text without it has no
//   Discord row), REPORT ISSUE (the launcher's bug report) and SPREAD THE WORD (how to
//   support the project). The rows are text fields made with createTextField: keywords in
//   kHudFont, the text in the box's own format.
// The game's text fields have no HTML text (no movie uses htmlText), so a field is one colour
// and one glow: each highlighted word is a field of its own.
// A GlowFilter on the mark's clip (or a clip around it) drew nothing, so the mark has none.

constexpr const char *kWelcomeMarker = "rsWelcomePatched";
constexpr const char *kWelcomeDiscord = " Join us on Discord: ";  // UtilComponent.WelcomeText
constexpr int kWelcomeMarkScale = 69;     // % of the 256 x 256 mark movie: 177 px
constexpr int kWelcomeMarkSize = 177;     // the stock box (9 lines) is 234 px high
constexpr int kWelcomeMarkLeft = 22;      // mark's left edge in the box
constexpr int kWelcomeTextShift = 236;    // the text's move right (mark + gaps)
constexpr int kWelcomeLineGap = 22;       // box bottom to the first row
constexpr int kWelcomeRowStep = 38;       // row to row
constexpr int kWelcomeKeyWidth = 186;     // keyword column
constexpr int kWelcomeValueWidth = 690;
constexpr int kWelcomeKeySize = 18;
constexpr int kWelcomeKeyDy = 3;          // keyword baseline nudge against the text
// Rows after the Discord one: keyword, text.
constexpr std::pair<const char *, const char *> kWelcomeRows[] = {
    {"REPORT ISSUE", "Found a bug? Report it with Report Issue in the RinkSide launcher."},
    {"SPREAD THE WORD", "Want to support RinkSide? Just tell your friends about the project."},
};
constexpr int kWelcomeAccent = 0x4CC3FF;  // ice blue of the RinkSide mark
constexpr int kWelcomeText = 0xFFFFFF;

// online.screens.login.WelcomeBackScreen (the class object).
void WelcomeClass(Script &a) { a.Var("online").Mem("screens").Mem("login").Mem("WelcomeBackScreen"); }
// The server's welcome text split at the Discord sentence (r1 = this): [body, link] or [body].
void WelcomeParts(Script &a) {
  a.S(kWelcomeDiscord).Int(1);
  a.Reg(1).Mem("mWelcomeBackStringId").Int(1).Reg(1).Mem("mStringLocalizer").S("GetString").Op({K::kCallMethod});
  a.S("split").Op({K::kCallMethod});
}

//   var C = online.screens.login.WelcomeBackScreen, P = C.prototype;
//   if (C && P.rsWelcomeDesc0 == undefined) {
//     P._InitializeButtons = function () {           // Continue only
//       var s = this.mStringLocalizer.GetString("SDB_CONTINUE");
//       this.mcButtonList.AddButton(0, s, cafe.utility.Delegate.Create(this, this._OnContinue), s);
//       this.mcButtonList.HighlightFirstButton(false);
//       this.mcButtonList.SetWrapping(true);
//       this.mcButtonList._y = C.BUTTON_ANCHOR_POSITION - this.mcButtonList._height;
//     };
//     P.rsWelcomeDesc0 = P._InitializeDescription;
//     P._InitializeDescription = function () {
//       this.rsWelcomeDesc0();                         // box sized, text set
//       var d = this.mcDescriptionText, t = d.txtContent;
//       var m = d.createEmptyMovieClip("rsMark", 1000);
//       m._x = t._x + kWelcomeMarkLeft;
//       m._y = (d.mOverallHeight - kWelcomeMarkSize) / 2;
//       m._xscale = kWelcomeMarkScale; m._yscale = kWelcomeMarkScale;
//       m.loadMovie("artAssets/rinkside/mark.swf");
//       t._x = t._x + kWelcomeTextShift; t._width = t._width - kWelcomeTextShift;
//       t.textColor = kWelcomeText; t._alpha = 100;
//       d.SetText(parts()[0]);                         // wrapped again in the narrower field
//       t._y = t._y + Math.max(0, (t._height - t.textHeight) / 2);
//     };
//     P._InitializeTextFields = function () {          // the rows, not the e-mail
//       var p = parts(), d = this.mcDescriptionText;
//       this.txtEmailAddressLabel.text = ""; this.txtEmailAddress.text = "";
//       var r = this.createEmptyMovieClip("rsRows", 16000);
//       r._x = this.txtEmailAddressLabel._x;
//       r._y = d._y + d.mOverallHeight + kWelcomeLineGap - (p.length < 2 ? kWelcomeRowStep : 0);
//       var kf = new TextFormat(kHudFont, kWelcomeKeySize);
//       var vf = d.txtContent.getTextFormat();
//       if (vf == undefined) vf = new TextFormat(kHudFont, kWelcomeKeySize);
//       if (p.length >= 2) row(0, "DISCORD", p[1]);
//       row(1, kWelcomeRows[0]...); row(2, kWelcomeRows[1]...);
//     };
//   row(i, key, text):
//       r.createTextField("k" + i, 2 * i + 1, 0, i * kWelcomeRowStep + kWelcomeKeyDy, kWelcomeKeyWidth, 30);
//       r["k" + i].text = key; r["k" + i].setTextFormat(kf); textColor = kWelcomeAccent;
//       r["k" + i].filters = [new flash.filters.GlowFilter(kWelcomeAccent, 1, 10, 10, 2, 2)];
//       r.createTextField("v" + i, 2 * i + 2, kWelcomeKeyWidth, i * kWelcomeRowStep, kWelcomeValueWidth, 30);
//       r["v" + i].text = text; r["v" + i].setTextFormat(vf); textColor = kWelcomeText;
//   }
Bytes WithWelcomeScreen(const Bytes &original) {
  AptFile file(original);
  for (const char *name : {"WelcomeBackScreen", "_InitializeButtons", "_InitializeDescription",
                           "_InitializeTextFields", "mcDescriptionText", "mcButtonList", "AddButton",
                           "HighlightFirstButton", "SetWrapping", "BUTTON_ANCHOR_POSITION",
                           "mWelcomeBackStringId", "mStringLocalizer",
                           "GetString", "txtEmailAddressLabel", "txtEmailAddress", "_OnContinue",
                           "SDB_CONTINUE"})
    if (!file.Has(name)) throw std::runtime_error(std::string("welcome screen lacks ") + name);
  if (file.Has(kWelcomeMarker)) throw std::runtime_error("welcome screen is patched already");
  const size_t at = file.Aligned();
  Script a(file, at);
  RunOnce(a, false, 5, [&] {
    const unsigned done = a.Label();
    WelcomeClass(a);
    a.Set(3);
    a.Reg(3).Op({K::kNot});
    a.Branch(K::kIf, done);
    a.Reg(3).Mem("prototype").Set(4);
    a.Reg(4).Mem("rsWelcomeDesc0").Op({K::kUndefined, K::kEquals, K::kNot});
    a.Branch(K::kIf, done);
    a.S(kWelcomeMarker).Op({K::kPop});

    // Complete the sign-in overlay through its own callback, avoiding
    // SelectHighlightedButton and its unsolicited confirmation sound.
    a.Reg(4).S("_AnimateComplete");
    {
      const size_t f = a.Begin({}, 3);
      a.Reg(1).S("mScreenHasFinishedTransition").Op({K::kTrue,K::kSetMember});
      a.Int(0).Reg(1).CallPop("_OnContinue");
      a.End(f);
    }
    a.Op({K::kSetMember});

    a.Reg(4).S("_InitializeButtons");
    {
      const size_t f = a.Begin({}, 4);
      a.S("SDB_CONTINUE").Int(1).Reg(1).Mem("mStringLocalizer").S("GetString").Op({K::kCallMethod}).Set(3);
      a.Reg(3);
      a.Reg(1).Mem("_OnContinue").Reg(1).Int(2).Var("cafe").Mem("utility").Mem("Delegate");
      a.S("Create").Op({K::kCallMethod});
      a.Reg(3).Int(0).Int(4).Reg(1).Mem("mcButtonList").CallPop("AddButton");
      a.Op({K::kFalse}).Int(1).Reg(1).Mem("mcButtonList").CallPop("HighlightFirstButton");
      // Without wrapping, DOWN moves the highlight past the one button and A does nothing.
      a.Op({K::kTrue}).Int(1).Reg(1).Mem("mcButtonList").CallPop("SetWrapping");
      a.Reg(1).Mem("mcButtonList").S("_y");
      WelcomeClass(a);
      a.Mem("BUTTON_ANCHOR_POSITION").Reg(1).Mem("mcButtonList").Mem("_height").Op({0x0B});  // Subtract
      a.Op({K::kSetMember});
      a.End(f);
    }
    a.Op({K::kSetMember});

    a.Reg(4).S("rsWelcomeDesc0").Reg(4).Mem("_InitializeDescription").Op({K::kSetMember});
    a.Reg(4).S("_InitializeDescription");
    {
      // r3 d, r4 t, r5 m
      const size_t f = a.Begin({}, 6);
      a.Int(0).Reg(1).CallPop("rsWelcomeDesc0");
      a.Reg(1).Mem("mcDescriptionText").Set(3);
      a.Reg(3).Mem("txtContent").Set(4);
      a.Int(1000).S("rsMark").Int(2).Reg(3).S("createEmptyMovieClip").Op({K::kCallMethod}).Set(5);
      a.Reg(5).S("_x").Reg(4).Mem("_x").Int(kWelcomeMarkLeft).Op({K::kAdd, K::kSetMember});
      a.Reg(5).S("_y").Reg(3).Mem("mOverallHeight").Int(-kWelcomeMarkSize).Op({K::kAdd});
      a.Int(2).Op({0x0D, K::kSetMember});  // Divide
      a.Reg(5).S("_xscale").Int(kWelcomeMarkScale).Op({K::kSetMember});
      a.Reg(5).S("_yscale").Int(kWelcomeMarkScale).Op({K::kSetMember});
      a.S("artAssets/rinkside/mark.swf").Int(1).Reg(5).CallPop("loadMovie");
      a.Reg(4).S("_x").Reg(4).Mem("_x").Int(kWelcomeTextShift).Op({K::kAdd, K::kSetMember});
      a.Reg(4).S("_width").Reg(4).Mem("_width").Int(-kWelcomeTextShift).Op({K::kAdd, K::kSetMember});
      a.Reg(4).S("textColor").Int(kWelcomeText).Op({K::kSetMember});
      a.Reg(4).S("_alpha").Int(100).Op({K::kSetMember});
      WelcomeParts(a);
      a.Int(0).Op({K::kGetMember}).Int(1).Reg(3).CallPop("SetText");
      a.Reg(4).S("_y").Reg(4).Mem("_y");
      a.Reg(4).Mem("_height").Reg(4).Mem("textHeight").Op({0x0B}).Int(2).Op({0x0D});
      a.Int(0).Int(2).Var("Math").S("max").Op({K::kCallMethod, K::kAdd, K::kSetMember});
      a.End(f);
    }
    a.Op({K::kSetMember});

    a.Reg(4).S("_InitializeTextFields");
    {
      // r3 parts, r4 rows clip, r5 keyword format, r6 text format, r7 a field
      const size_t f = a.Begin({}, 8);
      const unsigned has_format = a.Label(), placed = a.Label(), no_discord = a.Label();
      // One row; `text` pushes its text.
      const auto row = [&](int i, const char *key, auto &&text) {
        const std::string k = "k" + std::to_string(i), v = "v" + std::to_string(i);
        a.Int(30).Int(kWelcomeKeyWidth).Int(i * kWelcomeRowStep + kWelcomeKeyDy).Int(0).Int(2 * i + 1);
        a.S(k).Int(6).Reg(4).CallPop("createTextField");
        a.Reg(4).Mem(k.c_str()).Set(7);
        a.Reg(7).S("text").S(key).Op({K::kSetMember});
        a.Reg(5).Int(1).Reg(7).CallPop("setTextFormat");
        a.Reg(7).S("textColor").Int(kWelcomeAccent).Op({K::kSetMember});
        a.Reg(7).S("filters");
        a.Int(2).Int(2).Int(10).Int(10).Int(1).Int(kWelcomeAccent).Int(6);
        a.Var("flash").Mem("filters").S("GlowFilter").Op({0x53});  // NewMethod
        a.Int(1).Op({K::kInitArray, K::kSetMember});
        a.Int(30).Int(kWelcomeValueWidth).Int(i * kWelcomeRowStep).Int(kWelcomeKeyWidth).Int(2 * i + 2);
        a.S(v).Int(6).Reg(4).CallPop("createTextField");
        a.Reg(4).Mem(v.c_str()).Set(7);
        a.Reg(7).S("text");
        text();
        a.Op({K::kSetMember});
        a.Reg(6).Int(1).Reg(7).CallPop("setTextFormat");
        a.Reg(7).S("textColor").Int(kWelcomeText).Op({K::kSetMember});
      };
      WelcomeParts(a);
      a.Set(3);
      a.Reg(1).Mem("txtEmailAddressLabel").S("text").S("").Op({K::kSetMember});
      a.Reg(1).Mem("txtEmailAddress").S("text").S("").Op({K::kSetMember});
      a.Int(16000).S("rsRows").Int(2).Reg(1).S("createEmptyMovieClip").Op({K::kCallMethod}).Set(4);
      a.Reg(4).S("_x").Reg(1).Mem("txtEmailAddressLabel").Mem("_x").Op({K::kSetMember});
      a.Reg(4).S("_y").Reg(1).Mem("mcDescriptionText").Mem("_y").Reg(1).Mem("mcDescriptionText").Mem("mOverallHeight");
      a.Op({K::kAdd}).Int(kWelcomeLineGap).Op({K::kAdd, K::kSetMember});
      a.Reg(3).Mem("length").Int(2).Op({K::kLess, K::kNot});
      a.Branch(K::kIf, placed);
      a.Reg(4).S("_y").Reg(4).Mem("_y").Int(-kWelcomeRowStep).Op({K::kAdd, K::kSetMember});
      a.Bind(placed);
      a.Int(kWelcomeKeySize).S(kHudFont).Int(2).S("TextFormat").Op({K::kNewObject}).Set(5);
      a.Int(0).Reg(1).Mem("mcDescriptionText").Mem("txtContent").S("getTextFormat").Op({K::kCallMethod}).Set(6);
      a.Reg(6).Op({K::kUndefined, K::kEquals, K::kNot});
      a.Branch(K::kIf, has_format);
      a.Reg(5).Set(6);
      a.Bind(has_format);
      a.Reg(3).Mem("length").Int(2).Op({K::kLess});
      a.Branch(K::kIf, no_discord);
      row(0, "DISCORD", [&] { a.Reg(3).Int(1).Op({K::kGetMember}); });
      a.Bind(no_discord);
      for (size_t i = 0; i < std::size(kWelcomeRows); ++i)
        row(int(i) + 1, kWelcomeRows[i].first, [&, i] { a.S(kWelcomeRows[i].second); });
      a.End(f);
    }
    a.Op({K::kSetMember});
    a.Bind(done);
  });
  return FinishScript(file, at, a);
}
