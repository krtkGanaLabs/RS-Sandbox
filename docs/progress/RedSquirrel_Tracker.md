> History: kept for reference. This tracker is a snapshot of the first 438 commits (2026-11-06 to 2026-11-09). Later work is in [changes](../changes/README.md) and [releases](../changes/releases.md); [status](../STATUS.md) is current.

# RedSquirrel tracker

Every commit since the start, 438 in all, from `cfe583f` (2026-11-06) to `39054ca` (2026-11-09). Generated from git by `tools/tracker/tracker.py` (`python tools/tracker/tracker.py . docs/progress/RedSquirrel_Tracker.md`); the Windows column is then filled in by hand, so regenerate before ticking, not after.

## How to read it

| Column | Meaning |
| --- | --- |
| Unit tests | ✓ when the commit added or changed automated tests (RSCore, UI or the meaning-search sets) |
| Seen | ✓ for window changes made since the Linux screenshot harness was in use (2026-11-08); it checks each change by eye, so a single miss is possible |
| Windows by hand | to do: still to check by hand on Windows, ✓ checked, problem: found one, n/a nothing to check (documents, upkeep) |

## By area

| Area | Commits | With unit tests | Seen in screenshots | Windows by hand still to do |
| --- | ---: | ---: | ---: | ---: |
| Build, tests and upkeep | 13 | 4 | 0 | 4 |
| Core and commands | 136 | 94 | 0 | 117 |
| Window (ImGui) | 246 | 51 | 197 | 232 |
| Other | 16 | 8 | 0 | 16 |
| APACE | 6 | 0 | 0 | 4 |
| Documents | 18 | 0 | 0 | 0 |
| Git tools | 3 | 0 | 0 | 3 |
| **All** | **438** | **157** | **197** | **376** |

## By day

| Day | Commits | What happened |
| --- | ---: | --- |
| 2026-11-06 | 32 | Cairn imported as the base; the Python prototype trimmed (tree-sitter only, standard-library records); the C++ core started. |
| 2026-11-07 | 141 | RSCore in C++: storage, index, graph, retrieval, flows, commands, providers; Python removed; the ImGui app rewired to the core. |
| 2026-11-08 | 119 | The window rebuilt: one reader, Atlas pages, header and side bar, the squirrel; reviews, memory, local models; the APACE variant project and RS Guard findings. |
| 2026-11-09 | 146 | Atlas written by a model, prompt and context cards, offline meaning search with three test rounds, linked panels, workspace pill, camera and agent hooks, mode pill and / palette, the layout grid, the hook audit, import into the Atlas. |

## 2026-11-06

Cairn imported as the base; the Python prototype trimmed (tree-sitter only, standard-library records); the C++ core started.

| # | Commit | Change | Area | Unit tests | Seen | Windows by hand |
| ---: | --- | --- | --- | :---: | :---: | :---: |
| 1 | `cfe583f` | chore: import Cairn as RedSquirrel base | Build, tests and upkeep | ✓ | — | n/a |
| 2 | `37f5efe` | refactor(ingest): use tree-sitter as the only parser | Core and commands | ✓ | — | to do |
| 3 | `b1816d1` | refactor(config): replace pydantic with standard-library records | Core and commands | — | — | to do |
| 4 | `17fa5d6` | feat(llm): add Claude API backend on the standard library | Core and commands | ✓ | — | to do |
| 5 | `f862e81` | refactor(llm): make the remote backend provider-independent | Core and commands | ✓ | — | to do |
| 6 | `bebcf68` | refactor(agent): replace langgraph with an own state machine | Core and commands | ✓ | — | to do |
| 7 | `6bbf3e2` | feat(llm): make the local model backend optional | Core and commands | — | — | to do |
| 8 | `4f1177c` | test(security): allow network access only in provider modules | Core and commands | ✓ | — | n/a |
| 9 | `8ce007a` | feat(ui): add async logger based on GEAR | Window (ImGui) | — | — | to do |
| 10 | `0fc8fef` | refactor: rename package to redsquirrel | Other | ✓ | — | to do |
| 11 | `282ffbe` | feat(agent): add vendor-neutral tool loop with chat_completions and anthropic providers | Core and commands | ✓ | — | to do |
| 12 | `bac4685` | test(ui): add GoogleTest suite for the logger | Window (ImGui) | ✓ | — | n/a |
| 13 | `961f147` | feat(agent): run chats through the tool loop with approval for edits | Core and commands | ✓ | — | to do |
| 14 | `b015205` | feat(changes): commit each approved step on a local llmgen branch | Other | ✓ | — | to do |
| 15 | `1acf377` | feat(agent): plan change requests before editing, one step at a time | Core and commands | ✓ | — | to do |
| 16 | `910583d` | feat(agent): attach a call-graph figure to each plan | Core and commands | ✓ | — | to do |
| 17 | `63e92a5` | feat(llm): add optional GitHub Copilot provider locked to RedSquirrel tools | Core and commands | ✓ | — | to do |
| 18 | `860efde` | docs(design): add UI design spec | Window (ImGui) | — | — | n/a |
| 19 | `3a4ea2d` | docs(design): add diff colours, mix-ratio tints, atlas and memory to the UI spec | Window (ImGui) | — | — | n/a |
| 20 | `30d54c3` | feat(changes): add word-level and syntax colour spans to diffs | Other | ✓ | — | to do |
| 21 | `d50acfc` | feat(storage): add repository and user memory with retention | Core and commands | ✓ | — | to do |
| 22 | `7967132` | feat(graph): build a repository atlas after each index run | Other | ✓ | — | to do |
| 23 | `afcad67` | feat(ui): add theme tokens derived from the host style | Window (ImGui) | ✓ | — | to do |
| 24 | `28e1f6a` | refactor(ui): apply the RedSquirrel naming convention to logger, theme and tests | Window (ImGui) | ✓ | — | to do |
| 25 | `39c82d6` | feat(services): choose model and Ask/Build mode per message, add model health check | Core and commands | ✓ | — | to do |
| 26 | `3263c61` | feat(ui): expose models, model check, atlas and memory through the bridge | Window (ImGui) | — | — | to do |
| 27 | `980f175` | refactor(ui): rename logger to RedSquirrelGearLog and bridge to RedSquirrelBridge, move old UI to redsquirrel::legacy | Window (ImGui) | ✓ | — | to do |
| 28 | `05c88cf` | feat(ui): compile in Inter and Font Awesome 7 from GEAR | Window (ImGui) | — | — | to do |
| 29 | `0600948` | feat(ui): use Roboto as the default font, as in APACE | Window (ImGui) | — | — | to do |
| 30 | `0e33659` | feat(ui): add Settings window with model checks and keys in Windows Credential Manager | Window (ImGui) | ✓ | — | to do |
| 31 | `2839a5a` | feat(ui): add chat timeline model with phases and decisions | Window (ImGui) | ✓ | — | to do |
| 32 | `fbc1d1d` | feat(ui): add chat window with bubbles, phase pills, decisions and input | Window (ImGui) | — | — | to do |

## 2026-11-07

RSCore in C++: storage, index, graph, retrieval, flows, commands, providers; Python removed; the ImGui app rewired to the core.

| # | Commit | Change | Area | Unit tests | Seen | Windows by hand |
| ---: | --- | --- | --- | :---: | :---: | :---: |
| 33 | `914cd3f` | feat(ui): add animated red squirrel mascot to the chat | Window (ImGui) | — | — | to do |
| 34 | `4d915f5` | feat(chat): stop a running ask or resume from the UI | Window (ImGui) | ✓ | — | to do |
| 35 | `c56aff3` | feat(chat): undo and redo approved steps with Ctrl+Z and Ctrl+Y | Window (ImGui) | ✓ | — | to do |
| 36 | `6aa0488` | fix(bindings): take CancelToken from the services facade | Other | — | — | to do |
| 37 | `adfe48a` | feat(chat): show plan steps and coloured diffs inside review cards | Window (ImGui) | ✓ | — | to do |
| 38 | `daaab77` | feat(chat): render replies as Markdown with code blocks | Window (ImGui) | ✓ | — | to do |
| 39 | `81b6e38` | feat(chat): highlight changed words in the plain diff fallback | Window (ImGui) | ✓ | — | to do |
| 40 | `ecfc35c` | feat(chat): reopen saved conversations with any decision still waiting | Window (ImGui) | ✓ | — | to do |
| 41 | `12ced72` | feat(ui): add main window with docked sidebar and chat, replacing the legacy panel | Window (ImGui) | — | — | to do |
| 42 | `e8222e8` | feat(ui): save appearance settings in ui.toml and apply them live | Window (ImGui) | ✓ | — | to do |
| 43 | `da95025` | feat(ui): use the red squirrel logo as the application icon | Window (ImGui) | — | — | to do |
| 44 | `5242d4a` | feat(ui): add the repository atlas and the plan figure on a shared graph canvas | Window (ImGui) | ✓ | — | to do |
| 45 | `52957a4` | feat(mcp): serve the code tools to Claude Desktop and Claude Code over stdio | Core and commands | ✓ | — | to do |
| 46 | `e68037a` | feat(apace): add the static plugin, a host-agnostic assistant and a shared Python runtime | APACE | — | — | to do |
| 47 | `092ae95` | refactor(apace): draw through optional IPlugin UI hooks instead of a Module | APACE | — | — | to do |
| 48 | `0f259a9` | feat(core): read Visual Studio solutions and serve files to the code viewer | Core and commands | ✓ | — | to do |
| 49 | `e50f98f` | feat(ui): add the navigator rail with solution explorer and a tabbed code viewer | Window (ImGui) | ✓ | — | to do |
| 50 | `be604b8` | feat(chat): show citation chips that open the cited file and line | Window (ImGui) | ✓ | — | to do |
| 51 | `438ab11` | feat(ui): add the full diff viewer, the run trace window and a status strip | Window (ImGui) | ✓ | — | to do |
| 52 | `1cc496c` | chore(ui): remove the legacy Cairn panel | Window (ImGui) | — | — | n/a |
| 53 | `cad7773` | feat(agent): seed each question with local context, keep a working set, add grep | Core and commands | ✓ | — | to do |
| 54 | `485010c` | feat(chat): show the files a question started with on its reply | Window (ImGui) | ✓ | — | to do |
| 55 | `d3cafba` | feat(chat): show pins and the working set above the input, each removable | Window (ImGui) | — | — | to do |
| 56 | `6d502bd` | fix(retrieval): fall back to the app settings when the stores carry none | Core and commands | — | — | to do |
| 57 | `204ca11` | test(agent): cover the starting context with an overview and used files | Core and commands | ✓ | — | n/a |
| 58 | `a85def1` | feat(bridge): run quick calls, agent runs and indexing on separate lanes | Other | — | — | to do |
| 59 | `3f0c6b3` | feat(core): add the C++ core with ids, hashes, logging and the SQLite database | Core and commands | ✓ | — | to do |
| 60 | `5147b3d` | feat(core): add the repository and working-set stores behind the core singleton | Core and commands | ✓ | — | to do |
| 61 | `72746eb` | refactor(rscore): rename the C++ core to RSCore | Core and commands | ✓ | — | to do |
| 62 | `80422cf` | feat(rscore): add the index settings and wildcard file rules | Core and commands | — | — | to do |
| 63 | `5223f3b` | feat(rscore): scan repositories and watch them for changes in the background | Core and commands | ✓ | — | to do |
| 64 | `0540368` | chore(rscore): build tree-sitter, tinyxml2 and googletest from third_party | Core and commands | ✓ | — | n/a |
| 65 | `91d182d` | chore(rscore): vendor tree-sitter, the C++ grammar, tinyxml2 and googletest | Core and commands | ✓ | — | n/a |
| 66 | `7269299` | feat(rscore): parse C++ with tree-sitter into symbols, calls, includes and types | Core and commands | ✓ | — | to do |
| 67 | `1f61fd4` | feat(rscore): add the file, symbol and index-run stores and keep paths in UTF-8 | Core and commands | — | — | to do |
| 68 | `ec026cc` | feat(rscore): index repositories in parallel and parse only changed files | Core and commands | ✓ | — | to do |
| 69 | `ee78ab8` | feat(rscore): split documents into headed sections for search | Core and commands | ✓ | — | to do |
| 70 | `0daf0e8` | feat(rscore): save what the parser found per file so unchanged files need no parsing | Core and commands | — | — | to do |
| 71 | `4a6baa3` | feat(rscore): resolve calls, includes and base classes into scored edges | Core and commands | ✓ | — | to do |
| 72 | `20f897b` | feat(rscore): resolve the whole repository on every run and write only changed edges | Core and commands | ✓ | — | to do |
| 73 | `2f7e607` | feat(rscore): build the repository atlas and profile from the index | Core and commands | — | — | to do |
| 74 | `940a8d0` | feat(rscore): run index runs in the background with watcher, progress and cancel | Core and commands | ✓ | — | to do |
| 75 | `5e318e0` | feat(rscore): keep the index and layouts in a per-user data folder by default | Core and commands | — | — | to do |
| 76 | `891d499` | feat(rscore): export a shared index into the repository and start from it | Core and commands | ✓ | — | to do |
| 77 | `3b8dd8a` | feat(rscore): search symbols, documents and files, and query the graph | Core and commands | — | — | to do |
| 78 | `c080a28` | feat(rscore): build the starting context within a token budget | Core and commands | ✓ | — | to do |
| 79 | `07ce43a` | feat(rscore): model agent flows as node graphs saved in APACE-style XML | Core and commands | — | — | to do |
| 80 | `2417fd4` | feat(rscore): run flows step by step with approval pauses and checkpoints | Core and commands | ✓ | — | to do |
| 81 | `6c2e1db` | feat(rscore): add a mailbox to hand one request to running work | Core and commands | ✓ | — | to do |
| 82 | `bfbeaaa` | refactor(rscore): queue flow commands as structs and let running nodes take notes | Core and commands | ✓ | — | to do |
| 83 | `ebc5b4e` | docs(rscore): describe the threading rules | Core and commands | — | — | n/a |
| 84 | `4a9af7c` | docs(rscore): add the RedSquirrel source of truth | Core and commands | — | — | n/a |
| 85 | `040d078` | feat(rscore): talk to Anthropic and OpenAI-compatible models through one neutral interface | Core and commands | ✓ | — | to do |
| 86 | `6356c90` | docs(rscore): mark the providers as done in the source of truth | Core and commands | — | — | n/a |
| 87 | `f3be5b3` | fix(rscore): end a run as cancelled when Cancel stops a working node | Core and commands | — | — | to do |
| 88 | `3966799` | feat(rscore): add agent and tool nodes with read-only code tools and default Ask and Build flows | Core and commands | ✓ | — | to do |
| 89 | `536c81b` | docs(rscore): describe the agent nodes, tools and default flows | Core and commands | — | — | n/a |
| 90 | `a5d1e86` | feat(rscore): store conversations and their messages, and find the flow of a saved run | Core and commands | — | — | to do |
| 91 | `538979e` | feat(rscore): link the chat to flow runs with a flow library, run events, notes and reopen | Core and commands | ✓ | — | to do |
| 92 | `24ca21c` | docs(rscore): describe how the chat drives flow runs | Core and commands | — | — | n/a |
| 93 | `291ce22` | docs(rscore): note the provider, MCP and trust decisions to discuss | Core and commands | — | — | n/a |
| 94 | `c734ed4` | feat(rscore): run every action as a checked, tiered and logged command and move the code tools onto it | Core and commands | ✓ | — | to do |
| 95 | `8c37f18` | feat(rscore): add the rs command line and an MCP server on the same commands | Core and commands | ✓ | — | to do |
| 96 | `adca4d5` | docs(rscore): describe commands, the activity log, rs and rs mcp | Core and commands | — | — | n/a |
| 97 | `98158ff` | fix(rscore): read flow links and positions without sscanf so MSVC builds | Core and commands | — | — | to do |
| 98 | `a28bd68` | test(rscore): keep results alive while the resolver and provider tests read them | Core and commands | ✓ | — | n/a |
| 99 | `555014d` | fix(rscore): retry a note sent before a new run's mailbox opens and tell when a note waits | Core and commands | ✓ | — | to do |
| 100 | `6bf63c9` | docs(rscore): record the first Windows build | Core and commands | — | — | n/a |
| 101 | `7addfed` | fix(rscore): show each method once, drop stray indentation and rank a type above its constructor | Core and commands | ✓ | — | to do |
| 102 | `c8b995e` | chore(rscore): keep the SQLite amalgamation out of git and say where it comes from | Core and commands | — | — | n/a |
| 103 | `5df2d52` | fix(rscore): label functions in a namespace as functions, not methods | Core and commands | ✓ | — | to do |
| 104 | `3d922fd` | feat(rscore): let the chat choose the model for agents that name none | Core and commands | — | — | to do |
| 105 | `6822d24` | feat(ui): run the chat on RSCore flows with a flow picker and approval cards | Window (ImGui) | ✓ | — | to do |
| 106 | `f9846e0` | docs(rscore): mark the chat as running on RSCore | Core and commands | — | — | n/a |
| 107 | `7a16ef1` | feat(rscore): tell where each conversation's run is, so several can run at once | Core and commands | ✓ | — | to do |
| 108 | `a8e670f` | feat(ui): keep conversations running in the background and show their state when opened | Window (ImGui) | — | — | to do |
| 109 | `3661807` | feat(rscore): keep the model list in the config and let the chat swap models | Core and commands | ✓ | — | to do |
| 110 | `101f440` | feat(ui): answer the panels from RSCore instead of embedded Python | Window (ImGui) | ✓ | — | to do |
| 111 | `03ad54d` | chore: remove the Python core, its tests, scripts and the Cairn-era docs | Build, tests and upkeep | ✓ | — | n/a |
| 112 | `0f291b1` | feat(rscore): apply an approved diff as one commit on an llmgen/ branch | Core and commands | ✓ | — | to do |
| 113 | `9d8cb14` | feat(ui): show the git status and undo or redo approved changes | Window (ImGui) | ✓ | — | to do |
| 114 | `eef281e` | docs: mark the git port as done | Documents | — | — | n/a |
| 115 | `d709049` | feat(rscore): read Visual Studio solutions, projects and filters | Core and commands | ✓ | — | to do |
| 116 | `c9baa38` | feat(ui): show the Solution Explorer from the solution files | Window (ImGui) | ✓ | — | to do |
| 117 | `13e08c7` | docs: mark the solution reader as done | Documents | — | — | n/a |
| 118 | `28f129f` | refactor(rscore): name the provider format chat completions, not after a vendor | Core and commands | ✓ | — | to do |
| 119 | `4a65a51` | feat(rscore): build module map, call flow and impact views from the index | Core and commands | ✓ | — | to do |
| 120 | `2d65a2a` | feat(ui): offer the explain views to the session's commands | Window (ImGui) | — | — | to do |
| 121 | `9224a83` | fix(rscore): resolve calls in initialisers, lambdas, local objects, nested classes and member chains | Core and commands | ✓ | — | to do |
| 122 | `6f8612c` | feat(rscore): add class tree, include cycle and file views, and Mermaid output | Core and commands | ✓ | — | to do |
| 123 | `c7c63ba` | feat(rscore): lay out explain views and write them as SVG and static HTML pages | Core and commands | ✓ | — | to do |
| 124 | `5b1771c` | feat(ui): show explain views in the Atlas with linked table, code jumps and browser export | Window (ImGui) | ✓ | — | to do |
| 125 | `edfee34` | feat(rscore): add class tree, include cycle and file impact views and Mermaid output | Core and commands | ✓ | — | to do |
| 126 | `567d9d3` | fix(rscore): bring back the json, svg and html formats of explain_view | Core and commands | — | — | to do |
| 127 | `e85d278` | feat(ui): fill the trace window from the run's own events | Window (ImGui) | — | — | to do |
| 128 | `26d8139` | feat(rscore): let agents ask for an explain view | Core and commands | — | — | to do |
| 129 | `bd669d8` | feat(ui): draw explain views in the chat from /explain or the model's tool call | Window (ImGui) | ✓ | — | to do |
| 130 | `6ce17eb` | feat(rscore): prepare a branch review as one .rsreview.md file | Core and commands | ✓ | — | to do |
| 131 | `65015d6` | feat(ui): open the standalone window with GLFW and OpenGL 3 on every platform | Window (ImGui) | — | — | to do |
| 132 | `bc8634a` | feat(rscore): call models through libcurl on Linux and macOS | Core and commands | — | — | to do |
| 133 | `7950645` | feat(ui): open exported pages in the default browser on Linux and macOS | Window (ImGui) | — | — | to do |
| 134 | `8915462` | feat(rscore): connect Claude Code or Copilot to rs mcp with rs host | Core and commands | ✓ | — | to do |
| 135 | `b6b405f` | feat(rscore): add M365 Copilot as a text-only provider and a tools switch per model | Core and commands | ✓ | — | to do |
| 136 | `3863f37` | feat(ui): choose M365 Copilot and switch tools per model in Settings | Window (ImGui) | — | — | to do |
| 137 | `5aa3d81` | docs: add the Windows functionality test checklist | Documents | — | — | n/a |
| 138 | `b6921a7` | feat(rscore): grep, diff, read and review any branch without switching to it | Core and commands | ✓ | — | to do |
| 139 | `88b85cf` | feat(rscore): leave an approved change uncommitted for the IDE's own diff when asked | Core and commands | ✓ | — | to do |
| 140 | `b560c8c` | feat(ui): choose in Settings where approved changes go | Window (ImGui) | — | — | to do |
| 141 | `6dbf8dc` | chore: add scripts to build llama-server and measure a local model | Build, tests and upkeep | — | — | n/a |
| 142 | `2421ac1` | feat(rscore): reach other MCP servers through tiers, argument checks and a deny-by-default policy | Core and commands | ✓ | — | to do |
| 143 | `3b19f79` | feat(ui): start the repository's other MCP servers with the session | Window (ImGui) | — | — | to do |
| 144 | `b338c07` | docs: add notes for AI reviewers, MCP examples and a Python adapter | Documents | — | — | n/a |
| 145 | `a8c6fbb` | feat: share reviews and pictures as files, and set up the Copilot CLI | Other | ✓ | — | to do |
| 146 | `eaab685` | feat(rscore): start and stop a local model server with GPU or CPU profiles and checks first | Core and commands | ✓ | — | to do |
| 147 | `b293e59` | feat(ui): run a local model from Settings and add it to the models | Window (ImGui) | — | — | to do |
| 148 | `75054c6` | docs: record what is done and how to run a local model from Settings | Documents | — | — | n/a |
| 149 | `1f750b9` | chore: download llama.cpp's prebuilt server when no CUDA Toolkit is installed | Build, tests and upkeep | — | — | n/a |
| 150 | `5af35b1` | fix: read the CUDA version from newer NVIDIA drivers too | Other | — | — | to do |
| 151 | `f9c4e59` | fix: accept CUDA builds without a version in the name and list the files when none fits | Other | — | — | to do |
| 152 | `8eef318` | fix: take the newest llama.cpp release that has Windows builds | Other | — | — | to do |
| 153 | `1e87113` | fix: show llama-server's version without a PowerShell error | Other | — | — | to do |
| 154 | `3408f5f` | chore: record the first RTX 5060 Ti measurement and lengthen the long seed | Build, tests and upkeep | — | — | n/a |
| 155 | `7520996` | docs: record GPU and CPU measurements of a local model | Documents | — | — | n/a |
| 156 | `14caf44` | feat(rscore): let a quick model write titles, commit messages and pick the flow within a time budget | Core and commands | ✓ | — | to do |
| 157 | `99b3cb2` | feat(ui): add the Auto flow, quick titles and the quick model choice in Settings | Window (ImGui) | ✓ | — | to do |
| 158 | `f9bcffc` | docs: describe the quick tasks in the team guide | Documents | — | — | n/a |
| 159 | `5ccc36f` | feat(rscore): remember facts and hand work over between sessions | Core and commands | ✓ | — | to do |
| 160 | `a571281` | feat(rscore): export reports as one .rsreport.md with embedded pictures | Core and commands | ✓ | — | to do |
| 161 | `7b83161` | feat(rscore): summary and full activity log levels, rs log, and flow runs in the log | Core and commands | ✓ | — | to do |
| 162 | `bd84d8a` | feat(ui): let agents open a file or draw a picture in the app | Window (ImGui) | ✓ | — | to do |
| 163 | `c09ca82` | docs: memory, handoffs, reports, log levels and app commands | Documents | — | — | n/a |
| 164 | `d7cebe3` | fix(rscore): give each child process only its own pipes on Windows | Core and commands | — | — | to do |
| 165 | `c26402f` | fix(rscore): answer a company proxy's login with the Windows sign-in | Core and commands | — | — | to do |
| 166 | `72306c3` | fix(rscore): include the headers MSVC needs for DPAPI and tolower | Core and commands | — | — | to do |
| 167 | `3b8f7c2` | feat(ui): let agents pin files and use other servers' read-only tools | Window (ImGui) | ✓ | — | to do |
| 168 | `e39f353` | fix(rscore): start .cmd and .bat tools such as npx through cmd.exe on Windows | Core and commands | — | — | to do |
| 169 | `7ba550c` | feat(rscore): pack old activity log days into one file per month | Core and commands | ✓ | — | to do |
| 170 | `19949e8` | feat(rscore): declare settings in one place and expose them as commands | Core and commands | ✓ | — | to do |
| 171 | `163d80a` | feat(rscore): save flows for yourself or for the team | Core and commands | ✓ | — | to do |
| 172 | `1369912` | feat(ui): add a node editor for flows | Window (ImGui) | — | — | to do |
| 173 | `d2aae10` | docs: add the flow editor, settings and log packing to the Windows test | Documents | — | — | n/a |

## 2026-11-08

The window rebuilt: one reader, Atlas pages, header and side bar, the squirrel; reviews, memory, local models; the APACE variant project and RS Guard findings.

| # | Commit | Change | Area | Unit tests | Seen | Windows by hand |
| ---: | --- | --- | --- | :---: | :---: | :---: |
| 174 | `76cbb71` | fix(tests): write the host setup fixture in binary mode so Windows keeps its line ends | Build, tests and upkeep | ✓ | — | to do |
| 175 | `ecf8bd4` | fix(tests): close the call log before removing the remote tools fixture folder | Build, tests and upkeep | ✓ | — | to do |
| 176 | `6bddd35` | fix(ui): stop navigator loop variables hiding the index member | Window (ImGui) | — | ✓ | to do |
| 177 | `cbcf16e` | fix(ui): stop the atlas include loop hiding the target member | Window (ImGui) | — | ✓ | to do |
| 178 | `584b3c8` | fix(ui): read WINDIR with _dupenv_s on Windows | Window (ImGui) | — | ✓ | to do |
| 179 | `0db1f10` | fix(ui): guard WIN32_LEAN_AND_MEAN against redefinition | Window (ImGui) | — | ✓ | to do |
| 180 | `929c6fd` | chore(build): keep the GLFW source out of git like the other downloaded sources | Build, tests and upkeep | — | — | n/a |
| 181 | `c43cf56` | chore(build): ignore the build-ui folder | Build, tests and upkeep | — | — | n/a |
| 182 | `f20839b` | fix(rscore): find Class::Method inside a namespace for callers, callees and class_hierarchy | Core and commands | ✓ | — | to do |
| 183 | `ee6f2e4` | fix(rscore): keep &, * and const in function signatures | Core and commands | ✓ | — | to do |
| 184 | `96d8f5b` | fix(rscore): keep modules without links inside the module map | Core and commands | ✓ | — | to do |
| 185 | `d641156` | fix(rscore): show stored totals when an index run changes nothing | Core and commands | — | — | to do |
| 186 | `791dd19` | chore(build): keep a llama.cpp checkout in third_party out of git | Build, tests and upkeep | — | — | n/a |
| 187 | `79fdfda` | feat(rscore): add rs eval to score questions with known answers | Core and commands | ✓ | — | to do |
| 188 | `68915cd` | fix(rscore): list every calling function, not only the first 50 calls | Core and commands | ✓ | — | to do |
| 189 | `680efbd` | perf(rscore): rewrite only the graph rows of files whose links changed | Core and commands | ✓ | — | to do |
| 190 | `997e5a6` | feat(rscore): resolve overrides, hand-overs, callbacks and member use, and calls through headers | Core and commands | ✓ | — | to do |
| 191 | `b835300` | feat(rscore): start Ask from the call chain when a question names code | Core and commands | ✓ | — | to do |
| 192 | `929b4a1` | feat(ui): label may-run, hand-over and member links in the Atlas | Window (ImGui) | — | ✓ | to do |
| 193 | `2da6520` | docs: describe link kinds, incremental graph updates and rs eval | Documents | — | — | n/a |
| 194 | `367d899` | fix(rscore): pick an overload by argument type and keep a known class's overloads | Core and commands | ✓ | — | to do |
| 195 | `38b0b63` | fix(ui): stop the edge label size hiding a parameter (C4457) | Window (ImGui) | — | ✓ | to do |
| 196 | `f25ecfa` | test(eval): add 11 ACO planner cases checked against its code | Build, tests and upkeep | — | — | n/a |
| 197 | `7c0ad98` | fix(rscore): read parameter types once per function when picking overloads | Core and commands | — | — | to do |
| 198 | `e6a1a92` | perf(rscore): look up the symbol first in graph queries | Core and commands | — | — | to do |
| 199 | `d0381f8` | fix(rscore): unwrap macros that wrap a whole declaration before parsing | Core and commands | ✓ | — | to do |
| 200 | `fdb1176` | perf(rscore): index symbols by parent so a re-parse does not scan the table | Core and commands | — | — | to do |
| 201 | `1620792` | chore(tools): add one script for the routine Windows build, test and measurement run | Core and commands | — | — | n/a |
| 202 | `a8443bb` | feat(rscore): read one Atlas node at a time: children, code and call sites | Core and commands | ✓ | — | to do |
| 203 | `a5b1c8b` | feat(ui): turn the Atlas into a code tree with a reader | Window (ImGui) | ✓ | ✓ | to do |
| 204 | `43b4aa5` | feat(rscore): draw a function as a flowchart from its syntax | Core and commands | ✓ | — | to do |
| 205 | `af74cc6` | feat(ui): show a function's flowchart in the Atlas picture tab | Window (ImGui) | — | ✓ | to do |
| 206 | `029e62a` | feat(rscore): build a function's sequence of calls by class and thread | Core and commands | ✓ | — | to do |
| 207 | `beec910` | feat(ui): draw the sequence diagram in the Atlas picture tab | Window (ImGui) | ✓ | ✓ | to do |
| 208 | `5f25656` | fix(ui): stop an Atlas link name hiding a member (C4458) | Window (ImGui) | — | ✓ | to do |
| 209 | `99b11ff` | fix(ui): stop a sequence call name hiding a member (C4458) | Window (ImGui) | — | ✓ | to do |
| 210 | `f55de33` | feat(ui): add the shared style and controls from the design spec | Window (ImGui) | — | ✓ | to do |
| 211 | `a957b10` | feat(rscore): build Atlas pages that answer one question each | Core and commands | ✓ | — | to do |
| 212 | `e1eef34` | feat(ui): rebuild the Atlas as readable pages and style every panel | Window (ImGui) | ✓ | ✓ | to do |
| 213 | `820dfcb` | fix(ui): give each Atlas card its own id and the page title its size | Window (ImGui) | — | ✓ | to do |
| 214 | `ba2abbf` | fix(rscore): end an index run that throws instead of leaving it running | Core and commands | — | — | to do |
| 215 | `b367c11` | feat(ui): make the Atlas a side panel of tabs next to the chat | Window (ImGui) | — | ✓ | to do |
| 216 | `6aacdbb` | feat(app): log to a file and show which phase an index run is in | Window (ImGui) | — | ✓ | to do |
| 217 | `f1f30e0` | feat(ui): show the open project as a card with stop, and remove projects | Window (ImGui) | — | ✓ | to do |
| 218 | `488962a` | fix(app): cap the window at 60 frames a second | Window (ImGui) | — | ✓ | to do |
| 219 | `3309980` | feat(ui): restyle the chat to the design spec | Window (ImGui) | — | ✓ | to do |
| 220 | `b355a9f` | feat(ui): give the code view labelled actions and Show in Atlas | Window (ImGui) | — | ✓ | to do |
| 221 | `0a95fde` | feat(ui): show settings as a list of sections beside the chosen page | Window (ImGui) | — | ✓ | to do |
| 222 | `27b6ba6` | feat(ui): draw flow steps as rounded cards on a dot grid | Window (ImGui) | — | ✓ | to do |
| 223 | `4e01e42` | fix(ui): close the window at once and end a stuck shutdown after 4 s | Window (ImGui) | — | ✓ | to do |
| 224 | `e640b3e` | chore(ui): log slow panels, slow requests and slow repository walks | Window (ImGui) | — | ✓ | n/a |
| 225 | `419ed59` | fix(retrieval): walk callers and users through the incoming-edge index | Core and commands | — | — | to do |
| 226 | `35db944` | feat(atlas): describe each symbol in one line from the code alone | Window (ImGui) | ✓ | ✓ | to do |
| 227 | `8739b8e` | feat(ui): show a file as a summary of its parts in the code panel | Window (ImGui) | — | ✓ | to do |
| 228 | `7a895a4` | fix(profile): count each build file's depth once so the sort ends | Core and commands | ✓ | — | to do |
| 229 | `d43e481` | feat(atlas): mark few-line functions without a comment as small | Window (ImGui) | — | ✓ | to do |
| 230 | `df163fb` | feat(ui): pick lines, note thread hand-overs and fold small functions in the code panel | Window (ImGui) | — | ✓ | to do |
| 231 | `f40da52` | feat(ui): choose the Small and Standard models at the top of Models | Window (ImGui) | — | ✓ | to do |
| 232 | `1b9a9ee` | test(ui): expect a function page to open with its one-line description | Window (ImGui) | ✓ | ✓ | n/a |
| 233 | `a3d00ec` | fix(resolver): leave library calls unlinked instead of matching them by name | Core and commands | ✓ | — | to do |
| 234 | `e2ba02b` | fix(atlas): skip section banners and labels as descriptions | Window (ImGui) | — | ✓ | to do |
| 235 | `2ab5339` | feat(atlas): map a file into jobs and find the caller paths to a function | Window (ImGui) | ✓ | ✓ | to do |
| 236 | `dbfb7ae` | feat(atlas): join repeated returns into one flowchart box | Window (ImGui) | ✓ | ✓ | to do |
| 237 | `4605c99` | feat(ui): show a file as jobs, flowcharts and caller paths in Summary | Window (ImGui) | — | ✓ | to do |
| 238 | `c121641` | feat(atlas): group a file's functions by role, the main work in reading order | Window (ImGui) | ✓ | ✓ | to do |
| 239 | `8df453e` | feat(ui): lay out the file Summary like the File design | Window (ImGui) | — | ✓ | to do |
| 240 | `a20ccf0` | feat(ui): give the standalone app's frame the RedSquirrel colours | Window (ImGui) | — | ✓ | to do |
| 241 | `498f9b0` | feat(ui): replace the menu bar and status strip with the design's top bar | Window (ImGui) | — | ✓ | to do |
| 242 | `a5e7027` | feat(ui): make the side bar Chats, Files and Memory with a project picker | Window (ImGui) | — | ✓ | to do |
| 243 | `c98c8f9` | fix(ui): answer every file request, so the code panel never waits on Loading | Window (ImGui) | — | ✓ | to do |
| 244 | `9b5c173` | fix(ui): open the flow editor large and centred, beside the chat | Window (ImGui) | — | ✓ | to do |
| 245 | `02a16a2` | fix(atlas): cut comments on a sentence and a whole UTF-8 character | Window (ImGui) | — | ✓ | to do |
| 246 | `1522b0a` | feat(ui): add back and forward across the code panel and the Atlas | Window (ImGui) | — | ✓ | to do |
| 247 | `e574265` | feat(ui): merge Code and Atlas into one reader with file and family diagrams | Window (ImGui) | — | ✓ | to do |
| 248 | `ac9ddfd` | feat(ui): add a Usage page with tokens per day and per client | Window (ImGui) | — | ✓ | to do |
| 249 | `0ecbd24` | feat(ui): show a flow step's few choices as a segmented control | Window (ImGui) | — | ✓ | to do |
| 250 | `b4f1704` | fix(atlas): read a file's callers and callees through the edge indexes | Window (ImGui) | — | ✓ | to do |
| 251 | `cfb283c` | feat(flows): tidy a flow's nodes into rows from Start to End | Window (ImGui) | — | ✓ | to do |
| 252 | `09a1744` | feat(ui): space flowcharts by their boxes and colour graph nodes by kind | Window (ImGui) | — | ✓ | to do |
| 253 | `80c1d49` | feat(ui): add a light theme and drop dock tabs from the main panels | Window (ImGui) | — | ✓ | to do |
| 254 | `379a7af` | feat(ui): redraw the squirrel in C++ with smooth moods and small heads | Window (ImGui) | — | ✓ | to do |
| 255 | `a5c108f` | feat(ui): show answer steps and background work with small squirrel heads | Window (ImGui) | — | ✓ | to do |
| 256 | `1ba5d1d` | feat(ui): list flows beside the editor and open the first one | Window (ImGui) | — | ✓ | to do |
| 257 | `46fe0ea` | fix(ui): open Settings large and centred | Window (ImGui) | — | ✓ | to do |
| 258 | `94a3076` | fix(ui): show link words and drop badges in Markdown | Window (ImGui) | ✓ | ✓ | to do |
| 259 | `0a404c6` | fix(ui): open files from chat and pages in the reader | Window (ImGui) | — | ✓ | to do |
| 260 | `07aacac` | fix(ui): open the panels side by side the first time inside a host | Window (ImGui) | — | ✓ | to do |
| 261 | `280fd5b` | docs(engineering): describe how APACE hooks RedSquirrel in | Documents | — | — | n/a |
| 262 | `3a6fc60` | feat(ui): put the chat input, flow and model pills and send button in one card | Window (ImGui) | — | ✓ | to do |
| 263 | `9cb77c4` | fix(ui): bring the chat back when an old layout hides it behind the reader | Window (ImGui) | — | ✓ | to do |
| 264 | `6732bb1` | fix(ui): keep the side bar foot and the header buttons inside the window | Window (ImGui) | — | ✓ | to do |
| 265 | `98a6728` | feat(ui): read Markdown tables, nested link addresses and README badges | Window (ImGui) | ✓ | ✓ | to do |
| 266 | `c775ab8` | feat(ui): show Markdown files as a page in the reader | Window (ImGui) | — | ✓ | to do |
| 267 | `b4f6408` | feat(ui): give floating windows a rounded edge and a hairline border | Window (ImGui) | — | ✓ | to do |
| 268 | `5bb7045` | feat(ui): pick flow settings from lists and lay flows out left to right with zoom | Window (ImGui) | — | ✓ | to do |
| 269 | `709e93e` | fix(ui): wrap settings explanations and widen the models table columns | Window (ImGui) | — | ✓ | to do |
| 270 | `cf8eeeb` | feat(flow): pause a run after the working step when asked | Core and commands | ✓ | — | to do |
| 271 | `03d9cb2` | feat(ui): add Pause after this step and Carry on to the chat | Window (ImGui) | — | ✓ | to do |
| 272 | `8691cf8` | fix(ui): drop the flow note about a run_flow command that does not exist | Window (ImGui) | — | ✓ | to do |
| 273 | `70954d4` | feat(build): link RSCore against a host's SQLite instead of compiling a second copy | Build, tests and upkeep | — | — | to do |
| 274 | `4f9af8f` | docs(apace): correct the integration notes from APACE's real frame and build | APACE | — | — | n/a |
| 275 | `753d2e8` | feat(build): link RSCore against a host's tinyxml2 instead of compiling a second copy | Build, tests and upkeep | — | — | to do |
| 276 | `dfeb8b4` | feat(apace): add the APACE + RedSquirrel developer variant project | APACE | — | — | to do |
| 277 | `c1ce215` | docs(apace): describe the variant, folders, dependencies and build steps | APACE | — | — | n/a |
| 278 | `c728877` | fix(apace): compile the plugin glue with APACE's precompiled header | APACE | — | — | to do |
| 279 | `37b599d` | feat(index): leave precompiled headers out of the include graph | Core and commands | ✓ | — | to do |
| 280 | `312cb6f` | feat(index): list project items from imported property sheets with their properties expanded | Core and commands | ✓ | — | to do |
| 281 | `3f9b7a1` | fix(ui): inside a host, take back and forward keys only while a RedSquirrel window is active | Window (ImGui) | — | ✓ | to do |
| 282 | `f65b51e` | fix(overview): keep unlinked modules under the picture and boxes apart by their labels | Window (ImGui) | ✓ | ✓ | to do |
| 283 | `96fbcdb` | fix(cli): say which index counts are new and which are totals | Other | — | — | to do |
| 284 | `3d209e1` | feat(mcp): mark other servers' answers as data, not instructions | Core and commands | ✓ | — | to do |
| 285 | `305994d` | fix(mcp): stop offering other servers' tools through rs mcp | Core and commands | — | — | to do |
| 286 | `2745736` | feat(mcp): class raw remote commands by verb and give agents a read-only form | Core and commands | ✓ | — | to do |
| 287 | `09c456c` | docs(mcp): describe the Netherlands server with its real tools and the verb table | Core and commands | — | — | n/a |
| 288 | `f04cf75` | fix(review): count files, functions and callers in the singular when there is one | Window (ImGui) | — | ✓ | to do |
| 289 | `2133031` | fix(ui): open the diff and run trace windows large and centred | Window (ImGui) | — | ✓ | to do |
| 290 | `0695954` | feat(agent): let flows ask for a model part and plan Build with the strong one | Core and commands | ✓ | — | to do |
| 291 | `37fb5aa` | feat(ui): choose the strong model in Settings and pick parts in the flow editor | Window (ImGui) | — | ✓ | to do |
| 292 | `21273ae` | test(index): pin APACE's CREATE_THREAD shape as a hand-over | Core and commands | ✓ | — | n/a |

## 2026-11-09

Atlas written by a model, prompt and context cards, offline meaning search with three test rounds, linked panels, workspace pill, camera and agent hooks, mode pill and / palette, the layout grid, the hook audit, import into the Atlas.

| # | Commit | Change | Area | Unit tests | Seen | Windows by hand |
| ---: | --- | --- | --- | :---: | :---: | :---: |
| 293 | `051b1b4` | feat(core): add the model_mode setting | Core and commands | — | — | to do |
| 294 | `ef2c702` | feat(ui): show only model-free work offline | Window (ImGui) | — | ✓ | to do |
| 295 | `36a384a` | feat(ui): copy a question with its context for M365 Copilot | Window (ImGui) | — | ✓ | to do |
| 296 | `1979292` | fix(ui): keep links level with the text beside them | Window (ImGui) | — | ✓ | to do |
| 297 | `efb2abb` | feat(ui): one even toolbar for a file, and say where its summary comes from | Window (ImGui) | — | ✓ | to do |
| 298 | `b2c2f2f` | fix(ui): name the hand-off Copy for agent, wrap module rows and fit the file diagram | Window (ImGui) | — | ✓ | to do |
| 299 | `14d23c5` | fix(overview): drop empty and repeated class names, centre joined returns | Window (ImGui) | — | ✓ | to do |
| 300 | `9d551e8` | feat(git): read branches and fetch when the repository is quiet | Git tools | — | — | to do |
| 301 | `70fea04` | feat(review): check signatures, threads and tests, and write the brief for an agent | Window (ImGui) | ✓ | ✓ | to do |
| 302 | `057362a` | feat(atlas): keep notes as Markdown, export pages and draw Mermaid flowcharts | Window (ImGui) | ✓ | ✓ | to do |
| 303 | `8d9ca1c` | feat(overview): list good aspects and what to watch on the overview | Window (ImGui) | — | ✓ | to do |
| 304 | `3decba3` | feat(ui): draw Mermaid flowcharts in Markdown pages | Window (ImGui) | ✓ | ✓ | to do |
| 305 | `658c3a1` | feat(ui): add the animated switch and the start and git settings | Window (ImGui) | — | ✓ | to do |
| 306 | `5e87844` | feat(ui): add the PR panel, the branch picker, Copy for agent and the start setup | Window (ImGui) | — | ✓ | to do |
| 307 | `356c08b` | fix(overview): read the README's sentence through HTML and skip link rows | Window (ImGui) | — | ✓ | to do |
| 308 | `de72361` | feat(atlas): make the overview the home page with notes, export and a command line | Window (ImGui) | — | ✓ | to do |
| 309 | `f31b9da` | fix(ui): give a switch row its height inside auto-sized panels | Window (ImGui) | — | ✓ | to do |
| 310 | `cbe86d1` | feat(ui): show the branch in the Files tab and review a picked one | Window (ImGui) | — | ✓ | to do |
| 311 | `88f3f9b` | feat(ui): show how a file works by job, and copy a file for an agent with its size | Window (ImGui) | — | ✓ | to do |
| 312 | `71ec295` | feat(ui): switch the reader between Atlas and PR, and glide on the wheel | Window (ImGui) | — | ✓ | to do |
| 313 | `b8aadd8` | feat(overview): explain a file in sentences from its comments and calls, and draw its jobs | Window (ImGui) | — | ✓ | to do |
| 314 | `ab2cc8c` | feat(atlas): keep every row for agents and exports, order a module's files by who includes them | Window (ImGui) | — | ✓ | to do |
| 315 | `3df83cf` | fix(ui): size small Mermaid diagrams to their boxes | Window (ImGui) | — | ✓ | to do |
| 316 | `7c5061a` | feat(atlas): show the class family as a tree, Show all rows, and review badges | Window (ImGui) | — | ✓ | to do |
| 317 | `747b454` | feat(ui): keep the reviewer's notes per branch and function and send them with the brief | Window (ImGui) | — | ✓ | to do |
| 318 | `e64e892` | feat(ui): add the Projects tab to the side bar | Window (ImGui) | — | ✓ | to do |
| 319 | `eeb70bb` | feat(ui): add the Connections card and choice cards for where changes go | Window (ImGui) | — | ✓ | to do |
| 320 | `6d6305f` | feat(flow): add the Review flow: read the branch without a model, then write the page | Core and commands | ✓ | — | to do |
| 321 | `81a06ae` | fix(ui): centre a flow once its window has its size, and zoom small flows in | Window (ImGui) | — | ✓ | to do |
| 322 | `a4baa56` | fix(ui): keep a choice card's text inside the card | Window (ImGui) | — | ✓ | to do |
| 323 | `3580156` | fix(overview): skip licence and tool notes when reading a file's comment | Window (ImGui) | — | ✓ | to do |
| 324 | `5749b4e` | feat(overview): describe each main part as a card offline | Window (ImGui) | — | ✓ | to do |
| 325 | `81267b0` | feat(chat): keep team and personal prompt contexts | Window (ImGui) | ✓ | ✓ | to do |
| 326 | `73da100` | feat(ui): add the Memory panel, autosave the work and show it on every first view | Window (ImGui) | — | ✓ | to do |
| 327 | `1ce7d24` | feat(flows): run the flows that need no model offline, the rest behind a switch | Window (ImGui) | ✓ | ✓ | to do |
| 328 | `74bc6dd` | feat(atlas): tell same-named classes apart and say what each call does | Window (ImGui) | — | ✓ | to do |
| 329 | `51932ce` | feat(ui): open Settings as a page and list background work in the header | Window (ImGui) | — | ✓ | to do |
| 330 | `305a96f` | feat(ui): give the squirrel a light and motion per phase, and two ears | Window (ImGui) | — | ✓ | to do |
| 331 | `0d407e3` | feat(ui): keep the squirrel in the corner as a companion with the background work | Window (ImGui) | — | ✓ | to do |
| 332 | `b9a88da` | fix(ui): keep cards in a row one height and node names readable | Window (ImGui) | — | ✓ | to do |
| 333 | `a8a0fd2` | fix(ui): route flowchart links in right angles so they stop crossing boxes | Window (ImGui) | — | ✓ | to do |
| 334 | `4b1663d` | feat(ui): start at a Home page and give the squirrel its corner in the side bar | Window (ImGui) | — | ✓ | to do |
| 335 | `ec11ac1` | fix(ui): size table columns by what they hold | Window (ImGui) | — | ✓ | to do |
| 336 | `761e499` | feat(flows): mark model and approval steps on the canvas | Window (ImGui) | — | ✓ | to do |
| 337 | `21a4fc5` | feat(atlas): colour the class family and the code, and give symbol pages the file's bar | Window (ImGui) | — | ✓ | to do |
| 338 | `6089def` | feat(ui): slide a see-through capsule over the chosen segment and calm the Done light | Window (ImGui) | — | ✓ | to do |
| 339 | `9e0521d` | feat(ui): show Home in the centre when connected and give the chat a first view | Window (ImGui) | — | ✓ | to do |
| 340 | `1d8fce7` | feat(ui): lay out the header in three groups and let Home cover the whole window | Window (ImGui) | — | ✓ | to do |
| 341 | `6ba5da1` | feat(ui): give the PR and code panels a first view with branches and recent files | Window (ImGui) | — | ✓ | to do |
| 342 | `7b1ba64` | fix(review): give the PR columns room and rebuild a picked review after a restart | Window (ImGui) | — | ✓ | to do |
| 343 | `5f8872a` | feat(review): show changes side by side in code colours, in one wide card | Window (ImGui) | — | ✓ | to do |
| 344 | `d418c95` | feat(atlas): say why a file is used and note threads from the author's comments | Window (ImGui) | — | ✓ | to do |
| 345 | `139f29a` | feat(flows): run any flow as a command from rs and rs mcp | Window (ImGui) | — | ✓ | to do |
| 346 | `945e03d` | feat(ui): open Flows as a page instead of a floating window | Window (ImGui) | — | ✓ | to do |
| 347 | `61fd6c4` | fix(review): scroll long lines sideways in the side-by-side diff | Window (ImGui) | — | ✓ | to do |
| 348 | `abdbddf` | feat(ui): shrink the squirrel to a pill in the same corner | Window (ImGui) | — | ✓ | to do |
| 349 | `ae9a850` | feat(ui): hide scrollbars, wrap every sentence at its panel's edge and use switches throughout | Window (ImGui) | — | ✓ | to do |
| 350 | `1889f14` | fix(ui): keep every settings switch on one edge | Window (ImGui) | — | ✓ | to do |
| 351 | `7072a0d` | docs(test): update the Windows run list for the new UI and flow commands | Documents | — | — | n/a |
| 352 | `1a3e9de` | docs(ui): add the UI checklist | Window (ImGui) | — | ✓ | n/a |
| 353 | `3dde7b8` | feat(atlas): write the Atlas texts with one model call and refresh only what went stale | Window (ImGui) | ✓ | ✓ | to do |
| 354 | `f87e201` | feat(ui): ask once to set up the Atlas and show the model's texts as sized cards | Window (ImGui) | — | ✓ | to do |
| 355 | `4be52be` | feat(ui): put Home, back and forward in one see-through capsule | Window (ImGui) | — | ✓ | to do |
| 356 | `085f115` | feat(review): show the diff as two named lanes in a rounded card | Window (ImGui) | — | ✓ | to do |
| 357 | `d566b4a` | docs(ui): add the Atlas texts, the header capsule and the diff lanes to the checklist | Window (ImGui) | — | ✓ | n/a |
| 358 | `7e24b5a` | fix(ui): fade the side list out above a line over the squirrel's corner | Window (ImGui) | — | ✓ | to do |
| 359 | `64afd40` | fix(ui): keep the house icon for the app's Home only | Window (ImGui) | — | ✓ | to do |
| 360 | `f91fbaf` | fix(flows): put the flow's actions on their own row so nothing runs off a narrow panel | Window (ImGui) | — | ✓ | to do |
| 361 | `193cd3d` | feat(ui): show the chats beside the solution and put Solution \| Folders on the tree's head | Window (ImGui) | — | ✓ | to do |
| 362 | `627189b` | feat(memory): list recent prompts and let the person keep their own cards | Window (ImGui) | — | ✓ | to do |
| 363 | `a6bdd70` | feat(chat): greet an empty chat with the squirrel | Window (ImGui) | — | ✓ | to do |
| 364 | `7679104` | feat(app): add --tour to open each place in turn and save a screenshot of it | Window (ImGui) | — | ✓ | to do |
| 365 | `0ced789` | fix(ui): rename the locals MSVC warned hide a member | Window (ImGui) | — | ✓ | to do |
| 366 | `7993b7d` | fix(ui): drop the tab-bar triangle from the docked Settings page | Window (ImGui) | — | ✓ | to do |
| 367 | `1d112c3` | fix(flows): fit a short flow in the canvas and shorten the panel's labels | Window (ImGui) | — | ✓ | to do |
| 368 | `184768c` | fix(ui): size the squirrel's corner to the room really left so it is never cut | Window (ImGui) | — | ✓ | to do |
| 369 | `1bbc982` | feat(ui): show chats as tablets, the open one on top and older ones fainter | Window (ImGui) | — | ✓ | to do |
| 370 | `2829f63` | feat(ui): fade recent cards by age, newest strongest | Window (ImGui) | — | ✓ | to do |
| 371 | `6ddd86e` | fix(ui): never show a recent card without a name | Window (ImGui) | — | ✓ | to do |
| 372 | `10d0e9b` | fix(ui): give PR the full width when connected and open Memory and Settings in the chat's place | Window (ImGui) | — | ✓ | to do |
| 373 | `1f6919f` | test(ui): run the session test connected and expect the four built-in flows | Window (ImGui) | ✓ | ✓ | n/a |
| 374 | `ce4862c` | fix(ui): give Memory's autosave line a foot of its own under the tree | Window (ImGui) | — | ✓ | to do |
| 375 | `b0ce9ed` | fix(ui): pass AddRect's thickness before its flags, as ImGui 1.92.8 expects | Window (ImGui) | — | ✓ | to do |
| 376 | `c2ac481` | feat(memory): shape header and footer cards, pick a card's kind when adding one, and preview the prompt as a stack | Window (ImGui) | — | ✓ | to do |
| 377 | `db37da4` | feat(flows): show the prompt's headers and footers as caps on every model step | Window (ImGui) | — | ✓ | to do |
| 378 | `999fbe7` | feat(ui): fade Memory's notes and chat days and PR's recent reviews by age | Window (ImGui) | — | ✓ | to do |
| 379 | `98dc00b` | feat(memory): add context cards from Atlas pages or by hand, sent between the headers and the brief | Window (ImGui) | — | ✓ | to do |
| 380 | `c43ca81` | feat(flows): count the context cards on a model step's header cap | Window (ImGui) | — | ✓ | to do |
| 381 | `97bcd87` | feat(ui): give each place its own accent, with a switch in Appearance | Window (ImGui) | — | ✓ | to do |
| 382 | `f4ce6ea` | feat(ui): merge the side bar's tabs into one and make New chat a pill | Window (ImGui) | — | ✓ | to do |
| 383 | `ca72b7e` | feat(core): add offline meaning search: a phrasebook of question shapes, a meaning ranker and rs ask | Core and commands | ✓ | — | to do |
| 384 | `64aba73` | feat(chat): answer offline with meaning search, as cards, and keep the chat panel when no model is connected | Window (ImGui) | ✓ | ✓ | to do |
| 385 | `5425e9e` | feat(ui): link the panels: the side bar selects the Atlas's file and the Atlas follows the PR's function | Window (ImGui) | — | ✓ | to do |
| 386 | `83dde8f` | docs(ui): add offline meaning search and linked panels to the UI checklist | Window (ImGui) | — | ✓ | n/a |
| 387 | `fc7e45d` | feat(core): answer keyword requests offline: a PR, branch or work item from this clone, a file, class or doc by its keyword | Core and commands | ✓ | — | to do |
| 388 | `1ab2e3f` | feat(chat): keep typed instructions as a header, footer or context card from the composer | Window (ImGui) | — | ✓ | to do |
| 389 | `035e6df` | fix(ui): grow graph canvases to their drawing, fit pictures that arrive late, and add taller and full-window buttons | Window (ImGui) | — | ✓ | to do |
| 390 | `05ebc6d` | feat(ui): show the workspace as a pill that opens into its repositories, and the loaded one as a smaller pill with the squirrel while it indexes | Window (ImGui) | — | ✓ | to do |
| 391 | `550483e` | fix(core): sharpen meaning search from three rounds of generated questions | Core and commands | — | — | to do |
| 392 | `ef2f25e` | fix(chat): show the code under a code answer's card | Window (ImGui) | — | ✓ | to do |
| 393 | `5513abe` | test(core): add generated question sets for meaning search, their runner and the three rounds' reports | Core and commands | ✓ | — | n/a |
| 394 | `d51ca72` | feat(ui): draw a screenshot line in Markdown as a picture card | Window (ImGui) | ✓ | ✓ | to do |
| 395 | `4afab3e` | feat(ui): add the camera: screenshots of the window or a panel, now, after a delay or when something finishes | Window (ImGui) | — | ✓ | to do |
| 396 | `aae2a8b` | feat(ui): let agents bring a place forward, open an Atlas page and take a screenshot | Window (ImGui) | — | ✓ | to do |
| 397 | `4d8ca9b` | feat(chat): add the mode pill and the / tool palette to the composer | Window (ImGui) | — | ✓ | to do |
| 398 | `6c0b18d` | feat(ui): give the camera the place's accent, take the place in front with Ctrl+Shift+S, and let agents take shots and set the copy toggle | Window (ImGui) | — | ✓ | to do |
| 399 | `66a7f9b` | refactor(ui): draw every pill through one pill style and every hover menu through one hover panel | Window (ImGui) | — | ✓ | to do |
| 400 | `8b1569a` | feat(ui): put every control on one grid height with capsule corners, and give the camera a glass lens with a glowing icon | Window (ImGui) | — | ✓ | to do |
| 401 | `6dfd20e` | feat(ui): put small buttons, list rows, tablets and rail buttons on the grid | Window (ImGui) | — | ✓ | to do |
| 402 | `e28e6c9` | fix(ui): show a request that failed in the core in the header instead of dropping it | Window (ImGui) | — | ✓ | to do |
| 403 | `dfd3530` | docs(ui): add the audit of every UI hook, request and event | Window (ImGui) | — | ✓ | n/a |
| 404 | `efc14a4` | feat(ui): stretch segmented controls and button rows to their panel's full width so the edges line up | Window (ImGui) | — | ✓ | to do |
| 405 | `1a98412` | fix(review): tell an agent what the repository is and how to read the brief, and mark new functions as new | Window (ImGui) | ✓ | ✓ | to do |
| 406 | `95b3aae` | fix(git): keep full paths in branch_diff stats and say git's errors plainly | Git tools | — | — | to do |
| 407 | `52dc073` | docs: sort the documents into design, guides, progress and plans, and add the design decisions, APACE link and RS Guard plan | Documents | — | — | n/a |
| 408 | `d749a15` | feat(memory): add import_page: a Markdown page into the Atlas, personal or team, bundles split into pages | Window (ImGui) | ✓ | ✓ | to do |
| 409 | `f92114b` | feat(atlas): add an Import menu (clipboard or file, for me or the team) and show the team's pages | Window (ImGui) | — | ✓ | to do |
| 410 | `2fd4ff9` | docs(progress): add the tracker of every commit since the start, by day and area, with tests and the Windows hand check | Documents | — | — | n/a |
| 411 | `d16a230` | fix(memory): name the imported page by its title and its team: key | Window (ImGui) | — | ✓ | to do |
| 412 | `4ee50f4` | fix(markdown): join a wrapped list line to its item instead of starting a paragraph | Other | ✓ | — | to do |
| 413 | `b426966` | fix(ui): fit short table columns to their widest cell so headers and hashes are not clipped | Window (ImGui) | — | ✓ | to do |
| 414 | `ca3490b` | fix(atlas): cut long note tab titles at the end so the icon and start stay | Window (ImGui) | — | ✓ | to do |
| 415 | `15bb842` | docs(progress): mark the Windows hand check as 'to do' in text the app's font can draw | Documents | — | — | n/a |
| 416 | `07d6c45` | docs(atlas): add the design decisions as the first team page | Window (ImGui) | — | ✓ | n/a |
| 417 | `a91ba50` | fix(atlas): wrap the Import panel's hint on its own line inside the panel | Window (ImGui) | — | ✓ | to do |
| 418 | `170049b` | feat(review): tell agents which formatting the Atlas draws when they write a page | Window (ImGui) | — | ✓ | to do |
| 419 | `a97846b` | feat(notes): edit notes in place and keep pictures and links of imported files pointing at the same files | Other | ✓ | — | to do |
| 420 | `8f02190` | feat(markdown): draw colours, highlights, strikes, links, callouts, task lists, line breaks and coloured code | Other | ✓ | — | to do |
| 421 | `95fedf7` | feat(ui): show repository pictures in pages and open links in the Atlas | Window (ImGui) | — | ✓ | to do |
| 422 | `9aaee62` | feat(ui): add a Markdown editor with a formatting row on hover for notes, team pages and memory cards | Window (ImGui) | — | ✓ | to do |
| 423 | `2d844b7` | docs(design): show the design decisions with pictures, callouts, status colours and open tasks | Window (ImGui) | — | ✓ | n/a |
| 424 | `3f5906e` | feat(git): list branches, fetch, and make a local branch without switching to it | Git tools | — | — | to do |
| 425 | `e91efba` | feat(flows): add Value and Subflow steps, flow sections, and a Start that asks for a branch or a file | Window (ImGui) | — | ✓ | to do |
| 426 | `fada0bb` | feat(flows): add ready-made flows by section and check that every change waits for an approval | Window (ImGui) | ✓ | ✓ | to do |
| 427 | `e865193` | feat(flows): let agents read, check and save flows; run_flow walks sub-flows and stops at approvals | Window (ImGui) | — | ✓ | to do |
| 428 | `d7b73dd` | feat(ui): fold flows into sections, add a node-shaped add menu, Subflow steps and a branch list to run | Window (ImGui) | — | ✓ | to do |
| 429 | `60d7e72` | feat(chat): run flows without a model step from the mode pill offline, and start a chat when a pin has none | Window (ImGui) | — | ✓ | to do |
| 430 | `0bc305b` | refactor(ui): remove bridge events and options nothing uses | Window (ImGui) | — | ✓ | to do |
| 431 | `e2b037d` | docs: record the flow library, close the hook audit and update the design decisions | Documents | — | — | n/a |
| 432 | `5bb54f8` | docs(progress): bring the tracker up to the latest commits | Documents | — | — | n/a |
| 433 | `8b9da96` | feat(core): add the rs-html v1 check and file types told the way VS Code tells them | Core and commands | ✓ | — | to do |
| 434 | `af59a5f` | feat(notes): file team pages in groups and read a callout's words as a note's first line | Other | — | — | to do |
| 435 | `c953ff7` | feat(atlas): draw rs-html pages as cards on the grid and show team page groups | Window (ImGui) | ✓ | ✓ | to do |
| 436 | `176aa80` | feat(ui): give files an icon and colour by type and show HTML files through rs-html | Window (ImGui) | — | ✓ | to do |
| 437 | `3cdab1a` | docs(study): compare the Atlas written by Haiku, Sonnet and Opus for three repositories | Documents | — | — | n/a |
| 438 | `39054ca` | docs(atlas): add the three model groups as team pages and record rs-html in the design | Window (ImGui) | — | ✓ | n/a |
