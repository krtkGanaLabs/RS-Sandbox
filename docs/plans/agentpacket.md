# Agent packet and executors (agent engine, step 0)

Status: built (packet, content id, executors Local/Stub/API/MCP-stdio, result intake, "Send to" panel). Task jobs, the agent worktree, jobs, tools and the MCP server are built in the later plans. The API executor is a stub that stays off in Phase 1. Local uses the offline stub model until the local model is wired in (Phase 2). The acceptance walk is `tests/ui/agentpacket.rsui` (frozen, merge tier), written before the code.

## The idea
Copy to agent already builds one packet: the task, the context, the files, the findings and the rules of a branch. That packet becomes the
single, versioned job input for every executor. Three executors take it: the local engine, an API model (off by default) and an external
agent over MCP. Results come back one way too: findings, commits on a local agent branch, and a step journal.

Two kinds of job:
* **Review** (somebody else's PR): read-only. Findings and targeted tests. No commits.
* **Task** (own work): commits on `agent/<job>-<id>` in a separate worktree, the tests the change needs. Step by step now (a person
  presses Continue after each step), automatic later.

Hard rules, for every executor: it never pushes. Azure DevOps is written only after a person answers a Confirm dialog that says what is sent.
Nothing leaves the PC unless the API executor is on. Secrets are cut by `RedactSecrets` before a packet exists.

## What exists and is reused
| Need | Exists | Where |
|---|---|---|
| Packet text and its budget (Small / Large) | `BuildAgentContext`, `AgentPrInput`, `AgentPrBody` | `RSCore/Overview/RedSquirrelAgentContext.*`, `RedSquirrelAgentPr.*` |
| Copy to agent button, `agent.copy` action, clipboard | `CopyToAgentButton`, `PageHeaderWithAgentCopy`, `AgentCopyStart` | `ui/.../GUI/GUI_RedSquirrelAgentCopy.*` |
| PR packet as flow step; save for an agent | `NodePrBuildPacket`, the save-packet node (`.redsquirrel/agent-packet.md`) | `RSCore/Flow/Nodes/RedSquirrelCodePrNodes.*` |
| My PRs packet as data (header, sections, footer) | `PacketDocument`, `PacketMarkdownText` | `RSCore/Review/RedSquirrelReportFiles.*` |
| Redaction, secret files | `RedactSecrets`, `LooksLikeSecretFile` | `RedSquirrelAgentContext.h` |
| Plan, work, check, retry, ask a person, stop; journal | `AgentLoop`, `AgentLoopState`, `AgentJournalEntry`, `StubAgentModel` | `RSCore/Agent/RedSquirrelAgentLoop.*`, `RedSquirrelAgentLoopNode.*` |
| Model slot (stub / local / API) | `AgentLoopModel`, `LocalModelServer`, providers | `RSCore/Llm/*` |
| Rules and findings | review rules, `StaticFinding`, `AgentRule` | `RSCore/Review/RedSquirrelRules.h`, `RedSquirrelStaticChecks.h` |
| MCP server (stdio, tiers, limits) and MCP client | `McpServer`, `McpLimits`, `CommandTier`, `McpClient` | `RSCore/Cli/RedSquirrelMcpServer.*`, `RSCore/Mcp/*` |
| Chat streaming, Ask context items | `ChatService`, `AgentCopyContext` | `RSCore/Chat/*` |
| Job progress, Background lane, report files | Nightly report builder and lane | `RSCore/Nightly/*` |

New code is only: the packet struct and its JSON, the executor interface and registry, the agent worktree and branch helper, the result
intake, and the "Send to" choice. Everything else is called, not copied.

## Packet v1 (JSON)
One JSON object. `version` is an integer; a reader refuses a higher one with a clear message and ignores unknown fields of its own version.

| Field | Meaning | Comes from today |
|---|---|---|
| `version` | 1 | new |
| `content_id` | `sha256` (first 12 hex) of the canonical text of `task`, `context`, `files`, `findings`, `rules`; the same id appears in the Copy to agent clipboard text ("Content id: ...") | new; hashes what `cacheId` already names |
| `job.kind` | `review` or `task` | new (PR of others vs. own branch; the page knows which) |
| `job.mode` | `step` or `auto` (`auto` is refused for now) | new |
| `task.title`, `task.text` | what is asked: the answer format and the person's notes | envelope of `BuildAgentContext` (title, answer format), `AgentTarget.notes` |
| `story` | id, title, state, description, acceptance | `AgentPrInput.story` |
| `origin` | repository, branch, base, short commit, short base commit | `AgentOrigin` |
| `context.markdown`, `context.depth` (`small`/`large`), `context.tokens`, `context.not_included[]` | the text as copied, its size, what the budget left out | `AgentContext` |
| `files[]` | path, status, `+`/`-`, changed functions, patch; callers and callees by name | `ContextChangedFile`, `AgentPrInput.files` |
| `commits[]` | `abc1234 subject`, oldest first | `AgentPrInput.commits` |
| `findings[]` | id, check, path, line, severity, text, source (check, analyser, earlier agent) | `StaticFinding`, `AgentPrInput.checks`/`analysers` |
| `rules` | team review rules and guidelines (Markdown); rule ids with source | `AgentPrInput.rules`, `AgentRule` |
| `limits` | `max_steps`, `max_retries`, `token_budget`, `allowed_tools[]` (classes below) | `AgentLoopSettings`; tools from `CommandTier` |
| `worktree` | task only: the path and the branch `agent/<job>-<id>` that the engine made | new |

The clipboard text of Copy to agent is the packet rendered as Markdown (`context.markdown` with the envelope). Rendering is a pure function of the
packet, so the two always carry the same `content_id`.

## Executor interface (C++)
```
struct JobEvent { enum Kind { Step, Finding, Commit, Journal, Done, Failed, Stopped } kind; int step; std::string text; Json data; };
class Executor {
 public:
  virtual std::string Name() const = 0;                    // "local", "api", "mcp"
  virtual ExecutorState State() const = 0;                 // Ready | Off(reason) | Waiting(reason)
  virtual JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) = 0;
};
class JobHandle { public: Stop(); Continue();  Status(); Findings(); Commits(); Journal(); };
```
Events arrive on the Background lane and are copied to the UI thread. Exactly one terminal event (`Done`, `Failed` or `Stopped`) ends a job.
`Continue` answers the step-by-step pause (and the loop's "waiting for you"). `Stop` is always honoured at the next step.

## The three executors
* **Local** (default). Runs the existing `AgentLoop` with the model slot `stub`/`local` (rules only when no model runs). Review: the rule and
  check findings plus the loop's notes become `Finding` events; no commit is possible. Task: the loop works in the agent worktree, each
  accepted step is one `Commit` event on `agent/<job>-<id>`. The journal is `AgentLoopState.journal`. Offline, no network.
* **API** (stub behind a setting, off). `State()` is `Off("API models are off in Settings")`. Submit while off fails at once with that reason.
  When switched on later it is the same loop with a provider model (`UsesNetwork() true`) and a Confirm that names the provider and the
  size of the packet. Now: only the stub class and the setting; tests never touch the network (recorded transport only).
* **MCP** (the stdio server is in `mcp.md`; `McpStdioExecutor` is the in-process stub that waits for a client). RedSquirrel is the MCP server. Resources: `packet/<job>` (the JSON), `packet/<job>/markdown`.
  Tools by class, the same tiers as `McpServer`: **read** (`packet_get`, `file_read`, `symbol_find`, `callers`), **change** (`file_write`,
  `commit` — only inside the agent worktree, path-checked, never outside; counts against `McpLimits`), **approve** (a person only, never
  offered to the agent). Result intake: `result_submit` takes the intake format below. Now: a stdio stub (`McpStdioExecutor`) shows
  "Waiting for a client" and serves the packet to a scripted in-process client. No socket and no port is opened (stdio only).

## Result intake format (all executors)
```
{ "version": 1, "job": "<id>", "packet_content_id": "<12 hex>",
  "status": "done" | "failed" | "stopped",
  "findings": [ { "check": "...", "path": "...", "line": 0, "severity": "...", "text": "..." } ],
  "commits":  [ { "sha": "...", "subject": "feat(...): ..." } ],   // task only, on agent/<job>-<id>
  "journal":  [ { "step": 1, "attempt": 1, "state": "done|retried|escalated", "tokens": 0, "note": "..." } ],
  "error": "" }
```
Intake checks: `packet_content_id` equals the job's; commits exist on the agent branch only; a Review result with commits is refused;
findings are redacted again before they are shown or stored. The result is saved beside the packet under the app data folder and shown in
the job view. Posting to Azure DevOps is a separate button with a Confirm.

## Conformance test (one test, three doors)
One fixture packet with a fixed `content_id`. Feed it through: (1) Copy to agent text (render), (2) the Local executor with the stub model,
(3) the MCP stdio stub with a scripted client calling `packet_get` then `result_submit`. Assert the same shape each time: every path
carries the same `content_id` and `version`, the result has `status`, `findings`, `journal`, `commits` (empty for Review), and the
rendered text from (1) contains the ids of the findings of (2) and (3). A fourth case: API while off returns Failed("off") with no socket opened.

## Order of work
1. Packet struct, JSON, `content_id`, renderer; Copy to agent uses it (clipboard text unchanged except the id line).
2. Executor interface, Local executor over `AgentLoop`, the stub executor (`agent.stub_executor`), result intake.
3. "Send to" choice and the job view (findings, journal).
4. Agent worktree and branch helper (Task).
5. MCP stdio stub, then the real resources and tools.
6. API stub setting.

## Status of open areas
Auto mode for Task: built (`automode.md`). MCP over a socket: not planned (stdio only). API: stub only and off in Phase 1; remote providers come in Phase 2 behind their own build flag. Applying a result to the person's own branch: a person
does it, by hand, from the agent branch.
