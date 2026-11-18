# The agent MCP server (agent engine, step 6)

Status: built (server `RSCore/Mcp/RedSquirrelAgentMcpServer.*`, `rs mcp-agent`, Settings > Agents card, Jobs show the executor `mcp`, jobs of the MCP process are read again every 3 s). Builds on `agentpacket.md` (packet v1, content id, result intake), `agenttools.md` (registry, classes, sandbox, journal), `agentjobs.md` (job files) and `agentbranch.md` (worktree, commits).

## The idea
RedSquirrel already hands a packet to a person (Copy to agent), to the local engine and to a stub. This step lets an outside agent (Claude Code, Copilot, any MCP host) work through the same path: it asks for the packet, starts a job, uses the job's tools by class inside the job's worktree, and hands the result back through the same intake. Nothing new is decided on the way: the packet, the sandbox, the journal, the job files and the agent branch are the ones local jobs use.

## Transport and where it lives
* **stdio only.** JSON-RPC 2.0, one message per line, MCP protocol version `2025-06-18` (the older `2025-03-26` and `2024-11-05` are answered when the client asks for them). No network port, no socket.
* **A mode of the existing console program, not of the GUI app.** The app (`RedSquirrelApp`) is a `WIN32` GUI program with no usable stdin/stdout, so `RedSquirrel --mcp` cannot work there. `RedSquirrelCli` (target already shared with RSCore, already speaks `rs mcp` for the code index) gets the new subcommand `mcp-agent`: `RedSquirrelCli --repo <repo> --data <data folder> mcp-agent`. No new executable target. `rs mcp` (the code-index tools) is unchanged.
* Works on the app's data folder (`redsquirrel.db`, `jobs/`, `agent/`), so a job it creates shows in the Jobs place with executor `mcp`.
* Binary mode on stdin/stdout on Windows (`PrepareConsole` does it); the log goes to `<data>/redsquirrel-mcp.log` in this mode, never to stdout.

## Off by default
Two switches. First, a build flag: the whole server (`rs mcp`, `rs mcp-agent`, `rs host`) is compiled only with `REDSQUIRREL_WITH_MCP_SERVER`, which is OFF by default and has to be set by hand (see the IMPORTANT comment at the option in `RSCore/CMakeLists.txt`). Second, the setting `mcp_enabled` (`on`/`off`, default `off`). The Settings card (Settings > Agents) shows the exact command line and a ready config block to paste into an MCP client.
When off: `initialize` is answered (so the client sees why), `tools/list` and `resources/list` are empty, every `tools/call` answers `isError` with "RedSquirrel's MCP server is off: set mcp_enabled to on in Settings > Agents", `resources/read` is an error.

## What is exposed
MCP tool names allow no ".", so `packet.get` is offered as `packet_get` (the same rule `AgentToolMcpName` already applies to the job tools).

| Tool | Class | What it does |
|---|---|---|
| `packet_get` | read | The Copy to agent packet for a branch or selection (same arguments as the `agent_context` command, plus `job_kind`: review or task). Returns the packet JSON (`version`, `content_id`). Remembered as the session's current packet. |
| `job_start` | change | Starts a job of kind `review` or `task` from a packet (the current one, or the JSON given in `packet`). The content id is checked; `auto` mode is refused. A Task job gets its agent branch `agent/<job>-<id>` and worktree exactly like a local job (`AgentCreateWorktree`); one Task job per repository at a time (`AgentJobRefusal`, also against jobs started in the app). Job files `<data>/jobs/<id>/` with executor `mcp`. |
| `job_status` | read | Status, kind, branch, worktree, findings, commits, tool calls, the pending confirm cards. |
| `result_submit` | change | Findings, a commit message for the worktree's change, a journal note, and (default) the end of the job. See below. |
| every agent tool (`index_search`, `file_read`, `git_diff`, ..., `file_write`, `file_patch`, `git_commit`, `ado_comment` ...) | its own class | Through the job's `AgentToolSession`: same registry, same checks, same journal. Each takes the job id in `job` (optional while exactly one job is active). |

Classes (not a new scale): **read** tools freely; **change** tools only inside that job's worktree (`AgentCheckPath`, the person's repository folder and `.git` refused; a Review job's change call is refused "review jobs do not change files"); **approve** tools never act: the call answers `isError` with "needs the person: approve in RedSquirrel" and writes `<data>/jobs/<id>/pending_approval.json`; the job reads "Waiting for you" and the app shows the Confirm card (question, accept button). The server itself never approves and never posts.

Not exposed, and not reachable: push, any ADO write without a person, a shell or "run a command", any file outside the worktree (the sandbox is reused unchanged, `AgentCheckGit` still allows read subcommands only).

Resources: `redsquirrel://packet/current` and `redsquirrel://job/<id>/packet` (`application/json`, the packet), listed by `resources/list`, read by `resources/read`. The job's resource is the same text `packet_get` returned.

### result.submit
Arguments: `job`, `findings` (check, path, line, severity, text), `commit_message` (first line the subject, the rest the body; Task only; commits what the job's tools wrote, via `AgentCommitWritten`, trailer `Agent-Job:`), `note` (a journal line), `final` (default true), `status` (`done`, `failed`, `stopped`), `error`. It is turned into the intake format of `agentpacket.md` and parsed by `ParseAgentResult` (version, content id, secrets cut again, a Review result has no commits) before anything is kept. Findings go to `result.json`, the commit to the agent branch record, the note to the journal. `final` true ends the job with the status.

## Every call is journaled
Each `tools/call` that touches a job adds a row to `journal.json` (`model: "mcp"`, class, outcome, reason, inputs and result cut and redacted to 200 characters), also the refused and the "needs the person" ones. The job record says `executor: "mcp"`.

## One protocol, three doors
The packet test suite checks that Copy to agent (clipboard text), the local executor and the MCP server produce and consume the same packet: the content id on the clipboard equals the id in `packet_get`, a job started from it carries that id in `job.json` and in its result, and the result shape is the same one the local stub gives.

## Cancel and close
* `notifications/cancelled` for a running `tools/call`: the call is not interrupted (a tool body has its own time limit) but its reply is dropped, as the MCP spec asks.
* End of input (the client closed the pipe) while calls run: every job this server started and that is still active is marked `Stopped` ("Stopped (MCP client closed)") once the calls are done; the calls the client already sent finish first (each tool has its time limit), then the jobs stop and the server ends. Calls run one after the other in the order they were sent, so a client may pipeline `packet_get` and `job_start`. Partial results and the agent branch stay.
* Malformed input: invalid JSON is `-32700`, not a request `-32600`, unknown method `-32601`, bad parameters `-32602`; the server goes on with the next line.

## Tests (gtest, in-process through a stream pair)
`RSCore/Tests/RedSquirrelAgentMcpTests.cpp`: initialize and version, tools/list by class, disabled refusal, packet_get, job_start (task and review, tampered packet, auto mode, second task job), a read tool, a change tool inside and outside the worktree, a change tool in a review job, an approve tool (card, nothing sent), result_submit (findings, commit, review commit refused), job_status, the journal, malformed JSON-RPC, the pipe, cancel, close mid-call, resources, and the three-door packet check. The Settings card has the non-frozen `tests/ui/mcpsettings.rsui` (state keys `settings.mcp_enabled`, `settings.mcp_command`; Jobs state keys `jobs_mcp`, `job_executor`).

## Not built
A network transport (HTTP/SSE) and OAuth; sampling; prompts; progress notifications; budgets on the steps of an MCP job (the client drives the steps; the job's limits are shown but not enforced); answering a pending confirm card from the app (the Jobs place shows the status Waiting for you and the executor chip; the card file `pending_approval.json` is there for the Confirm card to read; ADO writers do not exist yet).
