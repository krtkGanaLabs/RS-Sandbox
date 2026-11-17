---
source: RSCore/Overview/RedSquirrelAgentContext.cpp
sha256: ec4fe22e9a1c0e6367b3f7c99d808659841039857b58346d29163c040c3c0a61
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelAgentContext.cpp
**In one line:** Builds the Markdown "Copy to agent" text for one job (symbol, selection, finding, tests report, conflict, pull request or commit), with secrets removed.

## How it works
- `BuildAgentContext` takes `AgentSources`, an `AgentKind`, an `AgentTarget` and an `AgentDepth`, and returns an `AgentContext`.
- The budget is `budgetTokens` if given, otherwise a default for the depth.
- For a pull request it gets the input from `sources.prInput` and builds the body with `BuildAgentPrBody`.
- Otherwise a builder runs the matching method: `Symbol`, `Selection`, `Commit`, `Finding`, `TestsReport` or `Conflict`. Each adds groups of text with `Add`, using `AddAround` and `LineText`.
- Every text block goes through `RedactSecrets` (line by line with `RedactLine` and `RedactUrls`). Files that look like secrets (`LooksLikeSecretFile`) are left out.
- The envelope (`Envelope`, `Header`, `TaskTitle`, `GoalLine`) wraps the text for the agent.

## Who uses it
- `RSCore/Command/RedSquirrelAgentCommands.cpp` -> calls `BuildAgentContext` for the copy command and MCP.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelAgentCopy.cpp` -> the Copy to agent UI.
- `RSCore/Tests/RedSquirrelAgentContextTests.cpp` -> tests the output without a database.

## Watch out for
- Every text block passes through `RedactSecrets`. A new block that skips it could leak a token or password.
- The text must not contain keys, tokens or anything from user data. Keep that rule when adding sources.
- `CapText` caps each block at 40000 characters before redaction. Changing the cap changes the budget.
