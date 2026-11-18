# Places and features

The left rail has one button per place. Code locations are under `ui/imgui/RedSquirrel/GUI/` (file prefix `GUI_RedSquirrel`) unless stated. Action ids are the stable names behind buttons; scripts and MCP (`ui_actions`, `ui_do`, `ui_state`, `ui_wait_for`, e2bc06d) use them. Open a place with `place.open place=<name>`.

| Place | Pages | Code | Main action ids |
|---|---|---|---|
| Home | Static start page: quick actions, repositories, Continue, Changed since you were here, Checks, Chains | `HomeScreen` | `code.open`, `flowlib.preview` |
| Ask | Chat on the left by session and day, conversation, context panel, composer with `/` tools; offline answers as Atlas cards | `Chat`, `AnswerCards`, `Navigator` | `ask.chat.open`, `ask.context_panel` |
| Code | Atlas, Walkthrough, Code view (context rail), Survey, Wiki; opens in the Code view, with context highlights and the side rail off until switched on; the only place with the repository tree | `Atlas*`, `CodeViewer`, `CodeOverlays`, `Tour` | `code.section`, `atlas.open`, `code.open_line`, `code.overlay.toggle`, `code.overlay.check` |
| PR | Home, My PRs, Reviews: change set, side-by-side diff, checks, packet, hygiene, guideline checklist | `PrPages`, `PrChecks`, `ReviewPanel`, `ReviewCards` | `pr.view`, `pr.run_checks`, `pr.review_branch`, `pr.check.accept`, `pr.check.hide`, `pr.checks.new_only`, `pr.guideline.set`, `pr.preset` |
| Git | Overview and Connections, Update branch, PR & commit, History, Branches | `GitPlace`, `BranchReplay` | `git.page`, `git.fetch`, `git.update.start`, `git.update.resolve`, `git.update.abort`, `git.commits.run`, `git.branch.delete` |
| Tests | Static, Integration (editor, run, coverage, processes), Reports, Nightly, Review eval, Bench (one-click parallel build and test) | `TestsPlace`, `TestPanel`, `TestEditor` | `tests.tab`, `tests.static.run`, `tests.static.export`, `tests.baseline.save`, `tests.integration.run` |
| Chains | Card library and editor side by side, with Palette and Inspector (the place is `Flows` in code) | `FlowLibrary`, `FlowEditor` | `flowlib.open`, `flowlib.run`, `flowlib.dry_run`, `flowlib.new`, `flow.run`, `flow.step` |
| Memory | Cards, pages, chats, prompt stack | `MemoryPanel` | none listed |
| Jobs | Agent jobs: status, journal, confirm cards, the executor chip | `Jobs`, `AgentBranch`, `AgentSend` | see `tests/ui/agentjobs.rsui` |
| Settings | Models, Performance, Connections and keys, Your data, appearance, Run APACE (with Allow scripts), Agents (MCP), Local model | `Settings` | `settings.open`, `settings.export`, `settings.import` |
| Activity | Drawer opened from the status chip or squirrel badge: tasks, Pause/Resume, Stop all, history | `MainWindow` | `activity.open`, `activity.pause`, `activity.stop` |

Sessions (`Sessions`): a session is a branch or PR with its own tab group (8 tabs). `session.new`, `session.switch`, `session.open_in`. See [decision 5](../decisions/README.md).

## Chains (flows in code and files)
In the UI this is a Chain; the code, the file format (`docs/schema/flow.xsd`) and ids keep the word flow. One schema for prompts and steps (`docs/schema/flow.xsd`, `flow-nodes.schema.json`). Nodes include logic, loop, counter, wait, note, prompt, classify, extract, summarize, command, script, Test, APACE, Human, Agent loop, Run chain, Code/Grep and Bench (3c51772, d9186d4, c000878). Loops, Parallel and Join run one branch after another; failed steps can follow an on-error link (96f5aeb). Lint demands an Approval before any posting or changing step on each path. Nodes that need a model are skipped offline and greyed out in Phase 1. Presets are files in the app folder (0096703); a flow pack imports as ready, future or rejected (100417e); a flow exports as one line (1338b5c).

The editor selects, edits, deletes and relinks nodes and links (Del, menus, inspector). Every edit is checked first and then stored as a snapshot, so undo and redo step back through whole edits. The flow is stored as XML. Nodes have named pins: Branch (Yes/No), Parallel (N branches), Join (one input per branch, waits for all) and Merge (N inputs, continues on the first). Refused links say why: taken input, missing pin, a loop no step can leave.

Lint also checks that a Rejected path ends without a posting step, and that Join and Merge have at least two ways in. Flow test plan presets carry the test-design guideline cards. Click script: `flowedit`.

### Model-in-a-loop node and layers
Status: the Agent loop node (plan, work, check, retry, ask a person, stop) is built; see [agent jobs](../plans/agentjobs.md). The rest below, the condition-driven loop and the layer view on the canvas, is not built. It needs a model, so it belongs to Phase 2.

- Model-in-a-loop node: runs a model step again until a condition holds or a maximum of rounds is reached.
- Its settings: the step (or a sub-flow), the condition (the flow-conditions syntax), the most rounds, and the value each round writes.
- Each round can see the last round's answer and the reason the condition did not hold yet.
- Outputs: Done (the condition held) and Gave up (the most rounds reached); both are linkable like any loop.
- Lint: the loop must have a maximum; a posting step inside it still needs an Approval on its path.
- Layers to show or hide on the canvas: Offline (steps that run without a model), Model (steps that ask a model), APACE (machine steps).
- A hidden layer greys its nodes out but keeps their links, so the flow's shape stays readable.
- The layer choice is a view setting per person, not part of the flow file.
- Dry runs mark the steps of a hidden layer the same way as shown ones.
- Open: whether layers also filter the palette.

## Git, Tests, PR and Settings details
- Git: Azure DevOps messages tell a found Azure DevOps repository from an on-prem server. When there is no remote, the base branch falls back to a local main, master or develop. Update branch shows the team workflow line (rebase onto master preferred, merge master as the fallback, never merge into master by hand), and the team workflow (branch name, target branch, work item) is also a guideline card and the default PR rules.
- Tests: Static includes GoogleTest test-design checks. Integration shows a "Demo data" banner because it is not connected to real runs yet.
- PR: default pull request rules are built in (commit subject, subject length, work item, work item title, branch name, target branch, description, tests touched) and can be overridden by id in team or personal rules. Board stories that are on hold carry an "On hold" tag. Gathering PR context stops after 25 seconds and shows a partial result.
- Settings: pages and answers are guarded against bad values, and loading and saving write to the log (the cause of an earlier hang is not proven).

## Checks, rules, baseline, guidelines
- Static checks come from tree-sitter, in levels L0 to L3 (`RSCore/Review/`). Efficiency checks marked "likely" are built but parked (see [status](../STATUS.md)).
- Test-design checks (GoogleTest) sit beside the code checks in Static.
- Rules layer: built in (including the default PR rules and the workflow and test-design guideline cards), then team `.redsquirrel/rules.json`, then personal `UserData/rules.json`. Locked team rules can only be tightened (7494f80). Schema: `docs/schema/rules.schema.json`.
- Baseline per branch: New, Fixed, Unchanged, with path-independent keys (d17a502). Schema: `docs/schema/baseline.schema.json`.
- Guidelines: machine-checkable rules become checks with a cited source; judgement rules become guideline cards with stable ids that feed the PR checklist and the packet (c5dae1e, 37b609b). User doc: [rules/Guidelines.md](../rules/Guidelines.md). Company guideline text is kept out of this repository.
- Exports: HTML, Markdown, SARIF, JUnit, CSV (6992df9).

## Packets and hand-off
PR context packets come in Small and Full depth (15d8801) and are delivered by MCP `pr_context`, a prompt file, a context file or the clipboard. "Copy to agent" sits on symbols, selections, findings, reports, update conflicts, pull requests, commits, branches and search and grep hits (first step: b2c2f2f). It is described below.

Other documents: [Git replay workflow](../workflows/ReplayBranch.md), [offline guide](../guide/RedSquirrel_OfflineMode.md).

## Copy to agent prompts
These places build a prompt for an external LLM (Copilot, Claude); the three main ones are described here, and commits, branches, findings, search and grep hits use the same layout that is meant to be answered in one shot. It is made offline from the index, git and the synced Azure DevOps copy, with no model, and goes to the clipboard. The button (Small | Large) shows the size before it copies. The same text is available from the `agent_context` tool.

Every prompt starts the same way: `# <task>`, a `Goal:` line, `Repository: <repo> · branch <b> · base <base> · <short sha>`, `Size: Small|Large · ≈N tokens`, and an `## Answer format` that tells the model how to reply. Then come `## Contents` (C1..Cn) and the sections, and last the list of what the budget left out. The same inputs always give the same bytes, and keys, tokens and secret files never appear.

- **Pull request** (PR › My PRs and PR › Reviews, at the right end of the page header; also in the review panel). Task: "Review <branch> against its story". Sections in a fixed order: Story (id from the linked work item or the branch name, with title, state, description and acceptance criteria; "Story <id>: not synced" or "No work item linked" when there is none), Pull request, Files, Commits, Changed functions and callers, Diff (each hunk under its function; Large adds whole changed functions and callee bodies), Tests reaching the change, Team rules and check findings, Your notes. Answer format: findings with file:line, severity, problem and fix; a story check per criterion; missing tests; a verdict.
- **Atlas symbol** (symbol page). Task: "Explain <name>". Signature, place, callers and callees; Large adds call sites, callee bodies, types, tests and recent commits. Answer format: what it does, how callers use it, risks, tests.
- **Update branch conflict** (Git › Update branch). Task: "Resolve the conflict in <file>". Each conflicting region with base, master's side and mine, and both commit messages; Large adds both whole files and what master changed. Answer format: the resolved code per region and one line why.
