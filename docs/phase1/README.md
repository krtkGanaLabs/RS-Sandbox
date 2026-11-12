# Phase 1

Phase 1 is the offline, connected-to-repositories part: no language model needed. Evidence is in [changes](../changes/README.md); current state in [status](../STATUS.md).

## Done
- Index, Atlas, offline meaning search and answer cards (ca72b7e, 64aba73).
- PR review: change set, checks, baseline, guidelines, context packets (d17a502, c5dae1e, 15d8801).
- Git place with guided branch update (83d57e7, f572f67).
- Tests place and TestBench integration engine (6992df9, 57c2c9f).
- Flows library, editor and presets (0096703, 100417e).
- Task hub, sessions, team pack, crash-safe user data (9037cd8, 8cb9b19, 6aa180d, b94b4d2).
- Windows beta package (7c89e14).
- Design system on all places (754feb0, 45ffbd9, f2c0244).
- Flow editor edits, relinking, undo, Merge and multi-input Join (c21d05e, f188566, f1088e7).
- Default PR rules and test-design checks and guideline cards (1e39d49, d7d9133, 6059dd0).

## Left for Phase 1
- Replace the Integration demo data with real runs.
- Find the cause of the Settings hang (logging is in).
- Add a Join input by click; check pin types.
- Move the remaining Atlas and Memory detail views to the shared blocks.
- Verify the Windows build of the 0.9.12 changes.
- Git review fixes, hang fixes, Copy to agent on every card, one screenshot sweep.

## Parked
- RS Guard and APACE hook merge; MCP licence gate ([decision 3](../decisions/README.md)).
- Semantic layer: efficiency checks, hotspots, clang-tidy tier.
- Git review fixes and hang fixes (see status).

## Phase 2
- First connected tests with a local llama.
- Own window title bar.
- B&R language pack (after the rest of Phase 2).
- Memory storage chart.
- Model-backed chat and agent nodes (reason not recorded beyond the earlier status note).
