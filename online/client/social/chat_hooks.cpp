// Text-chat transport (online/client/social/chat.h) over the game's own Blaze messaging: the
// same path the lobby's SendChatToPeers uses. The line goes to the Blaze
// server as MessagingComponent sendMessage ('gcht', text in attribute 0xFF02),
// which hands it to the other players of the game (online/blazeserver
// MessagingComponent.cs); they get it as NotifyMessage.
//
//   send:    as sub_82E8E5E0 does it: message = sub_82E84A70(messaging,
//            'gcht', 0, game + 364, text); sub_82EB8CF0(messaging, reply
//            listener, message, flags 0) - see Send() for the messaging
//            service during the match. Run from the network pump
//            (sub_82E972E8 called by sub_83145B10), i.e. on the guest thread
//            that services Blaze, inside its lock.
//   receive: the SDK messaging component's NotifyMessage dispatch
//            (sub_82520218), which runs in the lobby and the match alike.
//   game:    the SDK GameManager's registry (see CurrentGame), set from the
//            lobby through the match. No game = not connected; leaving the
//            game clears the chat (online/client/social/chat.cpp).
// (Found with Codex from the recompiled code; see documentation/online/in-game-chat.md.)

#include "generated/default/nhllegacy_init.h"

#include <algorithm>
#include <cstring>
#include <string>

#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include "online/client/social/chat.h"
#include "online/client/match/forfeit.h"
#include "online/client/spectating/broadcast.h"
#include "online/client/match/vote_kick.h"
#ifdef NHL_HAVE_VULKAN_BACKEND
#include "online/client/network/online.h"
#include "online/client/social/voice.h"
#endif

REX_EXTERN(__imp__sub_82E755B8);
REX_EXTERN(__imp__sub_82E84A70);
REX_EXTERN(__imp__sub_82EB8CF0);
REX_EXTERN(__imp__sub_82E75548);
REX_EXTERN(__imp__sub_82E972E8);
REX_EXTERN(__imp__sub_82520218);

namespace {
constexpr uint32_t kPumpCaller = 0x83145B50;
constexpr uint32_t kHub = 0x83BFA1BC;
constexpr uint32_t kChatType = 0x67636874;  // 'gcht'
constexpr uint32_t kTextAttribute = 0xFF02;
constexpr uint32_t kMessagingService = 0x6D736767;  // 'msgg'
constexpr uint32_t kDoNothing = 0x825AF4FC;  // a guest function that only returns

std::string GuestString(uint8_t *base, uint32_t at, size_t max) {
  std::string s;
  if (!at) return s;
  for (size_t i = 0; i < max; ++i) {
    const char c = char(REX_LOAD_U8(at + uint32_t(i)));
    if (!c) break;
    s += c;
  }
  return s;
}

// Guest memory for sends, allocated once: a reply listener whose methods all
// do nothing (the game calls it when the server answers, so it can't be null)
// and the text buffer (the game copies the text into its message).
struct Scratch {
  uint32_t listener = 0, service = 0, text = 0;
};
const Scratch &SendScratch(uint8_t *base) {
  static const Scratch scratch = [base] {
    Scratch s;
    const uint32_t block = REX_KERNEL_MEMORY()->SystemHeapAlloc(0x80 + 0x400);
    if (!block) return s;
    s.listener = block;
    const uint32_t vtable = block + 0x10;
    REX_STORE_U32(block, vtable);
    for (uint32_t i = 0; i < 12; ++i) REX_STORE_U32(vtable + 4 * i, kDoNothing);
    s.service = block + 0x40;  // stand-in messaging service: only +24 is used
    for (uint32_t i = 0; i < 0x40; i += 4) REX_STORE_U32(s.service + i, 0);
    s.text = block + 0x80;
    return s;
  }();
  return scratch;
}

// r3 = vcall(object, offset, r4..r7).
uint32_t VirtualCall(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t offset, uint64_t r4 = 0,
                     uint64_t r5 = 0, uint64_t r6 = 0, uint64_t r7 = 0) {
  if (!object || !REX_LOAD_U32(object)) return 0;
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(object) + offset);
  if (!fn) return 0;
  PPCContext c = ctx;
  c.r3.u64 = object;
  c.r4.u64 = r4;
  c.r5.u64 = r5;
  c.r6.u64 = r6;
  c.r7.u64 = r7;
  {
    PPCContext &ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}

// The Blaze game this console is in, 0 when there is none: the first game in
// the SDK GameManager's registry (gm = u32[vcall(hub, 192) + 1400]; 16-byte
// entries {u64 id, game*} from u32[gm + 452] to u32[gm + 456]). It lasts from
// the lobby until the game is left; the game-setup service the lobby UI uses
// (vcall(hub, 88)) is gone once the match is being played.
uint32_t CurrentGame(PPCContext &ctx, uint8_t *base, uint64_t *id = nullptr) {
  const uint32_t sdk = VirtualCall(ctx, base, REX_LOAD_U32(kHub), 192);
  const uint32_t manager = sdk ? REX_LOAD_U32(sdk + 1400) : 0;
  if (!manager) return 0;
  const uint32_t first = REX_LOAD_U32(manager + 452), end = REX_LOAD_U32(manager + 456);
  if (!first || end < first || end - first > 16 * 64) return 0;
  for (uint32_t entry = first; entry < end; entry += 16)
    if (const uint32_t game = REX_LOAD_U32(entry + 8)) {
      if (id) *id = REX_LOAD_U64(entry);
      return game;
    }
  return 0;
}

// What sub_82E8E5E0 does, with the game from the registry instead of its
// lobby-session lookup, which finds nothing once the match is being played.
// The game-level messaging service ('msgg') is torn down for the match too, but
// its factory (sub_82E84A70, slot 8) and submit (sub_82EB8CF0, slot 12) only use
// the allocation context at service + 24, which lasts: it is kept from the
// lobby and handed to them in a stand-in service. The target must be a real
// game: the message constructor calls into it.
// `type`: 'gcht' for a chat line, 'vkck' for a vote kick line (online/client/match/vote_kick.h) or 'frft' for a forfeit
// line (online/client/match/forfeit.h), those two for the server only.
void Send(PPCContext &ctx, uint8_t *base, uint32_t game, const std::string &text, uint32_t type = kChatType) {
  const Scratch &scratch = SendScratch(base);
  if (!scratch.listener) return;
  if (!REX_LOAD_U32(scratch.service + 24)) {
    REXLOG_WARN("[chat] can't send: no messaging context yet");
    return;
  }
  for (size_t i = 0; i < text.size() && i < 0x3FF; ++i) REX_STORE_U8(scratch.text + uint32_t(i), uint8_t(text[i]));
  REX_STORE_U8(scratch.text + uint32_t(std::min<size_t>(text.size(), 0x3FF)), 0);
  PPCContext c = ctx;
  c.r3.u64 = scratch.service;
  c.r4.u64 = type;
  c.r5.u64 = 0;
  c.r6.u64 = game + 364;
  c.r7.u64 = scratch.text;
  __imp__sub_82E84A70(c, base);
  const uint32_t message = c.r3.u32;
  if (!message) {
    REXLOG_WARN("[chat] can't send: the game made no message");
    return;
  }
  c = ctx;
  c.r3.u64 = 0;
  c.r4.u64 = message;
  __imp__sub_82E755B8(c, base);  // take a reference
  c = ctx;
  c.r3.u64 = scratch.service;
  c.r4.u64 = scratch.listener;
  c.r5.u64 = message;
  // The message's FLAG. The lobby's own chat sends 2, which asks the server for the sender's
  // own copy (it shows a line only as it comes back); Post() already shows ours, so a copy
  // would show it twice.
  c.r6.u64 = 0;
  __imp__sub_82EB8CF0(c, base);
  c = ctx;
  c.r3.u64 = message;
  __imp__sub_82E75548(c, base);  // and drop it
  if (type == kChatType) REXLOG_INFO("[chat] line sent");
}
}  // namespace

// Network pump: refresh the session state and send queued lines.
extern "C" REX_FUNC(sub_82E972E8) {
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_82E972E8(ctx, base);
  if (lr != kPumpCaller) return;
  uint64_t game_id = 0;
  const uint32_t game = CurrentGame(ctx, base, &game_id);
  const bool connected = game != 0;
#ifdef NHL_HAVE_VULKAN_BACKEND
  nhl::voice::SetGame(connected ? game_id : 0);  // voice chat in this game (online/client/social/voice.h)
#endif
  static bool was_connected = false;
  if (connected != was_connected) {
    // The Blaze game id pairs the logs of one match's copies (their PC clocks can be far apart).
    REXLOG_INFO("[chat] {} (game object {:08X}, game id {})", connected ? "in a game: chat on" : "no game: chat off",
                game, game_id);
    was_connected = connected;
  }
#ifdef NHL_HAVE_VULKAN_BACKEND
  nhl::online::SetInGame(connected);  // friend games (online/client/network/online.h)
  nhl::online::UpdateMatchRules(ctx, base, game);  // EASHL: no game misconducts
  if (auto format = nhl::online::FormatMessage(connected ? game_id : 0); !format.empty())
    Send(ctx, base, game, format, 0x72666D74); // 'rfmt' private server control
  nhl::vote_kick::SetGame(connected, nhl::online::OnlineTeamPlay());
  nhl::forfeit::SetGame(connected, nhl::online::OnlineTeamPlay() || nhl::online::OnlineGameMode() == 5);
  nhl::broadcast::SetGame(connected ? game_id : 0);  // the website's Watch here (online/client/spectating/broadcast.h)
#endif
  nhl::chat::SetConnected(connected, game_id);  // the id: its post-game room on the match server
  if (!connected) return;
  // Keep the messaging context while the lobby's messaging service exists.
  const Scratch &scratch = SendScratch(base);
  if (const uint32_t messaging = VirtualCall(ctx, base, REX_LOAD_U32(kHub), 48, kMessagingService);
      messaging && scratch.service)
    REX_STORE_U32(scratch.service + 24, REX_LOAD_U32(messaging + 24));
  for (int i = 0; i < 4; ++i) {
    auto line = nhl::chat::TakeOutgoing();
    if (!line) break;
    Send(ctx, base, game, *line);
  }
  for (int i = 0; i < 2; ++i) {
    auto line = nhl::vote_kick::TakeOutgoing();
    if (!line) break;
    Send(ctx, base, game, *line, nhl::vote_kick::kType);
  }
  for (int i = 0; i < 2; ++i) {
    auto line = nhl::forfeit::TakeOutgoing();
    if (!line) break;
    Send(ctx, base, game, *line, nhl::forfeit::kType);
  }
}

// The SDK messaging component's NotifyMessage dispatch, r4 = the decoded
// ServerMessage. It runs whether or not anything is registered for it, so it
// sees chat during the match too, when the game's own listener is gone.
//   payload = u32[m + 160]: TYPE u32 at +52; ATTR map at u32[payload + 100],
//   a sorted array of 16-byte {u32 key, char* value} from u32[map + 4] to
//   u32[map + 8]; NAME char* at u32[m + 32].
extern "C" REX_FUNC(sub_82520218) {
  const uint32_t message = ctx.r4.u32;
  // Vote kick and forfeit lines from the server (online/client/match/vote_kick.h, online/client/match/forfeit.h): no listener of the
  // game's knows the types.
  if (const uint32_t payload = message ? REX_LOAD_U32(message + 160) : 0;
      payload && (REX_LOAD_U32(payload + 52) == nhl::vote_kick::kType || REX_LOAD_U32(payload + 52) == nhl::forfeit::kType)) {
    const uint32_t type = REX_LOAD_U32(payload + 52);
    if (const uint32_t map = REX_LOAD_U32(payload + 100)) {
      const uint32_t first = REX_LOAD_U32(map + 4), end = REX_LOAD_U32(map + 8);
      for (uint32_t entry = first; first && entry < end && entry - first < 16 * 32; entry += 16)
        if (REX_LOAD_U32(entry) == kTextAttribute) {
          const std::string text = GuestString(base, REX_LOAD_U32(entry + 4), 999);
          if (type == nhl::forfeit::kType) nhl::forfeit::Received(text);
          else nhl::vote_kick::Received(text);
          break;
        }
    }
    REX_STORE_U32(payload + 52, 0);
    __imp__sub_82520218(ctx, base);
    REX_STORE_U32(payload + 52, type);
    return;
  }
  if (const uint32_t payload = message ? REX_LOAD_U32(message + 160) : 0;
      payload && REX_LOAD_U32(payload + 52) == kChatType) {
    std::string text;
    if (const uint32_t map = REX_LOAD_U32(payload + 100)) {
      const uint32_t first = REX_LOAD_U32(map + 4), end = REX_LOAD_U32(map + 8);
      for (uint32_t entry = first; first && entry < end && entry - first < 16 * 32; entry += 16)
        if (REX_LOAD_U32(entry) == kTextAttribute) {
          text = GuestString(base, REX_LOAD_U32(entry + 4), 999);
          break;
        }
    }
    const std::string name = GuestString(base, REX_LOAD_U32(message + 32), 255);
    nhl::chat::Received(name.empty() ? "Opponent" : name, text);
    // The game's own lobby chat listener (sub_82EAAC50 -> sub_832C5570) must not see the
    // line: it calls into lobby UI objects that can be half torn down, a null call (crash
    // report 2026-11-08, a player in an EASHL Drop-In lobby, the instant a line came in). The
    // overlay shows the line, so the listeners get the message with its TYPE blanked (they
    // all compare TYPE and ignore what isn't theirs); the rest of the dispatch runs as stock.
    REX_STORE_U32(payload + 52, 0);
    __imp__sub_82520218(ctx, base);
    // The dispatch only passes the message to listeners (the caller owns and frees it); the
    // TYPE is put back only if the message still holds this payload, untouched.
    if (REX_LOAD_U32(message + 160) == payload && REX_LOAD_U32(payload + 52) == 0)
      REX_STORE_U32(payload + 52, kChatType);
    return;
  }
  __imp__sub_82520218(ctx, base);
}
