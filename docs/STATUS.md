# Status

As of 2026-11-11. This page is the current source; older pages are history. Evidence: [changes](changes/README.md), [decisions](decisions/README.md).

## Versions
| Version | What it added (details: [releases](changes/releases.md)) |
|---|---|
| 0.9.8 | Place rail, sessions with tab groups, Activity drawer, PR Home / My PRs / Reviews, Tests place (655d70b) |
| 0.9.9 | More flow nodes, crash-safe user data with schemas, TestBench on APACE processes (153bcb0) |
| 0.9.10 | PR context packets (Small/Full), Memory prompt stack, tools button in chat (b65291a) |
| 0.9.11 | Git place with Update branch, flow upgrades, task hub entries, UI action ids (range after b65291a) |
| 0.9.11-b | Beta zip script, quick start, demo data switch (7c89e14, 80b94ee, d51933a) |

## Places
Home, Ask, Code (Atlas, Walkthrough, Code view, Survey, Wiki), PR (Home, My PRs, Reviews), Git, Tests (Static, Integration, Reports), Flows (library plus editor), Memory, Settings, and the Activity drawer. See [places and features](engineering/places-and-features.md).

## Tests
RSCoreTests: 458 pass, 1 skip. Click scripts in `tests/ui/` pass except two known failures (`places` line 13, `integration` "1 fail") that also fail on older builds. See [build, test, release](engineering/build-test-release.md).

## Open items
- Git review fixes (findings from review of the Git place not yet applied).
- Hang fixes (UI freezes found on Windows).
- Copy to agent on every card (today only on some cards).
- Screenshot sweep of all places, once, at the end.
- Parked: RS Guard and APACE hook merge, and the semantic layer (efficiency checks, hotspots, clang-tidy tier). Both wait for the MSVC build and first test.
- Phase 2 list: see [phase1/README.md](phase1/README.md).

Details of the open items beyond this list: reason not recorded.
