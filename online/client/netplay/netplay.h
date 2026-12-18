// Lockstep netplay: two PCs exchange controller input per frame over UDP and
// each runs the full simulation locally, so to the guest it is an ordinary
// local two-pad game (host pad = user 0, guest pad = user 1). No Blaze / XNet /
// Xbox Live code path is involved.
//
// Frame boundary = guest VdSwap (online/client/netplay/netplay_hooks.cpp). With an input delay of
// D frames, the pad sampled at the end of frame F is applied on frame F+1+D on
// BOTH machines; the swap blocks until the peer's input for the next frame has
// arrived. Packets carry a redundant window of recent frames, so loss is
// covered by the next send instead of a retransmit protocol.
//
// Desync detection: every NHL_NETPLAY_HASH_EVERY frames each side hashes the
// committed guest memory and exchanges the hash. A mismatch logs the frame and
// writes a per-64KiB-page hash dump (netplay_desync_<frame>_<side>.txt) so the
// two sides can be diffed to locate the diverging state.
//
// Env (all optional; netplay is off unless NHL_NETPLAY is set):
//   NHL_NETPLAY=host             listen on NHL_NETPLAY_PORT
//   NHL_NETPLAY=join:<ip>        connect to a host
//   NHL_NETPLAY_PORT=<n>         UDP port (default 47700)
//   NHL_NETPLAY_DELAY=<n>        input delay in frames (default 3)
//   NHL_NETPLAY_HASH_EVERY=<n>   desync check period in frames (default 60, 0=off)
//   NHL_NETPLAY_HASH_RANGES=<r>  hex guest ranges to hash, "begin-end,..."
//                                (default all but the 0x7xxxxxxx thread stacks)
//   NHL_NETPLAY_DUMP=1           write per-64KiB page hashes on every check
//   NHL_NETPLAY_RAW=<r>          write raw bytes of hex ranges on every check
//   NHL_NETPLAY_CLOCK=<m>        quantized (default) | strict | loose | off - guest time is
//                                derived from the frame number so both peers
//                                read identical time (SDK Clock tick source)
//   NHL_NETPLAY_FPS=<n>          guest frames per second of virtual time (30)
//   NHL_NETPLAY_PAD=none         send an idle pad instead of local controller 0

#pragma once

#include <cstdint>
#include <cstdio>

#include <rex/input/input.h>

namespace nhl::netplay {

// Reads the env config and, when enabled, opens the socket. Idempotent.
void Init();

bool Active();

// True on the host thread that runs the guest's VdSwap (frame boundary).
bool OnFrameThread();

// Seed shared by both peers once synced (false before the handshake). Guest
// RNG seeding is redirected to it, since boot threads seed from the clock at
// frame-unrelated moments.
bool SharedRngSeed(uint32_t* seed);

// Re-seeds every known guest RNG (kGuestRngs) from seed; netplay does it at sync.
void ReseedRngs(uint32_t seed, bool log = true);

// Guest VdSwap hook, called once per presented frame before the SDK swap.
// Blocks until the peer's input for the next frame is available.
void OnFrame();

// Netplay replacement for XamInputGetState / XamInputGetCapabilities.
// Returns false when netplay is inactive (caller falls back to the SDK path);
// otherwise *result holds the X_ERROR code to return to the guest.
bool GetState(uint32_t user_index, rex::input::X_INPUT_STATE* out, uint32_t* result);
bool IsUserConnected(uint32_t user_index, bool* connected);

// Desync diagnostics (online/client/netplay/netplay_hooks.cpp): writes "state lr count" lines for
// every guest RNG draw seen so far.
void DumpRngCallers(FILE* f);

}  // namespace nhl::netplay
