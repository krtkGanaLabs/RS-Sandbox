# Release summaries

Written from commit subjects only. Hashes are workstation short hashes; every one is listed in [README.md](README.md) with its date. Version tags v0.9.0 to v0.9.11-b exist on the workstation. Only 0.9.2 to 0.9.10 and 0.9.12 have a `chore(release)` commit in the log; for the others the commit range is not recorded.

## 0.9.0 and 0.9.1 (no release commit)
These tags have no release commit, so their exact commits are not recorded. The work before 0.9.2 starts at the import of Cairn as the base (cfe583f). Within a day it moved to tree-sitter as the only parser (37f5efe), a standard-library config (b1816d1) and provider-independent model backends (f862e81), then the package was renamed (0fc8fef). On 2026-11-07 the C++ core became RSCore (72746eb) with the atlas and profile built from the index (2f7e607).

## 0.9.2 (5231992, 2026-11-10)
The big first release, 554 commits over five days. The UI got its navigator rail and tabbed code viewer (e50f98f), the design's top bar (498f9b0), a light theme (80c1d49) and stable shared controls (f55de33). The Atlas gained flowcharts, notes, Mermaid and agent-written pages (af74cc6, 057362a, 6d935a6). Review, Azure DevOps, TestBench, MCP and RS Guard pieces appeared (70fea04, 3621836, 14525e8, 3dc4bb4, 360086d). It ends with CMake presets, the version in the title and the click-test runner (1a0086d, bc80069, 8f14075).

## 0.9.3 (bf57f26)
Small stability release. Chat now says indexing is still running instead of asking a half-written index (9d40e08), the app keeps running when a frame throws (b6d480f), and indexing shows the step and its time (747ed90).

## 0.9.4 (5a2965b)
One fix to the feature tour: it waits for a repository and its index and closes the PR draft between scenes (0609be3).

## 0.9.5 (860b134)
Polish and indexing fixes. The white flash when a place is first shown was removed (0a765af), Stop now ends linking and saving (967033a), chat answers while calls are being linked (4e0a780), screenshots got an on/off switch (5d56b32), and wiki `:::mermaid` blocks are read as fenced blocks (29580b3).

## 0.9.6 (61f4f8b)
Indexing speed and robustness: common names are linked without ranking hundreds of candidates (e3e1f25), links are saved in parts so the app can write between them (51bbb10), an unreadable entry no longer ends a folder walk (cb99761), and stale library paths are forgotten after a rename (946e551).

## 0.9.7 (62d1c86)
Pull requests appear as lanes in the PR side bar (4af42b9), covered by a new click script and TestBench suite (dff6997).

## 0.9.8 (655d70b)
The place model arrives: place rail, sessions with tab groups, Activity drawer, PR Home, My PRs and Reviews (8cb9b19), and the Tests place with static checks, reports and exports (6992df9). The side bar now serves the current place (e7826c3). Docs added a master file for working between workstation, laptop and APACE (5dfc915) and the Test Editor design (b811321).

## 0.9.9 (153bcb0)
Flows and data. New flow nodes: logic, loop, counter, wait, note (3c51772) and prompt, classify, extract, summarize, command, script (d9186d4). User data moved into crash-safe files with schemas (b94b4d2). TestBench can run existing APACE processes (9c12599). Code sections, an Ask context panel, settings pages and data export/import landed together (0b8b75b).

## 0.9.10 (b65291a)
Chat gets a tools button and a `/` hint (60034b8); Memory shows how each request is assembled (5bff260); PR context packets with Small and Full depth and several delivery routes were added (15d8801). Also linking progress reporting (de06e24) and two UI crash guards (806d266, 978e4e2).

## 0.9.11 and 0.9.11-b (no release commit, 126 commits on 2026-11-11)
The split between the two tags is not recorded; the only beta-specific commits are the beta zip script, quick start and demo data switch (7c89e14, 80b94ee, d51933a). This range added stable UI action ids with ui_do and ui_wait_for (e2bc06d), the Git place with Update branch (f572f67, 83d57e7), flow upgrades (parallel branches and on-error: 96f5aeb; import/export as one line with lint: 1338b5c; preset library: 0096703; flow pack import: 100417e), prompts built from parts with token budgets (86e4bd4), GEAR walk files (042fcaf), and task hub entries for flow runs, sync and fetch (ad5308f). Late fixes covered presets copied on build (9a67ee8) and numbering a second same-day backup (0c0beb6).

## 0.9.12 (2dff72b, 2026-11-12) and the work after it
The release commit came first (2dff72b) together with the MSVC `/utf-8` fix (8ef8420); the rest of the version's work followed and is listed as "after 0.9.12" in the README (32 commits). It has three themes.

Design system: new state colours, per-place accents and a tinted segmented control (754feb0), shared building blocks (45ffbd9), then Home, Ask, Memory, Code, Git, PR, Tests, Flows and Settings rebuilt from them (387212b, 561482e, 6b1cf42, 13c20f2, df1ee9b, e7cd1ff, 4ab4d6c, 7bac496, 767a485, 6beb90b, f2c0244).

Flows: a Merge node and one Join input per branch (f1088e7), checked editor edits with an undo stack (c21d05e), delete, relink and explained refused links in the editor (f188566), lint for Rejected paths and Join/Merge inputs (f03fe35), a click script for editing (85bed42), and test-plan presets with the test-design guideline cards (bd17411, 6059dd0).

Review, Git and fixes: built-in default pull request rules, overridable by id (1e39d49, 52b8b8f, 146e54c, e9b4e87), GoogleTest test-design checks (d7d9133), Azure DevOps found/on-prem messages (e9086db), fallback to a local main, master or develop when there is no remote (4a5d94e), a time limit with partial result for PR context (841dfee), safer Settings loading and saving with logging (21cde98), and the Code view opening first with highlights and rail off (7cda2ce).
