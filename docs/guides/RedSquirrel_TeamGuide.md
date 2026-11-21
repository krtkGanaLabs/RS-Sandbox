# Using RedSquirrel with Claude, Copilot and Microsoft 365

RedSquirrel indexes a C++ code base on your own PC and answers code questions from that index: who calls a
function, what a change affects, what a branch touched. AI assistants use it as a tool, so they read a few
lines of answer instead of whole files.

## Which way to use it

| Way | What you do | Approval needed |
|---|---|---|
| RedSquirrel app | Open the repository, ask in the chat, look at the Atlas | none (model answers in the chat are greyed out in Phase 1; Ask answers from the index) |
| Claude Code or Claude Desktop | `rs --repo <repo> host claude write` once | none beyond the Claude licence |
| GitHub Copilot in VS Code | `rs --repo <repo> host copilot write` once | MCP must be allowed in the organisation's Copilot policies (an admin setting, once) |
| GitHub Copilot CLI | `rs --repo <repo> host copilot-cli write` once | same Copilot policy |
| Microsoft 365 Copilot, Teams, SharePoint | In the chat: `/review`, or *Save for sharing* in the Atlas; drag the file from the folder that opens | none: it is a file you share |
| M365 Copilot directly from RedSquirrel | Settings → Models → kind *M365 Copilot* | admin consent for the Microsoft Graph permissions it needs; off until then, and not available in Phase 1 |

`host ... ` without `write` only shows what it would change. It keeps any servers and text already there. `host`, `rs mcp` and `rs mcp-agent` exist only in a build with `REDSQUIRREL_WITH_MCP_SERVER` (off by default, stdio only). This guide describes the full setup; model parts are Phase 2.

## Everyday tasks

- **Review a pull request branch without switching to it:** fetch in Visual Studio, then
  `/review origin/main origin/<branch>` in the chat (or `rs review_changes base=origin/main head=origin/<branch>`).
  The `.rsreview.md` lists changed files, touched functions and the callers to check, plus the team's rules
  from `.redsquirrel/review.md`. Attach it to the PR or give it to Copilot.
- **Search or compare another branch:** `branch_grep`, `branch_diff`, `branch_file` (in the chat's tools, `rs` and MCP).
- **See what a change affects:** `/explain impact <function>` in the chat, or the Atlas.
- **Let a model make a change (Phase 2, needs a model):** use the Build playbook. You approve the plan, then the diff. Settings → Changes
  decides where it goes: a commit on an `llmgen/` branch, or uncommitted on your branch so you review it in
  Visual Studio's Git Changes.

## What RedSquirrel will not do

- Send code anywhere except to the model you chose, and only the parts a question needs.
- Apply a change, or let an AI host apply one, without a person approving it.
- Pass on tools of other MCP servers that its policy does not allow (see `integration/mcp/`).

## Local models (optional, Phase 2)

In Phase 1 these settings are greyed out with a reason. They come after IT approval, and a running local server is a test-only option.

Settings → Local model → *Quick tasks use* lets a fast model (best a local one) write conversation titles, word commit
messages in the team format and pick Ask or Build for the *Auto* flow. Each task waits at most 2.5 s; without an answer
RedSquirrel uses its own rule, so nothing depends on it.

`tools/local-models/` has scripts: one builds llama.cpp's server (CUDA or CPU), one measures a model on
your machine. A running local server is added in Settings → Models as *Chat completions* at
`http://127.0.0.1:8080/v1`.
