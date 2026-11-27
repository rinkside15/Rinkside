# Agent rules

## Documentation

- Start with `documentation/README.md`: it maps every area of the repo, has a "Where is ..." lookup and a glossary.
- For a guest function (`sub_XXXXXXXX`), look it up in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before writing a hook.
- When you change how something works, update its page under `documentation/` in the same change.

## Testing

- Never write unit tests after you write code.
- Highly prefer E2E tests as the sole testing mechanism. Use them to verify complex features work. At the end of E2E tests, produce a verifiable and repeatable artifact.
- If you must test a system in isolation, first write down all the ways it could fail, then write the code.
- Goal for the rigs: they must find bugs quickly and efficiently. When you touch a rig, prefer changes that make it
  catch more failures (crashes, hangs, desyncs) sooner or run faster, unattended. The plan is
  `documentation/workflows/rig-test-plan.md`.
