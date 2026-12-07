"""Crash guards that need one instruction inside a game function changed (tools/codegen/guard_patch_gen.py).

A guard that only wraps a function can check its arguments; a null loaded halfway through (after a guest call that
must run exactly once) needs the function's own code with a check at that instruction. tools/codegen/guard_patch_gen.py
copies each function listed here out of generated/default/*.cpp, applies the change and emits it as
guarded_sub_X in src/guard_patched.gen.cpp. src/guard_patches.cpp owns the REX_FUNC(sub_X) (or the existing hook
calls guarded_sub_X in place of __imp__sub_X) and turns the copies off with NHL_GUARD_PATCHES=0.

Each change checks the instruction it replaces, so another game build or recompiler output stops the script.
The C++ may use nhl_guard_hit(site, value, lr): logs (8 times per site) and returns true; and nhl_guard_test(site):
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
# string hash faulted. The same fix as sub_829D2918's (src/null_guards.cpp): a type past its table shows as 0.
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


def changes():
    return SITE_TEAM_SOURCE_UPDATE + SITE_CAMERA_COLLECTION + SITE_PLAYER_TYPE_NAME + SITE_LOBBY_NOTIFY
