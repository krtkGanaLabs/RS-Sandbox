> History: written before the 2026-11-11 docs refresh; may be out of date. Current pages: [architecture](../architecture.md), [places and features](../places-and-features.md).

# RedSquirrel — engineering notes

Load the part you need. The overview, status and roadmap are in `../design/RedSquirrel_SourceOfTruth.md`.

| File | What is in it | Load it when |
|---|---|---|
| `08-threading.md` | How RSCore uses threads: queued commands, the mailbox for running work, lock order, atomics, SQLite per thread | Adding a worker or anything shared between threads |
| `09-commands-cli-mcp.md` | Commands, their tiers and the activity log; the `rs` command line and `rs mcp` for Claude Code and Copilot | Adding a command or connecting an AI host |
| `11-azure-devops.md` | The read-only Azure DevOps link: the sync and its modes, the signed-in WebView2 reader, its safety rules, the ado_* commands | Changing the PR panel's Merge or Board pages, or anything that reads Azure DevOps |
| `10-apace-hook.md` | How a host such as APACE links RedSquirrel: the three calls, what changes inside a host, settings, later guardrail work | Embedding RedSquirrel in APACE or another ImGui program |
