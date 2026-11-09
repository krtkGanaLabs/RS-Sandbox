# RedSquirrel – notes for AI assistants and reviewers

RedSquirrel is a C++ code assistant for large C++ code bases (built for APACE). A local index
(tree-sitter, SQLite) answers most questions without a model; models are asked only for what the
index cannot answer. It runs as a Dear ImGui app, as an APACE plugin, and as `rs` / `rs mcp`.

## How it fits next to an existing MCP server

RedSquirrel does not replace a team's own MCP server; it adds to it.

| | Your server (e.g. Python, live machine control) | RedSquirrel (`rs mcp`, C++) |
|---|---|---|
| Knows | the running equipment: state, axes, processes | the code: symbols, callers, impact, branches, reviews |
| Typical tools | `state.get`, `axes.move`, `process.start` | `search_symbols`, `callers`, `explain_view`, `review_changes`, `branch_diff` |
| Changes | the machine | nothing; diffs are applied only after a person approves them in RedSquirrel |

Two ways to use both in one session:

1. **Side by side:** list both servers in the host's MCP config (see `integration/mcp/claude-desktop.example.json`).
2. **Through RedSquirrel's guard:** list your server in `.redsquirrel/mcp-servers.json`
   (see `integration/mcp/mcp-servers.example.json`). RedSquirrel then offers its tools as commands with a tier:
   - `always` (e.g. stop, abort): allowed for everyone, never blocked
   - `navigate`: reads, allowed for models and hosts
   - `change`: allowed for hosts, not decided by a model alone
   - `approve` and anything not listed: a person only, in RedSquirrel's UI; MCP hosts do not even see these tools
   - every value is checked: line breaks and NUL are refused, so no argument can add a second command

The real safety rule for motion belongs in the equipment software itself, at the one function every
motion path passes (limits, finite values, simulation or locally armed); RedSquirrel's tiers are a
second line, not the first.

## Connect a host in one step

```
rs --repo <repository> host claude     # or: host copilot   (shows the files; add "write" to save them)
```

## Build and test

```
cmake -S RSCore -B build -DSQLITE_DIR=<sqlite amalgamation>      && cmake --build build && build/RSCoreTests
cmake -S ui/imgui -B build-ui -DSQLITE_DIR=... -DGLFW_DIR=<glfw>   && cmake --build build-ui
```
C++20, no runtime downloads (everything is in `third_party/`), Windows, Linux and macOS.

## Where things are

- `RSCore/` – index, retrieval, flows, agents, models, chat, commands, git, review, `rs`, MCP server and client
- `ui/imgui/` – the ImGui front end; `integration/apace/` – the APACE plugin
- `docs/design/RedSquirrel_SourceOfTruth.md` – decisions and status; `docs/engineering/` – threading, commands, CLI, MCP

## Conventions

- Names: `RedSquirrel*` files and classes, `GUI_RedSquirrel*` for drawing code, namespace `redsquirrel`.
- One command per action in `CommandRegistry`, with a schema and a tier; handlers only call services.
- Commits: `<type>(<scope>): <summary>` with feat, fix, refactor, test, docs or chore.
- Thread safety first: one SQLite connection per thread, a mailbox for running work, scoped locks.
