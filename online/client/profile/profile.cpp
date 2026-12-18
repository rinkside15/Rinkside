// Signed-in profile from the launcher account (NHL_PROFILE_NAME=<username>).
// The SDK signs player 1 in as a fixed "User" profile; with the env var set,
// player 1's name becomes the account name (shown in the game's menus) and its
// XUID a stable per-name offline XUID, so each account is its own profile.
// Unset: every override passes straight through to the SDK.

#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/user_profile.h>
#include <rex/types.h>

#include "online/client/network/online.h"

namespace rex::kernel::xam {
// Same typedef'd struct as src/kernel/xam/xam_user.cpp: the entry's mangled
// name uses this typedef name, so it must match to link.
typedef struct {
  rex::be<uint64_t> xuid;
  rex::be<uint32_t> unk08;
  rex::be<uint32_t> signin_state;
  rex::be<uint32_t> unk10;
  rex::be<uint32_t> unk14;
  char name[16];
} X_USER_SIGNIN_INFO;
static_assert(sizeof(X_USER_SIGNIN_INFO) == 40);

u32 XamUserGetName_entry(u32 user_index, mapped_string buffer, u32 buffer_len);
i32 XamUserGetSigninInfo_entry(u32 user_index, u32 flags, ppc_ptr_t<X_USER_SIGNIN_INFO> info);
i32 XamUserGetXUID_entry(u32 user_index, u32 type_mask, mapped_u64 xuid_ptr);
}  // namespace rex::kernel::xam

namespace {

struct Profile {
  bool active = false;
  std::string name;  // <= 15 chars (gamertag limit)
  uint64_t xuid = 0;
};

// The SDK lists, opens and deletes saves under its own profile's XUID
// (UserProfile::xuid_, fixed at 0xB13EBABEBABEBABE), while the game creates
// them under the XUID it is given here, so Load found nothing and every launch
// made new profile saves. UserProfile has no setter: xuid_ is its first member
// (no base, no vtable), changed only while it still holds the SDK's value.
void UseXuidForContent(uint64_t xuid) {
  constexpr uint64_t kSdkXuid = 0xB13EBABEBABEBABEull;
  auto* profile = REX_KERNEL_STATE()->user_profile();
  auto* field = profile ? reinterpret_cast<uint64_t*>(profile) : nullptr;
  if (field && profile->xuid() == kSdkXuid && *field == kSdkXuid) *field = xuid;
  if (!profile || profile->xuid() != xuid)
    REXLOG_WARN("[profile] saves stay under the SDK profile; Load may not list them");
}

const Profile& Get() {
  static const Profile p = [] {
    Profile p;
    const char* env = std::getenv("NHL_PROFILE_NAME");
    // Online needs a real identity even without a launcher account.
    if ((!env || !*env) && nhl::online::Enabled()) env = "Player";
    if (!env || !*env) return p;
    p.active = true;
    p.name.assign(env, std::min<size_t>(std::strlen(env), 15));
    // FNV-1a of the lowercased name the account signed up with (NHL_PROFILE_ID;
    // else the shown name): the same account is the same profile, after a
    // username change too.
    const char* id_env = std::getenv("NHL_PROFILE_ID");
    std::string id_name = id_env && *id_env ? id_env : p.name;
    id_name.resize(std::min<size_t>(id_name.size(), 15));
    uint32_t h = 2166136261u;
    for (char c : id_name) h = (h ^ uint8_t(std::tolower(uint8_t(c)))) * 16777619u;
    // Offline-profile XUID form (0xE0...). Bits 54-55 must stay clear: some
    // titles refuse XUIDs with them set (see the SDK's UserProfile).
    p.xuid = 0xE000000000000000ull | h;
    // Online (NHL_ONLINE): the Live form of the same id, which the game sends to
    // the Blaze server at login.
    if (nhl::online::Enabled()) p.xuid = nhl::online::OnlineXuid(p.xuid);
    REXLOG_INFO("[profile] signed in as '{}' (xuid {:016X})", p.name, p.xuid);
    UseXuidForContent(p.xuid);
    return p;
  }();
  return p;
}

void StoreBE64(uint8_t* p, uint64_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 8);
}

}  // namespace

REX_HOOK_RAW(__imp__XamUserGetName) {
  const Profile& p = Get();
  if (!p.active || ctx.r3.u32 != 0 || !ctx.r4.u32 || !ctx.r5.u32) {
    rex::ppc::HostToGuestFunction<&rex::kernel::xam::XamUserGetName_entry>(ctx, base);
    return;
  }
  const uint32_t cap = std::min<uint32_t>(ctx.r5.u32, 16);
  char* dst = reinterpret_cast<char*>(base + ctx.r4.u32);
  std::memset(dst, 0, cap);
  std::memcpy(dst, p.name.data(), std::min<size_t>(p.name.size(), cap - 1));
  ctx.r3.u64 = 0;  // X_E_SUCCESS
}

// X_USER_SIGNIN_INFO: be u64 xuid @0, ..., char name[16] @0x18.
REX_HOOK_RAW(__imp__XamUserGetSigninInfo) {
  const uint32_t user = ctx.r3.u32, info = ctx.r5.u32;
  rex::ppc::HostToGuestFunction<&rex::kernel::xam::XamUserGetSigninInfo_entry>(ctx, base);
  const Profile& p = Get();
  if (!p.active || user != 0 || !info || ctx.r3.u32 != 0) return;
  StoreBE64(base + info, p.xuid);
  if (nhl::online::Enabled()) {
    const uint32_t live = std::byteswap(2u);  // eXUserSigninState_SignedInToLive
    std::memcpy(base + info + 0xC, &live, 4);
  }
  char* name = reinterpret_cast<char*>(base + info + 0x18);
  std::memset(name, 0, 16);
  std::memcpy(name, p.name.data(), p.name.size());
}

REX_HOOK_RAW(__imp__XamUserGetXUID) {
  const uint32_t user = ctx.r3.u32, out = ctx.r5.u32;
  rex::ppc::HostToGuestFunction<&rex::kernel::xam::XamUserGetXUID_entry>(ctx, base);
  const Profile& p = Get();
  if (p.active && user == 0 && out && ctx.r3.u32 == 0) StoreBE64(base + out, p.xuid);
}
