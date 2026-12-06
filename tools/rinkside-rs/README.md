# RinkSide servers and tools in Rust

The Rust ports of RinkSide's servers, their black-box harnesses and the game data tools.
Production runs the Rust match server and Blaze (since 2026-12-02); the Python match server
(`tools/matchserver`) and the C# Blaze (`tools/blazeserver`) stay in step with them, and the
harnesses check both against the same expectations.

The launcher, setup and installer are not here: they live in their own repository,
https://github.com/b9llach/rinkside-launcher. A game release builds that repository at the commit
`release/launcher.ref` pins (`release/fetch_launcher.ps1 -Build`); see
`documentation/launcher-and-release.md`.

## Layout

```
crates/matchserver    rinkside-match (accounts, records, website, API, tunnel; a drop-in
                      for tools/matchserver/matchserver.py) and rinkside-bot
crates/match-harness  conformance checks and benchmark of a match server (Python or Rust)
crates/blazeserver    rinkside-blaze, the port of tools/blazeserver
crates/blaze-proto    the Blaze 3 wire format (TDF, Fire frames); golden-gen/ (C#) writes
                      its BlazeSDK fixtures
crates/blaze-harness  conformance checks and benchmark of a Blaze server (C# or Rust)
crates/relay          rinkside-relay, the Zamboni game relay (a drop-in for ZamboniDedicated)
crates/relay-harness  conformance checks and benchmark of a game relay
crates/node           rinkside-node, the game host agent: starts and supervises relays for
                      Blaze (documentation/servers/orchestrator-design.md)
crates/datatools      rinkside-data and datatools-golden: ports of the tools/*.py data scripts
```

## Building

Rust 1.92 or newer (rustup). Every crate builds and tests on Windows and Linux with no system
libraries beyond a C toolchain:

```
cargo build --release --workspace          # programs in target/release
cargo test --release --workspace
```

CI does the same on Ubuntu 22.04 (`.github/workflows/ci-linux.yml`). The production Linux package
is made by `tools/deploy/build_rust_package.sh`.

## Documentation

- `documentation/servers/matchserver.md`, `servers/blaze.md`, `servers/blaze-rust-port.md`,
  `servers/zamboni-node.md`
- `documentation/workflows/testing-and-rigs.md`: running the harnesses
- `documentation/tools/datatools-rust.md`
