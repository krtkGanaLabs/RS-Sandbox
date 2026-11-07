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

Every command run is one JSON line in `<data folder>/Activity/activity-YYYY-MM-DD.jsonl`: time (UTC), user, machine, client (`ui`, `cli`, `mcp:<host>`, `agent`), repository, commit (read from `.git`), conversation, run, command, tier, shortened arguments, outcome, tokens and duration. Prompts and answers stay in the database. Agents never write the log; the policy layer does. One file per day, so old days can be packed or handed on as a whole (packing is not built yet).

## The `rs` command line

```
rs [--repo <folder>] [--data <folder>] [--json] [--no-index] <command> [value ...] [name=value ...]

rs index                              update the index, say what changed
rs callers Axis::Home
rs read_code motion/Axis.cpp start_line=40 end_line=80
rs --json search_symbols Home limit=5 for scripts
rs help [command]
rs mcp                                serve the commands to an MCP host over stdio
```

- Plain values fill the required parameters in order; `name=value` sets any parameter.
- Before each command the index is brought up to date (fast when nothing changed); `--no-index` skips it.
- Exit code 0 on success, 1 when the command failed, 2 for a wrong command line. Problems go to stderr, the answer to stdout.

## Using it from AI command lines

**Shell tool:** Claude Code, the Copilot CLI and Copilot agent mode can run `rs` directly. A line in `CLAUDE.md` or `.github/copilot-instructions.md` is enough, for example: "For questions about C++ structure (callers, class trees, includes, where a symbol is), run `rs <command>`; `rs help` lists the commands."

**MCP:** hosts that load MCP servers start `rs mcp` and see the commands as tools with their schemas. Examples (check the exact form against the host version you use):

```
# Claude Code
claude mcp add redsquirrel -- rs mcp --repo D:\Code\APACE

# VS Code (Copilot agent mode), .vscode/mcp.json
{ "servers": { "redsquirrel": { "type": "stdio", "command": "rs", "args": ["mcp", "--repo", "${workspaceFolder}"] } } }
```

The server speaks JSON-RPC 2.0, one message per line (`initialize`, `tools/list`, `tools/call`, `ping`), protocol versions 2025-06-18, 2025-03-26 and 2024-11-05. The index is refreshed before a call at most every 5 seconds.

### Connecting a host in one step

`rs --repo <folder> host claude` or `host copilot` shows the files it would write; add `write` to save them. It adds a `redsquirrel` server to `.mcp.json` (Claude Code) or `.vscode/mcp.json` (Copilot in VS Code), keeping the other entries (comments in the file are not kept), and a marked section to `CLAUDE.md` or `.github/copilot-instructions.md` that says which tools to use. Running it again replaces that section. `apply_diff` is an Approve command, so MCP hosts never see it.

### Other MCP servers behind RedSquirrel

List another server in `.redsquirrel/mcp-servers.json` (example in `integration/mcp/`). RedSquirrel starts it, reads its tools and adds each as a command `<key>_<tool>` in area `remote`, with a tier from the patterns: `always` and `navigate` are Navigate, `change` is Change, `approve` and anything not listed is Approve (a person only; MCP hosts do not see it). Values with a line break or NUL are refused before they reach the server, and the tool's own schema is checked by the registry. Tools with parameters RedSquirrel cannot check (objects) are left out and logged. `rs` starts the servers only for `mcp`, `help` or a remote command.

## Adding a command

1. Add a descriptor and a short handler to the command set of its area (or a new file for a new area).
2. Pick the lowest tier that fits.
3. Test it through `CommandRegistry::Run`, as `Tests/RedSquirrelCommandTests.cpp` does. The adapters need no change.
