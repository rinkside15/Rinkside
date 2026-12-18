# Development tools

Run commands from the repository root. The [contributor guide](../CONTRIBUTING.md) lists prerequisites and compile-only commands.

| Task | Folder |
|---|---|
| Build the game or prepare a new checkout | [build](build/), [sdk](sdk/) |
| Prepare rosters, pictures, music and packs | [content](content/) |
| Regenerate client hooks and patch sources | [codegen](codegen/) |
| Run gameplay rigs or isolated checks | [e2e](e2e/), [tests](tests/) |
| Inspect captures, traces and benchmarks | [analysis](analysis/), [re](re/), [replay](replay/) |
| Package the client or deploy services | [release](release/), [deploy](deploy/) |

## Previous paths

- `scripts/build/` and `scripts/e2e/` moved here at the same depth.
- `sdk/` and `release/` are now `tools/sdk/` and `tools/release/`.
- The [renderer](../shared/renderer/), [GPU code](../shared/gpu/) and [assets](../shared/assets/) live under `shared/`.
- Generated files, build outputs and external dependencies still use `generated/`, `out/` and `third_party/` at the repository root.
