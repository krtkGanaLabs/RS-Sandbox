# Commands, the command line and MCP

Every action of RedSquirrel is a **command**: the same for a button, the chat, the `rs` command line and MCP hosts such as Claude Code or Copilot. The index does the work; the front ends only translate.

## Layers

```
 Adapters      ImGui │ chat agents (AddCommandTools) │ rs │ rs mcp
                          ↓ only call CommandRegistry::Run(name, arguments, caller)
 Policy        arguments checked against the parameters, tier ceiling per caller, activity log
                          ↓
 Command sets  one file per area (Command/RedSquirrelCodeCommands.cpp, ...)
                          ↓ only call existing services
 RSCore        index, graph, retrieval, flows
```

- **Command** (`Command/RedSquirrelCommand.h`): area, a unique name, a one-line summary, parameters (`Text`, `Integer`, `Number`, `Toggle`, `Choice`, `List`, with ranges and choices), a tier and a handler. The JSON schema for models and MCP, the `rs help` text and the checks all come from this one description.
- **Tiers**: `Navigate` reads, `Change` changes RedSquirrel state, `Approve` decides on a plan, a change or the machine. People in the UI may approve; scripts and AI hosts may at most change, so an AI never approves its own work. An MCP host does not even see commands above its tier.
- **Arguments** are checked once, in the registry: unknown names, missing required values, wrong types, numbers out of range or not finite are refused before a handler runs. No handler parses its own input.
- **A handler** is a few lines that call a service. When one grows, the logic belongs in the service.
- **Git** (`Command/RedSquirrelGitCommands.cpp`, on `Git/RedSquirrelGitWorkspace`): `git_status` reads; `apply_diff` is an `Approve` command. The Build flow's Apply step runs it after the person approved the diff, through the run's action tools, which no model is offered. A change becomes one commit on an `llmgen/` branch; a working tree with uncommitted changes is never touched, nothing is fetched or pushed, and only the diff's files are committed. Undo and redo move that branch back and forward (`git reset --keep`).

## Activity log

Every command run is one JSON line in `<data folder>/Activity/activity-YYYY-MM-DD.jsonl`: time (UTC), user, machine, client (`ui`, `cli`, `mcp:<host>`, `agent`), repository, commit (read from `.git`), conversation, run, command, tier, shortened arguments, outcome, tokens and duration. Prompts and answers stay in the database. Agents never write the log; the policy layer does. One file per day, so old days can be packed or handed on as a whole (`rs log pack days=N` merges older days).

Flow runs are written next to the commands their agents ran (client `chat`): `flow.started`, `flow.waiting`, `flow.approved` / `flow.rejected`, `flow.finished`, `flow.paused`, `flow.cancelled`, with tokens and time. The log is personal. Two levels, set in Settings → Changes or with `rs log level summary|full` (stored as `log_detail`):

- **Summary** (default): arguments shortened to 300 characters, no answers, no code.
- **Full**: whole arguments and answers (up to 20,000 characters each). On Windows they are sealed with DPAPI (`crypt32`, no key of our own), so only the same person on the same PC reads them back; elsewhere the files are owner-only.

`rs log [words] [days=N] [limit=N]` reads it back, newest last; `--json` for scripts.

## What the call graph knows

Besides plain calls, the index records links that a reader of the code would follow, each named for what it is.
`callers`, `callees`, the explain views and the Atlas show the name; dashed lines in pictures are links that are
not a direct call.

| Link | Meaning | Example |
|---|---|---|
| calls | a direct call | `StartAbs()` calls `StartCommand()` |
| may run | a call to a virtual method may run each override | `axis->Reset()` may run `LinearAxis::Reset` |
| hands over | a function passed as a value runs later | `CREATE_THREAD(WorkerThread)`, `std::thread(&Axis::Run, this)` |
| wakes | `notify_one`/`notify_all` on a condition variable wakes the function that waits on it | `TryStartCommand` wakes `WorkerThread` |
| calls back | calling a `std::function` member | `command.done(ok)` |
| reads / writes | a function uses a data member | `users AxisBase::cmdTargetPos` |

Calls also follow declarations: a call to a function declared in a header the file includes, directly or through
other headers, goes to that function's definition wherever it is. `auto` variables and range-for loops take the
type of the function result they come from. Without a compile database, macros are not expanded and calls
through plain function pointers stay unknown.

Index runs rewrite only the graph rows of files whose links changed; a fingerprint per file decides. A changed
resolver version resolves everything again once.

## Checking retrieval

`rs eval <cases.json>` scores questions with known answers against an indexed repository (see
`tools/retrieval-eval/README.md`). The test suite runs `RSCore/Tests/Fixtures/machine.eval.json` against the
fixture repository next to it on every build.

## Memory, handoffs and reports

- `remember`, `recall`, `forget`: personal notes about the repository in RedSquirrel's database. A note about a file records its SHA-256; `recall` marks it stale once the file changed.
- `share_memory` (Approve, so only a person): copies a note to `.redsquirrel/team-memory.jsonl` to commit; `recall` reads that file too.
- `handoff_save`, `handoff_load`, `handoffs`: leave work for the next session (Claude, Copilot or a person); loading names the files that changed since.
- `export_report`: one `.rsreport.md` with front matter, the text, explain pictures as embedded SVG `data:` images and an `rs-report` JSON block at the end, so tools read the figures back without parsing prose.

In the app, agents also get `open_file` and `show_picture` (area `ui`, Navigate): they only queue what to show, and the window takes it once per frame.

## The `rs` command line

```
rs [--repo <folder>] [--data <folder>] [--json] [--no-index] <command> [value ...] [name=value ...]

rs index                              update the index, say what changed
rs callers Axis::Home
rs read_code motion/Axis.cpp start_line=40 end_line=80
rs --json search_symbols Home limit=5 for scripts
rs help [command]
rs mcp                                serve the commands to an MCP host over stdio (only in a build with REDSQUIRREL_WITH_MCP_SERVER)
```

- Plain values fill the required parameters in order; `name=value` sets any parameter.
- Before each command the index is brought up to date (fast when nothing changed); `--no-index` skips it.
- Exit code 0 on success, 1 when the command failed, 2 for a wrong command line. Problems go to stderr, the answer to stdout.

### `rs chat`: a whole flow from the terminal

```
rs chat "<question>" [flow=Ask] [model=<name>] [timeout=300]
rs --json chat "<question>"           the answer, steps, tokens (total and per step), model calls and time
```

- Built like the app's chat: the saved models (or the defaults), the parts from `quick_model` and `strong_model`, the team's and your flows.
- Agents get the read-only code tools, plus `explain_view`, `review_changes` and `change_set`. Tool steps may only read, so a terminal run changes nothing.
- The tokens per step go to stderr; `--json` gives everything on stdout.
- Exit codes: 0 finished, 3 waiting for a person (the plan or diff comes back; decide in the app), 1 paused, cancelled or timed out, 2 for a wrong call or no model.
- Offline (`model_mode` not connected, or no model) it refuses and says what to set. `run_flow` runs a flow's command steps offline.
- The conversation is saved, so the app can continue it; a waiting run stays open for Reopen.

## Using it from AI command lines

**Shell tool:** Claude Code, the Copilot CLI and Copilot agent mode can run `rs` directly. A line in `CLAUDE.md` or `.github/copilot-instructions.md` is enough, for example: "For questions about C++ structure (callers, class trees, includes, where a symbol is), run `rs <command>`; `rs help` lists the commands."

**MCP** (only in a build with `REDSQUIRREL_WITH_MCP_SERVER`, which is OFF by default and has to be set by hand; stdio only, no port): hosts that load MCP servers start `rs mcp` and see the commands as tools with their schemas. Examples (check the exact form against the host version you use):

```
# Claude Code
claude mcp add redsquirrel -- rs mcp --repo D:\Code\APACE

# VS Code (Copilot agent mode), .vscode/mcp.json
{ "servers": { "redsquirrel": { "type": "stdio", "command": "rs", "args": ["mcp", "--repo", "${workspaceFolder}"] } } }
```

The server speaks JSON-RPC 2.0, one message per line (`initialize`, `tools/list`, `tools/call`, `ping`), protocol versions 2025-06-18, 2025-03-26 and 2024-11-05. The index is refreshed before a call at most every 5 seconds.

Limits per host session:

- Every tool carries annotations (`readOnlyHint`, `destructiveHint`, `idempotentHint`, `openWorldHint`), so hosts ask the person before a call that is not read-only.
- At most 25 Change-tier calls a session; after that a person starts a new session.
- At most 120 calls a minute.
- Results are cut at 60,000 characters (never inside a UTF-8 character), with a note saying so.
- A message line over 1 MiB is refused.

### Connecting a host in one step

`rs --repo <folder> host claude` or `host copilot` shows the files it would write; add `write` to save them. It adds a `redsquirrel` server to `.mcp.json` (Claude Code) or `.vscode/mcp.json` (Copilot in VS Code), keeping the other entries (comments in the file are not kept), and a marked section to `CLAUDE.md` or `.github/copilot-instructions.md` that says which tools to use. Running it again replaces that section. `apply_diff` is an Approve command, so MCP hosts never see it. `rs host` belongs to the same build flag as `rs mcp`.

### Other MCP servers behind RedSquirrel

List another server in `.redsquirrel/mcp-servers.json` (example in `integration/mcp/`). RedSquirrel starts it, reads its tools and adds each as a command `<key>_<tool>` in area `remote`, with a tier from the patterns: `always` and `navigate` are Navigate, `change` is Change, `approve` and anything not listed is Approve (a person only; MCP hosts do not see it). Values with a line break or NUL are refused before they reach the server, and the tool's own schema is checked by the registry. Tools with parameters RedSquirrel cannot check (objects) are left out and logged. Their answers come back marked as data from that server, not instructions. A tool that passes any command line on (a remote-control server's `apace_do`) is named as `rawCommand` with a verb table (`integration/apace/rsguard-verbs.json`, shared with APACE's remote-control guard): the tool itself stays at its policy tier, and RedSquirrel adds `<key>_<tool>_read` at Navigate, which refuses every command the table does not class as `read`. That read-only form is the one the app's agents can use. `rs` starts the servers only for `help` or a remote command typed by a person; `rs mcp` never offers them, so an MCP host that wants another server connects to it itself, under its own trust settings.

## Adding a command

1. Add a descriptor and a short handler to the command set of its area (or a new file for a new area).
2. Pick the lowest tier that fits.
3. Test it through `CommandRegistry::Run`, as `Tests/RedSquirrelCommandTests.cpp` does. The adapters need no change.
