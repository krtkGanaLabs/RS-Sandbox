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

## 0.9.12 (8c5e04b, 2026-11-12)
The release commit came first (8c5e04b) together with the MSVC `/utf-8` fix (5ccdd90); the rest of the version's work followed (34 commits in all in the README). It has three themes.

Design system: new state colours, per-place accents and a tinted segmented control (d3b229e), shared building blocks (0aae398), then Home, Ask, Memory, Code, Git, PR, Tests, Flows and Settings rebuilt from them (579826a, 6c5f5ed, 6b4d3a4, 2c7aabd, 679b189, 0b45250, 54bd74f, 5fa58e5, 733253f, 476fe11, ff873fa).

Flows: a Merge node and one Join input per branch (00970f4), checked editor edits with an undo stack (8050774), delete, relink and explained refused links in the editor (d26d044), lint for Rejected paths and Join/Merge inputs (45b1933), a click script for editing (a258dc6), and test-plan presets with the test-design guideline cards (f54ed2e, 259bd15).

Review, Git and fixes: built-in default pull request rules, overridable by id (9c5c683, c8aedfa, bd75b3e, 2ea60ee), GoogleTest test-design checks (86982f7), Azure DevOps found/on-prem messages (426f844), fallback to a local main, master or develop when there is no remote (3d203b7), a time limit with partial result for PR context (d70ba25), safer Settings loading and saving with logging (4f35c0d), and the Code view opening first with highlights and rail off (47b07f7).

## 0.9.13 to 0.9.17 (0.9.13 release commit 3021588, 2026-11-18)
These numbers were round labels in the notes: Chains wording and Run a program in the quick start, test quality work and chain editor steps. Only 0.9.13 has a release commit; the code constant stayed at 0.9.12 until 0.9.18.

## 0.9.18 (1003327, 2026-11-18)
Threading refactor and shipping set, and the first laptop zip. Highlights:
- Threads: thread checks with named callers, lock-free `Snapshot` status boards (0963e94), one writer per database and an index/app database split, a Git service that batches `git cat-file`, and an Azure DevOps network owner thread (b127028, bdfed57).
- Bench: one-click parallel build and test with shards (4629c61, 6e4a3d7). Code search service with `code.grep` and a Code/Grep chain node.
- Offline mode: the app stays offline and Azure DevOps syncs read only (8526095).
- Run APACE and Allow scripts, off by default (3a5fea3, 4047bb4).
- Atlas pages written by an agent, stamped with the source hash, with an Agent page card on the Atlas file page (a3b8f63).
- Git: one Fetch control with a status chip and compact history rows.
- Flow shown as Chain in all UI text (9381bc4, 97452a8).

## 0.9.19 (4c7549f, 2026-11-18)
The analysers (MSVC Code Analysis, clang-tidy) skip with a reason while scripts are off, so Tests › Static finishes.

## After 0.9.19 (same working tree)
- One feature table that greys model and online features with a reason: Ask-about and model picker controls (12b013a), model chain runs (f1f8ff6), the model pages in Settings and review model options (2d8da47). A click script `offlinegrey` walks the look (a60e718).
- The MCP server commands are behind `REDSQUIRREL_WITH_MCP_SERVER`, OFF by default (d039d50). `McpLoopbackExecutor` is renamed `McpStdioExecutor` (44ebdfe).
- `REDSQUIRREL_WITH_ADO_READER`, ON by default, with a not-in-build banner (7bb6bf8) and tests for the reader's navigation rules and 3xx replies (97cc1eb).
