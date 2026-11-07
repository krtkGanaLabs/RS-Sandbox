# Using RedSquirrel with another MCP server

- `claude-desktop.example.json` – both servers side by side in an MCP host (Claude Desktop, Claude Code `.mcp.json`).
  Each keeps its own rules.
- `mcp-servers.example.json` – copy to `<repository>/.redsquirrel/mcp-servers.json` to reach the other server
  through RedSquirrel. Its tools then become commands named `<key>_<tool>` with the tier the patterns give
  (`always`, `navigate`, `change`, `approve`; anything unlisted needs a person). `rs help` lists them under
  "remote"; `rs mcp` passes on only those a host may use. Tools whose parameters RedSquirrel cannot check
  (objects) are left out and named in the log.
- Python code that wants RedSquirrel's answers can use `../python/redsquirrel_rs.py` (standard library only).
