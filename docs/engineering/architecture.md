# Architecture

RedSquirrel is a C++20 offline code assistant: an index of a repository, answered as cards, plus review, git and test tools. "Offline" means no language model is connected; everything comes from the local index, tree-sitter and git (see [decision 1](../decisions/README.md)). In Phase 1 the app starts offline and greys out model and online features with their reason ([decision 25](../decisions/README.md)).

## Modules

| Module | Path | Role |
|---|---|---|
| RSCore | `RSCore/` | The engine: no UI. Commands, index, Atlas, review, git, flows. Built as a library plus the `rs` command line (`RSCore/CMakeLists.txt`). |
| UI | `ui/imgui/` | Dear ImGui app (`RedSquirrelApp`). All files are `GUI_RedSquirrel<Name>` in `ui/imgui/RedSquirrel/GUI/`. |
| RS Guard | `beta/RSGuard/` | Small library that checks remote commands before they run (log-only first). Promotion to `RSGuard/` is parked, see [status](../STATUS.md). |
| TestBench | `beta/TestBench/` | Integration test engine: suites, approvals, APACE steps, reports. |
| Other beta | `beta/Drey`, `beta/ChangeSet`, `beta/AnswerEval`, `beta/MeaningMisses`, `beta/M365Share` | HTML viewer (litehtml), change-set cards, evaluation harnesses. |
| APACE plugin | `integration/apace/` | Plugin that hosts RedSquirrel inside APACE. |
| Third party | `third_party/` | ImGui, GLFW, SQLite, tree-sitter (+cpp), nlohmann json, stb, tinyxml2, googletest. |

RSCore folders (`RSCore/`): `Index` (parse and link), `Retrieval`, `Overview` (Atlas pages, answer cards), `Review` (static checks, rules, baseline, PR packets), `Git` (status, branch replay), `Ado` (Azure DevOps read link), `Flow` (chains), `Chat`, `Agent` (packet, executors, jobs, tools), `Llm` (providers and the local model, off in Phase 1), `Mcp` (built only with `REDSQUIRREL_WITH_MCP_SERVER`), `Command`, `Cli`, `Storage`, `Common`, `Gear`, `Library`, `Analysis` (MSVC Code Analysis and clang-tidy runners), `Search` (code search), `Nightly`, `Bench`, `Triage`, `Bisect`, `Eval`, `GuideMe`.

## Data flow

```mermaid
flowchart LR
  repo[Repository folder] --> index[Index: tree-sitter parse, link calls]
  index --> db[(SQLite index in LOCALAPPDATA)]
  db --> atlas[Atlas pages]
  db --> ask[Ask: meaning search, answer cards]
  db --> pr[PR: change set, checks, packets]
  db --> tests[Tests: static checks, baseline, reports]
  git[git] --> pr
  git --> gitplace[Git place: update branch, history]
  ado[Azure DevOps read link] --> pr
  atlas --> ui[ImGui UI]
  ask --> ui
  pr --> ui
  tests --> ui
```

Commands are the one entry point: the UI, the `rs` line, MCP and flows call the same command registry (`RSCore/Command/`). The UI reaches RSCore through the bridge (`ui/imgui/RedSquirrelBridge.cpp`).

## Threading rules

- One `TaskHub` (`RSCore/Common/RedSquirrelTaskHub.h`) runs background work with 1 to 4 workers; it supports pause, resume, cancel and a `Snapshot()` the UI reads each frame. Index runs, flow runs, Azure DevOps sync, git fetch and static checks register as tasks (9037cd8, 12e9617, ad5308f).
- The UI thread never waits on indexing. The bridge has a second quick lane for reads (repositories, tree, file view, git status) so slow jobs do not block them.
- SQLite runs in WAL mode. Long writes go in chunks of about 150 ms at file boundaries (`WriteParts`, 51bbb10) and keep their indexes, so readers stay fast during a save.
- Change events from the index are queued by a handler and consumed on the UI thread in `Draw`.
- Since 0.9.18: one writer thread per database (`DbWriter`), lock-free `Snapshot` boards that publish status to the UI, a Git service that batches `git cat-file` calls and releases a repository before its folder is deleted, and one owner thread for the Azure DevOps network work. Thread checks name the expected caller. See [threading](08-threading.md).

## Storage layout

- `%LOCALAPPDATA%\RedSquirrel\`: `UserData\` (settings, sessions, prompts, rules, schemas), `index.db` (files, symbols, graph, facts, index runs) and `app.db` (settings, conversations, memory, the Azure DevOps copy, repositories, chain runs; a single older `redsquirrel.db` is split into the two on first start), `Reports\<repo>\`, `Autosave\`, `Flows\` (chain files), `redsquirrel.log`.
- UserData files are written to a temp file, then replaced, and a `.bak` is kept (b94b4d2). No secret is stored there.
- Keys live in the Windows Credential Manager (0e33659); on other systems for the session only.
- Team pack: the index and Atlas can be exported and imported as a pack. Packs hold parsed facts only, are size-capped and hashed, and importing asks for a confirm (6aa180d, d4296c6). A new build reuses an older compatible index (54bc6c9).
