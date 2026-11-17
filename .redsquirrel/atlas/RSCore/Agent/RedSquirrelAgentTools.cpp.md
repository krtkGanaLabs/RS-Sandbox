---
source: RSCore/Agent/RedSquirrelAgentTools.cpp
sha256: 751cbf2d78eb2dea254042dc58f3d824142aa60fe982a1d43eccfad19115b190
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelAgentTools.cpp
**In one line:** The tool registry an agent job may use, with the sandbox that checks every path and git call before a tool runs.

## How it works
- `BuildSpecs` makes the list returned by `AgentToolSpecs`. Each `AgentToolSpec` has a class: Read, Change or Approve. `AgentToolTier` maps the class to a command tier.
- `AgentToolFind` looks up a tool by name. There is no tool that runs a shell command.
- `AgentCheckPath` resolves a path, follows links and requires it to be inside the job's root. For a change it also refuses the person's repository folder and git's own folder.
- `AgentCheckGit` allows only read git subcommands and refuses `-C`, `--git-dir`, `--work-tree` and `-c`.
- `AgentToolSession::Call` finds the tool and runs it through `AgentToolSession::Run`, which checks the path arguments, the job's class and the approval, then calls the body. Each call is written to the journal.
- `MergeTool` handles the merge tools, which merge only the job's own agent branch.

## Who uses it
- `RSCore/Agent/RedSquirrelReviewJob.cpp` -> creates an `AgentToolSession` for each review run and steps through it.
- `RSCore/Agent/RedSquirrelBisectJob.cpp` -> creates a session per commit it checks.
- `RSCore/Agent/RedSquirrelAgentMergeFlow.cpp` -> `AgentMergeRun::Session` builds a session for a merge.
- `RSCore/Mcp/RedSquirrelAgentMcpServer.cpp` -> creates a session for each started job.

## Watch out for
- `AgentToolSession::Call` blocks while a tool body or an approval card runs. Call it from a background task, never from the UI frame.
- Tool output is cut at `kAgentToolOutputBytes` (8192 bytes).
- A Review job refuses Change tools. Changing `review` or the `sandbox.task` check in `Run` opens write access there.
- Path checks run before every tool body. Skipping `AgentCheckPath` for a new path argument would let a tool read or write outside the sandbox.
