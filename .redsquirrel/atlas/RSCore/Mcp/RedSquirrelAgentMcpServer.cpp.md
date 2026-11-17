---
source: RSCore/Mcp/RedSquirrelAgentMcpServer.cpp
sha256: a0b87605cabb06e1f28973cd7418a21606771eddcc8b6e4929deb086ef36ee86
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelAgentMcpServer.cpp
**In one line:** Lets an outside agent use RedSquirrel over MCP (JSON-RPC on stdio): it asks for a packet, starts a job, uses job tools and hands back a result.

## How it works
- `AgentMcpServer::Handle` answers one JSON-RPC message. `Initialize`, `ToolList`, `CallTool` and the resource calls are its main branches.
- `AgentMcpServer::Serve` reads lines from the input. A `tools/call` runs on a worker thread, so a cancel can arrive meanwhile. Replies are written whole, one per line.
- Tools include `PacketGet`, `JobStart`, `JobStatusTool` and `ResultSubmit`. `JobToolCall` runs a job's tool inside its worktree.
- `ApplyApprovalAnswers` reads the person's answers from a file and resumes a job that waited for them.
- `CommitWorktreeChange` makes the commit for the `git.commit` tool and for `ResultSubmit`.
- `AgentMcpServer::StopAllJobs` ends active jobs at exit or on request.
- The settings screen uses `AgentMcpCommandLine` and `AgentMcpConfigBlock` to show the client setup.

## Who uses it
- `RSCore/Cli/RedSquirrelCliMain.cpp` -> creates an `AgentMcpServer` for the mcp-agent command.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelSettings.cpp` -> calls `AgentMcpProgramPath`, `AgentMcpCommandLine` and `AgentMcpConfigBlock` for the Settings card.

## Watch out for
- The server is off unless `mcp_enabled` is set. When off, it answers `initialize` and refuses every tool.
- Nothing here pushes, writes to Azure DevOps, runs a shell or opens a socket, according to the file header. Keep it that way.
- Output goes through `outputLock`, so replies from several threads cannot mix. Changing the locking order of `lock` and a job's `lock` risks a deadlock.
- `CommitWorktreeChange` decides what an outside agent can commit, so a change there changes that.
