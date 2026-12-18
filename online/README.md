# Multiplayer

## Client

Use the [client source map](client/) to locate individual fixes and their public interfaces.

| Feature | Code |
|---|---|
| Lobby flow and multiplayer overlays | [lobby](client/lobby/), [ui](client/ui/) |
| Accounts, profile and chat | [profile](client/profile/), [social](client/social/) |
| GM Connected and Ultimate Team | [gm-connected](client/gm-connected/), [hut](client/hut/) |
| Live scores, forfeits and observers | [match](client/match/), [spectating](client/spectating/) |
| Connections and synchronized simulation | [network](client/network/), [netplay](client/netplay/) |
| Desync tracing and captures | [diagnostics](client/diagnostics/) |

Match notifications and waiting-player status live in [match](client/match/).
Input queuing, Versus pacing and repeat handling live in [netplay](client/netplay/).
Faceoff checkpoints belong to [spectating](client/spectating/).

## Services

| Component | Location |
|---|---|
| Match server, API and website | [Python](matchserver/) · [Rust](rust/crates/matchserver/) |
| Blaze matchmaking and game sessions | [C#](blazeserver/) · [Rust](rust/crates/blazeserver/) |
| Game relays | [C#](zamboni/) · [Rust](rust/crates/relay/) |
| Host agent, protocol tools and harnesses | [Rust workspace](rust/) |

[Build commands](../CONTRIBUTING.md#build-only-what-you-changed) · [Architecture](../documentation/architecture.md) · [Deployment](../tools/deploy/)
