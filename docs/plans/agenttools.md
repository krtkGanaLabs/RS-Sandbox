# Agent tools: one registry, three classes, a sandbox (Phase 3, step 3)

Status: design only. Nothing here is built. The acceptance walk `tests/ui/agenttools.rsui` (frozen, merge tier) is written before the code.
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

Owner rules kept: jobs read, search and run tests freely; changes only on the agent branch in its own worktree; never push; Azure DevOps writes only after Confirm.

## Which job kind may call what
Review jobs: `read` tools only (plus `ado.*` after Confirm). A `change` call from a Review job is refused: "review jobs do not change files".
Task jobs: `read` and `change`; `approve` goes to a Confirm card. Review jobs run targeted tests only (changed code and its callers); Task jobs run the tests they need.

## The first tool set
| Tool | Class | Inputs | Output (max 8 KB, cut with a note) | Limit | Jobs | Existing code it uses |
|---|---|---|---|---|---|---|
| `index.search` | read | `query`, `limit` | hits: path, line, symbol, snippet | 5 s | R, T | `search_symbols`, `find_text`, `search_docs` (index) |
| `symbol.callers` | read | `symbol` | callers: path, line, caller | 5 s | R, T | `callers`, `read_symbol` |
| `file.read` | read | `path`, `from`, `to` | numbered lines | 2 s | R, T | `read_code` (worktree for Task, the PR's tree for Review) |
| `git.log` | read | `path?`, `count` | commits | 5 s | R, T | `RSCore/Git` reads |
| `git.diff` | read | `base`, `head?`, `path?` | unified diff | 10 s | R, T | `RedSquirrelChangeSet` |
| `git.show` | read | `rev`, `path?` | commit or file at rev | 5 s | R, T | `RSCore/Git` reads |
| `pr.checks` | read | `pr?` | rule hits on the change | 20 s | R, T | `pr_check`, `RedSquirrelPrCheck` |
| `static.run` | read | `files` (default: changed) | findings | 60 s | R, T | `static_checks`, `RedSquirrelStaticChecks` |
| `tests.targeted` | read | none (uses the change) | the tests picked, each with the reason ("covers Foo.cpp", "calls changed Bar()"), then results | 120 s | R, T | impacted selection from changed code plus callers, `test_run` |
| `tests.run` | read | `filter` | pass/fail list, first failure text | 300 s | T | `test_run`, Tests runner |
| `build` | read | `target?` | ok or first errors | 600 s | T | the build step of the Nightly runner |
| `file.write` | change | `path`, `content` | bytes written | 2 s | T | `AgentWriteFiles` (path checked with `InsideRoot`) |
| `file.patch` | change | `path`, `old`, `new` | lines changed | 2 s | T | same checks |
| `git.commit` | change | `message` | commit id | 10 s | T | `AgentCommit` (agent branch only; becomes a commit card) |
| `ado.comment`, `ado.set_state`, `ado.link` | approve | text or fields | sent or declined | 20 s | R, T | `RSCore/Ado` writes |

`build` and the test tools only read the tree and write build output inside the worktree; they are `read` because they change no source. They run
with the worktree as working folder.

## The sandbox rule (checked in one place, before any tool body runs)
1. Every path argument is resolved against the job's root: the worktree for a Task job, a read-only checkout of the PR for a Review job. Resolved means
   made absolute, `.` and `..` folded, symlinks and junctions followed, case normalised, then compared with the root (`InsideRoot`).
2. A path that ends outside the root is refused, including `..` escapes, absolute paths, symlinks that point out, and the person's repo folder.
3. `change` tools refuse any path under the person's repository folder, even if a worktree path happens to be nested there.
4. Git runs as an argument list with the worktree as working folder. Refused entirely, for every job and every executor: `push`, `fetch`, `pull`,
   `remote`, `merge`, `rebase` onto the person's branch, `checkout` or `reset` outside the worktree, `config` of remotes, and `-C` / `--git-dir` /
   `--work-tree` arguments. There is no tool that names a remote, so these can only arrive as an attempt and are refused.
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
Every call is one journal entry (agentjobs.md), including refused ones. New fields: `class` (`read` / `change` / `approve`), `outcome`
(`allowed` / `refused` / `declined`), `reason` (the denial sentence, empty when allowed). Inputs are cut and run through `RedactSecrets`.
The job view shows class and outcome next to the tool name; replay shows them and calls nothing.

## One registry, two doors
The registry is built once from `ToolDefinition` (extended with `class`, `timeLimitMs`, `jobKinds`). The in-app executors call it through the job runner.
The MCP server exposes the same entries as tools, by class: an MCP client in a job sees `read` tools, `change` tools if the job is a Task job,
and `approve` tools only as a request that becomes a Confirm card in the app (the MCP host tier never approves). The sandbox check is the same function;
MCP calls are journaled the same way and count against the same budgets and `McpLimits`. Outside a job, the MCP server keeps its present commands.

## Tools list in the Jobs place
A "Tools" section in the Jobs place (and in the job view) lists the tools with a class chip (`read`, `change`, `approve`), the job kinds, and the time limit.

## Order of work
1. Registry type, class, job-kind and time-limit fields; the sandbox function with its denial messages (pure RSCore, tests for `..`, symlink, person's repo, push).
2. Read tools mapped to existing code; `tests.targeted` selection and reasons.
3. Change tools and `git.commit` on top of the step 1 worktree code; journal fields.
4. Approve tools and the Confirm card; MCP door; Tools list in the Jobs place; `agent.stub_tools`.

## Status of open areas
Real model tool calling uses the same registry; only the stub is tested. Network tools (web fetch) are not offered. Per-tool user overrides of limits: not built.
