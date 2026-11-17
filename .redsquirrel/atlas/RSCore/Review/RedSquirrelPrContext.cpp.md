---
source: RSCore/Review/RedSquirrelPrContext.cpp
sha256: c9a91f3d70f8c11937f0bf590f8ec999ca944fdbe2e08cdc0a78983ac9b93547
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelPrContext.cpp
**In one line:** Builds the context a pull request review gets: the changed code plus related code, cut to a token budget.

## How it works
- `GatherContext()` takes the changed files and a `ContextIndex`, then collects related items such as callees, callers, tests, type bodies and commits. It reads each file once and records each item's group.
- `CutToBudget()` drops included items until the total fits the budget. Groups are cut in a fixed order, starting with callee bodies. Changed code is never cut.
- `EstimateTokens()` gives a rough token count for each item.
- `PrContextMarkdown()`, `PrContextJson()` and `ChangesMarkdown()` write the context for prompts and for output.
- The PR flow is stored as XML. `PrFlowToXml()` and `PrFlowFromXml()` convert it, `LoadPrFlows()` reads the flows folder, and `SavePrFlow()` writes one.
- `ExcludeLocally()` adds a generated file to `.git/info/exclude`. It only does this when a `.git` folder exists.

## Who uses it
- `RSCore/Overview/RedSquirrelAgentContext.cpp` -> `GatherContext()` for the agent's context.
- `RSCore/Overview/RedSquirrelAgentPr.cpp` -> `GatherContext()` with full depth.
- `RSCore/Command/RedSquirrelPrContextCommands.cpp` -> `GatherContext()`, `LoadPrFlows()`, the PR packet.
- `RSCore/Review/RedSquirrelPrNodes.cpp` -> the PR flow nodes.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelPrStudio.cpp` -> `LoadPrFlows()`.

## Watch out for
- The budget is a rough estimate. A change to `EstimateTokens()` changes what fits.
- `CutToBudget()` must never cut changed code, signatures or declarations. Only the listed groups can be cut.
- `ExcludeLocally()` writes to the repository's `.git/info/exclude`. Keep that write small and only when the file is missing from the list.
- `GatherContext()` reads files through `index.readFile`, so a slow reader slows the whole gather.
