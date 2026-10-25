// Text-chat transport (src/chat.h) over the game's own Blaze messaging: the
// same path the lobby's SendChatToPeers uses. The line goes to the Blaze
// server as MessagingComponent sendMessage ('gcht', text in attribute 0xFF02),
// which hands it to the other players of the game (tools/blazeserver
// MessagingComponent.cs); they get it as NotifyMessage.
//
//   send:    sub_82E8EC00(r3 = 0, r4 = text, r5 = reply listener, r6 = 0) resolves
//            the game-setup service itself and submits the message. Run from
//            the network pump (sub_82E972E8 called by sub_83145B10), i.e. on
//            the guest thread that services Blaze, inside its lock.
//   receive: sub_82E6FA10 builds the incoming message object (called at
//            0x82EAADB8, before any listener runs): type at +16, the 0xFF02
//            text inline at +80, the sender's NAME inline at +1080.
//   session: hub = u32[0x83BFA1BC]; service = vcall(hub, 88);
//            game = vcall(service, 32). No game = not connected; leaving the
//            game clears the chat (src/chat.cpp).
// (Found with Codex from the recompiled code; see docs/in-game-chat.md.)

#include "generated/default/nhllegacy_init.h"

#include <algorithm>
#include <cstring>
#include <string>

#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include "src/chat.h"

REX_EXTERN(__imp__sub_82E8EC00);
REX_EXTERN(__imp__sub_82E972E8);
REX_EXTERN(__imp__sub_82E6FA10);

namespace {
constexpr uint32_t kPumpCaller = 0x83145B50;
constexpr uint32_t kMessageBuilt = 0x82EAADB8;
constexpr uint32_t kHub = 0x83BFA1BC;
constexpr uint32_t kChatType = 0x67636874;  // 'gcht'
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

uint32_t CurrentGame(PPCContext &ctx, uint8_t *base) {
  const uint32_t hub = REX_LOAD_U32(kHub);
  if (!hub) return 0;
  PPCContext c = ctx;
  // r3 = vcall(object, offset) with no other arguments; 0 for a null object.
  const auto call = [&](uint32_t object, uint32_t offset) -> uint32_t {
    if (!object) return 0;
    const uint32_t vtable = REX_LOAD_U32(object);
    if (!vtable) return 0;
    c.r3.u64 = object;
    PPCContext &ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(vtable + offset));
    return c.r3.u32;
  };
  return call(call(hub, 88), 32);
}

// Guest memory for sends, allocated once: a reply listener whose methods all
// do nothing (the game calls it when the server answers, so it can't be null)
// and the text buffer (the game copies the text into its message).
struct Scratch {
  uint32_t listener = 0, text = 0;
};
const Scratch &SendScratch(uint8_t *base) {
  static const Scratch scratch = [base] {
    Scratch s;
    const uint32_t block = REX_KERNEL_MEMORY()->SystemHeapAlloc(0x40 + 0x400);
    if (!block) return s;
    s.listener = block;
    const uint32_t vtable = block + 0x10;
    REX_STORE_U32(block, vtable);
    for (uint32_t i = 0; i < 12; ++i) REX_STORE_U32(vtable + 4 * i, kDoNothing);
    s.text = block + 0x40;
    return s;
  }();
  return scratch;
}

void Send(PPCContext &ctx, uint8_t *base, const std::string &text) {
  const Scratch &scratch = SendScratch(base);
  if (!scratch.listener) return;
  for (size_t i = 0; i < text.size() && i < 0x3FF; ++i) REX_STORE_U8(scratch.text + uint32_t(i), uint8_t(text[i]));
  REX_STORE_U8(scratch.text + uint32_t(std::min<size_t>(text.size(), 0x3FF)), 0);
  PPCContext c = ctx;
  c.r3.u64 = 0;
  c.r4.u64 = scratch.text;
  c.r5.u64 = scratch.listener;
  c.r6.u64 = 0;
  __imp__sub_82E8EC00(c, base);
  REXLOG_INFO("[chat] line sent");
}
}  // namespace

// Network pump: refresh the session state and send queued lines.
extern "C" REX_FUNC(sub_82E972E8) {
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_82E972E8(ctx, base);
  if (lr != kPumpCaller) return;
  const uint32_t game = CurrentGame(ctx, base);
  const bool connected = game != 0;
  static bool was_connected = false;
  if (connected != was_connected) {
    REXLOG_INFO("[chat] {} (game object {:08X})", connected ? "in a game: chat on" : "no game: chat off, cleared", game);
    was_connected = connected;
  }
  nhl::chat::SetConnected(connected);
  if (!connected) return;
  for (int i = 0; i < 4; ++i) {
    auto line = nhl::chat::TakeOutgoing();
    if (!line) break;
    Send(ctx, base, *line);
  }
}

// An incoming message object was built: keep chat lines.
extern "C" REX_FUNC(sub_82E6FA10) {
  const uint32_t message = ctx.r3.u32, lr = uint32_t(ctx.lr);
  __imp__sub_82E6FA10(ctx, base);
  if (lr != kMessageBuilt || !message) return;
  if (REX_LOAD_U32(message + 16) != kChatType) return;
  const std::string text = GuestString(base, message + 80, 999);
  const std::string name = GuestString(base, message + 1080, 255);  // ServerMessage NAME
  nhl::chat::Received(name.empty() ? "Opponent" : name, text);
}
