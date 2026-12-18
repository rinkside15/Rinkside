"""Crash guards that need one instruction inside a game function changed (tools/codegen/guard_patch_gen.py).

A guard that only wraps a function can check its arguments; a null loaded halfway through (after a guest call that
must run exactly once) needs the function's own code with a check at that instruction. tools/codegen/guard_patch_gen.py
copies each function listed here out of generated/default/*.cpp, applies the change and emits it as
guarded_sub_X in shared/runtime/guard_patched.gen.cpp. shared/runtime/guard_patches.cpp owns the REX_FUNC(sub_X) (or the existing hook
calls guarded_sub_X in place of __imp__sub_X) and turns the copies off with NHL_GUARD_PATCHES=0.

Each change checks the instruction it replaces, so another game build or recompiler output stops the script.
The C++ may use nhl_guard_alloc_ok(base, allocator, fn): the allocator's vtable is in .rdata and fn is code;
nhl_guard_hit(site, value, lr): logs (8 times per site) and returns true; and nhl_guard_test(site):
true once when NHL_TEST_GUARD_SITE=<site>[:<n>] (rig) asks for the n-th pass. Sites are numbered below.

Reports and reasons: documentation/investigations/2026-12-04/index.md.
"""
from collections import namedtuple

Change = namedtuple("Change", "addr asm kind old new why")


def replace(addr, asm, code, why=""):
    return Change(addr, asm, "replace", None, code, why)


def before(addr, asm, code, why=""):
    return Change(addr, asm, "before", None, code, why)


# Site 1. sub_82AC16E8 (an ActionScript native of offline league drafts, 0.31.10-0.32.3: 10 reports, 5 players,
# all in an offline 32-team league draft): the team source the front-end service's +24 answers is called at +4
# with no check; with none (the getter sub_82AB7010 already logs "no team source" and answers 7777) it called
# address 0 (abort, guest lr 82AC1740). With no source (or no +4) the call is skipped, as the function does itself
# when u8[u32[0x83BD72A0] + 88] is set: the rest runs from 82AC1740.
SITE_TEAM_SOURCE_UPDATE = [
    before(0x82AC1724, "lwz r11,0(r3)",
           "if (!ctx.r3.u32 || !REX_LOAD_U32(ctx.r3.u32) || !REX_LOAD_U32(REX_LOAD_U32(ctx.r3.u32) + 4) ||\n"
           "    nhl_guard_test(1)) {\n"
           "\tnhl_guard_hit(1, ctx.r3.u32, 0x82AC1724);\n"
           "\tgoto loc_82AC1740;\n"
           "}",
           "no team source: skip its +4 call"),
]

# Site 2. sub_834665C0 (camera state refresh, 11 reports 0.31.10-0.32.x): for game situation type 34 it reads the
# selected entry of the replay/highlight collection *0x83C31DD4 (+0x157C8) with no check. The replay module frees
# and clears that pointer on teardown/reset (sub_833748C8), so a refresh in that window read guest 0x157C8: an
# access violation. No collection now reads as no selected entry (0), the value the game's own "none" has.
SITE_CAMERA_COLLECTION = [
    replace(0x83466F70, "lwzx r11,r11,r10",
            "if (ctx.r11.u32 && !nhl_guard_test(2)) {\n"
            "\tctx.r11.u64 = REX_LOAD_U32(ctx.r10.u32 + ctx.r11.u32);\n"
            "} else {\n"
            "\tnhl_guard_hit(2, ctx.r11.u32, 0x83466F70);\n"
            "\tctx.r11.u64 = 0;\n"
            "}",
            "no replay collection: no selected entry"),
]

# Site 3. sub_82A8F938 case 9 (a player's type name on league screens, 0.32.1: 3 reports, 32-team GM Connected):
# the type from the player's vfn 140 indexes the goalie (0x8205F0C4, 12-byte rows, 3 types) or skater
# (0x8205EFE8, 20-byte rows, 11 types) table with no range check; goalie type 43 read a "name" of 81A69E8B and the
# string hash faulted. The same fix as sub_829D2918's (offline/rosters/player_type_guard.cpp): a type past its table shows as 0.
SITE_PLAYER_TYPE_NAME = [
    replace(0x82A8FEF4, "lwzx r5,r10,r11",
            "{\n"
            "\tconst uint32_t stride = ctx.r11.u32 == 0x8205F0C8 ? 12 : ctx.r11.u32 == 0x8205EFEC ? 20 : 0;\n"
            "\tif (stride && (ctx.r10.u32 >= stride * (stride == 12 ? 3 : 11) || nhl_guard_test(3))) {\n"
            "\t\tnhl_guard_hit(3, stride ? ctx.r10.u32 / stride : 0, 0x82A8FEF4);\n"
            "\t\tctx.r10.u64 = 0;\n"
            "\t}\n"
            "}\n"
            "ctx.r5.u64 = REX_LOAD_U32(ctx.r10.u32 + ctx.r11.u32);",
            "a type past its table: type 0"),
]

# Site 4. sub_82E98720 (a lobby notification through the Blaze pump, 0.32.3: 1 report, joining Team Play): the
# object the interface at arg +8 answers from its +64 is called at +4 with no check, once before and once after
# the listener callbacks; a listener can take it away (abort, guest lr 82E98854). With none the function returns
# (its epilogue), as it does for a null or foreign argument.
SITE_LOBBY_NOTIFY = [
    before(0x82E98788, "lwz r11,0(r3)",
           "if (!ctx.r3.u32 || !REX_LOAD_U32(ctx.r3.u32) || !REX_LOAD_U32(REX_LOAD_U32(ctx.r3.u32) + 4)) {\n"
           "\tnhl_guard_hit(4, ctx.r3.u32, 0x82E98788);\n"
           "\tgoto loc_82E988E0;\n"
           "}"),
    before(0x82E98844, "lwz r11,0(r3)",
           "if (!ctx.r3.u32 || !REX_LOAD_U32(ctx.r3.u32) || !REX_LOAD_U32(REX_LOAD_U32(ctx.r3.u32) + 4) ||\n"
           "    nhl_guard_test(4)) {\n"
           "\tnhl_guard_hit(4, ctx.r3.u32, 0x82E98844);\n"
           "\tgoto loc_82E988E0;\n"
           "}"),
]


# Site 6. sub_82BD23F0 (offline 32-team league draft, 0.32.x-0.33.2: 5 reports, perellzy x2, selectahpat x2, c_lef):
# the same missing team source as site 1, one call later. Right after "[null-guard] site 1 ... league draft: no
# team source" and the team-for-side setter's "no team source; not told", for an id below 20001 it asks the
# front-end service u32[0x83BD0974] (sub_829C3B58) +24 for the team source and calls its +68(id) with no check:
# address 0 (abort, guest lr 82BD259C). With no source (or no +68) the count stays 2, the value the function itself
# uses for ids of 20001 and up (li r30,2 at 82BD2568), and the rest runs from 82BD25A0.
SITE_TEAM_SOURCE_COUNT = [
    before(0x82BD2588, "lwz r11,0(r3)",
           "if (!ctx.r3.u32 || !REX_LOAD_U32(ctx.r3.u32) || !REX_LOAD_U32(REX_LOAD_U32(ctx.r3.u32) + 68) ||\n"
           "    nhl_guard_test(6)) {\n"
           "\tnhl_guard_hit(6, ctx.r3.u32, 0x82BD2588);\n"
           "\tctx.r30.u64 = 2;\n"
           "\tgoto loc_82BD25A0;\n"
           "}",
           "no team source: count 2"),
]


# Site 7. sub_82A2F470 (Versus team select set-up, 0.32.15-0.33.2: 6 reports, ChrisThorburn x4 within 5 minutes with
# a roster save, HarryRice x2): the front-end service it took from sub_8289F5B0 on entry (stack slot 112, reloaded
# into r30 at 82A2F9CC) is asked its +32 at 82A2FA88 with no check; the 0.29.1 guard in shared/frontend/service_guard.cpp remakes
# a null service, and these reports log no "[null-guard] the front-end service ... was null", so the object held
# a vtable with no +32 (address 0: abort, guest lr 82A2FA8C; HarryRice's 0.32.15 report an access violation on the
# same load). An object whose vtable is not in the executable's data or whose +32 is not code is first replaced by
# the service the slot u32[0x83B6DD58] holds now, when that one is whole; otherwise the call answers false
# (r3 = 0), the answer that lets the set-up go on (true leaves it at 82A3000C).
SITE_VERSUS_SERVICE = [
    before(0x82A2FA74, "lwz r10,0(r30)",
           "{\n"
           "\tauto whole = [&](uint32_t o) {\n"
           "\t\tif (o < 0x40000000u || (o & 3)) return false;\n"
           "\t\tconst uint32_t vt = REX_LOAD_U32(o);\n"
           "\t\tif (vt < 0x82000000u || vt >= 0x82400000u || (vt & 3)) return false;\n"
           "\t\tconst uint32_t fn = REX_LOAD_U32(vt + 32);\n"
           "\t\treturn fn - uint32_t(REX_CODE_BASE) < uint32_t(REX_CODE_SIZE) && !(fn & 3);\n"
           "\t};\n"
           "\tconst bool test = nhl_guard_test(7);\n"
           "\tif (test || !whole(ctx.r30.u32)) {\n"
           "\t\tconst uint32_t now = REX_LOAD_U32(0x83B6DD58);\n"
           "\t\tnhl_guard_hit(7, ctx.r30.u32, 0x82A2FA74);\n"
           "\t\tif (!test && whole(now)) {\n"
           "\t\t\tctx.r30.u64 = now;\n"
           "\t\t} else {\n"
           "\t\t\tctx.r25.u64 = ctx.r11.u32 & 0xFF;\n"
           "\t\t\tctx.r3.u64 = 0;\n"
           "\t\t\tgoto guard7_answered;\n"
           "\t\t}\n"
           "\t}\n"
           "}",
           "a service with no +32: the live one, else false"),
    replace(0x82A2FA88, "bctrl",
            "ctx.lr = 0x82A2FA8C;\n"
            "REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);\n"
            "guard7_answered:",
            "label for the false answer"),
]


# Site 8. sub_827136F8 (the MemoryFramework allocation walk: each allocator in turn, its +20, until one answers a
# block). 0.31-0.33.2, 7 reports (latest colee7231 + duraglazer, 2026-12-13, both copies of one Versus match): an
# in-match write puts 0x50-byte records (NaN floats, a counter 0x13A, BDCF0000) over allocator 7's header at
# BDC60000, so its vtable reads 0; shared/runtime/heap_guard.cpp already logs it ("[heap] allocator 7 ... corrupt vtable") and
# keeps free working, but the next allocation that reached allocator 7 called address 0 (abort, guest lr 82713854 /
# 82713774). An allocator whose vtable is not in .rdata or whose +20 is not code now answers no block (r3 = 0), as a
# full allocator does, and the walk asks the next one; healthy allocators are called as before.
SITE_ALLOC_WALK = [
    replace(0x82713770, "bctrl", "if (nhl_guard_alloc_ok(base, ctx.r3.u32, ctx.ctr.u32) && !nhl_guard_test(8)) {\n\tctx.lr = 0x82713774;\n\tREX_CALL_INDIRECT_FUNC(ctx.ctr.u32);\n} else {\n\tnhl_guard_hit(8, ctx.r3.u32, 0x82713770);\n\tctx.r3.u64 = 0;\n}", "a corrupt allocator answers no block"),
    replace(0x82713850, "bctrl", "if (nhl_guard_alloc_ok(base, ctx.r3.u32, ctx.ctr.u32) && !nhl_guard_test(8)) {\n\tctx.lr = 0x82713854;\n\tREX_CALL_INDIRECT_FUNC(ctx.ctr.u32);\n} else {\n\tnhl_guard_hit(8, ctx.r3.u32, 0x82713850);\n\tctx.r3.u64 = 0;\n}", "a corrupt allocator answers no block"),
]


def changes():
    return SITE_TEAM_SOURCE_UPDATE + SITE_CAMERA_COLLECTION + SITE_PLAYER_TYPE_NAME + SITE_LOBBY_NOTIFY + SITE_TEAM_SOURCE_COUNT + SITE_VERSUS_SERVICE + SITE_ALLOC_WALK
