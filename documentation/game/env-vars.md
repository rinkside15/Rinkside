# Environment variables (NHL_*) read by the game

Every `NHL_*` name that `src/` and `renderer/` read through `std::getenv` (or the small wrappers around it:
`EnvU32` in `src/netplay.cpp`, `Flag` in `src/chat.cpp`, `Env` in `src/sim_sync_jobs.cpp`, `GetEnvironmentVariableA` in
`src/vp6_bridge.cpp`), with its effect and file. The game reads each variable once, usually into a `static const`, so
set it before launching. Context for the probes is in [probes-and-diagnostics.md](probes-and-diagnostics.md).
`gpu/` (high-cut renderer hooks, outside this doc's scope) has more `NHL_HIGHCUT_*`, `NHL_ANIM_CAPTURE`, `NHL_D3D9_TAP`,
`NHL_DRAW_TAP` names that are not listed here.

## Where is ...

| Concept | Section |
|---|---|
| Convention: what counts as "set" | "Conventions" |
| Launcher-provided variables (identity, server, version) | "Identity, server and launcher" |
| Frame pacing, CPU, input, boot, display | "Performance, pacing and display" |
| Vulkan backend (`NHL_VK_*`) and renderer-level dev toggles | "Vulkan backend" and "Renderer: capture, replay and the D3D12 beta path" |
| Netplay (`NHL_NETPLAY_*`), determinism (`NHL_DET_*`) | "Lockstep netplay and determinism" |
| Online, observer, spectating | "Online, observer and spectating" |
| Audio probes | "Audio and voice" |
| Names that look like env vars but are not | "Not environment variables" |

## Conventions

- "On" depends on the call site; the common patterns are `v && *v && *v != '0'` (set, non-empty, not `0`),
  `std::getenv(name) != nullptr` (any value, even empty, turns it on), and default-ON switches that only the value `0`
  disables. The Effect column says which applies where the code is explicit; otherwise set it to `1`.
- Files named in the last column are repo-relative; `renderer/core/nhl_command_processor.cpp` is abbreviated `cp.cpp`,
  `renderer/core/nhl_vk_backend.cpp` is `vk_backend.cpp`, `src/nhllegacy_app.h` is `app.h`.
- (unknown) means the variable is read but its purpose is not stated near the read.

## Identity, server and launcher

| Env var | Effect | File |
|---|---|---|
| `NHL_PROFILE_NAME` | Display name / player-1 profile name and the Live gamertag base (online XUID derived from it); the launcher passes the account username. Also read by chat, voice, rating card, branding | `src/profile.cpp`, `src/account.cpp`, `src/chat.cpp`, `src/branding_assets.cpp`, `src/voice.cpp`, `src/online/online.cpp`, `renderer/core/nhl_chat_overlay.cpp`, `renderer/core/nhl_rating_card.cpp` |
| `NHL_PROFILE_ID` | Stable account name hashed (FNV-1a of the lowercased name) into the profile id, so a username change keeps the profile | `src/profile.cpp`, `src/online/online.cpp` |
| `NHL_MATCH_SERVER` | Match server base URL (launcher passes its configured server); fallback `https://<NHL_ONLINE_SERVER>` for name tags | `src/account.cpp`, `src/name_tags.cpp`, `src/online/spectate_remote.cpp` |
| `NHL_ACCOUNT_TOKEN` | Launcher session token; with `NHL_MATCH_SERVER` makes `account::Available()` true | `src/account.cpp`, `src/online/spectate_remote.cpp` |
| `NHL_ONLINE_TICKET` | Launcher game ticket; sent in the tunnel HELLO and as header `X-RinkSide-Ticket` | `src/online/online.cpp` |
| `NHL_RINKSIDE_VERSION` | Release version string from the launcher; used by the update check and crash reports (not set = not started by a release launcher) | `src/chat.cpp`, `src/crash_report.cpp` |
| `NHL_RINKSIDE_PLATFORM` | Platform tag sent with the update check | `src/chat.cpp` |
| `NHL_UPDATE_POLL_S` | Dev/test rigs: seconds between update asks instead of 60 | `src/chat.cpp` |
| `NHL_CHAT` | `0` turns in-game chat off (default on) | `src/chat.cpp` |
| `NHL_CHAT_ECHO` | `1`: offline test, the chat box is available without an online session | `src/chat.cpp` |
| `NHL_CHAT_ECHO_LOG` | `1` with `NHL_CHAT_ECHO=1`: each echoed line is logged as shown, hex UTF-8 (`[chat] echo shown <hex>`), for `scripts/e2e/chat_accents.ps1`; real chat is never logged | `src/chat.cpp` |
| `NHL_LOBBY_PICTURES` | `0` turns lobby profile pictures off | `src/lobby_pictures.cpp` |
| `NHL_LOBBY_PICTURES_LOG` | Any: log each name's box, draw state and covered check; the player cards' squares and what covers them | `src/lobby_pictures.cpp` |
| `NHL_KONAMI_LOG` | `1` logs each D-pad / B / A press the Konami code watcher takes in (`[konami] pad <n> pressed <U/D/L/R/B/A>`) | `src/konami.cpp` |
| `NHL_SCORER_BG_SHEET` | `1` draws every player card background at once (scorer card + lobby card) and logs their vertex counts | `renderer/core/nhl_scorer_banner.cpp` |
| `NHL_CARD_BACKGROUNDS` | `0` turns the player card backgrounds on the online player cards off | `src/lobby_pictures.cpp` |
| `NHL_LOBBY_PICTURES_TEST` | `[*]<label>[=<picture url>][,...]`: offline test, treat these menu labels as players (`*` = verified) | `src/lobby_pictures.cpp` |
| `NHL_NAME_TAG_TEST` | `<rrggbb>[,<rrggbb>]`: style every indicator label with this colour and optional glow (offline rendering check) | `src/name_tags.cpp` |
| `NHL_NAME_TAG_GLOW` | `0` turns the name-tag halo off | `src/name_tag_hooks.cpp` |
| `NHL_NAME_TAG_HOLD_MS` | Milliseconds name tags stay before fading (default 3000; 0 = the game's own fade) | `src/name_tag_hooks.cpp` |
| `NHL_NAME_TAG_PROBE` | Any: log where name / gamertag label textures are bound | `src/name_tag_hooks.cpp` |
| `NHL_NAME_TAG_SHOTS` | Any, with `NHL_DEV_PAD`: appends `shot nametag_N_<tag>` commands to the pad file to screenshot the first frames that draw labels | `src/name_tag_hooks.cpp` |
| `NHL_RATING_CARD_TEST` | Any: show the latest counted ranked game's rating card immediately (preview) | `renderer/core/nhl_rating_card.cpp` |
| `NHL_SCORER_BANNER` | `0`: no EASHL scorer banner | `src/scorer_banner.cpp` |
| `NHL_SCORER_BANNER_TEST` | `<gamertag>`: a scorer banner for that player every 20 s (preview) | `src/scorer_banner.cpp` |
| `NHL_SCORER_BANNER_ANYMODE` | `1`: the scorer banner in every mode for any scorer (offline tests show NHL players' names) | `src/scorer_banner.cpp` |
| `NHL_SCORER_BANNER_LEVEL` | `<n>`: every scorer card shows level n; `cycle`: 1, 20, 40, 60, 80, 100 in turn (badge previews) | `src/scorer_banner.cpp` |
| `NHL_LEVEL_BADGE_SHEET` | `1`: the overlay draws every tier's level badge in a grid (previews, screenshots) | `renderer/core/nhl_level_badge.cpp` |
| `NHL_SCORER_BANNER_TEST_SECONDS` | `<n>` (at least 3): seconds between `NHL_SCORER_BANNER_TEST` cards (default 20) | `src/scorer_banner.cpp` |
| `NHL_SCORER_BANNER_BG` | `<id>`: every scorer card in that background; `cycle`: the next background each card | `renderer/core/nhl_scorer_backgrounds.cpp` |
| `NHL_SCORER_BANNER_DEBUG` | `1`: a red dot on the scorer's projected head and a green one on the card's anchor (placement checks) | `renderer/core/nhl_scorer_banner.cpp` |
| `NHL_SCORER_CARD_PROGRESS` | `games,wins,goals,assists,points[,level,level_xp,level_next]`: the F1 Profile tab's level row and scorer card picker's challenge progress shown instead of the server's line (tests; what is unlocked still comes from the match server once it answers) | `renderer/core/nhl_overlay.cpp` |
| `NHL_HUD_TEXT_LOG` | Any: log every distinct text a UI field is laid out with (`[hud-text]`, text, box, font), for finding UI text | `src/lobby_pictures.cpp` |
| `NHL_LIVE_SCORE_LOG` | `1`: log each new score or period of the live board (offline too) | `src/live_score.cpp` |
| `NHL_SCHEDULE_OFFLINE` | `1`: favourite-team schedule fetch is skipped | `src/favorite_schedule.cpp` |
| `NHL_FAVORITE_TILE_TRACE` | `1`: favourite-team tile `[favorite-tile]` trace (capped at 256 events) | `src/favorite_team_probe.cpp` |
| `NHL_SPECTATE_UI` | `0`: serve the stock movies instead of the spectator front end assets | `src/branding_assets.cpp` |
| `NHL_MENU_CLOCK` | `<x>`: guest clock speed while the RinkSide menu covers the native one (default 4, `1` off) | `renderer/core/nhl_overlay.cpp` |
| `NHL_MENU_REPEAT` | `<n>`: frontend update and ION script steps per call while the RinkSide menu covers the native one (default 4, `1` off) | `renderer/core/nhl_overlay.cpp`, `src/menu_probe.cpp` |
| `NHL_TITLE_PRELOAD` | `0`: the title waits for the player's START instead of taking it for controller 1 and loading the main menu behind the RinkSide title | `src/menu_kbm.cpp` |
| `NHL_MENU_SPEED` | `0`: serve the stock movies instead of the menu-speed patched ones | `src/branding_assets.cpp`, `src/menu_speed_assets.inc` |
| `NHL_BRANDING_SKIP` | Comma list (e.g. `teamselect,autosave`): leave those archives unpatched | `src/branding_assets.cpp` |
| `NHL_BUTTON_ICONS` | `playstation` (or `ps`) / `xbox`: force the menus' button icons; unset, a connected Sony controller decides | `src/ps_buttons.cpp` |
| `NHL_PS_BUTTONS_DUMP` | `<dir>`: also write every button icon file served redrawn for a PlayStation controller there (`scripts/e2e/ps_button_icons.ps1`) | `src/ps_buttons.cpp` |
| `NHL_BRANDING_DUMP` | `<dir>`: write every arena file the game would serve redrawn (`PatchArenaTextures`) under that directory | `src/branding_assets.cpp` |

## Performance, pacing and display

| Env var | Effect | File |
|---|---|---|
| `NHL_FPS_CAP` | `<fps>` or `-1`: guest frame-rate cap (overrides the saved `fps_cap` setting); `0` = Console (60 fps in play, 30 in menus). A cap is a frame limiter: a late frame is shown as soon as it is ready, not at the next vblank | `src/frame_pacing.cpp` |
| `NHL_EARLY_VBLANK` | `0` disables firing a guest vblank as soon as a flip is queued when uncapped or frame-limited (default on) | `src/frame_pacing.cpp` |
| `NHL_FRAME_LIMITER` | `0` caps by the vblank again (a frame that misses its vblank waits a whole extra one; Console = the game's own 60 Hz pacing) instead of the frame limiter (default on) | `src/frame_pacing.cpp` |
| `NHL_MENU_UNCAPPED` | `1`: uncapped menus run at full uncapped rate (old behaviour) instead of waiting 7 of the 1000 Hz vblanks per frame (~143 fps) | `src/frame_pacing.cpp` |
| `NHL_GPU_POLL_SLEEP` | `0` keeps the pause-only spin in the D3D GPU wait poll (`sub_827E2BC8`); default spins 50 us then sleeps 100 us between polls | `src/frame_pacing.cpp` |
| `NHL_PRESENT_AHEAD` | Max guest swaps not yet shown before the command processor waits (default and minimum 1) | `renderer/core/nhl_present_pacing.h`, `vk_backend.cpp` |
| `NHL_FRAME_CSV` | `<file>`: one line per frame (`frame,t_ms,frame_ms,draws`), buffered, written once a second | `vk_backend.cpp` |
| `NHL_PIN_PCORES` | `0`/`off`/`false`/`no` disables pinning the process to P-cores on Intel hybrid CPUs (default on) | `src/cpu_affinity.cpp`, `app.h` |
| `NHL_TIMER_RESOLUTION` | `0` skips the Windows timer-resolution request | `src/cpu_affinity.cpp`, `app.h` |
| `NHL_FAST_BOOT` | `<speed>` > 1: scale the guest clock until the main menu background asset opens | `src/fast_boot.cpp` |
| `NHL_NO_TASKBAR_FLASH` | Any non-empty value other than `0` disables online match/loading taskbar flashes | `src/attention.cpp` |
| `NHL_FREELIST_LOCK` | `global` restores the old global-lock path for the allocator atomics (default lock-free hooks) | `src/freelist_lock.cpp` |
| `NHL_INPUT_POLL_MS` | Milliseconds a pad poll answer is reused (default 4; 0 = every call) | `src/input_block.cpp` |
| `NHL_PAD_TUNING_LOG` | `1`: log each changed pad 0 sample, raw -> tuned by the advanced controller settings | `src/pad_tuning.cpp` |
| `NHL_INPUT_FOCUS` | `1`: only the copy whose window is in front reads the real controller (two local copies) | `src/input_block.cpp`, `src/dev_pad.cpp` |
| `NHL_COMPOSITE_READBACK` | `0` disables the helmet/glove composite fix that forces `readback_resolve=full` during equipment composites | `src/composite_readback.cpp` |
| `NHL_CAM_LOCK` | `0` disables the camera director lock | `src/camera_director_lock.cpp` |
| `NHL_SO_CAM_ORIG` | Any: keep the game's own shootout-camera orientation (comparison) | `src/shootout_camera.cpp` |
| `NHL_AUDIO_MAXQFRAMES` | Audio queue depth in frames (default 16 on the Vulkan path; SDK clamps 4-64) | `app.h` |
| `NHL_DISCORD` | `0`/`1`: Discord Rich Presence off/on, over the `discord_presence` setting | `src/discord_presence.cpp` |
| `NHL_DISCORD_APP_ID` | Discord application id for Rich Presence (else asked from the match server, `/api/discord/app`) | `src/discord_presence.cpp` |
| `NHL_DISCORD_LOG` | `1`: log each Rich Presence activity and Discord's replies (`[discord]`) | `src/discord_presence.cpp` |
| `NHL_DEV_OVERLAYS` | `1` keeps the SDK developer overlays (F3 debug, F4 settings, backtick console) and shows the overlay's Developer page | `app.h`, `renderer/core/nhl_overlay.cpp` |
| `NHL_CPU_SAMPLE` / `NHL_CPU_SAMPLE_SECONDS` / `NHL_CPU_SAMPLE_STACKS` | Built-in CPU sampler (delay s / window s, default 20 / stack thread names, default `GPU Commands`) | `src/cpu_sampler.cpp` |
| `NHL_PGO_DUMP_AFTER` | PGO builds only (`NHL_PGO_INSTRUMENT`): seconds, then write the profile and hard exit | `app.h` |

## Vulkan backend

`NHL_VK_BACKEND` is defaulted to `1` in `OnPreSetup` of `app.h` unless it or `NHL_VK_BACKEND_OFF` is set (`_putenv_s`).

| Env var | Effect | File |
|---|---|---|
| `NHL_VK_BACKEND` | Selects the Vulkan graphics system (`NhlVkGraphicsSystem`); default on; also gates the enhancements overlay | `app.h` |
| `NHL_VK_BACKEND_OFF` | `1` forces the legacy D3D12 path (GPUs without fragment shader interlock) | `app.h` |
| `NHL_VK_RT_PATH` | `fbo` (default, host render targets) or `fsi` (EDRAM emulation via fragment shader interlock); `fsi` skips `execute_unclipped_draw_vs_on_cpu` | `app.h` |
| `NHL_CLEAR_PAGE_STATE` | `1` turns the frame-end page-state refresh back on (`clear_memory_page_state`; default off) | `app.h` |
| `NHL_VK_NO_VSYNC` | Any: vsync off (uncapped present; perf measurement) | `app.h` |
| `NHL_VK_PRESENT_IMMEDIATE` | Any: do not prefer mailbox present mode (restores immediate for A/B) | `app.h` |
| `NHL_VK_NO_READBACK` | Any: disable the resolve readback fix (A/B) | `app.h` |
| `NHL_VK_READBACK_MODE` | `full`, `fast` or `some` (default `some`) for `readback_resolve` | `app.h` |
| `NHL_VK_READBACK_DUMP_DIR` | Test aid: the SDK writes each equipment composite readback (while `readback_resolve_ignore_size_gate` is on) to `<dir>/rbNNNN_<addr>_f<fmt>_p<pitch>_h<height>.bin`, tiled guest bytes; read by `scripts/e2e/composite_readback_compare.py` | `sdk/rexglue-vk-resolution-scale-1-5x.patch` |
| `NHL_VK_READBACK_MAX_LEN` | Byte threshold for the size-gated readback (defaulted to 3000000 by `_putenv_s`; 0 disables the gate); honoured by the SDK | `app.h` |
| `NHL_VK_WINDOW` | `<w>x<h>`: window size for test rigs, whatever the launcher saved | `app.h` |
| `NHL_MUTE` | `1`: silence to the speakers (SDK `audio_mute`, voice output marked silent); the game's audio still runs and is timed as usual. Every script that starts the game sets it unless already set (`NHL_MUTE=0` to hear test copies) | `app.h`, `voice_wasapi.cpp` |
| `NHL_HEADLESS` | `1`: the window is cloaked by DWM (still composed and painted, so the overlay and presents run as usual; off-screen windows are never painted), has no taskbar button and is never activated (`WH_CBT` and `WH_CALLWNDPROCRET` hooks installed before the SDK creates it). For pad-driven rigs: scripts that bring the game to the front for keyboard input do not work with it | `headless.cpp` |
| `NHL_VK_FULLSCREEN` | `0` windowed, `1` borderless, `2` fullscreen | `app.h` |
| `NHL_VK_MONITOR` | Monitor index | `app.h` |
| `NHL_VK_SS` | Internal-resolution supersampling scale (overrides the saved setting; cap 2); `1.5` = 1080p render (1.5x) | `app.h` |
| `NHL_VK_SS_ALLOW_UNSAFE` | Any: lift the 2x supersampling cap to 4 (developers only; >4 GB buffer fault) | `app.h` |
| `NHL_VK_SHADOW_FILTER` | `1`/`t`/`T` on: bilinear shadow filtering (overrides saved setting) | `app.h` |
| `NHL_VK_SHADOW_BLUR` | Extra depth blur passes 0-4 (overrides saved setting) | `app.h` |
| `NHL_VK_DIAG_FILE` | `<path>`: re-read draw experiments about once a second; tokens `addr=<hex> dims=<w>x<h> blend alphatest dxt3 noatoc log` | `vk_backend.cpp` |
| `NHL_VK_DRAWLOG` | Any: per-frame counts of draws enabling alpha-test and diagnostic inventory (enables `diag_active_`) | `vk_backend.cpp` |
| `NHL_VK_SKIP_DXT3` | Any: skip DXT3 draws (experiment) | `vk_backend.cpp` |
| `NHL_VK_SKIP_ALPHATEST` | Any: skip alpha-test draws (experiment) | `vk_backend.cpp` |
| `NHL_VK_SKIP_BLEND` | Any: skip blended draws (experiment) | `vk_backend.cpp` |
| `NHL_VK_SKIP_ADDR` | `<hex>`: skip draws binding that texture address | `vk_backend.cpp` |
| `NHL_VK_NET_SKIP` | Any: skip the "net" target (DXT3 drawn with alpha-to-coverage, or the draw binding `NHL_VK_NET_ADDR`) | `vk_backend.cpp` |
| `NHL_VK_NET_NOBLEND` | Any: draw the net target without blending | `vk_backend.cpp` |
| `NHL_VK_NET_ADDR` | `<hex>` net texture address (default `0x191CB000`) | `vk_backend.cpp` |
| `NHL_VK_NET_REF` | Float: alpha-test reference override for the net | `vk_backend.cpp` |
| `NHL_VK_NET_FORCE_AT` | Float: force alpha-test with this reference on the net | `vk_backend.cpp` |
| `NHL_VK_NO_ATOC_FIX` | Any: disable the alpha-to-coverage emulation (the rink net renders opaque on the FSI path without it; default fix on) | `vk_backend.cpp` |
| `NHL_VK_ATOC_REF` | Float cutoff for the alpha-to-coverage emulation (default 0.5) | `vk_backend.cpp` |
| `NHL_HOTKEY_CAPTURE` | `1`: F9 toggles a streaming GPU capture into `gpu_trace/scene_NN/<title>_stream.xtr` | `cp.cpp`, `vk_backend.cpp` |

## Lockstep netplay and determinism

See [simulation-and-netplay.md](simulation-and-netplay.md) for the design. Netplay is off unless `NHL_NETPLAY` is set.

| Env var | Effect | File |
|---|---|---|
| `NHL_NETPLAY` | `host` (listen) or `join:<ip>` | `src/netplay.cpp`, `src/netplay_hooks.cpp`, `app.h` |
| `NHL_NETPLAY_PORT` | UDP port (default 47700) | `src/netplay.cpp` |
| `NHL_NETPLAY_DELAY` | Input delay in frames (default 3) | `src/netplay.cpp` |
| `NHL_NETPLAY_HASH_EVERY` | Desync check period in frames (default 60, 0 = off) | `src/netplay.cpp` |
| `NHL_NETPLAY_HASH_RANGES` | Hex guest ranges `begin-end,...` to hash (default all but the `0x7xxxxxxx` thread stacks) | `src/netplay.cpp` |
| `NHL_NETPLAY_HASH_FROM` / `NHL_NETPLAY_HASH_TO` | Limit checks (and dumps) to a frame window | `src/netplay.cpp` |
| `NHL_NETPLAY_DUMP` | Any: write per-64 KiB page hashes on every check | `src/netplay.cpp` |
| `NHL_NETPLAY_RAW` | Hex ranges: write raw bytes on every check | `src/netplay.cpp` |
| `NHL_NETPLAY_CLOCK` | `quantized` (default), `strict`, `loose`, `off`: how guest time derives from the frame number | `src/netplay.cpp` |
| `NHL_NETPLAY_FPS` | Guest frames per second of virtual time (default 30, clamped 1-60) | `src/netplay.cpp` |
| `NHL_NETPLAY_PAD` | `none` (idle pad) or `replay:<file>` (feed a recording) | `src/netplay.cpp` |
| `NHL_NETPLAY_RECORD` | `<file>`: append `frame buttons lt rt lx ly rx ry` per frame | `src/netplay.cpp` |
| `NHL_NETPLAY_POLL_LOG` | Any: log every guest pad poll as run-length records | `src/netplay.cpp` |
| `NHL_NETPLAY_SHOT_EVERY` | `<n>`: every n frames write the presented image | `src/netplay.cpp` |
| `NHL_DET_RNGSEED` | `<u32>`: pin the guest RNG boot seed (hook of `sub_82775F68`); also `src/dev_bench_seed.cpp` mentions it | `src/netplay_hooks.cpp` |
| `NHL_DEV_BENCHSEED` | `<u32>`: re-seed the main RNG every A tick so benchmarks replay the same match | `src/dev_bench_seed.cpp`, `src/dev_pad.cpp`, `src/online/probe.h` |
| `NHL_DET_TICKCLOCK` | `1`: force guest ns stopwatch to sim ticks; `0`: force off. Default off (online-by-default deferred pending live-observer tick rebase). | `src/det_clock.cpp` |
| `NHL_SCRIPT_CLOCK_MATCH_RESET` | `0`: the script clock keeps its state across matches, as before 0.31.2 (rig contrast) | `src/det_clock.cpp` |
| `NHL_TEST_SCRIPT_HISTORY` | Rig only: the first match load sees the script clock and stream index of a copy that had played a match to `<index>` | `src/det_clock.cpp` |
| `NHL_DET_SCRIPTCLOCK` | `0` forces off; any other non-empty value forces the ScriptsManager-only stream-index clock on. Default enabled with `NHL_ONLINE`, but applied only while the active input queue is the OCUQ. Other queues keep wall time. Explicit `1` forces the old unconditional behavior (diagnostic; can freeze presentations). | `src/det_clock.cpp` |
| `NHL_DET_CAMGATE` | `1`/`0` forces the cut-in camera input gate on/off (default on when `NHL_ONLINE` is set) | `src/sim_camera_gate.cpp`, `src/camera_director_lock.cpp`, `src/online/observer.cpp` |
| `NHL_CAMGATE_RELEASE` | `0` turns off the cut-in gate's shared release (on by default in online team games: the gate opens once every copy's own camera has ended the cut-in) | `src/sim_camera_gate.cpp` |
| `NHL_DET_SIMRNG` | `0` disables per-A-tick re-seeding of the main RNG in online matches (default on online) | `src/sim_rng.cpp` |
| `NHL_DET_SYNCJOBS` | `1`: run every EA::Jobs job kicked inside a live sim pass on the sim thread | `src/sim_sync_jobs.cpp` |
| `NHL_DET_PASS_TIMER` | `1`: log sim-pass wall time and sim-thread CPU cycles | `src/sim_sync_jobs.cpp` |
| `NHL_DEV_PAD` | `<command file>`: scripted pad 0 (commands in [probes-and-diagnostics.md](probes-and-diagnostics.md)); the game takes the file by renaming it to `<file>.taken` and deletes that | `src/dev_pad.cpp` |
| `NHL_DEV_PAD_REAL` | `1`: merge the real controller back in with the scripted pad | `src/dev_pad.cpp`, `src/online/observer_walk.cpp` |
| `NHL_OT_TEST_PENALTY` | Any: overtime starts as if the away team took a penalty (test) | `src/overtime.cpp` |
| `NHL_OT_TEST_START` | Any: play with the overtime strength from the first time lines are chosen (test) | `src/overtime.cpp` |
| `NHL_3V3_TRACE` | `1`: log each 3 on 3 line set and each change of who is on the ice and in the box (`[3v3] ice:`); in Club Rules off Team Play lobby sessions `[lines] ice:` from the team's on-ice slots, on a change and every 1200 A ticks | `src/overtime.cpp` |
| `NHL_3V3_TEST_PENALTIES` | `<team><team>...` (0 home, 1 away): call a minor at each of the next stoppages (test). `<team>:<n>` calls it on roster skater `n` (a human's or a CPU's); `g<team>` is a power-play goal by that team in live play (`sub_8331AB60(team, 1)`: the other team's shortest penalty ends) | `src/overtime.cpp` |
| `NHL_3V3_TEST_LIVE` | `1`: the live-play `NHL_3V3_TEST_PENALTIES` events (`g<team>` goals) in any offline match, not only 3v3 / Team Play lines (`scripts/e2e/pwhl_check.ps1`). Ignored in an online game | `src/overtime.cpp` |
| `NHL_PWHL_RULES` | `<mask>` (1 Jailbreak, 2 No Escape, 4 high-sticking the puck): plays those PWHL rules whatever Play Now sent (dev/rigs). Still offline only: no effect in an online game, netplay or spectating. Each rule action logs `[pwhl] rule ...` | `src/pwhl/pwhl.cpp` |
| `NHL_3V3_TEST_GAP` | Ticks of penalty clock between test penalties (default 1200) | `src/overtime.cpp` |
| `NHL_3V3_TEST_ROSTER` | Roster skater index to call test penalties on | `src/overtime.cpp` |
| `NHL_3V3_TEST_DELAYED` | `1`: call the `NHL_3V3_TEST_PENALTIES` in live play (a delayed penalty, boxed at its whistle) instead of at stoppages; also in Club Rules off Team Play lobby sessions | `src/overtime.cpp` |
| `NHL_3V3_TEST_SECONDS` | Length of EASHL 3 on 3 penalties in game-clock seconds instead of 60 (test: overlapping penalties) | `src/overtime.cpp` |
| `NHL_3V3` | `1` forces EASHL 3 on 3 mode (dev, any mode) | `src/online/three_on_three.cpp`, `src/online/online.h` |
| `NHL_COOP_VERSUS` | `0` turns co-op Play a Friend off (both friends on one side vs the CPU) | `src/online/match_rules.cpp` `CoopVersus` |
| `NHL_3V3_OUTDOOR_ICE` | `0` turns off the outdoor-ice behaviour of 3 on 3 (`ThreeOnThreeOutdoorIce()`; its details are (unknown) here) | `src/online/three_on_three.cpp` |

## Online, observer and spectating

See [../online/client-online.md](../online/client-online.md) and [../online/spectating.md](../online/spectating.md).

| Env var | Effect | File |
|---|---|---|
| `NHL_ONLINE` | Any: enable native online (everything else inert otherwise) | `src/online/online.cpp`, `src/crash_report.cpp`, `src/profile.cpp`, `src/sim_camera_gate.cpp`, `src/sim_rng.cpp`, `src/online/spectate_remote.cpp` |
| `NHL_ONLINE_SERVER` | Blaze server host (IPv4 or name); every `*.ea.com` lookup resolves here (default 127.0.0.1) | `src/online/online.cpp`, `src/name_tags.cpp` |
| `NHL_ONLINE_IP` | This console's address as peers see it (two local copies use 127.0.0.2 / 127.0.0.3) | `src/online/online.cpp`, `src/online/c1_capture.cpp`, `src/online/observer_feed.cpp` |
| `NHL_ONLINE_TRACE` | `1`: log network/Live diagnostics; `2` includes per-packet calls | `src/online/online.cpp` |
| `NHL_ONLINE_TUNNEL` | `<host>:<port>` of the server's game tunnel; peer traffic goes through it | `src/online/online.cpp` |
| `NHL_ONLINE_FRIENDS` | Dev/test: `Name1,Name2` shown online as friends | `src/online/online.cpp` |
| `NHL_FIND_STRING` | Dev: `<text>` logs where the game image holds that text | `src/online/online.cpp` |
| `NHL_TUNNEL_DUMP` | `1`: log the first packets of each ProtoTunnel virtual connection (hook `sub_82595D48`) | `src/online/online.cpp` |
| `NHL_PROBE` | `1`: Phase 0B probe build (press latency, sim CPU per tick, fine digest per confirmed tick, stats upload) | `src/online/probe.cpp`, `src/online/probe_digest.cpp`, `src/online/c1.h`, `src/online/observer.cpp` |
| `NHL_PROBE_INPUT_TRACE` | `1` with `NHL_PROBE=1`: first 32 live A ticks per match log game time, index, main-RNG hash and raw OCUQ input record; off by default | `src/online/probe_digest.cpp` |
| `NHL_C1_AGREE` | `0` turns off faceoff agreement (default on) | `src/online/c1_capture.cpp` |
| `NHL_C1_DIR` | Directory for C1 faceoff checkpoint files | `src/online/c1_capture.cpp`, `src/online/observer_join.cpp` |
| `NHL_C1_TEST_SKEW` | `<hexaddr>[:<hexmask>]`: test skew of the gameplay LCG at a tick | `src/online/c1_capture.cpp` |
| `NHL_LIVE_JOIN` | `0` turns off the observer's live join at a faceoff (default on) | `src/online/observer_join.cpp` |
| `NHL_OBSERVER` | `1`: this copy is an observer (spectator copy) | `src/online/observer*.cpp`, `src/online/spectate_remote.cpp` |
| `NHL_OBSERVER_MODE` | `teamplay` (default), `versus`, `hut`: menu path the observer walks | `src/online/observer_session.cpp`, `observer_walk.cpp`, `observer_versus.cpp`, `observer.h` |
| `NHL_OBSERVER_TOKEN` | Token from Blaze's mint call | `src/online/observer_session.cpp`, `observer_walk.cpp`, `rink_feed.cpp` |
| `NHL_OBSERVER_STREAM` | `<ip:port>` of the relay's observer TCP port | `src/online/observer_session.cpp`, `observer_feed.cpp` |
| `NHL_VERSUS_REPEAT` | `0` turns the Versus relay repeat off (on by default; read once, this copy's setting) | `src/online/observer_versus.cpp`, `versus_repeat.cpp` |
| `NHL_VERSUS_PACE` | `0` turns the Versus/HUT relay send clock fix off (on by default; this copy's setting only, not Sim) | `src/online/versus_pace.cpp` |
| `NHL_DIRECT` | `0`: no direct path to the other player (no direct socket; Blaze then keeps the game server); `force`: game traffic goes direct whenever the direct pings answer, faster or not (rigs on one PC) | `src/online/direct_path.cpp` |
| `NHL_DIRECT_CUT_AFTER` | Rigs: `<s>` drops every direct packet both ways once direct game traffic has gone on for that long (the fallback to the tunnel) | `src/online/direct_path.cpp` |
| `NHL_RINK_FEED` | Match server base URL: observer copy also posts the live rink (puck sampling) | `src/online/rink_feed.cpp`, `src/live_score.cpp` |
| `NHL_RINK_FEED_KEY` | Key for the rink feed | `src/online/rink_feed.cpp` |
| `NHL_RINK_FEED_SCALE` | Float multiplier for every rink coordinate (default 1; e.g. 0.3048 if the units turn out to be feet) | `src/online/rink_feed.cpp` |
| `NHL_LOBBY_POSITIONS` | `0` turns off lineup position assignment and the Club Rules on goalie correction (the lineup is still logged) | `src/online/lobby_positions.cpp` |
| `NHL_HOLD_GOALIE` | `0` leaves a Team Play team's starting goalie byte as the game data has it (default: one that is not 18/19 is set to 18 before the controller pass) | `src/online/lobby_positions.cpp` |
| `NHL_TEST_TEAM_GOALIE` | Rig only: team 1's starting goalie byte is first set to this + the last number of `NHL_ONLINE_IP` (a different wrong goalie per copy) | `src/online/lobby_positions.cpp` |
| `NHL_SERVICE_GUARD` | `0` turns off the rebuild of a null front-end service (u32[0x83B6DD58]) | `src/null_guards.cpp` |
| `NHL_TEST_NULL_SERVICE` | Rig only: `1` empties the front-end service slot when Versus team select first asks for it | `src/null_guards.cpp` |
| `NHL_TEST_NULL_CONTAINER` | Rig only: the n-th sub_828C20F8 component lookup sees a null container | `src/null_guards.cpp` |
| `NHL_CONTAINER_GUARD` | `0` runs the component lookups sub_828C2048 / sub_828C20A0 / sub_828C2150 unguarded | `src/null_guards.cpp` |
| `NHL_TEST_NULL_CONTAINER_SIBLING` | Rig only: the n-th call to any of sub_828C2048 / 20A0 / 2150 sees a null container (guard off: the container is really cleared) | `src/null_guards.cpp` |
| `NHL_CAREER_INIT_GUARD` | `0` runs sub_82A4DC78 as the game has it (a career set-up may start again inside itself) | `src/null_guards.cpp` |
| `NHL_TEST_CAREER_INIT_ZERO` | Rig only: `1` clears the career set-up byte inside a set-up, so the guard's no-recursion path runs | `src/null_guards.cpp` |
| `NHL_GUARD_PATCHES` | `0` runs the original game functions in place of the guarded copies (sites 1-4, `src/guard_patched.gen.cpp`) and the series-query guard (site 5) | `src/guard_patches.cpp` |
| `NHL_TEST_GUARD_SITE` | Rig only: `<site>[:<n>]` the n-th pass through guard site 1-8 takes the guard's path (see documentation/investigations/2026-12-04/index.md and 2026-12-14/index.md) | `src/guard_patches.cpp` |
| `NHL_TEST_NEW_DRAFT` | Rig only: `1` runs a new Entry Draft (sub_82B77480 + sub_82B741E8) at the first league event of a 32-team league | `src/online/gmc_fixes.cpp` |
| `NHL_TEST_CPU_DRAFT` | Rig only, with `NHL_TEST_NEW_DRAFT`: then runs the draft day's CPU draft (sub_82B6F488: board set-up and 7 x 32 picks); see documentation/investigations/2026-12-08/index.md | `src/online/gmc_fixes.cpp` |
| `NHL_QM_SLOT_GUARD` | `0` lets QueueManager messages for a slot past 11 through (sub_8313E540) | `src/online/probe.cpp` |
| `NHL_TEST_QM_BAD_SLOT` | Rig only: the n-th received input message (type 3/4) also comes through with slot -1 and must be dropped (guard off: the real one gets slot -1, the reports' crash) | `src/online/probe.cpp` |
| `NHL_TEST_FANTASY_CANARY` | Rig only: `1` fills the fantasy draft object's old table room (+324..+14848) when it is made and logs whether anything wrote it when it is destroyed (`scripts/e2e/fantasy_draft_check.ps1`), and logs each team block's skater / goalie counts at the league set-up | `src/online/fantasy_draft_check.cpp` |
| `NHL_GMC_EMPTY_PAGE_ORG` | `0` turns off the organisation put into a GM Connected players page before it is read (an empty page marked a garbage organisation loaded) | `src/online/gmc_trace.cpp` |
| `NHL_MENU_KBM_LOG` | `1` logs each change of the keys/mouse read for the menus and each new set of buttons controller 1 gets from them (`scripts/e2e/menu_kbm_test.ps1`) | `src/menu_kbm.cpp` |
| `NHL_TEAM_SOURCE_GUARD` | `0` turns off the team-for-side native's and setter's null team-source guards (sub_82AB7010, sub_82AB7250) | `src/null_guards.cpp` |
| `NHL_TEST_NULL_TEAM_SOURCE` | Rig only: the n-th sub_82AB7010 call sees no team source | `src/null_guards.cpp` |
| `NHL_TEST_NULL_TEAM_SETTER` | Rig only: the n-th sub_82AB7250 (team-for-side setter) call sees no team source | `src/null_guards.cpp` |
| `NHL_FACEOFF_SCALE` | `0` turns off setting on-ice skaters' height scale from their height before online faceoff placement | `src/online/c1_capture.cpp` |
| `NHL_TEST_FACEOFF_SCALE` | Rig only: `<scale>[@<NHL_PROFILE_NAME>]`, that copy sets team 0's first on-ice skater's scale before the first placement | `src/online/c1_capture.cpp` |
| `NHL_TEST_FACEOFF_HEIGHT` | Rig only: `<object>:<scale>[@<NHL_PROFILE_NAME>]`, that copy takes that object's height as giving that placement scale (copies disagreeing on a human's height) | `src/online/c1_capture.cpp` |
| `NHL_LIST_GUARD` | `0` turns off the checked list walk (sub_827992A8) | `src/null_guards.cpp` |
| `NHL_TEST_BAD_LIST_LINK` | Rig only: the n-th list walk from the container iterator (return 0x8279F0B8) sees a link of 01000000 | `src/null_guards.cpp` |
| `NHL_PLAYER_TYPE_GUARD` | `0` turns off the player-type range check (sub_829D2918) | `src/null_guards.cpp` |
| `NHL_TEST_PLAYER_TYPE` | Rig only: every player type the league screens show reads `<n>` (with the guard off too) | `src/null_guards.cpp` |
| `NHL_CPU_FILL_SEED` | `0` turns off the per-place seeding of the EASHL CPU fill (each CPU player's generator draws then follow every earlier place's, as in the original game) | `src/online/lobby_positions.cpp` |
| `NHL_TEST_CPU_FILL_SKEW` | Rig only: the copy in this player slot draws the gameplay generator once more just before the EASHL CPU fill (a moved stream, as on the split copies of prod games 8541/8542) | `src/online/lobby_positions.cpp` |
| `NHL_TEST_GOALIE_LOOKUP` | Rig only: every EASHL CreatedPlayer G lookup answers this roster index first (`0` reproduces "picked G, played a skater") | `src/online/lobby_positions.cpp` |
| `NHL_TEST_EVENTS` | Rig only, offline and online (every copy alike: sim state): `<tick>:<op>;...` (`,` or `;`), ticks = live-play A ticks since the match began. `goal:home` / `goal:away`: a shot put 0.25 m in front of the other goal line at 20 m/s, so the game's own goal code counts it (one shot every 20 ticks, at most 10; logs `[test-events] ... goal by home counted`). `end`: the period clock (game state `0x83C87508` +426, seconds left) to 1 s, and every later period 1 s: the match ends within seconds (score first, or a tie goes to OT/shootout). `log`: puck and goalie positions. Example `NHL_TEST_EVENTS=120:goal:home;240:end` | `src/test_events.cpp` |
| `NHL_TEST_EMPTY_NETS` | Rig only, offline: `1` pulls both goalies 60 A ticks into every stretch of live play (the game's own pull, `sub_833DCFD8`), so CPUs score fast (`scorer_banner_test.ps1 -EmptyNets`) | `src/overtime.cpp` |
| `NHL_FIGHT_TRACE` | `1`: fight-rules trace | `src/online/fight_rules.cpp` |
| `NHL_WAITING_PLAYERS` | `0`: never show the "waiting to skip / resume" gamertag strip | `src/waiting_players.cpp` |
| `NHL_STORY_STRAGGLER` | `<records>`: how long the story barrier waits for copies still in their presentation once one is done (default 90 = 3 s; `0` waits for all). Same value on every copy | `src/online/story_barrier.cpp` |
| `NHL_STORY_BARRIER` | `0` off, `1` forces on the STORYTELLER / PRE_FACEOFF flag-word barrier; default on in online team games | `src/online/story_barrier.cpp` |
| `NHL_TEST_P<N>_ENV` | Rig only (`scripts\e2e\online_local.ps1`): `K=V,K2=V2` extra environment for copy N only | `scripts/e2e/online_local.ps1` |
| `NHL_GMC32` | `1`/`0` forces the 32-team GM Connected mode (30 or 32 NHL teams, 60 or 64 league teams follow it) | `src/online/gmc32.cpp` |
| `NHL_GMC32_PROBE` | Any non-0: log first call of probed functions and notes | `src/online/gmc32.cpp` |
| `NHL_GMC_TRACE` | Any non-0: GM Connected trace with guest call chains | `src/online/gmc_trace.cpp` |
| `NHL_IMPORT_TRACE` | Any: import tracer, only in builds with `NHLLEGACY_IMPORT_TRACE=ON` (`import_trace.gen.cpp`) | `src/online/import_trace.h` |
| `NHL_IMPORT_TRACE_FIRST` | Number of first calls logged per import (default 4) | `src/online/import_trace.h` |
| `NHL_IMPORT_TRACE_ONLY` | `<name>,<name>,...`: log only these imports (e.g. `NtCreateFile,NtReadFile,XamContentClose`) | `src/online/import_trace.h` |
| `NHL_ROSTER_UPGRADE_DUMP` | `<folder>`: the boot roster upgrade writes `current.db`, `<save>.old.db`, `<save>.upgraded.db`, and each Load Roster `loaded.db` (tools/content/verify_roster_upgrade.py reads them) | `src/online/online.cpp` |
| `NHL_SESSION_TRACE` | `1`: log Team Play's session view rows and the settings adaptor | `src/online/session_settings.cpp` |
| `NHL_SESSION_SETTINGS` | `0` turns off the session-settings changes (Ejections row, Club Rules default) | `src/online/session_settings.cpp` |
| `NHL_TEST_SKATERS` | `3` (rigs): a session this copy creates is 3 on 3 | `src/online/session_settings.cpp` |

## Audio and voice

| Env var | Effect | File |
|---|---|---|
| `NHL_AUDIO_JOBS`, `NHL_AUDIO_PROF`, `NHL_AUDIO_GAIN`, `NHL_AUDIO_ZIPPER`, `NHL_AUDIO_ARGS`, `NHL_AUDIO_GAINLOG`, `NHL_AUDIO_GAINLOG_DELAY`, `NHL_AUDIO_CUBIC`, `NHL_AUDIO_SEGFIX`, `NHL_AUDIO_SRCCHECK`, `NHL_MIX_DUMP`, `NHL_MIX_STAMPS`, `NHL_FP_PROBE`, `NHL_STAGE_PROBE`, `NHL_COPY_CHECK`, `NHL_HISTORY_CHECK`, `NHL_PITCH_PROBE`, `NHL_CONVERT_CHECK`, `NHL_CHAIN_PROBE`, `NHL_VOICE_DUMP_ONLY`, `NHL_VOICE_DUMP_DELAY`, `NHL_VOICE_DUMP_SECS` | Mixer / voice-engine probes, each documented in the table of the audio_probe section of [probes-and-diagnostics.md](probes-and-diagnostics.md) | `src/audio_probe.cpp` |
| `NHL_VOICE_DUMP` | In `src/audio_probe.cpp`: `<dir>` for per-voice stage WAVs. In `src/voice.cpp`: file for a WAV of what the voice-chat player plays (16-bit 48 kHz mono) | `src/audio_probe.cpp`, `src/voice.cpp` |
| `NHL_VOICE` | `0` turns voice chat off | `src/voice.cpp` |
| `NHL_VOICE_TONE` | `<hz>`: send a sine tone instead of the microphone | `src/voice.cpp` |
| `NHL_VOICE_STATS` | `1`: log packet counts every 10 s | `src/voice.cpp` |
| `NHL_VOICE_SILENT` | `1`: play nothing | `src/voice.cpp` |
| `NHL_VOICE_LOOPBACK` | `1`: offline, what is sent comes back from "Echo" | `src/voice.cpp` |
| `NHL_VOICE_MIC_MUTED` | `1` or a profile name: start with the microphone muted (all copies or only that profile) | `src/voice.cpp` |

## Front-end, assets, VP6 and misc diagnostics

| Env var | Effect | File |
|---|---|---|
| `NHL_APT_TRACE` | `1`: log front-end ActionScript `trace()` lines as `[apt]` | `src/diag_hooks.cpp` |
| `NHL_VP6_BRIDGE` | Default on; `0` opts out of the host ffmpeg VP6 decode bridge (ffmpeg inherits only its stdout pipe and stderr; a movie whose ffmpeg run ends without a frame is not retried) | `src/diag_hooks.cpp`, `src/vp6_bridge.cpp` |
| `NHL_VP6_FFMPEG` | Path of `ffmpeg.exe` for the bridge (default `ffmpeg.exe` on PATH) | `src/vp6_bridge.cpp` |
| `NHL_VP6_LAST_OPEN_HOST` | Set internally (`SetEnvironmentVariableA`) to the host path of the last `.vp6` the guest opened | `src/loose_tree_device.cpp`, `src/vp6_bridge.cpp` |
| `NHL_VP6_LAST_OPEN` | Set internally: guest path of the last opened movie; consumed by the movie-setup hook (`sub_8277ABB8`) | `src/vp6_bridge.cpp`, `src/vp6_bridge.h` |
| `NHL_VP6_IDCT`, `NHL_VP6_RECON`, `NHL_VP6_PUB`, `NHL_VP6_PUB2`, `NHL_VP6_TESTPAT`, `NHL_VP6_CHUNK`, `NHL_VP6_RGBA`, `NHL_VP6_TRAP` | VP6 codec RE taps (hex address values for `RGBA` and `TRAP`); see the diag_hooks section of [probes-and-diagnostics.md](probes-and-diagnostics.md). `NHL_VP6_TAP` is only mentioned in a comment as an SDK-side log, not read in `src/` | `src/diag_hooks.cpp` |
| `NHL_LOG_ASSET_OPENS` | Any: log every loose asset the guest opens (`[asset-open] path (bytes)`) | `src/loose_tree_device.cpp` |
| `NHL_TRACE_STICK_OPEN` | Any: capture host stack at `stickN.big` opens to `stick_caller_trace.txt` | `src/loose_tree_device.cpp`, `src/stick_caller_trace.h` |
| `NHL_TRACE_TEXLIB_OPEN` | Any: capture host stack at `texlib_N.rx2` opens to `texlib_caller_trace.txt` | `src/loose_tree_device.cpp` |
| `NHL_INJECT_CAPTURE` | Any: hash served `.rx2` payloads into the injection registry for texture-base correlation | `src/loose_tree_device.cpp` |
| `NHL_LOOSE_PROBE` | Any: log each distinct union-device probe | `src/union_device.cpp` |
| `NHL_MENU_PROBE` | `1` or `<file>`: menu latency probe | `src/menu_probe.cpp` |
| `NHL_CRASH_REPORT` | `0` disables the crash-report handler | `src/crash_report.cpp` |
| `NHL_CRASH_TEST` | `<seconds>`: fault inside generated code after that long (rig check) | `src/crash_report.cpp` |
| `NHL_CRASH_TEST_GPU` | `<seconds>`: abort on a thread named "GPU Submission" after that long (device-lost report and dialog check) | `src/crash_report.cpp` |
| `NHL_CRASH_NO_DIALOG` | Any: no message box after a graphics-device-lost crash report | `src/crash_report.cpp` |
| `NHL_HANG_WATCHDOG` | `0` turns off the freeze report (`logs/crash_<UTC>_hang.txt` after no game frame for `NHL_HANG_SECONDS`) | `src/hang_watchdog.cpp` |
| `NHL_HANG_SECONDS` | Seconds without a new game frame before a freeze report (default 10, at least 3) | `src/hang_watchdog.cpp` |
| `NHL_HANG_TEST` | `<seconds>`: the render thread sleeps 20 s that long into play (freeze report rig, `scripts/e2e/hang_report_test.ps1`) | `src/hang_watchdog.cpp` |
| `NHL_CRASH_STACK` | `1`: log new access-violation call chains to `crash_stack.txt` | `src/dev_watch.cpp` |
| `NHL_WATCH`, `NHL_WATCH_TEXT`, `NHL_WATCH_TEXT_AFTER`, `NHL_WATCH_TEXT_AT`, `NHL_WATCH_TEXT_UPPER_AT`, `NHL_WATCH_TEXT_EVERY_MS`, `NHL_WATCH_TEXT_NEW`, `NHL_WATCH_READS_LATER`, `NHL_SAMPLE` | Hardware watchpoints and call-chain sampler; syntax in the dev_watch section of [probes-and-diagnostics.md](probes-and-diagnostics.md) | `src/dev_watch.cpp` |
| `NHL_THREAD_PROBE` | `1`: guest thread pacing probe | `src/thread_probe.cpp` |
| `NHL_SCORE_PROBE` | `1` chain logger, `2` plus scan | `src/score_probe.cpp` |
| `NHL_CAM_PROBE` | `1`: camera probe logging | `src/camera_probe.cpp`, `src/camera_director_lock.cpp` |
| `NHL_CAM_FORCE` | `0`/`1`: force the director orientation getter (experiment; ignored when `NHL_ONLINE` is set and not `0`) | `src/camera_probe.cpp` |
| `NHL_LOG_LEVEL` | `debug` / `trace` etc.: applies the SDK log level to all categories | `app.h` |
| `NHL_BETA_D3D12_DEBUG` | Any: enable the D3D12 debug layer (set before the device is created); messages go to the log | `app.h`, `cp.cpp` |
| `NHL_BACKEND` | `beta`: legacy D3D12 "beta" owned-draw backend (forces bindful descriptors, synchronous PSO creation, no tiled shared memory) | `app.h`, `cp.cpp`, `renderer/core/nhl_command_processor.h` |
| `NHL_BETA_PSO_SYNC` | Number of D3D12 pipeline creation threads under beta (default 0 = synchronous) | `app.h` |
| `NHL_BETA_TILED` | Any: keep D3D12 tiled shared memory under beta (default off) | `app.h` |
| `NHL_DUMP_TUNABLES`, `NHL_DUMP_TUNABLES_RUNTIME`, `NHL_DUMP_OVERALL_WEIGHTS`, `NHL_DUMP_OVERALL_RUNTIME`, `NHL_DUMP_IMAGE`, `NHL_ANIM_DECODE`, `NHL_DUMP_DELAY_MS` | Startup dump modes and the wait (ms) for runtime ones; table in the tunable_registry_dump section of [probes-and-diagnostics.md](probes-and-diagnostics.md) | `app.h` (the `NHL_ANIM_DECODE` harness itself is `src/anim_decode.cpp`) |
| `NHL_REPLAY_XTR` | `<frame.xtr>`: replay a captured frame through the live backend instead of launching the guest, writes `replay_frame.png`, then exits | `app.h`, `cp.cpp`, `vk_backend.cpp` |
| `NHL_REPLAY_BENCH` | `<iterations>`: with `NHL_REPLAY_XTR`, benchmark the SDK command processor on the replayed frame | `app.h`, `vk_backend.cpp` |

## Renderer: capture, replay and the D3D12 beta path

All in `renderer/core/nhl_command_processor.cpp` unless noted. These belong to the D3D12 "beta" owned-draw/takeover
path (`NHL_BACKEND=beta`, and the `NHL_HIGHCUT_*` plume experiments) and are diagnostics from the renderer investigation
(history: `documentation/archive/agent-coordination-handoff.md`, `documentation/archive/tier1-backend-build-order.md`, `docs/highcut-*.md`). The shipping
path is Vulkan (`NHL_VK_*`).

### Capture and ground-truth dumps

| Env var | Effect |
|---|---|
| `NHL_CAPTURE_FRAME` | `<n>`: one-shot trace of frame n to `gpu_trace/` |
| `NHL_CAPTURE_STREAM` | `<start>:<end>`: streaming trace bracketing those frames |
| `NHL_CAPTURE_FULL` | `1`: at the start of a streaming capture force re-record of all guest RAM |
| `NHL_DRAW_INVENTORY` | `1`: per-draw frame-feature inventory |
| `NHL_SHOT_FRAME` | `<n>`: grab the presented frame via the presenter (`live_frame.png`) for comparison with offline replay |
| `NHL_SHOT_CONTINUOUS` | Overwrite `live_frame.png` every frame |
| `NHL_SHOT` | Named in a comment about the capture path (see `NHL_SHOT_FRAME`) |
| `NHL_DUMP_ADDRS` | `"0x1AF09000,..."`: dump each guest address as a 1280x720 8888 image |
| `NHL_DUMP_FRAME` | Frame at which `NHL_DUMP_ADDRS` dumps (default 30) |
| `NHL_DUMP_TILED` | Untile the Xenos 32bpp tiled layout for those dumps |
| `NHL_BETA_CAPTURE_FRAME` | `<n>`: capture frame n instead of frame 0 (streaming traces) |
| `NHL_BETA_GPUDUMP` | `"0xADDR,..."`: copy those guest addresses out of beta's shared-memory GPU buffer at end of frame |
| `NHL_BETA_GPUDUMP_W`, `NHL_BETA_GPUDUMP_H`, `NHL_BETA_GPUDUMP_LINEAR`, `NHL_BETA_GPUDUMP_ALPHA` | Dump dimensions, linear (skip untile) layout, include alpha |
| `NHL_BETA_EDRAMDUMP` | `"base:pitch:W:H,..."`: read beta's live EDRAM buffer |
| `NHL_BETA_EDRAMDUMP_ALPHA` | Include alpha in EDRAM dumps |
| `NHL_BETA_FLAT_DUMP` | Write each per-resolve host-texture snapshot (flat path) |
| `NHL_BETA_WATCH_ADDR` | `0x...`: log every trace memory write covering that guest address |
| `NHL_BETA_RENDERDOC` | Programmatic RenderDoc capture bracketing the takeover |
| `NHL_BETA_RDOC_ORACLE` | Bracket the base-path draws for inspection in RenderDoc |
| `NHL_HIGHCUT_FRAME_CAPTURE` | High-cut C-5a dense per-frame index of owned draws |
| `NHL_HIGHCUT_CAPTURE_ANYFRAME` | Opt out of the C-5i broadcast-frame guard (keep any frame) |
| `NHL_HIGHCUT_CAPTURE_MIN3D` | Threshold of dense full-res 3D draws that latches a frame (default 150) |
| `NHL_INJECT_CORRELATE` | Stage-1 auto-mapping of guest texture bases to loose assets during a capture/replay frame |
| `NHL_INJECT_REGISTRY_ROOT` | Root scanned to populate the injection registry on replay (default `_compiled`) |
| `NHL_INJECT_REGISTRY_CATEGORIES` | Categories filter for that scan |

### D3D12 beta path: setup, render targets, depth, EDRAM

| Env var | Effect |
|---|---|
| `NHL_BETA_RT_PATH` | `rov` or (default) `rtv` render-target cache path |
| `NHL_BETA_SSAA` | Internal-resolution supersampling factor (1-4) |
| `NHL_BETA_MSAA` | `1|2|4`: true MSAA (forces SSAA off) |
| `NHL_BETA_TAKEOVER` | Full-frame takeover: draws render into beta's offscreen RT instead of delegating |
| `NHL_BETA_LIVE` | Present beta's offscreen RT to the window every frame |
| `NHL_BETA_LIVE_START_FRAME` | `<n>`: arm the live takeover at frame n (default 0 = immediate) |
| `NHL_BETA_LIVE_HOTKEY` | F10 arms the live takeover |
| `NHL_BETA_LIVE_TRACE` | Trace live-path events |
| `NHL_BETA_LIVE_NO_INVALIDATE` | Disable live invalidation (probe) |
| `NHL_BETA_MAX_DRAW` | Cap on takeover draws |
| `NHL_BETA_NO_PRESENT` | Skip the live present (isolate its direct-queue submission) |
| `NHL_BETA_DEPTH` | Bring up a depth target lazily on the first owned draw |
| `NHL_BETA_DEPTH_CLEAR` | Far depth clear value (1.0 default; 0 for reversed-Z) |
| `NHL_BETA_DEPTH_DIAG` | Read back depth min/max/spread |
| `NHL_BETA_DEPTH_FORCE_NEVER` / `NHL_BETA_DEPTH_FORCE_ALWAYS` | Diagnostic: force depth compare NEVER / ALWAYS |
| `NHL_BETA_EDRAM` | Route owned draws through the EDRAM multi-pass path |
| `NHL_BETA_EDRAM_DIAG` | Log color/depth base+pitch of each draw |
| `NHL_BETA_NO_RESEED` | Skip the per-frame EDRAM snapshot reseed |
| `NHL_BETA_ZFAR`, `NHL_BETA_ZFAR_BASE`, `NHL_BETA_ZFAR_COUNT` | Far-seed the player's depth EDRAM tiles in the cached snapshot |
| `NHL_BETA_RESOLVE_DIAG` | Log per-resolve registers (also read with `NHL_BETA_DEPTH_DIAG`) |
| `NHL_BETA_SKIP_RESOLVE` | `3,4,5`: skip those SDK resolves |
| `NHL_BETA_FORCE_SAMPLE` | `<n>`: override `copy_sample_select` |
| `NHL_BETA_WINOFF` | Prototype fold-aware predicated-tiling window offset |
| `NHL_BETA_VP_FULLRT` | Use the full render target for the viewport |
| `NHL_BETA_ROV_ZERO_SIGNS` | Zero texture signs on ROV (control; do not set: it makes the player disappear) |
| `NHL_BETA_CLEAR_DIAG` | Clear with purple instead of black |
| `NHL_BETA_FLAT` | High-cut multi-pass flat path (route a) |
| `NHL_BETA_FLAT_DIAG`, `NHL_BETA_FLAT_KEEPFIRST`, `NHL_BETA_FLAT_DEPTH_COPY`, `NHL_BETA_FLAT_CLEAR`, `NHL_BETA_FLAT_FAKE` | Flat-path diagnostics and behaviour toggles (see comments in `cp.cpp` near each) |
| `NHL_BETA_NO_UNFOLD` | Disable the flat-path viewport un-fold |

### D3D12 beta path: draws, textures, shaders

| Env var | Effect |
|---|---|
| `NHL_BETA_NODRAW` | Do not issue the owned draw |
| `NHL_BETA_SKIP_DRAW` / `NHL_BETA_ONLY_DRAW` | Comma lists of draw indexes to skip / render only |
| `NHL_BETA_SKIP_RANGE` | `lo-hi`: skip geometry of draws in that index range |
| `NHL_BETA_TEXONLY` | Skip geometry of untextured draws |
| `NHL_BETA_ZEN_FILTER` | `1` render only depth-tested draws, `0` only non-depth-tested |
| `NHL_BETA_NOBLEND`, `NHL_BETA_NOCULL`, `NHL_BETA_NOALPHA` | Force blend / cull / alpha test off |
| `NHL_BETA_NOTEX`, `NHL_BETA_NOSAMP`, `NHL_BETA_NOSHMEM` | Opt out of texture binding / own samplers / the shared-memory heap path |
| `NHL_BETA_SAMP` | Gate for reading the CP's private bindful heap pointer (sampler heap diag) |
| `NHL_BETA_FAKETEX` | Bind a solid red texture in place of the real one |
| `NHL_BETA_NO_VSTEX_CPU` | Disable the CPU-built vertex-shader texture upload path |
| `NHL_BETA_PSTEX_DIAG`, `NHL_BETA_PS_TRANSP_RANGE`, `NHL_BETA_MISSING_TRANSP`, `NHL_BETA_PS_SHOW` | Pixel-shader texture diagnostics: log bindings, bind NULL SRV for a range, opt-in missing-texture transparency, show missing as red |
| `NHL_BETA_PS_BANK_OLD` | A/B back to the old shared-bank read |
| `NHL_BETA_BIND_DIAG`, `NHL_BETA_INJECT_DIAG` | Binding / injection diagnostics (shared-memory upload probe) |
| `NHL_BETA_UCODE_DRAW` | `<rendered idx>`: dump VS/PS ucode disassembly of that textured draw |
| `NHL_BETA_VTX_DUMP` | `<draw_index>`: ground-truth decode of that draw's vertices |
| `NHL_BETA_VTX_DIAG`, `NHL_BETA_NO_VTX_INVALIDATE`, `NHL_BETA_VTX_INV_MAX_MB` | Vertex range invalidation diagnostics and cap |
| `NHL_BETA_SHMEM_MB`, `NHL_BETA_SCAN_MB`, `NHL_BETA_TEX_WIN_MB` | Shared-memory residency size (default 512 MB), scan range (default 512 MB), texture window |
| `NHL_BETA_PROBE_ADDR` | `0x...`: probe a specific guest address instead of scanning |
| `NHL_BETA_PROBE_INVALIDATE` | Force the invalidation (control) |
| `NHL_BETA_INJECT` | `<addr>=<relpath.rx2>[:slot];...`: loose-asset texture injection (replay only) |
| `NHL_BETA_INJECT_ROOT`, `NHL_BETA_INJECT_SIDECAR`, `NHL_BETA_INJECT_ALLOW_LINEAR`, `NHL_BETA_INJECT_SWAP16` | Injection root, sidecar json (or auto `<xtr>.inject.json`), allow LINEAR slots, 16-bit-pair swap |

### High-cut / plume path (renderer side)

| Env var | Effect |
|---|---|
| `NHL_HIGHCUT_LIVE_FEED` | Feed the plume side live each frame instead of disk replay |
| `NHL_HIGHCUT_MT_PRODUCER` | Multi-threaded per-draw packet producer (`documentation/archive/mt-producer-stage1-plan.md`) |
| `NHL_HIGHCUT_MT_SYNC`, `NHL_HIGHCUT_MT_LIVEREAD` | Debug ladder: consumer on the CP thread / read live instead of the snapshot |
| `NHL_HIGHCUT_DRAWCACHE`, `NHL_HIGHCUT_DRAWCACHE_HASHLEN` | F-5 draw-level cache (needs live feed); hash prefix length (0 = full content) |
| `NHL_HIGHCUT_GEOM_BYID` | Geometry by id (needs live feed) |
| `NHL_HIGHCUT_KEEP_OWNED_DRAW` | `1`: keep the SDK owned render after the packet is built (default skips it under live feed) |
| `NHL_HIGHCUT_NO_READBACK_RESOLVE` | Opt out of the default `readback_resolve=full` |
| `NHL_HIGHCUT_NO_YFLIP`, `NHL_HIGHCUT_NOCULL` | Disable Y flip / force no culling |
| `NHL_HIGHCUT_PRESENT` | Hand translated SPIR-V to the plume Vulkan thread (`gpu/hooks/plume_present.cpp`) |
| `NHL_HIGHCUT_SPIRV_PROBE` | P-1: prove glslang builds/links |
| `NHL_HIGHCUT_XLAT_TEST`, `NHL_HIGHCUT_XLAT_DRAW` | P-3 shader translation test; which draw the plume bridge gets |
| `NHL_HIGHCUT_C5_CUBE` | Populated cube texture from untiled faces (C-5) |
| `NHL_HIGHCUT_PROFILE`, `NHL_HIGHCUT_VERBOSE`, `NHL_HIGHCUT_F4PROBE`, `NHL_HIGHCUT_BUSYPROBE`, `NHL_HIGHCUT_SNAPPROBE` | Profiling and logging probes (producer cost buckets, CP sub-breakdown, busy-vs-wait CPU time, snapshot cost) |

### Other renderer-side variables

`NHL_DEV_OVERLAYS` (overlay Developer page), `NHL_PROFILE_NAME` (chat overlay, rating card), `NHL_RATING_CARD_TEST`, `NHL_PRESENT_AHEAD`,
`NHL_FRAME_CSV`, `NHL_HOTKEY_CAPTURE`, `NHL_VK_*` are listed in the sections above.

## Not environment variables

These `NHL_*` tokens appear in code but are macros, compile definitions or prefixes:

| Token | What it is |
|---|---|
| `NHL_AUDIO_PROBE_CALL`, `NHL_AUDIO_ARGS_HOOK`, `NHL_AUDIO_RAWLOG_HOOK`, `NHL_STAGE_HOOK` | Hook-generating macros in `src/audio_probe.cpp` |
| `NHL_VP6_SWEEP_HOOK` | Hook-generating macro in `src/diag_hooks.cpp` |
| `NHL_SDK`, `NHL_TRACE_IMPORT`, `NHL_SOCKET_IMPORT` | Macros in `src/online/online.cpp` that wrap SDK imports with tracing |
| `NHL_HAVE_VULKAN_BACKEND` | Compile definition from CMake option `NHLLEGACY_VULKAN_BACKEND` |
| `NHL_CPU_PAUSE` | `_mm_pause()` wrapper macro in `src/frame_pacing.cpp` |
| `NHL_DET_LOG2` | Compile definition from CMake option `NHLLEGACY_DET_LOG2` (deterministic `log2f`, `src/det_log2.cpp`); not an env var |
| `NHL_PGO_INSTRUMENT` | Compile definition for PGO-instrumented builds |
| `NHL_CHAT_FILTER_TEST` | Compile definition: `tools/tests/test_chat_filter.cpp` builds `src/chat_filter.cpp` without the SDK |
| `NHL_DUMP_` | Prefix in a comment in `src/nhllegacy_app.h` |
