# Shared client systems

| Folder | Responsibilities |
|---|---|
| [assets](assets/) | Embedded fonts, branding, team logos, card backgrounds and Windows icons |
| [renderer](renderer/) | Vulkan backend, frontend screens and the common overlay |
| [gpu](gpu/) | Graphics hooks, shader translation and smoke build |
| [app](app/) | Entry point, startup, fast boot and language |
| [frontend](frontend/) | Branding, menu assets and favorite teams |
| [input](input/) | Controller tuning, mouse, keyboard and input capture |
| [gameplay](gameplay/) | Cameras and common gameplay hooks |
| [media](media/) | Animation decoding and readback |
| [performance](performance/) | Frame pacing and CPU scheduling |
| [runtime](runtime/) | Memory, stability and SDK integration |
| [diagnostics](diagnostics/) | Developer probes and tracing |

For menu drawing see [the frontend](renderer/core/nhl_frontend.inc) and
[overlay](renderer/core/nhl_overlay.cpp). Multiplayer widgets live in
[online/client/ui](../online/client/ui/).

[Build the client](../CONTRIBUTING.md#build-only-what-you-changed) · [Offline features](../offline/) · [Multiplayer](../online/)
