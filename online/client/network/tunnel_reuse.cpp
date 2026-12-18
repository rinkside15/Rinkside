// A dedicated game (Online Team Play, EASHL drop-in) after a peer game in the same session.
//
// Prod 2026-11-08: players whose Team Play / EASHL games all failed with "The connection to
// your opponent has been lost" (Blaze: "X: connection to X DISCONNECTED", 10 s after the
// game was made, the relay never heard from them), game after game until they restarted
// RinkSide. Every such streak followed a peer-hosted game in the same session (a Play a
// Friend / Versus / HUT lobby, even one left alone); rig-reproduced that way.
//
// The game's network setup for a game, sub_82503C18(adapter), keeps DirtySDK's ProtoTunnel at
// u32[u32[adapter + 10152] + 184]: it creates it only when the game wants one (sub_82503810:
// peer games), but once there it is never destroyed and every later game is set up with it:
// ConnApi gets it (conn + 180, conn = u32[adapter + 10144]), and the game's ports are added as
// DirtySock virtual ports (SocketControl 'vadd'). The relay port is one of them, so SocketBind
// (sub_825870B0) closes the real socket ("virtual bind") and the game's datagrams go into the
// tunnel, which the relay doesn't speak. A fresh session has no tunnel, so the same setup binds
// a real socket.
//
// Here a game that wants no tunnel is set up as in a fresh session: the stale tunnel is hidden
// during the setup and ConnApi's reference is dropped; the adapter keeps the tunnel for the
// next peer game, which hands it to ConnApi again (sub_82503C18 sets conn + 180 when it is 0).

#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_82503C18);

extern "C" REX_FUNC(sub_82503C18) {
  constexpr uint32_t kConn = 10144, kNet = 10152, kNetTunnel = 184, kConnTunnel = 180;
  const uint32_t adapter = ctx.r3.u32;
  const uint32_t net = adapter ? REX_LOAD_U32(adapter + kNet) : 0;
  const uint32_t tunnel = net ? REX_LOAD_U32(net + kNetTunnel) : 0;
  if (!tunnel) return __imp__sub_82503C18(ctx, base);
  PPCContext c = ctx;
  sub_82503810(c, base);  // does this game want a tunnel?
  if (c.r3.u8 != 0) return __imp__sub_82503C18(ctx, base);
  const uint32_t conn = REX_LOAD_U32(adapter + kConn);
  REXLOG_INFO("[online] game without a tunnel: the last peer game's tunnel {:08X} is left out of it", tunnel);
  REX_STORE_U32(net + kNetTunnel, 0);
  if (conn) REX_STORE_U32(conn + kConnTunnel, 0);
  __imp__sub_82503C18(ctx, base);
  if (!REX_LOAD_U32(net + kNetTunnel)) REX_STORE_U32(net + kNetTunnel, tunnel);
}
