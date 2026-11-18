# Agent tools: one registry, three classes, a sandbox (agent engine, step 3)

Status: built (agent engine step 3). `RSCore/Agent/RedSquirrelAgentTools.*` holds the registry, the sandbox and the session; the acceptance walk `tests/ui/agenttools.rsui` (frozen, merge tier) was written before the code. Names below were checked against the code; where the first draft guessed wrong it is fixed in place.
Builds on `agentpacket.md`, `agentbranch.md` (worktree, commits, confirm) and `agentjobs.md` (runner, budgets, journal).

## The idea
A job does its work only through tools. A tool is a named, checked call with a class, a time limit and a short result. Every executor (local model, API,
MCP client, the scripted stub) gets the same tools with the same checks, so the same packet gives the same results whoever drives it.
No tool is a shell. There is no "run a command" tool.

## Classes (the existing UiActionClass / CommandTier, not a new scale)
| Class | Meaning | Who decides |
|---|---|---|
| `read` | looks only (maps to Read / Navigate) | the job, freely |
| `change` | writes inside the job's worktree or the agent branch (maps to Change) | the job, inside the sandbox only |
| `approve` | leaves the machine or speaks for the person (maps to Approve) | the person, always a Confirm card |

Rules kept: jobs read, search and run tests freely; changes only on the agent branch in its own worktree; never push; Azure DevOps writes only after Confirm.

## Which job kind may call what
Review jobs: `read` tools only (plus `ado.*` after Confirm). A `change` call from a Review job is refused: "review jobs do not change files".
Task jobs: `read` and `change`; `approve` goes to a Confirm card. Review jobs run targeted tests only (changed code and its callers); Task jobs run the tests they need.

## The first tool set
| Tool | Class | Inputs | Output (max 8 KB, cut with a note) | Limit | Jobs | Existing code it uses |
|---|---|---|---|---|---|---|
| `index.search` | read | `query`, `limit` | hits: path, line, symbol, snippet | 5 s | R, T | `search_symbols`, `find_text`, `search_docs` (command registry, `RSCore/Command/RedSquirrelCodeCommands.cpp`); backend body supplied by the host |
| `symbol.callers` | read | `symbol` | callers: path, line, caller | 5 s | R, T | `callers` (command registry) |
| `file.read` | read | `path`, `from`, `to` | numbered lines | 2 s | R, T | own reader behind the sandbox: `read_code` reads the person's tree, which a Task job must not do |
| `git.log` | read | `path?`, `count` | commits | 5 s | R, T | `AgentGit` (`RedSquirrelAgentBranch.h`), read subcommands only |
| `git.diff` | read | `base`, `head?`, `path?` | unified diff | 10 s | R, T | `AgentGit diff` (`RedSquirrelChangeSet` is a symbol-level view and is not used here) |
| `git.show` | read | `rev`, `path?` | commit or file at rev | 5 s | R, T | `AgentGit` (`RedSquirrelAgentBranch.h`), read subcommands only |
| `pr.checks` | read | `pr?` | rule hits on the change | 20 s | R, T | `pr_check` (command registry); backend body supplied by the host |
| `static.run` | read | `files` (default: changed) | findings | 60 s | R, T | `static_checks` (command registry); backend body supplied by the host |
| `tests.targeted` | read | none (uses the change) | the tests picked, each with the reason ("covers Foo.cpp", "calls changed Bar()"), then results | 120 s | R, T | `AgentSelectTests` over `GraphQueries` (`FileSymbols`, `CallersOf`, `IncludedBy`, via `AgentGraphTestImpact`); results through `test_run` when a body is supplied (it runs approved suites only) |
| `tests.run` | read | `filter` | pass/fail list, first failure text | 300 s | T | `test_run` (command registry) |
| `build` | read | `target?` | ok or first errors | 600 s | T | the Build step of the Nightly runner (`RedSquirrelNightlyReal`); host supplies the body |
| `file.write` | change | `path`, `content` | bytes written | 2 s | T | built-in body: `AgentCheckPath` (`AgentIsInside` after symlink resolution) then a write; there is no `AgentWriteFiles` |
| `file.patch` | change | `path`, `old`, `new` | lines changed | 2 s | T | same checks |
| `git.commit` | change | `message` | commit id | 10 s | T | `AgentCommitWritten` (new; stages exactly the paths the tools wrote, then the same commit code as `AgentMakeCommit`; there is no `AgentCommit`); becomes a commit card |
| `ado.comment`, `ado.set_state`, `ado.link` | approve | text or fields | sent or declined | 20 s | R, T | none yet: `RSCore/Ado` and the `ado_*` commands only read. The Confirm card, the refusal and the journal exist; the body is empty until an Azure DevOps writer is built |

`build` and the test tools only read the tree and write build output inside the worktree; they are `read` because they change no source. They run
with the worktree as working folder.

## The sandbox rule (checked in one place, before any tool body runs)
1. Every path argument is resolved against the job's root: the worktree for a Task job, a read-only checkout of the PR for a Review job. Resolved means
   made absolute, `.` and `..` folded, symlinks and junctions followed, case normalised, then compared with the root (`InsideRoot`).
2. A path that ends outside the root is refused, including `..` escapes, absolute paths, symlinks that point out, and the person's repo folder.
3. `change` tools refuse any path under the person's repository folder, even if a worktree path happens to be nested there.
4. Git runs as an argument list with the worktree as working folder (`AgentCheckGit`). Only read subcommands pass (log, diff, show, status, rev-parse,
   rev-list, ls-files, ls-tree, blame, grep, cat-file, show-ref, merge-base, describe ...). Refused entirely, for every job and every executor, with
   "<command> is never allowed": `push`, `fetch`, `pull`, `remote`, `merge`, `rebase`, `checkout`, `switch`, `reset`, `clone`, `config`, `worktree`,
   `submodule`, `update-ref` and the like; any other command is "<command> is not allowed in a job". The arguments `-C`, `-c`, `--git-dir`, `--work-tree`,
   `--exec-path` and, after the command, `--output`, `--upload-pack`, `--receive-pack` are refused too. There is no tool that names a remote, so these
   can only arrive as an attempt: a call to an unknown tool `git.<command>` is checked as that git command (so `git.push` reads "push is never allowed").
   Symlinks that point out, dangling symlinks and `.git` folders are refused for writes.
5. Refusal returns a result with `isError` set and writes nothing; the job continues (the model may try something else). It is not a crash.

Denial messages (exact wording, plain words):
* "outside the job's worktree" (path escape, symlink, person's repo)
* "push is never allowed" (push, and the other remote-changing commands: "<command> is never allowed")
* "review jobs do not change files"
* "needs your OK: <what>" (approve tool waiting; no refusal yet)
* "declined by you" (Decline on a Confirm card; nothing is sent)
* "time limit reached: <tool> <n> s" (tool killed, partial output kept)

## Time and budgets
Each call has a time limit (table). A tool that runs past it is stopped and returns what it has. Tool time counts toward the job's minutes budget;
time on a Confirm card does not (it is `Waiting for you`). Each call also counts as part of its planned step (no extra step budget).

## Journal
Every call is one journal entry (agentjobs.md), including refused ones; the planned step's own row reads tool `step`. New fields (only on a tool row): `class` (`read` / `change` / `approve`), `outcome`
(`allowed` / `refused` / `declined`), `reason` (the denial sentence, empty when allowed). Inputs are cut and run through `RedactSecrets`.
The job view shows class and outcome next to the tool name; replay shows them and calls nothing.

## One registry, two doors
The registry is built once from `ToolDefinition` (extended with `class`, `timeLimitMs`, `jobKinds`). The in-app executors call it through the job runner.
The MCP server exposes the same entries as tools (the `.` becomes `_` in the name, `index_search`, because MCP tool names allow no dot), by class: an MCP client in a job sees `read` tools, `change` tools if the job is a Task job,
and `approve` tools only as a request that becomes a Confirm card in the app (the MCP host tier never approves). The sandbox check is the same function;
MCP calls are journaled the same way and count against the same budgets and `McpLimits`. Outside a job, the MCP server keeps its present commands. The door is `McpServer::SetAgentTools(session, taskJob)`; without a session nothing changes. A session with no Confirm card behind it (an MCP host alone) refuses an approve tool with "needs your OK: ..."; it never approves.

## tests.targeted
Changed files (what the tools wrote, `git status`, and `git diff --name-only <base> HEAD`) -> the functions each defines -> their callers -> the callers that are tests, also through one more caller, and the test files that include the changed file or its same-named header. Reasons: "is part of the change", "calls changed Bar()", "calls Baz() which calls changed Bar()", "covers Foo.cpp". A test is listed once with its strongest reason. Results come from `runTests` when the host supplies one; otherwise "Results: not run here."

## Tools list in the Jobs place
A "Tools" section at the top of the Jobs place lists the tools with a class chip (`read`, `change`, `approve`; the chip is the item `##toolClass_<tool>`; job kinds, limit and the code it uses are in its tooltip). The job view has the full table (job kinds, limit, what it does) under "Tools of this job", a Confirm card for an approve tool, a "Tests picked" list and the Journal with Class, Outcome and Reason columns.

## Order of work
1. Registry type, class, job-kind and time-limit fields; the sandbox function with its denial messages (pure RSCore, tests for `..`, symlink, person's repo, push).
2. Read tools mapped to existing code; `tests.targeted` selection and reasons.
3. Change tools and `git.commit` on top of the step 1 worktree code; journal fields.
4. Approve tools and the Confirm card; MCP door; Tools list in the Jobs place; `agent.stub_tools`.

## Status of open areas
Real model tool calling uses the same registry; only the stub is tested (`agent.stub_tools`, `agent.stub_tools_review`: canned search hits, a small fixture index for the tests, no network). A tool that runs past its limit is not killed: git calls get the limit as their own timeout, a body that ignores the limit is noted "time limit reached" afterwards. The picked tests of a job are kept in memory (not in journal.json), so after a restart only the journal row remains. Network tools (web fetch) are not offered. Per-tool user overrides of limits: not built.
