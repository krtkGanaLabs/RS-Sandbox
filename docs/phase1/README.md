# Phases

RedSquirrel has three phases, agreed with IT. Phase 1 is the offline build. Evidence is in [changes](../changes/README.md); current state in [status](../STATUS.md).

> History note: before 2026-11-18 this page used "Phase 1" for the part that needs no model and "Phase 2" for the connected part. The phases now mean what is below. Older pages that say "Phase 2" or "Phase 3" for build rounds mean those early rounds, not these phases.

## Rules that hold in every phase
- Internal development only: not shipped, not for production, never connected to APACE machines or hardware.
- The runtime default is Offline.
- No telemetry, no downloads at build or run time, no scripts unless a person turns on Allow scripts.

## Phase 1: Offline (now)
Scope: index, search, Atlas (with agent-written pages), Ask from the index, Git (fetch only), PR review with read-only Azure DevOps (Edge WebView2, Windows sign-in, GET only, an allowlist), context packets and Copy to agent, static checks, Bench, Nightly, chains without model steps, and Run APACE (one program, no shell).

- Model and online features stay visible and are greyed out with their reason. Nothing disappears. Provider and API panels in Settings stay hidden while offline.
- The app always starts offline and the Connected switch is disabled. This is temporary, until online mode is complete.
- There is no listening port. The MCP server is behind the build flag `REDSQUIRREL_WITH_MCP_SERVER` (OFF by default, stdio only).
- The Azure DevOps reader has its own build option `REDSQUIRREL_WITH_ADO_READER` (ON by default) so a special build can leave it out.

### Done
- Index, Atlas, offline meaning search and answer cards (ca72b7e, 64aba73).
- PR review: change set, checks, baseline, guidelines, context packets (d17a502, c5dae1e, 15d8801).
- Git place with guided branch update (83d57e7, f572f67), now with one Fetch control.
- Tests place and TestBench integration engine (6992df9, 57c2c9f).
- Chains library, editor and presets (0096703, 100417e); checked edits, relinking, undo, Merge and multi-input Join (8050774, d26d044, 00970f4).
- Task hub, sessions, team pack, crash-safe user data (9037cd8, 8cb9b19, 6aa180d, b94b4d2).
- Design system on all places (d3b229e, 0aae398, ff873fa).
- Default PR rules, test-design checks and guideline cards (9c5c683, 86982f7, 259bd15).
- Threading refactor, Bench, Code search, Run APACE and Allow scripts, Atlas agent pages, Flow shown as Chain (see [releases](../changes/releases.md)).
- Windows beta package (7c89e14) and the laptop zip for 0.9.19.
- Greyed model and online features with a reason, the MCP build flag and the Azure DevOps reader build option.

### Left for Phase 1
- An action and network log (every outbound call: time, host, path, GET or git fetch) with a Log tab in Tests.
- A short page of checks for IT that uses only Command Prompt commands (`netstat -ano`, `dumpbin /imports`), and a build-features line in `rs about` and Settings › About.
- A test that no remote provider is active in an offline build.
- A check of the Azure DevOps sync and the Run APACE flow with real data on the laptop.
- Smaller items: tooltip polish, a Join input added by click, pin type checks on chain nodes.

## Phase 2: Local models and the full setup (after IT approval)
Planned and told to IT. Code follows approval. Large parts of the agent engine already exist (jobs, tools, PR review, triage, bisect, Nightly, merge flow, MCP over stdio).

- In-process local model (llama.cpp, CPU, GGUF files added by hand, behind a flag that is off by default).
- `llama-server` on 127.0.0.1 as a test-only option.
- Remote providers behind their own flag, `REDSQUIRREL_WITH_REMOTE_PROVIDERS` (OFF by default).
- An online test build for IT to review, and a network outreach test on a sandboxed laptop in the guest network (its network log, `netstat -ano` and the firewall log compared with the expected hosts).
- GEAR screen capture and the APACE hook (needs APACE's own build).
- A standalone setup through to the full agentic workflow: model routing and measurements, Azure DevOps writes behind Confirm, a tray runner, Atlas pages for APACE with a local model, docs and Atlas export.
- Several open-source models (EU and US origin) side by side, each reported to IT first. An NVIDIA 20 GB bench.
- Own window title bar and the B&R language pack come after the rest.

## Phase 3: Production models (later)
Analysis of open-source local models for production use, where hosted assistants cannot run. It starts from the Phase 2 results.

## Parked
- RS Guard and APACE hook merge; MCP licence gate ([decision 3](../decisions/README.md)). Both belong to Phase 2.
- Semantic layer: efficiency checks, hotspots, clang-tidy tier (the analysers exist and skip while scripts are off).
- Memory rework, guidelines from Azure DevOps history, the rest of the test quality plan.
