---
kind: imported
title: RedSquirrel: the design decisions behind it
date: 2026-11-09
---

# RedSquirrel: the design decisions behind it

This page explains why RedSquirrel looks and works the way it does: the choices made on the way from the first
prototype to today's offline assistant, and the reasons behind them. It is written for anyone who joins the project,
reviews it, or wants to build on it.

> [!NOTE] Where things stand
> The status of every change, with its tests and the Windows hand check, is in the
> [tracker](docs/progress/RedSquirrel_Tracker.md). This page explains the *why*; the tracker says *how far*.

## What RedSquirrel is

RedSquirrel helps people understand and change large C++ code bases. It reads the code once, keeps what it learned in
a local index, and answers questions from that index: who calls a function, what a change could break, where
something is handled, what a branch changed. A language model is only asked what the index cannot answer, and only
when one is connected.

It comes in three forms that share one core:

| Form | For whom | What it is |
| --- | --- | --- |
| Desktop app | People | A Dear ImGui window: the Atlas, the chat, the PR review, Memory, Flows |
| APACE plugin | People inside APACE | The same windows, drawn inside the host application |
| `rs` and `rs mcp` | Scripts and agents | The same commands on the command line, and as tools for Claude or Copilot |

```mermaid
flowchart LR
  Code[Repository] --> Index[Local index]
  Index --> Commands[Command list]
  Commands --> App[Desktop app]
  Commands --> Plugin[APACE plugin]
  Commands --> Cli[rs command line]
  Commands --> Mcp[rs mcp for agents]
  Model[Model, when connected] -.-> Commands
```

## Status at a glance

| Part | Status | Tests |
| --- | --- | --- |
| Index and command list (RSCore) | <span style="color:green">**working**</span> | 184 unit tests |
| Window (Atlas, PR, Memory, Flows, chat) | <span style="color:green">**working**</span>, Windows hand test <span style="color:orange">to do</span> | 66 unit tests, screenshot harness |
| Offline meaning search | <span style="color:green">**working**</span>, 95% right on generated questions | 3 rounds, 277 questions |
| Import, notes and team pages | <span style="color:green">**working**</span> | unit tests, smoke tested on this repository |
| Flows: ready-made library, Subflow, flow commands | <span style="color:green">**working**</span> | unit tests, every built-in flow checked, run on this repository |
| First live model call | <span style="color:orange">**next**</span> | - |
| APACE plugin | <span style="color:orange">**next**</span>, one file at a time | - |
| RS Guard | <span style="color:gray">planned</span> | - |

## Where it came from

RedSquirrel grew out of four earlier projects, each of which left something behind:

1. **Cairn (versions 0 to 0.7)**: a Python prototype that proved a code index plus a small set of questions answers most
   of what developers ask. Its ideas of a working set and of approvals before changes carried over.
2. **The APACE AI Assistant**: an assistant inside a large machine-control application. It showed that people want the
   answers next to their work, inside the tool they already use.
3. **The GEAR logger**: a logging tool that set the bar for a small, dependable C++ library with no services to install.
4. **RedSquirrel**: the rewrite that combines the three, in C++20, with the index at its heart.

## Principles that decided many smaller choices

- **Work without a model first.** ==A model adds writing and judgement, never the facts.== Everything that can be answered from the code is answered from the code, offline,
  on the person's own PC.
- **Independent of any vendor.** Models and connectors stay generic. Claude and Copilot are supported first, a local
  model can stand in, and nothing in the core is tied to one provider.
- **Few dependencies, no new services.** Fewer approvals from IT: no servers to run, keys only in the Windows
  Credential Manager, logs sealed with Windows' own data protection.
- **Thread safety first.** Every background job has one clear owner, the database has one connection per thread, and
  the window only ever reads results handed over to it.
- **Never over-engineer.** A feature earns its place by being used; half-finished animations and unused options are
  removed rather than kept.
- **Readable code.** Descriptive names, plain structures when only data is needed, few comments and no jargon.

## The core: one index, one command list

### Rewriting the core in C++

The Python prototype was replaced by a C++20 library, RSCore. The deciding reasons:

- The host application (APACE) is C++, and a plugin should not need a second runtime.
- Indexing a large code base must be fast and must not freeze the window; C++ threads with clear ownership made this
  predictable.
- One language for the core, the app and the command line means one set of tests.

The port kept the Python version's database layout and identifiers, so indexes could be compared during the move.
Once the C++ side covered everything, the Python code was removed.

### How the code is read

- **tree-sitter** parses C++ without compiling it. It tolerates unfinished code and needs no build settings, so the
  index works on any checkout, even one that does not build yet.
- **SQLite** in write-ahead mode stores files, symbols, calls, includes and documents. It is one file in the data
  folder, needs no server, and reads quickly while a background job writes.
- **Only changed files are parsed again.** A full index of a large repository takes seconds once; after that, one
  changed file takes a few seconds, so the index can follow the person's edits.
- **Calls are resolved with a confidence.** Some calls cannot be known for sure without compiling (virtual calls,
  callbacks). Each link carries how sure it is, and answers say "uncertain" instead of guessing silently.

### One command list for everyone

Every question RedSquirrel can answer is a command with a name, a one-line summary and typed parameters: `callers`,
`callees`, `search_symbols`, `find_text`, `review_changes`, `branch_diff`, `remember`, `import_page` and more. The
same list serves the app, the agents inside flows, the `rs` command line and `rs mcp`.

- One implementation means an answer is the same wherever it is asked.
- New features arrive everywhere at once: a command added for the app is immediately a tool for Claude and Copilot.
- Commands carry a **tier**: *Navigate* (reads and shows), *Change* (writes files or notes) and *Approve* (needs a
  person). An agent can never raise its own tier.

## Models, when there is one

- **Three model parts**: a small one for quick jobs (titles, commit messages, choosing a flow), a standard one for
  answers, and a strong one for plans and reviews. A flow names the part it needs, not a vendor.
- **Providers stay generic**: Anthropic, any chat-completions server (including a local model), and M365 Copilot
  through text handoff. On Windows the company proxy is answered with the person's own sign-in.
- **Copy for agent instead of an API**: every page and review can be copied as a brief, a self-contained Markdown
  text with what RedSquirrel found, a picture of the calls, and the page it asks the agent to write back. This works
  with any chat window, including ones that cannot be connected, such as M365 Copilot.
- **Local models are optional**: a local server can take the small jobs on the PC (a title in under 50 ms on a mid-range
  graphics card). Shipped models must come from a European or US source under an open licence.

## Flows: work as a picture

Longer jobs (answer a question, build a change, review a branch) are **flows**: small graphs of steps drawn in a node
editor, where each step is a command, a model agent, or a person approving.

```mermaid
flowchart LR
  Start[Start] --> Plan[Plan, strong model]
  Plan --> Approve1{A person approves}
  Approve1 --> Change[Change, standard model]
  Change --> Approve2{A person approves}
  Approve2 --> Apply[Apply on its own branch]
  Apply --> End[End]
```

- Runs survive closing the app, can be paused after a step and carried on later, and take steering notes while they run.
- Changes land on their own branch (`llmgen/`) or are left uncommitted for Visual Studio, so Undo is always possible.
- Flows that need no model run offline. Model steps show the headers and footers they will send, so nothing is hidden.
- Teams save flows in the repository (`.redsquirrel/flows`); people keep their own in their data folder.
- **Ready-made flows, by section.** Git read only (pull request review, what a branch changed, the working copy,
  getting up to date), Git changes (a local review branch for a pull request, after an approval), Search (text only,
  names, meaning only, and everything together), Atlas and wiki, Memory, Set up and Checks. None needs a model.
- **Flows inside flows.** A Subflow step runs another flow as one step, so a set-up flow is a few steps that each
  hold a flow. Steps inside cannot wait for a person, so approvals stay in the outer flow.
- **Changes wait for a person.** A step that changes the repository (a branch, a commit, a note) refuses to run
  until an approval before it was given, and the flow check finds any path to such a step without one.
- **Agents can write flows.** `flow_schema` describes every step and the file format, `flow_check` tests a flow,
  and `flow_save` keeps it as the person's own draft; only a person shares a flow with the team.

## The Atlas: a wiki written by the code

The Atlas is RedSquirrel's map of a repository. Every module, file, class and function has a page that RedSquirrel
writes from the index alone: what it holds, who uses it, what it can run, how it fits. Pages open in tabs with their
own history, like a browser.

- **Offline first.** Every page works without a model.
- **A model writes once, not on every visit.** When connected, a model may write the repository's front page in one
  call and a file's text when it is stale. Texts are kept with a time stamp, so the model is not asked again.
- **Pages from elsewhere come in through Import.** An agent's answer, a design document or an exported Atlas can be
  imported as a page, either for yourself or for the team (written into the repository's `.redsquirrel/atlas`). The
  same import is a command (`import_page`), so an agent can add pages too. This is how the Atlas grows into a wiki:
  RedSquirrel writes the facts, people and agents add the reasons.
- **Export goes the other way.** The Atlas exports to one Markdown file with its pictures, which any agent or person
  can read, and which imports back as pages.
- **Pages read like documents.** Headings, tables, task lists, callouts like the ones on this page, colours for
  status, highlights, code coloured as in the code view, Mermaid flowcharts and pictures from the repository. Every
  request that asks a model or an agent for a page lists these, so what comes back uses them.
- **Pages can be edited in place.** A note or team page opens in an editor; a row of formatting buttons (bold,
  italic, strike, highlight, colour, code, heading, lists, task, callout, link, picture, preview) fades in near the
  editor's lower right corner and keeps a strip of its own, so it never covers the text below.

![Import beside Copy for agent: for me or for the team, from the clipboard or a file](docs/design/images/atlas-import.png)

![What a page can show: colours, highlights, callouts, tasks, coloured code and pictures](docs/design/images/atlas-formatting.png)

![Editing a note: the formatting row appears near the corner](docs/design/images/note-editor.png)

- **HTML through a schema.** A model or an agent may write a page in rs-html v1: plain structure plus the only
  extras RedSquirrel declares (`rs-card` on the 12-column grid, `rs-link` to a page, `rs-code` to a code page, `rs-img`
  from the repository). Everything else is removed before drawing. rs-html is drawn natively, as cards made of the
  same blocks as Markdown, so it works inside APACE without an HTML engine. `.html` files in the code reader go
  through the same schema. A full HTML viewer (Drey, on litehtml) is for other HTML once it is merged.
- **Groups of team pages.** Team pages can sit in a group (a folder in `.redsquirrel/atlas`), shown together on the
  Atlas home; `import_page group=...` files a page there. A study used one group per model (`krka_haiku`,
  `krka_sonnet`, `krka_opus`); see `docs/study/RedSquirrel_AtlasModelStudy.md`.
- **File types as VS Code tells them.** The whole name first (CMakeLists.txt, Makefile), then the extension, then
  the first line (`#!`, `<?xml`, `<!DOCTYPE html>`), then the bytes. Each type has its icon, colour and viewer:
  code, Markdown page, rs-html page, picture, data or text.

> [!TIP] Growing the wiki
> RedSquirrel writes the facts from the code; people and agents add the reasons. An agent's answer to
> **Copy for agent** comes back through **Import** as a page, so every review or explanation can stay in the Atlas.

## Memory: what is worth keeping

- **Prompts, headers, footers and context cards.** Text that goes with every request is kept as cards in four kinds:
  prompt cards to reuse, headers before the request, context cards (pages or notes) between, and footers after. Each
  kind has its own shape and colour: headers rounded on top, footers rounded below.
- **Facts and handoffs.** `remember` keeps a fact about a file and marks it stale once the file changes. A handoff
  leaves work for the next session and names the files that changed since.
- **Personal and team.** Everything is personal by default. Only a person can share an entry with the team, which
  writes it into the repository where it travels with the code.

## The window

The interface was rebuilt several times, each time simpler. The decisions that stayed:

- **Places, not tabs.** The header holds a capsule with three places (Atlas, PR, Memory), plus Home, Back and Forward.
  Each place has its own accent colour, so the colour alone says where you are.
- **One side bar.** The workspace (all repositories in the folder that holds them), the loaded repository, its branch,
  and below them the solution tree or the chats. Earlier separate tabs for projects and chats said the same things twice.
- **One reader.** Files, functions and Atlas pages open in the same tabs with one back-and-forward history.
- **Linked panels.** The page on show selects its file in the side bar; the function on show in the PR moves the Atlas
  there; a card in the chat opens its page. Selecting something anywhere shows it everywhere.
- **Cards and pills everywhere.** Answers, recent work, prompts and tools are cards; choices are pills. One pill style
  and one hover panel draw them all, so a change of look happens in one place.
- **A layout grid.** Every control in a row has the same height (28 px) on a 4 px grid, with capsule corners and 8 px
  between controls. Segmented controls and button rows stretch to their panel's width so the edges line up.
- **A companion.** A squirrel in the corner of the side bar shows what is going on (thinking, reading, working, done,
  needs you) and lists background work on a click. While a repository indexes, the squirrel works inside its pill
  instead of a loading screen.
- **Age fades.** Older chats, notes and reviews fade, so the newest stands out without sorting.

![The Atlas home of this repository: team pages and notes under the overview](docs/design/images/atlas-home.png)

## The chat, online and offline

- **Offline meaning search.** Without a model the chat still answers, from the index. A phrasebook of question
  shapes ("who calls X", "what breaks if I change X", "where is X handled") turns a question into a command; a ranker
  that knows how names are built (`ResetHoming` is "reset" and "homing") answers the rest by meaning. Answers come
  back as the same cards as everywhere else.
- **Keyword requests.** "Get me the details of user story 1054" or "fetch branch timing" drops the filler words and
  acts on the keyword: branches, work items, files, classes.
- **Teach a question.** A question nobody taught it can be taught once and saved to a personal phrasebook; a team
  phrasebook can live in the repository.
- **Tested with generated questions.** Three rounds of questions generated from two repositories' own indexes (277 in
  all) took the offline answers from 86% to 95% right. The sets and the runner are in `tools/meaning_eval`.
- **Modes and tools.** A mode pill picks Ask, Build or a flow; typing `/` opens every command by area as a coloured,
  fuzzy palette (`/code/callers`), which works offline too.

## Screenshots and hooks for agents

- **A camera in the header** takes the place in front (or the whole window) now, after a delay, or when an answer
  or an index run finishes. Ctrl+Shift+S does the same. Each shot is saved with a small thumbnail.
- **Screenshots become pictures in any page.** A Markdown picture line pointing at a shot shows as a picture card in
  notes, chats and exported pages, which makes writing documentation with pictures quick.
- **Agents can drive the window.** Commands let an agent bring a place forward, open a page and take a screenshot,
  so it can show something and capture the result. A toggle copies each shot as a Markdown picture line.

## APACE

- **A variant project, not changes to APACE's projects.** RedSquirrel's repository carries its own APACE variant
  project, which adds the plugin. APACE itself needs only three small changes: full-text search in its SQLite build,
  two optional plugin hooks for drawing windows and menus, and a licence feature.
- **The host's libraries.** Inside APACE, RedSquirrel uses APACE's ImGui, SQLite, JSON and XML libraries, so nothing is
  linked twice.
> [!WARNING] Connect, but do not trust
> Other tools that can drive a machine (such as a remote-control server reached through MCP) are used through a
> read-only list by default. **Motion is gated**, approvals only come from a person, and control characters in
> commands are rejected.

- **RS Guard.** A small guard, always part of APACE, will check each remote command before it runs (allow, ask at the
  machine, or refuse) against a shared table of verbs, starting in a log-only mode. The plan is in
  `docs/plans/RedSquirrel_RSGuardPlan.md`.

## How the work is done

- **One logical change per commit**, written as `<type>(<scope>): <summary>`, without attribution lines.
- **Tests at three levels**: unit tests for the core (184) and the window's logic (66); a screenshot harness that draws
  the window without a graphics card, used to check every change visually; and a hand test on Windows, still to do for
  most of the window.
- **One writer at a time** on the working copy; the command-line agent works in its own worktree.
- **A tracker of every commit** since the start, with its area, its tests, whether it was seen in the screenshot
  harness and whether it still needs the Windows hand check, generated from the history by `tools/tracker/tracker.py`.

![The tracker as an Atlas page](docs/design/images/tracker.png)

- **No analysis on code that is not ours to analyse.** RedSquirrel reads only the files a task needs in host code
  bases, and their evaluation cases stay private.

## What is open

- [x] Import path, notes and team pages
- [x] Richer pages and the note editor
- [x] HTML pages through rs-html, team page groups, file types
- [ ] Merge the Drey HTML viewer (litehtml) for HTML outside the schema
- [ ] The Windows build and hand test of the latest window changes
- [ ] The first live model call from the app (Claude, Copilot, M365 Copilot through Copy for agent)
- [x] A library of ready-made flows, a Subflow step, and flow commands so agents can write and check flows
- [ ] The APACE hooks and the first setup inside APACE, one file at a time
- [ ] RS Guard's verb table agreed with the team that owns the remote control
