# RinkSide

**NHL Legacy, online again, natively on PC.** RinkSide is a native Windows port of NHL Legacy
(Xbox 360), made by static recompilation: the game's PowerPC code is translated into a real x86-64
program with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), not emulated. Around the
port, RinkSide runs its own online services, so the game's online modes work again: EASHL clubs,
Online Team Play, Versus, Hockey Ultimate Team and GM Connected leagues, plus spectating, voice
chat and a website.

> **You must provide your own legally dumped copy of the game.** RinkSide ships no game content of
> any kind. Piracy is not condoned: do not ask for, share or use illegally obtained game files.
> This project is not affiliated with or endorsed by EA or Microsoft.

## What you get

**Online**
- **EASHL and Online Team Play:** clubs, drop-in and lobby sessions (including 3-on-3), with
  dedicated game servers.
- **Online Versus** with a ranked ladder: ratings, placement games and ranks.
- **Hockey Ultimate Team:** cards, packs and the auction house.
- **GM Connected:** online franchise leagues with 32 teams, the entry draft and season rollover.
- **Spectating:** watch live matches from inside the game, or press Watch on the website.
- **Voice and text:** in-game voice chat, a global chat, friends and invites, community lobby rooms.
- **Website and Discord:** player pages, leaderboards, Discord sign-in and a Discord bot (`/status`).
- **Server updates that never end a match:** players finish their game and get an "Update ready"
  notice.

**The port**
- **Native performance:** a real Windows program, well above the console's frame rate.
- **Vulkan renderer** with AMD FidelityFX (FSR upscaling, CAS sharpening) and optional
  supersampling.
- **In-game RinkSide menu** (F1 or the controller's Guide button): graphics settings, friends,
  your profile and voice, plus an on-screen FPS counter (F2).
- **Working movies:** the intros and FMVs are decoded by a bundled `ffmpeg.exe`.
- **Mod-friendly files:** the game's archives are unpacked into a loose file tree; anything in
  `game\_mods` is used in place of the original.

**The launcher**
- **One file to install:** `RinkSide-Setup.exe` installs the launcher, which builds your game
  install from your own disc image.
- **Automatic updates** of the game and launcher, and community roster packs (current rosters and
  jerseys).
- **Remembers your language** after the first pick, so later starts skip the language screen.

## Requirements

- Windows 10 or 11, 64-bit. Linux and Steam Deck work through Proton (see
  [documentation/linux.md](documentation/linux.md)); the launcher also has a Linux build.
- A Vulkan-capable GPU.
- The [Microsoft Visual C++ Redistributable (x64)](https://aka.ms/vs/17/release/vc_redist.x64.exe)
  on Windows.
- About 10 GB of free disk space.
- **Your own dump of NHL Legacy:** a raw `.iso` of your disc, or an extracted game folder that holds
  `default.xex`.

## Getting started

1. Get `RinkSide-Setup.exe` from the RinkSide download page or a release, and run it. It installs
   the launcher and opens it.
2. On the launcher's Install page, pick your NHL Legacy `.iso` and an install folder. The launcher
   checks your `default.xex`, copies the game off the disc, unpacks its archives and downloads the
   current roster pack.
3. Sign in and press Play. The launcher keeps the game and itself up to date on every start.

The port is recompiled from one specific vanilla image of the game, so your `default.xex` is
checked by hash. A different region, a modified dump, or a dump with a title update applied will
not pass. To check a dump without installing:

```
nhl-legacy-builder verify --iso "C:\dumps\NHL Legacy.iso"
```

`nhl-legacy-builder install --iso <iso> --out <folder>` (or `--from <extracted folder>`) does the
install from a terminal.

## For developers and AI agents

Start with **[documentation/README.md](documentation/README.md)**. It maps every part of the
repository: architecture, the build, how reverse engineering and hooking work (with an index of
every game function the code touches), the game, online and renderer code, the servers, the
launcher, the tools, testing and deployment. Rules for agents are in [AGENTS.md](AGENTS.md).

| Folder | What it is |
|---|---|
| `src/` | The host program and the hooks into the recompiled game: online play, spectating, netplay, UI, chat and voice |
| `renderer/`, `gpu/` | The Vulkan renderer, the in-game RinkSide menu and overlays |
| `sdk/` | Patches applied to the pinned ReXGlue SDK |
| `generated/` | The recompiled game code, made by `rexglue codegen` from your `default.xex` (not in git) |
| `tools/blazeserver/` | The Blaze server (C#): sign-in, matchmaking, clubs, Ultimate Team, game sessions |
| `tools/zamboni/` | The dedicated game-server relays and the Ultimate Team service (C#) |
| `tools/matchserver/` | The match server (Python): accounts, ratings, the game tunnel, website, GM Connected |
| `tools/rinkside-rs/` | The Rust ports of the servers (match server, Blaze, relay), the relay orchestrator, the data tools and their test harnesses |
| `tools/deploy/` | Production and staging installers, blue/green Blaze deploys |
| `tools/content/`, `tools/codegen/` | The roster, art and music pipeline; the generators whose output is committed under `src/` |
| `tools/tests/`, `tools/analysis/`, `tools/re/` | Test harnesses; rig and bench output readers; reverse-engineering helpers |
| `scripts/build/`, `scripts/e2e/` | Build scripts; the end-to-end game rigs |
| `release/` | Cutting a release: build, package, publish |
| `documentation/` | Reference documentation for developers and agents |

The launcher, setup and installer live in their own repository,
[b9llach/rinkside-launcher](https://github.com/b9llach/rinkside-launcher); a release builds the commit
`release/launcher.ref` pins.

**Building the game** (Windows: Visual Studio 2022 Build Tools, LLVM/Clang 20+, CMake 3.25+,
Ninja, the Vulkan SDK). Set up a machine with [documentation/bootstrap.md](documentation/bootstrap.md): it fetches and patches
the SDK (`scripts\build\setup_sdk.ps1`), builds it, and runs codegen on your own `default.xex`. Then:

```bat
:: optimized build, from the repo root
scripts\build\_build_vk_opt.bat configure
scripts\build\_build_vk_opt.bat
```

The servers need the .NET 8 SDK (Blaze, relays), Python 3.12 (match server) and Rust (the Rust
servers, the orchestrator and the launcher). How to run, test, release and deploy each part is in
[documentation/workflows/testing-and-rigs.md](documentation/workflows/testing-and-rigs.md),
[documentation/launcher-and-release.md](documentation/launcher-and-release.md) and
[documentation/workflows/deploy-and-operations.md](documentation/workflows/deploy-and-operations.md).

## Legal

You must own NHL Legacy and dump your own copy. No game assets are included or distributed with
this project, and none will be provided. This is a fan preservation and portability effort, not
affiliated with or endorsed by EA or Microsoft. See `THIRD-PARTY-NOTICES.txt` in a release for the
licenses of bundled components.
