# Part 6 — Change history

Cairn was built over five days, 26–30 August 2026, by **kkrishnan**. Most of that work predates this git repository: releases were cut as dated zips and recorded in `CHANGED-FILES.md`, which is the authoritative history. Both records are reproduced here.

## Release timeline (from the release log)

Dates and times are UTC, taken from the release identifier. Every entry names files that changed and what to do after applying it — see `CHANGED-FILES.md` for those lists.

| Date | Time | Release | Author | What changed |
|---|---|---|---|---|
| 2026-08-26 | 17:36 | `cairn_20260826-1736` | kkrishnan | Neo4j removal, privacy settings, ImGui client |
| 2026-08-26 | 17:56 | `cairn_20260826-1756` | kkrishnan | first successful Windows compile |
| 2026-08-26 | 18:29 | `cairn_20260826-1829` | kkrishnan | menu bar, default layout, session names |
| 2026-08-26 | 19:25 | `cairn_20260826-1925` | kkrishnan |  |
| 2026-08-26 | 20:00 | `cairn_20260826-2000` | kkrishnan | layout, chat input fix, app icon |
| 2026-08-26 | 20:06 | `cairn_20260826-2006` | kkrishnan | sharper icon |
| 2026-08-26 | 20:44 | `cairn_20260826-2044` | kkrishnan | streaming answers |
| 2026-08-26 | 21:04 | `cairn_20260826-2104` | kkrishnan | say why a proposal was empty |
| 2026-08-27 | 17:42 | `cairn_20260827-1742` | kkrishnan | Pass A: scale and resolution correctness |
| 2026-08-29 | 13:00 | `cairn_20260829-1300` | kkrishnan | find references: incremental correctness, operator() arity |
| 2026-08-29 | 20:53 | `working tree` | kkrishnan | workflow, UI and C++20 fixture |
| 2026-08-30 | — | `V0.6` | kkrishnan | merge: 0.4.1 base, cherry-picks from ref_0.4 and the web client |
| 2026-08-30 | — | `working tree` | kkrishnan | context strategy under test |
| 2026-08-30 | — | `working tree` | kkrishnan | libclang is a requirement, not an extra |
| 2026-08-30 | — | `working tree` | kkrishnan | procedural questions ("how do I build this") |
| 2026-08-30 | — | `working tree` | kkrishnan | repository profile, built once and hash-refreshed |
| 2026-08-30 | — | `working tree` | kkrishnan | repository questions, and honest progress |
| 2026-08-30 | — | `working tree` | kkrishnan | supervisor DAG wired in |

## Git history (this repository)

The repository was created on 30 August 2026 when V0.6 was assembled, carrying forward the two commits that existed in the 0.4.1 tree. Everything before that date lives in the table above.

| Date | Time | Commit | Author | Message |
|---|---|---|---|---|
| 2026-08-30 | 01:38 | `7c0244e` | kkrishnan | chore: checkpoint verified imported workspace |
| 2026-08-30 | 01:48 | `8648c6f` | kkrishnan | feat: add multi-tier supervisor agent system |
| 2026-08-30 | 19:52 | `8f02dac` | kkrishnan | Cairn V0.6: 0.4.1 base, ref_0.4 cherry-picks, web client imported unwired |
| 2026-08-30 | 20:03 | `8c6f906` | kkrishnan | docs: record that ref_0.3 was checked and contributes nothing |
| 2026-08-30 | 20:18 | `c9a4f04` | kkrishnan | docs: single consolidated field manual with architecture diagrams |
| 2026-08-30 | 20:26 | `4ae2d22` | kkrishnan | docs: field manual in HTML, Markdown and PDF, with exported diagrams |
| 2026-08-30 | 20:34 | `eb6bdb2` | kkrishnan | docs: user guide - setup, UI reference, workflows, troubleshooting |
| 2026-08-30 | 20:38 | `25ba987` | kkrishnan | docs: fix guide layout - overlapping labels in the window map, blank page from a tall screenshot |
| 2026-08-30 | 20:49 | `134c18b` | kkrishnan | docs: architecture dossier for IT and management review |

## Why two records

Work moved faster than commits for the first four days: each wave was zipped, logged in `CHANGED-FILES.md` with its file list and its post-update step, and copied over the previous folder. That is a real changelog — it is simply not a git one. It is preserved here so no feature is undocumented merely because it predates the repository.

**From V0.6 onward the git history is authoritative.** New work should be committed rather than zipped, and `CHANGED-FILES.md` kept for the per-release *what to do afterwards* notes that a commit message cannot carry.

