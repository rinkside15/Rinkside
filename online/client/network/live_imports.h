#pragma once

#include "online/client/network/transport_internal.h"
#include "shared/runtime/guest_memory.h"
#include <rex/hook.h>
#include <rex/logging.h>
#include "generated/default/nhllegacy_init.h"

namespace nhl::online::detail {
using PPCFn = void (*)(PPCContext&, uint8_t*);
PPCFn SdkImport(const char* name);
void TraceCaller(const char* name, uint32_t lr);
void TraceCall(const char* name, const uint32_t (&args)[6], uint32_t ret);
void SignalEvent(uint32_t handle);
void ForwardWsaError(PPCContext& ctx, uint8_t* base, int host_error);
}  // namespace nhl::online::detail

#define NHL_SDK(name)                                       \
  static const auto sdk_fn = nhl::online::detail::SdkImport("__imp__" #name);   \
  auto CallSdk = [&] { if (sdk_fn) sdk_fn(ctx, base); }
