# RedSquirrel — engineering notes

Load the part you need. The overview, status and roadmap are in `../RedSquirrel_SourceOfTruth.md`.

| File | What is in it | Load it when |
|---|---|---|
| `08-threading.md` | How RSCore uses threads: queued commands, the mailbox for running work, lock order, atomics, SQLite per thread | Adding a worker or anything shared between threads |
| `09-commands-cli-mcp.md` | Commands, their tiers and the activity log; the `rs` command line and `rs mcp` for Claude Code and Copilot | Adding a command or connecting an AI host |
