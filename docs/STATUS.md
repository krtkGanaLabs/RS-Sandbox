# Status

As of 2026-11-18 (version 0.9.19, `4c7549f`). This page is the current source; older pages are history. Evidence: [changes](changes/README.md), [decisions](decisions/README.md). The offline and online plan is in [phase1/README.md](phase1/README.md).

## What this build is
RedSquirrel is an offline C++ code assistant for internal development. It is not shipped, not for production, and never connected to machines or hardware. The current build is **Phase 1: offline**.

- The app starts offline and the Connected switch is disabled.
- Features that need a model or a remote provider stay visible but are greyed out, each with its reason ("off in Phase 1: waits for IT approval"). One feature table decides this for every entry, so turning online on later needs no second pass.
- No listening port, no telemetry, no downloads at build or run time.
- Scripts are off by default (Settings › Run APACE › Allow scripts). One process starter refuses PowerShell, cmd and script files while they are off.
- Azure DevOps is read only (page loads, GET only, an allowlist of hosts). Git runs `fetch` only, never push, pull or clone.

## Build options
| Option | Default | Effect |
|---|---|---|
| `REDSQUIRREL_WITH_MCP_SERVER` | OFF | Turns on the MCP server commands (`rs mcp`, `rs mcp-agent`, `rs host`). Stdio only. A programmer has to set it by hand. |
| `REDSQUIRREL_WITH_ADO_READER` | ON | Builds the signed-in Azure DevOps reader (Edge WebView2). OFF gives a build without a browser component; the stored copy and demo data still show. |
| `REDSQUIRREL_DEMO_DATA` | ON | Compiles in the recorded Azure DevOps demo and sample data. The beta package turns it OFF. |
| `REDSQUIRREL_WITH_TESTBENCH`, `REDSQUIRREL_WITH_DREY`, `REDSQUIRREL_USE_APACE_LIBRARIES`, `REDSQUIRREL_BUILD_TESTS` | see [build, test, release](engineering/build-test-release.md) | |

## Versions
| Version | What it added (details: [releases](changes/releases.md)) |
|---|---|
| 0.9.8 to 0.9.11 | Place rail, sessions, Activity drawer, PR pages, Tests place, chains, Git place with Update branch |
| 0.9.12 | Design system on all places, chain editor editing, default PR rules, test-design checks |
| 0.9.13 to 0.9.17 | Round labels only (Chains wording in the quick start, test quality, chain editor); the code constant stayed 0.9.12 |
| 0.9.18 (`1003327`) | Threading refactor, shipping set, offline mode, Run APACE and Allow scripts, Atlas agent pages, Git fetch and history rework, Flow shown as Chain; first laptop zip |
| 0.9.19 (`4c7549f`) | The analysers (MSVC Code Analysis, clang-tidy) skip with a reason while scripts are off, so Tests › Static finishes |

After 0.9.19 (same working tree): one feature table that greys model and online features with a reason, the MCP build flag and the `McpStdioExecutor` rename, and the Azure DevOps reader build option with tests for the allowlist, redirects and 3xx replies.

## Places
Home, Ask, Code (Atlas with agent-written pages, Walkthrough, Code view, Survey, Wiki), PR (Home, My PRs, Reviews, read-only Azure DevOps), Git (Overview, Update branch, PR & commit, History, Branches; one Fetch control), Tests (Static, Integration, Reports, Nightly, Review eval, Bench), Chains (library plus editor), Jobs, Memory, Settings (including Run APACE), and the Activity drawer. See [places and features](engineering/places-and-features.md).

## What works offline
Index, search, Atlas, Ask from the index, Git (fetch only), PR review with read-only Azure DevOps, context packets and Copy to agent, static checks, Bench, Nightly, chains without model steps, Run APACE (one program, no shell). See [offline mode](guide/RedSquirrel_OfflineMode.md).

## Agent engine
Built and tested, with the model parts off in Phase 1: the packet and executors, agent branch and worktree, jobs and the journal, agent tools with a sandbox, PR review, failure triage, regression bisect, Nightly summary, merge flow, auto mode, code search, and the agent MCP server (stdio, behind the build flag). Plans: [plans/](plans/).

## Tests
- RSCore unit tests: 1326 pass. UI unit tests: 120 pass. Gear recorder tests: 5 pass.
- Click scripts: 71 in `tests/ui/`, listed in `tests/ui/suite.json` with tier and maker. Targeted reruns for 0.9.19 are green.
- See [windows suite](testing/windows-suite.md) and [build, test, release](engineering/build-test-release.md).

## Phases
| Phase | Scope | State |
|---|---|---|
| 1: Offline (now) | The list above, with model and online features greyed | 0.9.19 package ready. Left: an action and network log with a Log tab, a checks page for IT, a check of the Azure DevOps sync against real data |
| 2: Local models and the full setup (after IT approval) | In-process local model, `llama-server` on 127.0.0.1 as a test-only option, remote providers behind their own flag, an online test build for IT, a network outreach test, GEAR screen capture, the APACE hook, a standalone setup through to the full agentic workflow, several open-source models side by side | Planned. Large parts of the agent engine already exist |
| 3: Production models (later) | Analysis of open-source local models for production use | Later, from Phase 2 results |

## Open items
- Half done: the MCP Approve card records the answer, but approved Azure DevOps actions do nothing until Azure DevOps writes exist. Real bisect needs a build command in Settings › Nightly. Review and triage evals score a run but do not save runs for comparison. The GEAR record start, stop and mark commands are not wired (list and read are).
- Decisions still open: which Azure DevOps writes come first and their Confirm wording; model routing and measurements with a real local model; the default auto-fetch interval for the laptop (2 minutes today); two build configurations (Phase 1 and Full).
- Known: a few click scripts time out under a loaded queue and pass alone; one freeze seen once in the PR review script; startup migrations run database calls on the UI thread; the bisect stub takes 26 seconds on the UI thread in tests.
- Not started: tooltip polish, memory rework, guidelines from Azure DevOps history, B&R language pack, the rest of the test quality plan (coverage, fuzzing, sanitizer builds, mutation sweep, Windows scale baseline).
- The APACE hook needs APACE's own build and is postponed to Phase 2.
