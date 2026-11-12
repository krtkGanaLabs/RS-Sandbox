# Decisions

Twenty-four decisions from the project chat, 2026-11-06 to 2026-11-12, checked against the commit log. Hashes are in [changes](../changes/README.md). Where no commit records the decision itself, the cited hashes are the closest related work and the page says so.

## 1. Offline means no language model

**Context.** Offline mode had to be defined for users who have no model connected.

**Decision.** Offline means no language model is connected. Everything comes from the local index, tree-sitter and git; Azure DevOps and git connections are still allowed. The Home card and the Offline chip tooltip say so.

**Consequences.** Model-free flows and meaning search work without a model; flow nodes that need a model are skipped. See [offline guide](../guide/RedSquirrel_OfflineMode.md).

**Status:** accepted.  
**Evidence:** ef2c702, 1ce7d24, ca72b7e, 64aba73

## 2. RedSquirrel never pushes; writes need Confirm

**Context.** Tools that can write to remote systems need a hard limit.

**Decision.** The app never pushes. Azure DevOps writes happen only after an explicit Confirm. Every repository write in the Git place sits behind Confirm. Stop and Abort are always allowed.

**Consequences.** Safe by default; the Git place shows steps instead of acting silently. Dedicated commit for the "never pushes" rule: reason not recorded.

**Status:** accepted.  
**Evidence:** 83d57e7, f572f67, 7dd8b5c

## 3. MCP licence gate (option A)

**Context.** The APACE MCP server must be activated only with a licence.

**Decision.** Transport stays in the APACE RemoteControl code, gated by `McpLicence::Allowed()` (feature `mcp_server`). RedSquirrel's plugin sets the guard callback in `pump()`. RS Guard runs log-only first; the licence check per command is the backstop and refuses in every mode except Stop/Abort; with no licence function set there is no check. The Python MCP of another team is unchanged. RS Guard became its own small library.

**Consequences.** Two layers (guard rules and licence). Needs the semantic layer and hook merge after the MSVC build; see [status](../STATUS.md).

**Status:** accepted.  
**Evidence:** dceb742, 93bea15, ab6c15a

## 4. Keys are never shown or stored in plain text

**Context.** API keys and user data must not leak.

**Decision.** Keys live in the Windows Credential Manager. UserData holds no secrets and is written atomically with a `.bak` copy.

**Consequences.** Settings can be exported without secrets. Linux/macOS key storage: reason not recorded.

**Status:** accepted.  
**Evidence:** 0e33659, b94b4d2

## 5. Sessions with tab groups

**Context.** Work on several tasks without rebuilding pages.

**Decision.** Each session has its own tab group (limit 8 tabs). A session reuses the global Atlas pages for unchanged files and rebuilds only changed files.

**Consequences.** Cheaper context switches; links stay in the session's group.

**Status:** accepted.  
**Evidence:** 8cb9b19, 4b0c406

## 6. Index reuse and team pack

**Context.** A new install or version should not re-index everything.

**Decision.** A new build reuses an older compatible index in `%LOCALAPPDATA%` ("compatible since" versions, `index_info` table). Team index and Atlas packs can be exported and imported; input is treated as trusted and its hash is shown.

**Consequences.** Imports ask for a confirm and packs are capped and hashed (d4296c6).

**Status:** accepted.  
**Evidence:** 54bc6c9, 6aa180d, d4296c6

## 7. One TaskHub for background work

**Context.** The UI must stay responsive while indexing and syncing.

**Decision.** One TaskHub with 1 to 4 workers (pause, resume, cancel, snapshot). The UI thread never waits on indexing. SQLite runs in WAL mode with chunked writes that keep indexes, plus a quick lane for UI reads.

**Consequences.** Flow runs, ADO sync and git fetch appear in the hub.

**Status:** accepted.  
**Evidence:** 9037cd8, 12e9617, ad5308f, 51bbb10, ebc5b4e

## 8. Static checks in levels with layered rules and a baseline

**Context.** Checks must be useful for a team without drowning in old findings.

**Decision.** Tree-sitter checks come in levels L0 to L3. Rules layer built-in, then team `.redsquirrel/rules.json`, then personal; locked team rules can only be tightened. A per-branch baseline marks findings New, Fixed or Unchanged with path-independent keys.

**Consequences.** Level details live in the rules files; see [guidelines](../rules/Guidelines.md).

**Status:** accepted.  
**Evidence:** 7494f80, d17a502, 6992df9

## 9. Guidelines: checks versus cards

**Context.** Not every rule can be checked by machine.

**Decision.** Machine-checkable rules become checks with a cited source. Judgement rules become guideline cards with stable ids, used for a PR checklist and for packet injection by tag. Company guideline text stays in the APACE repository's `.redsquirrel/`, never in this repository.

**Consequences.** Guideline tags are read only when a rules file changed (07669d7).

**Status:** accepted.  
**Evidence:** c5dae1e, 37b609b, 22da64f

## 10. PR context packets and Copy to agent

**Context.** External models need everything they would otherwise grep for.

**Decision.** Packets come in Small and Full depth with a table of contents, a not-included list and caller confidence. Delivery: MCP `pr_context`, prompt file, context file or clipboard. "Copy to agent" generalises this everywhere.

**Consequences.** Copy to agent everywhere is still coming; today the hand-off exists as Copy for agent on some cards (b2c2f2f).

**Status:** accepted.  
**Evidence:** 15d8801, b2c2f2f, c5dae1e

## 11. Flow schema and deterministic execution

**Context.** Flows must be safe and testable.

**Decision.** One schema for prompts (header, context cards, footer with budgets); presets are files. ForEach loops and Parallel/Join run one branch after another; on-error links exist. Lint requires an Approval before any posting or changing step on every path. Nodes that need a model are skipped offline. An external flow pack is imported as ready, future or rejected.

**Consequences.** No true concurrency inside a flow, by design.

**Status:** accepted.  
**Evidence:** 86e4bd4, 96f5aeb, 1338b5c, 100417e, fada0bb

## 12. Places

**Context.** The UI needed a stable structure.

**Decision.** Home (static start page), Ask (chat, answers as Atlas cards), Code (Atlas, Walkthrough, Code view, Survey, Wiki), PR (Home, My PRs, Reviews), Git (Overview and Connections, Update branch, PR & commit, History, Branches), Tests (Static, Integration, Reports), Flows (library plus separate editor page), Memory, Settings.

**Consequences.** See [places and features](../engineering/places-and-features.md).

**Status:** accepted.  
**Evidence:** 8cb9b19, 6992df9, 83d57e7

## 13. UI style follows the mockups

**Context.** Visual consistency.

**Decision.** Match the design mockups (corner radii, dark palette), one text size scale, text fitted to its box with an ellipsis and a tooltip, and the user's SVG squirrel badge with a state dot.

**Consequences.** See [conventions](../engineering/conventions-and-style.md).

**Status:** accepted.  
**Evidence:** f681342, 6992df9, 69c4e9f

## 14. Parallel helpers, patches only

**Context.** Large changes were built by several helpers at once.

**Decision.** Work runs in parallel helpers on separate copies and delivers patches only. Independent review is used only where mistakes are costly (threading, data, repository writes). Screenshots are taken once at the end; one full test run on the merged tree. MSVC fixes are made in a separate chat as `fix(msvc)` commits. Laptop fixes are delivered as patch files plus one PowerShell line.

**Consequences.** Process, not code; no single commit records it (reason not recorded).

**Status:** accepted.  
**Evidence:** afb3a11, 714bf44

## 15. Commit format and repository hygiene

**Context.** Readable history.

**Decision.** `<type>(<scope>): <summary>`, no attribution lines, no colleague names in the repository. APACE code is analysed only on the laptop. Other chats own the gamma, theta and think folders.

**Consequences.** The log follows the format (see [changes](../changes/README.md)).

**Status:** accepted.  
**Evidence:** cfe583f, 9a67ee8

## 16. Own window title bar

**Context.** A custom title bar was considered.

**Decision.** Postponed to Phase 2, after the connected part.

**Consequences.** Not started.

**Status:** postponed.  
**Evidence:** none (no commit yet)

## 17. B&R language pack

**Context.** A language pack for B&R was planned.

**Decision.** Postponed until after Phase 2. Hand-over note: claude/RedSquirrel_BR_LanguagePack.md in the project.

**Consequences.** Not started.

**Status:** postponed.  
**Evidence:** none (no commit yet)

## 18. Memory storage chart

**Context.** A chart of memory storage was wanted.

**Decision.** Postponed.

**Consequences.** Reason not recorded.

**Status:** postponed.  
**Evidence:** none (no commit yet)

## 19. Semantic layer and RS Guard/APACE hook merge

**Context.** These need a verified Windows build first.

**Decision.** Postponed until after the MSVC build and the first test. First connected tests with a local llama also go to Phase 2.

**Consequences.** Parked pieces are listed in [status](../STATUS.md).

**Status:** postponed.  
**Evidence:** e075977, ab6c15a (RS Guard pieces already in the log; the merge is not done)

## 20. Shared design blocks instead of per-page styling

**Context.** Each place had grown its own cards, spacing and buttons, and the pages looked different.

**Decision.** Pages are built only from the shared blocks (header, section card, key-value, chips, buttons, split pane) with tokens and a per-place accent from the theme.

**Consequences.** A restyle is one change in the blocks. New pages must not style by hand. See [conventions](../engineering/conventions-and-style.md). Some Atlas and Memory detail views are still in the old style.

**Status:** accepted.  
**Evidence:** 754feb0, 45ffbd9, 387212b, f2c0244

## 21. Compile every MSVC target with /utf-8

**Context.** Source files with non-ASCII text were read differently by MSVC than by the other compilers.

**Decision.** All MSVC targets get the `/utf-8` flag.

**Consequences.** Same text on every platform. The Windows build of the latest changes is still to be verified.

**Status:** accepted.  
**Evidence:** 8ef8420

## 22. Default PR rules are built in, overridable by id

**Context.** Teams had to write rules before the PR checks said anything.

**Decision.** The rules a team workflow asks for (branch name, target branch, work item and its title, description, commit subject) are built in. A team or personal rule with the same id replaces the default.

**Consequences.** PR checks work from the first start. The defaults are added when rules are loaded, not in the code catalogue.

**Status:** accepted.  
**Evidence:** 1e39d49, 52b8b8f, e9b4e87, 146e54c, 6059dd0

## 23. Flows are stored as XML, edits are snapshots

**Context.** The editor needed delete, relink and undo without breaking a flow.

**Decision.** A flow stays one XML file. Each edit is checked, then the whole flow is kept as a snapshot on an undo stack.

**Consequences.** Undo and redo are simple and safe. Refused edits say why and change nothing.

**Status:** accepted.  
**Evidence:** c21d05e, f188566

## 24. Join waits for every branch, Merge takes the first

**Context.** Branches of Parallel and Branch needed two ways to come back together.

**Decision.** Join has one input per branch and waits for all of them. Merge has N inputs and continues when one arrives. Lint checks that both have at least two ways in.

**Consequences.** Flows can drop a branch without a stuck Join. Adding a Join input by click is not built yet.

**Status:** accepted.  
**Evidence:** f1088e7, f03fe35
