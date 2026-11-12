# Status

As of 2026-11-12. This page is the current source; older pages are history. Evidence: [changes](changes/README.md), [decisions](decisions/README.md).

## Versions
| Version | What it added (details: [releases](changes/releases.md)) |
|---|---|
| 0.9.8 | Place rail, sessions with tab groups, Activity drawer, PR Home / My PRs / Reviews, Tests place (655d70b) |
| 0.9.9 | More flow nodes, crash-safe user data with schemas, TestBench on APACE processes (153bcb0) |
| 0.9.10 | PR context packets (Small/Full), Memory prompt stack, tools button in chat (b65291a) |
| 0.9.11 | Git place with Update branch, flow upgrades, task hub entries, UI action ids (range after b65291a) |
| 0.9.11-b | Beta zip script, quick start, demo data switch (7c89e14, 80b94ee, d51933a) |
| 0.9.12 | Design system on all places, Flow editor editing, relinking, undo and multi-port nodes, default PR rules, test-design checks (2dff72b and the commits after it) |

## What landed in 0.9.12
- Design system: one set of shared blocks (header, section cards, key-value rows, chips, buttons, split pane) and per-place accents. Home, Ask, Memory, Code, Git, PR, Tests, Flows and Settings are built from them.
- Flow editor: delete, relink and undo with checked edits, refused links explain why, Merge node, Join with one input per branch. The Flows page shows the library and the editor side by side.
- Code place opens in the Code view; context highlights and the side rail start off.
- Fixes: Azure DevOps found/on-prem messages, base branch fallback to local main, master or develop, UTF-8 compile flag for MSVC, Settings load and save guarded and logged, PR context stops after a time limit and shows a partial result.
- Default pull request rules from the team workflow (branch name, target branch, work item, work item title, description), overridable by id; on-hold board stories are tagged.
- Test-design checks for GoogleTest and test-design guideline cards, also in the test plan presets.

## Places
Home, Ask, Code (Atlas, Walkthrough, Code view, Survey, Wiki), PR (Home, My PRs, Reviews), Git, Tests (Static, Integration, Reports), Flows (library plus editor), Memory, Settings, and the Activity drawer. See [places and features](engineering/places-and-features.md).

## Tests
RSCoreTests: 512 pass, 1 skip. All click scripts in `tests/ui/` pass. See [build, test, release](engineering/build-test-release.md).

## Open items
- Integration page still shows demo data (it says so in a banner).
- Settings hang: the cause is not proven; logging was added to find it.
- Join nodes: a new input is not added by clicking yet.
- Pin types on flow nodes are not checked.
- Some Atlas and Memory detail views still use the old style.
- The Windows build of the 0.9.12 changes is not verified yet.
- Git review fixes (findings from review of the Git place not yet applied).
- Hang fixes (UI freezes found on Windows).
- Copy to agent on every card (today only on some cards).
- Screenshot sweep of all places, once, at the end.
- Parked: RS Guard and APACE hook merge, and the semantic layer (efficiency checks, hotspots, clang-tidy tier). Both wait for the MSVC build and first test.
- Phase 2 list: see [phase1/README.md](phase1/README.md).

Details of the open items beyond this list: reason not recorded.
