# Rust services and tools

From this directory, run `cargo build --locked --workspace --all-targets` to compile all crates.
For one release binary, use `cargo build --locked --release -p rinkside-node`.
The [launcher](../../launcher/) has its own Cargo workspace and output directory.

```text
crates/matchserver    rinkside-match (accounts, records, website, API, tunnel; a drop-in
                      for online/matchserver/matchserver.py) and rinkside-bot
crates/match-harness  conformance checks and benchmark of a match server (Python or Rust)
crates/blazeserver    rinkside-blaze, the port of online/blazeserver
crates/blaze-proto    the Blaze 3 wire format (TDF, Fire frames); golden-gen/ (C#) writes
                      its BlazeSDK fixtures
crates/blaze-harness  conformance checks and benchmark of a Blaze server (C# or Rust)
crates/relay          rinkside-relay, the Zamboni game relay (a drop-in for ZamboniDedicated)
crates/relay-harness  conformance checks and benchmark of a game relay
crates/node           rinkside-node, the game host agent: starts and supervises relays for
                      Blaze (documentation/servers/orchestrator-design.md). No window:
                      `cargo build --release -p rinkside-node` needs no WebKitGTK
crates/datatools      rinkside-data and datatools-golden: ports of the tools/*.py data scripts
```

See [the online map](../README.md) for client code and the Python and C# implementations.
