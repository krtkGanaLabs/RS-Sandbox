<!-- Cairn V0.6 engineering document — index. Load this file first. -->

# Cairn — Engineering Document

**Version 0.6 · 30 August 2026 · kkrishnan**

Offline C++ code analysis with a local model. This directory is the single
reference for the project. When the code changes, this changes with it.

Two forms of the same document:

| Form | Where | Use it for |
|---|---|---|
| Markdown parts | `cairn/docs/engineering/*.md` | Editing, diffing, and loading one part at a time. Each file stands alone. |
| Single PDF | `cairn/docs/Cairn-Engineering-Document.pdf` | Reading, printing, sending. 234 pages. Regenerated from the parts — never edited directly. |

## The parts

| # | File | Lines | What is in it | Load it when |
|---|---|---|---|---|
| 1 | `01-architecture.md` | ~390 | Deployment footprint, the seven layers, every third-party component and why it was chosen, the code graph, the model boundary, change control, 13 security properties, test strategy, risk register, config reference | Approving it, reviewing security, explaining what it is built from |
| 2 | `02-internals.md` | ~270 | Communication and threading, the three indexing layers, resolution rules, retrieval and its budget, the supervisor workflow, KV prefix caching, the change flow, panel design, verification | Modifying the code |
| 3 | `03-usage.md` | ~210 | Setup, the window, asking a question well, getting a change proposed, troubleshooting. Screenshots throughout | Onboarding a user |
| 4 | `04-build.md` | ~105 | Building from source, what to rebuild after which change, cutting a release | Building, releasing |
| 5 | `05-function-reference.md` | ~9,800 | Every module, class and function — signature, purpose, first lines of the body, what it calls. **Generated** | Finding what a function does or who calls it |
| 6 | `06-change-history.md` | ~50 | Every release from 26 August, with dates and author; the zip-era history and the git history | Answering "when did this change" |
| 7 | `07-mcp.md` | ~45 | Serving the code tools to Claude Desktop or Claude Code over MCP; read-only by default, proposals optional | Connecting an outside agent |
| 8 | `08-threading.md` | ~45 | How RSCore uses threads: queued commands, the mailbox for running work, lock order, atomics, SQLite per thread | Adding a worker or anything shared between threads |
| 9 | `09-commands-cli-mcp.md` | ~80 | Commands, their tiers and the activity log; the rs command line and rs mcp for Claude Code and Copilot | Adding a command or connecting an AI host |

Assets live one level up and are shared: `../figures/` (architecture diagrams),
`../diagrams/` (internals diagrams), `../ui/` (screenshots and guide diagrams).

## Loading this into a session

Start with this index, then load only the part you need. Part 5 is large — grep
it rather than reading it whole:

```bash
grep -n "^#### \`resolve" 05-function-reference.md     # find a function
grep -n "Calls: .*safe_join" 05-function-reference.md  # find callers
```

## Regenerating

| Part | Command | When |
|---|---|---|
| 5 | `python scripts/gen_reference.py` | After any change under `src/cairn/` |
| 6 | add one row | Per release |
| 1–4 | edit by hand | When behaviour changes |
| PDF | rebuild from the parts | Before sending it to anyone |

## Ground rules this document records

1. Nothing leaves the machine.
2. The model never chooses control flow.
3. The model never composes a query.
4. Exactly one module writes to the source tree.
5. Everything the model sees passes one chokepoint.
6. Inferred facts carry a confidence, and it is shown.
7. Imports point downward only.
8. Code that has never executed is deleted, not kept.

Each is enforced by a test, not by convention. Part 1 §08 says where.
