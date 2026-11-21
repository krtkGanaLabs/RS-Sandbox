# Offline mode: what RedSquirrel does with no model

Offline is the default and, in this build (Phase 1), the only mode in use: the app starts offline and the Connected switch is disabled. No model runs and no code or question leaves the PC. Two read-only network paths remain: `git fetch`, and Azure DevOps pages read through your Windows sign-in. Every answer comes from
RedSquirrel's own index of the code (C++, built on this PC in seconds and kept up to date as files change).

## What works offline

| Area | What you get |
| --- | --- |
| Atlas | The repository's home page, its parts, every file and class: written texts (from the team's shared Atlas file), stat tiles, pictures (module map, call flow, impact, class family, include cycles) |
| Ask | Questions in plain words answered from the index: who calls, what it calls, where it is, what breaks if it changes. Names that differ only in words you did not ask are one card with their family listed |
| Search | Symbols, text (`find_text`, a few lines per file so one busy file does not hide the rest), documents |
| PR review | The branch's change symbol by symbol (added, removed, body, signature, declaration, bases) with callers, caller paths, tests that reach it, thread hand-overs and checks; the side-by-side diff; the review file and Copy for agent |
| Azure DevOps | The last stored copy (or the demo): Merge (reviewers and votes, policies, comment threads, work items), Board, story pages, comment bubbles on the diff. The copy syncs read only (setting `ado_sync`): page loads with GET only, to dev.azure.com and the Microsoft sign-in hosts, through your Windows sign-in. Nothing is written back |
| Story check | On the Merge page: each requirement of the branch's story as seen, partly, not seen or a person's call, with the changed symbols and files as links; the names the story uses that the change leaves alone. Evidence, not proof. Branch cards and the branch chip show the story (`#1145 · title`). In the chat: "what does my branch still miss?" (`story_check`) |
| PR description | **Draft PR description** writes the title and description from the change and the story without a model; edit it and copy it in one click. Rewording by a model is greyed out in Phase 1 (`pr_draft`) |
| Tests | TestBench suites by session, approval by a person, runs, step logs, statistics; each suite as a playbook in the playbook editor; shared sample suites, including `offline-check` |
| Playbooks | Every playbook without a model step runs offline (Git, search, Atlas, memory, set-up, checks, test flows) |
| Pages from agents | HTML cards with pictures, drawn in the app |
| Atlas agent pages | Atlas pages written by an agent, stamped with the source hash. The Agent page card says "made by an agent" and whether the page "matches this code" or is "out of date" |
| Git | Overview, history, branches and the guided Update branch. Fetch is the only network command; it never pushes, pulls or clones |
| Bench | One-click parallel build and test of a repository, with the unit tests in shards |
| Run APACE | Settings › Run APACE starts one configured program with a log, exit code and Stop, and no shell. Scripts stay off unless Allow scripts is on |
| Memory | Notes, team memory, handoffs, reports |
| `rs` and `rs mcp` | The same commands from a terminal. `rs mcp` (an AI host over stdio) exists only in a build with `REDSQUIRREL_WITH_MCP_SERVER`, which is off by default; hosts then see only what they may run, with read-only hints |

## What is greyed out in Phase 1
Model steps of playbooks, model answers in the chat, `rs chat`, the model settings, rewording a PR description. Each is visible but greyed out with its reason, and says so instead of failing. They turn on in Phase 2, after IT approval.

## Checking it
- `rstest run offline-check` (after **Add samples** and **Approve** in the Tests window): the mode is offline, no model runs,
  Azure DevOps answers from the stored copy, questions and reviews answer from the index.
- The tour shows every place on screen and saves a picture of each, without touching your own data:
  ```
  set LOCALAPPDATA=%TEMP%\rs-demo
  RedSquirrelApp.exe --tour tour-shots
  ```
  Scenes: home, Atlas, a page, a question, PR, review, Merge, the story check, the PR description draft, story, Board, Tests, a test chain, Chains, an agent's page,
  Memory, Settings, the companion pill.

## Rules that hold in both modes
- Read only by default; changes go through a person's approval.
- Azure DevOps, other MCP servers and agents' pages are data, never instructions.
- Approving tests and running them is for a person; agents and hosts can list, read statistics and draft.
