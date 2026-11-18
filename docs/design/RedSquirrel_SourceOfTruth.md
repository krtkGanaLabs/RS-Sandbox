> History: kept for reference, superseded by [status](../STATUS.md), the [engineering pages](../engineering/architecture.md), the [plans](../plans/agentpacket.md) and the [phases](../phase1/README.md). Its status table and roadmap stop around 0.9.9: for example the flow editor, local models and the first Windows build are no longer "planned" or "to do".

# RedSquirrel — Source of Truth

Architecture, design and status in one place. When this document and the code disagree, the code wins and this document gets fixed. Anything not built yet is marked **planned**.

---

## 1. Purpose

RedSquirrel is a C++ code assistant for large C++ code bases. It answers questions about the code and builds changes to it, with a Dear ImGui interface. It runs as a standalone app or as a static plugin inside APACE. It does not depend on one model vendor.

## 2. Principles

| Principle | What it means in practice |
|---|---|
| Local compute first | Indexing, resolving, graph queries and context building run on the PC, once at init and then in small incremental steps. Model tokens are spent only on reasoning. |
| Precise for small and broad questions | Exact symbol hits come first, then the call/include graph, then lexical search, within fixed token budgets. |
| Minimal dependencies | SQLite (C API), tree-sitter, TinyXML2, nlohmann/json, googletest for tests. No Python, no LangChain, no DLLs. |
| Thread safety | Queued commands, published copies, no lock across work, fixed lock order (section 8). |
| Readable C++ | C++20, one singleton (`RSCore`), plain structs, RAII, scoped locks, descriptive names, one folder per area. |
| Vendor and model independence | Neutral chat types; providers translate. Cloud or local models behind the same interface. |
| Every setting in the GUI | All settings are plain structs, drawn by one generic settings layer (**planned**). |
| Agents are flows | Agents, tools and approvals are nodes in a graph, like the APACE Process Manager, not hidden code. |
| Don't overengineer | Build what the next step needs. |

## 3. System overview

```mermaid
flowchart TB
    subgraph Hosts
        SA[Standalone app<br/>ImGui window]
        AP[APACE<br/>static plugin, IPlugin hooks]
    end
    subgraph UI["UI (ui/imgui)"]
        Chat[Chat + flow picker]
        Nav[Navigator / atlas]
        View[Code & diff viewers]
        FE[Flow editor - planned]
        SL[Settings layer - planned]
    end
    SA --> UI
    AP --> UI
    UI --> Core[RSCore::Instance]
    subgraph RSCore
        Common
        Storage
        Index
        Overview
        Retrieval
        Flow
        Agent
        Chat
        Command
        Llm
    end
    Core --> RSCore
    Storage --> DB[(SQLite, WAL<br/>per-user data folder)]
    Index --> Repo[[Repository files]]
    Index --> Shared[[.redsquirrel/ shared index<br/>in the repository]]
    Llm --> Prov[Model providers<br/>Claude (Messages) / chat completions (Copilot-style, local)]
    Flow --> Layouts[[Flow XML<br/>.redsquirrel/flows or user folder]]
```

### Folder layout

```
RSCore/
  RSCore.h/.cpp        singleton: Start/Stop, owns every store and service
  CMakeLists.txt       RSCore, RedSquirrelTreeSitter, RedSquirrelTinyXml, RSCoreTests
  Common/              hash, ids, log sink, paths, settings structs, mailbox
  Storage/             SQLite wrapper, migrations, stores
  Index/               file rules, scanner, watcher, C++ parser, facts, resolver, pipeline, shared index
  Overview/            atlas and repository profile
  Retrieval/           search, graph queries, slicer, context builder, context seed
  Flow/                node model, registry, graph, XML, runner
  Agent/               Agent and Tool nodes, tool registry, code tools, default flows, flow library
  Chat/                chat service: messages start flow runs, events for the UI, notes, approvals
  Command/             command registry, policy, activity log, code commands
  Cli/                 rs command line and rs mcp server (adapters on the commands)
  Llm/                 chat types, HTTP transport, providers, recorded transport
  Tests/               googletest suites, one per area
ui/imgui/              ImGui front end on RSCore (bridge worker for the panels, CoreSession for the chat)
integration/apace/     APACE plugin glue
third_party/           vendored sources (tree-sitter, sqlite, tinyxml2, nlohmann, googletest)
```

## 4. The core singleton

`RSCore::Instance()` is the single entry point.

- `Start(CoreSettings)` opens the database, applies migrations and creates the stores and services. `Stop()` tears them down in reverse; the indexing service is created last and reset first.
- Accessors: `Settings()`, `GetDatabase()`, `Repositories()`, `WorkingSet()`, `Files()`, `Symbols()`, `IndexRuns()`, `Facts()`, `Documents()`, `Graph()`, `Profiles()`, `Indexing()`, `IndexingStores()`.
- `CoreSettings` holds `StorageSettings` (database file, layout folder), `IndexSettings` (globs, excluded folders, max file size, parse threads, document size limit, watch and intervals, shared index on/off and folder) and `RetrievalSettings` (budgets).

## 5. Modules

### 5.1 Common

| Piece | Role |
|---|---|
| `RedSquirrelHash` | SHA-256 (file contents), BLAKE2b (ids) |
| `RedSquirrelIds` | `RepositoryId`, `FileId`, `SymbolId` (BLAKE2b of parts joined by `\x1f`, first 24 hex), `RandomId`, `NowUtc`, `NormalisePath` |
| `RedSquirrelLog` | `Log` through a sink set by the host (`SetLogSink`), so APACE gets the messages in its own log |
| `RedSquirrelPaths` | UTF-8 path conversion, `InsideRoot`, `DefaultDataFolder` |
| `RedSquirrelSettings.h` | the settings structs |
| `RedSquirrelMailbox.h` | hand one request to running work (section 8) |

### 5.2 Storage

- A thin RAII wrapper over the sqlite3 C API: `Statement` (Bind/Step/Run/Reset, binds only up to `ParameterCount()`), `Connection`, `Transaction`, `Database`.
- `Database::ForThisThread()` gives each thread its own connection; WAL keeps readers from blocking the writer.
- Stores, one per table group: Repository, WorkingSet, File, Symbol, IndexRun, Fact, Document, Graph, Profile, FlowRun.

### 5.3 Index — the index run

```mermaid
flowchart LR
    A[Scan repository<br/>globs, excludes, size limit] --> B[Compare SHA-256<br/>with stored states]
    B -->|unchanged| Z[Skip file]
    B -->|new / changed| C{Shared index has<br/>same sha256 + parser version?}
    C -->|yes| D[Take facts from<br/>.redsquirrel/facts]
    C -->|no| E[Parallel parse<br/>tree-sitter-cpp, one slot per thread]
    D --> F[Save symbols + file_facts]
    E --> F
    F --> G{Anything changed?}
    G -->|no| H[Done, no resolve]
    G -->|yes| I[Resolve whole repository<br/>from stored facts]
    I --> J[Diff-sync graph_edges<br/>and symbol_references]
    J --> K[Documents: split + doc_chunks]
    K --> L[Profile + atlas]
```

- **Parser.** `CppParser` uses the tree-sitter C API and the vendored C++ grammar. Output per file is a `ParsedFile`: symbols, includes, calls, inheritance, variables and references. Namespaces are recovered without doubling.
- **Facts.** `FactsCodec` writes a file's parse result as tab-separated lines (`S` symbol, `I` include, `C` call, `H` inheritance, `V` variable, `R` reference). Stored in `file_facts`, and exported to the shared index.
- **Resolver.** Turns names into edges with a rule ladder and a confidence per rule:

| Rule | Confidence |
|---|---|
| qualified_name | 0.95 |
| same_file | 0.90 |
| receiver_type | 0.88 |
| receiver_class | 0.85 |
| method_of_scope | 0.80 |
| namespace_scope | 0.78 |
| include_closure | 0.70 |
| global_unique | 0.55 |
| ambiguous (up to 3 candidates) | 0.25 |

- **Services.** `IndexService` starts, cancels and watches runs (one thread per run, one `IndexWatcher` per repository). `SharedIndex` loads and exports `.redsquirrel/facts/<module>.facts` with a `format.txt`.
- **Measured.** googletest repository (167 files, 30,252 edges): first run 1.2 s, unchanged second run 24 ms (debug build, Linux).

### 5.4 Overview

- `BuildAtlas`: modules, folders and their sizes for the navigator.
- `BuildProfile` / `ProfileStore`: the repository's conventions and key facts, used as cheap context.

### 5.5 Retrieval — the question flow

```mermaid
flowchart LR
    Q[Question] --> T[QueryTerms]
    T --> S1[Exact symbol hits<br/>score >= 50]
    T --> S2[FTS5 symbols + documents]
    T --> S3[Grep]
    S1 --> G[Graph: callers, callees,<br/>class tree, includes, impact]
    S1 & S2 & S3 & G --> CB[ContextBuilder<br/>Pinned < Exact < Graph < Lexical]
    CB --> SL[Slicer: only the lines that matter]
    SL --> SEED[Context seed<br/>within token budgets]
    SEED --> FR[Flow run: Agent + Tool nodes]
    FR --> AP{Approval node}
    AP -->|approved| ANS[Answer / diff card]
    AP -->|rejected + note| FR
```

- `CodeSearch`: Symbols, Exact, Documents, Grep. Declarations shadowed by a definition are dropped; definitions get +1.
- `GraphQueries`: CallersOf, CalleesOf, CallHierarchy, ClassAncestors/Descendants/Methods, FileSymbols, IncludedBy/IncludesOf, Neighbourhood, ImpactOfFile, FactsAround. Results render as short `GraphFact` lines.
- Budgets (default): context 5000 tokens, pinned 1200, seed 1500. Token estimate: 1 per 4 alphanumeric characters plus 1 per punctuation mark or line break.
- `ContextBuilder` trims exact chunks to fit rather than dropping them.

### 5.6 Flow — agents as node graphs

Same conventions as the APACE Process Manager, in a small model of its own (no APACECore dependency):

| Item | Convention |
|---|---|
| Node ids | Start = 1, End = 2, custom nodes from 3 |
| Pin keys | `InputPinKey = (pin << 24) \| node`; output pins add `0x80` to the pin |
| Link key | `(outKey << 32) \| inKey` |
| Node states | Idle, Ready, Running, Done, DoneAlt, Error |
| File | `<APACE FileType="RedSquirrelFlow" Version="1.0">`, links `out=\|in=\|node=`, positions `X=..\|Y=..` |
| Registry | `Register<T>("Path/Name")`; each type has static `typeDescription` and `typeSummary` |

Node kinds:

| Node | Status | Pins / properties |
|---|---|---|
| Start, End | done | — |
| Approval | done | out: Approved / Rejected; `value`, `noteTo` |
| Branch | done | out: Yes / No; `value`, `match`, `contains` |
| Agent | done | provider, instructions, Reads (values), Writes (value), tools list, max model calls, max answer tokens |
| Tool | done | tool, JSON arguments with `{{value}}` placeholders, Writes |

Runner state machine:

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Running: Start / Resume (checkpoint)
    Running --> Waiting: Approval node reached
    Waiting --> Running: Decide(approved / rejected + note)
    Running --> Paused: node Error
    Paused --> Running: Continue (failed try not counted)
    Running --> Paused: maxVisits exceeded (node Error)
    Running --> Finished: End reached
    Running --> Cancelled: Cancel
    Waiting --> Cancelled: Cancel
    Paused --> Cancelled: Cancel
    Finished --> [*]
    Cancelled --> [*]
```

- One `std::jthread` per run. Commands (`FlowCmd`: Start, Resume, Decide, Continue, Cancel) are structs in a `std::variant`, queued and handled one at a time.
- The run thread works on its own copy; readers get the `published` snapshot under the mutex.
- Every step is checkpointed to `flow_runs` (`RunSnapshot::Encode/Decode`), so a run resumes after a restart.
- `Steer` puts a note into the running node's mailbox (the user typing during a run).
- A node stopped by Cancel ends the run as Cancelled, not as a failed node.

### 5.7 Agent — agents, tools and default flows

- **`AgentServices`** is what a run's `FlowContext` points to: the providers (first is the default), the `ToolRegistry`, and callbacks `onText`, `onToolCall`, `onUsage`. The callbacks run on the run's thread; the UI queues what it shows.
- **`NodeAgent`** builds one prompt from the values it reads (`## question`, `## context`, ...), then loops: take steering notes, call the model, run the requested tools (only those in its list; others are refused as an error result), until the model answers or the call limit is reached. The answer goes to its output value. A model error pauses the run (Continue retries).
- **`NodeTool`** runs one tool without a model, arguments filled from values.
- **`ToolRegistry`** holds `ToolDefinition`s (schema, C++ handler, `changesFiles`). Filled once, then read-only, so runs share it. Unknown tools, bad arguments and exceptions come back as error results; results are cut to a budget (`LimitText`).
- **Code tools** are the code commands (section 5.9), given to agents through `AddCommandTools`; all read-only, about 1500 tokens per result at most: `search_symbols`, `read_symbol`, `read_code`, `find_text`, `search_docs`, `callers`, `callees`, `class_hierarchy`, `file_overview`. Short names resolve to up to three qualified names.
- **Default flows** (`MakeAskFlow`, `MakeBuildFlow`):

```mermaid
flowchart LR
    subgraph Ask
        S1((Start)) --> A1[Agent: Answer<br/>reads question, context] --> E1((End))
    end
    subgraph Build
        S2((Start)) --> P[Agent: Plan] --> AP{Approve plan}
        AP -->|Rejected + note → planFeedback| P
        AP -->|Approved| C[Agent: Change<br/>writes unified diff] --> AC{Approve change}
        AC -->|Rejected + note → changeFeedback| C
        AC -->|Approved| E2((End))
    end
```

Applying the approved diff to the files comes with the git tools (**planned**).

### 5.8 Llm — providers

```mermaid
flowchart LR
    AG[Agent node] --> REQ[ChatRequest<br/>neutral types]
    REQ --> P{Provider}
    P --> AN[Anthropic Messages]
    P --> OA[Chat completions]
    P --> LC[Local llama.cpp - planned]
    AN & OA --> RT[PostWithRetries] --> HT[HttpTransport<br/>WinHTTP / test doubles]
    HT --> SSE[SseReader] --> TURN[ModelTurn<br/>text, tool calls, usage, error]
```

- **Neutral types** (`RedSquirrelChat.h`, written): `ChatMessage`, `ChatRole`, `ToolCall`, `ToolSchema`, `ChatRequest`, `TokenUsage`, `ModelTurn` (errors as a string, empty = success).
- **Transport** (`RedSquirrelHttp`, written): `HttpTransport` interface, `RetryPolicy`, `PostWithRetries` (429/500/502/503/504/529 and failed connections; backoff 1, 2, 4… up to 16 s; no retry once streaming has started), `SseReader`. WinHTTP on Windows (`RedSquirrelWinHttp.cpp`, system proxy, cancel checked between reads; not yet built on Windows); `MissingTransport` elsewhere.
- **Anthropic** (`AnthropicFormat`): `/v1/messages`, `x-api-key`, `anthropic-version: 2023-06-01`, `cache_control: ephemeral` on the system prompt and last tool, content blocks with `tool_use` / `tool_result`, streaming.
- **Chat completions** (`ChatCompletionsFormat`, kind `chat-completions`): the wire format of Copilot-style endpoints and local servers. `/chat/completions`, Bearer key, `tool_calls` with JSON-string arguments, `stream_options.include_usage`. Covers most hosted and self-hosted servers.
- **ChatProvider** runs one request: builds the body, posts with retries, streams text to a callback, returns a `ModelTurn`.
- **ProviderSettings** (in `CoreSettings::providers`): name, kind, base URL, model, API key environment variable, stream, prompt caching, timeout, retries. Keys are read from the environment, never stored. Max tokens and temperature travel with each `ChatRequest`.
- **Test double**: `RecordedTransport` keeps every request and answers with queued replies. No network in tests.
- **MCP** (**planned**): RedSquirrel as a client of the existing APACE remote-control MCP server; its own MCP server later, if needed. Both can work side by side.
- **Local models** (**planned**): llama.cpp behind a build flag, GGUF files; production models of EU/US origin with an open licence. The Qwen GGUF in `third_party/GGUF` is only for plumbing tests.

### 5.9 Command — one registry for every front end

RedSquirrel is a C++ code analyser first; AI is one way to use it. Every action is a command, the same for a button, the chat, the `rs` command line and MCP hosts (Claude Code, Copilot, Copilot Studio). Details: `docs/engineering/09-commands-cli-mcp.md`.

```mermaid
flowchart TB
    UI[ImGui] --> REG
    AG[Agent nodes<br/>AddCommandTools] --> REG
    CLI[rs] --> REG
    MCP[rs mcp<br/>Claude Code, Copilot] --> REG
    REG[CommandRegistry::Run<br/>check arguments · tier ceiling · activity log] --> SETS[Command sets per area<br/>code, later view, settings, flow, APACE navigation]
    SETS --> SVC[RSCore services]
```

- A **command** is data: area, unique name, summary, parameters (kinds, ranges, choices), tier, handler. Schema, help text and checks come from it; no handler parses its own input.
- **Tiers**: Navigate, Change, Approve. People may approve; scripts and AI hosts at most change, so an AI never approves its own work.
- **Activity log**: one JSON line per command run, one file per day, with user, machine, client, repository, commit, conversation, run, command, outcome, tokens and duration. Written by the policy layer only. Packing old days is planned.
- **Code commands** (area `code`, read-only): the nine former code tools, now also with data for scripts. Agent nodes get them through `AddCommandTools`, so their calls are checked and logged too.
- **`rs`**: `rs callers Axis::Home`, `rs --json search_symbols Home`, `rs index`, `rs help`; the index is refreshed before each command.
- **`rs mcp`**: JSON-RPC over stdio; hosts see only the commands up to their tier.
- **Live APACE** stays a separate safety domain. The Netherlands server is to be reached through RedSquirrel (an allowlist of its commands, logged and gated), not directly by AI hosts.
- Size so far: about 1,300 lines for the registry, policy, log, code commands, CLI and MCP together.

### 5.10 Works without AI

The index, graph and atlas need no model. Planned views on the existing queries: code map (atlas), impact view (`ImpactOfFile`, `CallersOf`), navigator (definition, call hierarchy, class tree, references), and a review helper that lists the functions a branch touches and who calls them, as a checklist for a pull request.

## 6. Chat and flows

The chat is the front end; flows are what runs behind it.

```mermaid
sequenceDiagram
    actor User
    participant Chat as Chat panel
    participant Run as FlowRun (own thread)
    participant Agent as Agent node
    participant Box as Mailbox
    User->>Chat: pick flow (Ask / Build / team flow), send message
    Chat->>Run: Start(flow, conversation, seed)
    Run->>Agent: run node
    Agent-->>Chat: stream text into reply card (phase pills = flow steps)
    User->>Chat: types while running
    Chat->>Box: Steer(note)
    Box-->>Agent: note taken between steps
    Run-->>Chat: Approval node → plan / diff card
    User->>Chat: Approve / Reject + note
    Chat->>Run: Decide(...)
    Run-->>Chat: Done → final answer
```

`ChatService` (one per open repository) does this; the UI only draws.

- **Send** starts the chosen flow with three values: `question`, `context` (the context seed, built locally) and `history` (the newest earlier messages, up to 3000 characters). While a run works, a new message becomes a **note**: it is handed to the working agent on a helper thread (the UI never waits) and a `Note` event says whether the agent took it. While a run waits or is paused, `Send` answers `Busy`.
- **Events** (`Started`, `Step`, `Text`, `ToolCall`, `Waiting`, `Paused`, `Finished`, `Cancelled`, `Note`) are queued by the run threads and taken by the UI thread once per frame (`TakeEvents`). `Waiting` carries the plan or diff the approval node shows; `Finished` carries the reply (the `answer` value, or the last approved value), already saved as a message, and the run's token usage.
- **Decide / Continue / Cancel** act on the conversation's run. **Reopen** carries on a run that waited or was paused when the app closed (closing never cancels a waiting run).
- **Flow picker**: `FlowLibrary` lists the built-in Ask and Build, the team's flows in `.redsquirrel/flows/` and personal flows in the data folder. A file overrides a built-in flow of the same name, a personal one a team one.
- Messages and conversations are stored by `ConversationStore`.
- Not yet: pinned files and the working set in the seed, the ImGui cards on top of these events.

## 7. Data

### 7.1 Where data lives

| Place | What | Shared? |
|---|---|---|
| Per-user data folder (`DefaultDataFolder`) | SQLite database: index, conversations, runs, settings | no |
| APACE workspace | UI layouts when hosted in APACE | per workspace |
| `.redsquirrel/` in the repository | `facts/<module>.facts` + `format.txt` (shared index), `flows/` (team flows) | yes, through git |

The shared index lets a teammate skip parsing: files with the same SHA-256 and parser version are taken as-is, and only the resolve runs locally.

### 7.2 Tables

| Migrations | Tables | Owner |
|---|---|---|
| 0001–0009 (from the Python schema) | repositories, files, symbols, symbols_fts (FTS5, triggers), index_runs | Repository/File/Symbol/IndexRun stores |
| | graph_edges, symbol_references | GraphStore |
| | doc_chunks (FTS5) | DocumentStore |
| | repo_profile, repo_profile_source, atlas | Overview |
| | working_set, pinned_context | WorkingSetStore / Retrieval |
| | conversations, messages | ConversationStore |
| | memory | (**to be ported**) |
| | change_proposals, proposal_files | Build flow (**to be ported**) |
| | traces, trace_steps, app_config | diagnostics, settings |
| 0010_file_facts | file_facts | FactStore |
| 0011_flow_runs | flow_runs | FlowRunStore |
| | schema_migrations | Migrations |

## 8. Threading

Full rules: `docs/engineering/08-threading.md`. Summary:

1. **Callers queue, workers act.** Commands are plain structs; workers publish copies for readers.
2. **Mailbox for running work.** One request at a time, the sender waits in real time and withdraws if not taken, closing answers anything pending.
3. **No lock across work, fixed lock order.** Service lock before worker lock.
4. **Atomic flags** with release/acquire; results go into slots fixed before threads start.
5. **One SQLite connection per thread**, WAL, short transactions, never across a model call.

```mermaid
sequenceDiagram
    participant UI as Sender (UI thread)
    participant MB as Mailbox
    participant W as Worker (run thread)
    W->>MB: Open() (RAII OpenScope)
    UI->>MB: Send(request, timeout)
    Note over MB: Pending
    alt taken in time
        W->>MB: Take() → Processing
        W->>MB: Answer(reply) → Done
        MB-->>UI: reply
    else not taken in time
        MB-->>UI: withdrawn (Empty)
    end
    W->>MB: Close() — a pending request gets the closing reply
```

## 9. APACE integration

- Static library linked with `/WHOLEARCHIVE`, `/MD`, `/std:c++20`, `/utf-8`. No DLL.
- The plugin implements the `IPlugin` UI hooks (`DrawMenu`, `DrawGui`) and passes a log sink to `SetLogSink`.
- Layouts are stored in the APACE workspace; the core data stays in the user's data folder.
- Gated by the APACE licence check.
- Standalone and plugin share the same `RSCore` and UI code; only the host differs.

## 10. Testing

- googletest suites per area: Hash, Storage, Index, TreeSitter, CppParser, IndexPipeline, Document, Resolver, Overview, Retrieval, Flow, Mailbox, Llm, Agent, Chat, Command, CodeCommands, Cli.
- Threaded tests repeated (`--gtest_repeat=30`).
- Model calls tested with Capture/Replay, never the network.
- Bugs fixed while porting from Python, now covered by tests: hashes saved before comparing (no re-parse), graph neighbours ranked above named symbols, doubled namespaces, stale `doc_chunks` after deleting documents.

## 11. Status

| Area | Status |
|---|---|
| Common, Storage, migrations 0001–0011 | done |
| Index: scan, parse, facts, resolve, edge diff sync, watcher, shared index | done |
| Overview: atlas, profile | done |
| Retrieval: search, graph queries, slicer, context builder, seed | done |
| Flow: model, registry, graph, XML, runner, checkpoints, steering | done |
| Mailbox, threading rules | done |
| Llm: chat types, retries, SSE, Claude (Messages), chat completions, recorded transport, tests | done |
| Llm: WinHTTP transport | builds with MSVC; first live call still to do |
| Agent and Tool nodes, tool registry, code tools, Ask/Build flows | done |
| Applying an approved diff: Build flow Apply step, `apply_diff` (Approve), one commit on `llmgen/`, undo/redo and status in the UI (git.exe, no libgit2) | done |
| Chat ↔ flow link in RSCore (service, events, notes, reopen, flow library, conversations) | done |
| Chat in the ImGui UI on RSCore (`RedSquirrelCoreSession`, `RedSquirrelChatFeed`, flow and model pickers, plan and diff cards, Try again, note indicator) | done; first MSVC UI build to do |
| Command registry, policy, activity log, code commands, `rs` CLI, `rs mcp` | done |
| UI, settings and flow command sets; activity log packing | done |
| Tokens per flow step (on the run's end, in What it did and on the reply), `rs chat` for whole flow runs from the terminal, `rs mcp` tool hints and session limits | done |
| APACE-navigation command set | planned |
| Views without AI: code map, impact view, navigator, review helper | done (Atlas, PR review) |
| Change set: a branch compared symbol by symbol (added, removed, body, signature, bases) with callers, caller paths, tests reaching it, class family, overrides and hand-overs, plus checks without a model; `change_set` command, in `review_changes`, the `.rsreview.md` file and Copy for agent; cards, checks and Tests to run in the PR review | done (Linux); first MSVC build to do |
| Azure DevOps link (read only, stored copy, demo data; WebView2 reader when its SDK is in third_party): Merge, Board and story pages drawn like ADO (avatars with votes, policies, thread cards, work item cards, board columns), thread markers on the diff, the PR in the review file and Copy for agent; Offline holds the sync off | done (Linux); MSVC build and the WebView2 reader to do |
| TestBench (beta): integration suites as commands (test_list, test_stats, test_import for hosts; test_history, test_approve, test_run, test_samples, test_from_flow, test_schema in the app), the Tests window, suites as flows under Flows > Tests, shared sample suites, the latest Windows check in the PR panel | done (Linux); MSVC build to do |
| HTML cards from agents (`ui/show_html`, Drey beta on litehtml): free layout, tables, inline SVG drawn as ImGui shapes in the theme's colours (arrowheads at both ends, quoted marker urls, context colours), Copy | done (Linux); first MSVC build to do |
| Offline meaning search: name families on one card (best match leads, up to 24 variants, a +N chip lists them); `find_text` at most 4 lines per file; generated eval sets 272/277 (98%) | done |
| Atlas written by agents (`atlas_slots`, `atlas_write`) into `.redsquirrel/atlas-written.json`, shared through git; home and file pages lead with it | done |
| Solution reader (.sln, .vcxproj, .filters) for the Solution Explorer | done |
| Panels on RSCore (repositories, index status, files, code viewer with tree-sitter colours, atlas, memory, pins, working set); models editable in Settings and kept in `app_config`; Python removed | done; undo/redo, git status count and the solution reader wait for the git and solution ports |
| Explain views (module map, call flow, impact, class tree, include cycles, file impact), SVG/HTML/Mermaid, Atlas and chat cards | done |
| Branch tools (branch_grep, branch_diff, branch_file) and branch reviews (`.rsreview.md`, `/review`) without switching branches | done |
| Approved changes: commit on `llmgen/` or left uncommitted for Visual Studio (Settings → Changes) | done |
| Hosts: `rs host claude / copilot / copilot-cli`; M365 by sharing files; M365 Copilot provider (text only, needs admin consent) | done |
| Other MCP servers behind tiers (`.redsquirrel/mcp-servers.json`), deny by default, Stop always allowed; AGENTS.md; Python adapter | done |
| Standalone window on GLFW + OpenGL 3; libcurl transport on Linux/macOS | done |
| Local models: build/measure scripts, LocalModelServer (GPU/CPU profiles, AVX2 and hash checks), Settings → Local model | done; to be measured on the RTX 5060 Ti, the 20 GB station and the laptops |
| Node editor canvas (imgui-node-editor 0.9.2) | planned |
| Generic settings layer | planned |
| Local models (llama.cpp) | planned |
| First MSVC build (VS 2026, MSVC 19.51): RSCore, 94 tests, `rs` | done |
| APACE plugin build | to do |

## 12. Roadmap

1. A live call to the provider at hand (GitHub Copilot now, Claude later) and `rs index` on APACE for real timings.
2. Hook `rs` / `rs mcp` into the AI command lines (instruction files, MCP config) and measure: about 20 real questions, with and without the tools.
3. Views without AI on the existing queries: code map, impact view, navigator, review helper.
4. View, settings and flow command sets: done.
5. Atlas Explainer (figure-first views from the index) and the PR review export: done, with the change set in the export.
5a. Change set next: before/after flowcharts per changed symbol in the Atlas (the change set already builds with the review on the activity tray).
5b. HTML cards: used sparingly (SVG pictures, free layout); rs-html pages stay on the Atlas grid.
6. First MSVC build and run of the UI (the panels are on RSCore, Python is gone).
7. Netherlands server through RedSquirrel: read-only allowlist first, motion only behind a sim gate and an approval.
8. Later, when needed: node editor canvas, generic settings layer on the command descriptors, local models.

## 13. Open decisions and risks

| Topic | Note |
|---|---|
| Windows | Builds and passes all tests with MSVC 19.51 (VS 2026); tests also run under AddressSanitizer on Linux. Not yet measured on the full APACE repository. |
| MCP | Client of the APACE remote-control MCP first; own server only if a use appears. A comparison (own agent vs MCP host) is to be discussed once the core runs; its suggestion is RSCore as the core, its `ToolRegistry` also served over MCP, live-APACE control kept a separate server. |
| Providers available | GitHub Copilot now, Claude from Dec/Jan; one setup for everyone, no separate hosted setups. Which Copilot endpoint the licence allows is to be checked (chat completions is covered by `ChatCompletionsFormat`). |
| Provider features | Stay general without holding a provider back: a capabilities description per provider (prompt caching, reasoning effort, parallel tool calls, context size) that each format maps to what it has, and ignores otherwise. |
| Netherlands MCP | Connect, but do not trust it: our client allows read-only verbs only; motion verbs blocked until the server has a sim gate; every call behind an Approval node; arguments checked on our side. |
| Local model choice | EU/US origin, open licence; size vs quality on developer PCs to be measured. |
| Shared index format | Versioned by `format.txt` and parser version; a grammar update invalidates it (by design). |
| Resolver accuracy | Heuristic for templates, macros and overloads; ambiguous edges are kept with low confidence rather than guessed. |
| Token cost | Budgets are fixed defaults; to be tuned per flow once Agent nodes run. |
| ImGui add-ons | ImPlot (MIT) for charts and report images, imgui-node-editor (MIT) for flows; check each licence and APACE's copies before adding to `third_party`. |
| Flow editor | APACE already builds `imgui_node_editor` 0.9.2; standalone needs it in `third_party`. APACE sets one current editor, so RedSquirrel switches with `SetCurrentEditor` and uses `SetGlobalTooltip` in the canvas. |
