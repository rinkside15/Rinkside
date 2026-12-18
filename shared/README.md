# Shared client systems

| Folder | Responsibilities |
|---|---|
| [assets](assets/) | Embedded fonts, branding, team logos, card backgrounds and Windows icons |
| [renderer](renderer/) | Vulkan backend, frontend screens and the common overlay |
| [gpu](gpu/) | Graphics hooks, shader translation and smoke build |
| [filesystem](filesystem/) | Asset lookup, loose files, texture overrides and the cache mount |
| [profile](profile/) | Account names and offline and online player IDs |
| [rosters](rosters/) | Guest roster export and import for save upgrades and online play |
| [app](app/) | Entry point, startup, fast boot and language |
| [frontend](frontend/) | Branding, team assets, menu event dispatch and favorite teams |
| [input](input/) | Controller tuning, mouse, keyboard and input capture |
| [gameplay](gameplay/) | Overtime, penalty strength, cameras and pro unlocks |
| [media](media/) | Animation decoding, VP6 playback and readback |
| [performance](performance/) | Frame pacing and CPU scheduling |
| [runtime](runtime/) | Memory, stability and SDK integration |
| [diagnostics](diagnostics/) | Developer probes, rating weight dumps and import tracing |

For menu drawing see [the frontend](renderer/core/nhl_frontend.inc) and
[overlay](renderer/core/nhl_overlay.cpp). Multiplayer widgets live in
[online/client/ui](../online/client/ui/).

[Build the client](../CONTRIBUTING.md#build-only-what-you-changed) · [Offline features](../offline/) · [Multiplayer](../online/)
