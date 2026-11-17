---
source: RSCore/Flow/RedSquirrelFlowDsl.cpp
sha256: cb4e2bd9ac2553f4132ea7299fe15856f389e7af429dbd04edb4486e62908a59
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelFlowDsl.cpp
**In one line:** Turns a one-line flow text, such as `step>step>step`, into a flow graph and back.

## How it works
- `ParseFlowDsl()` reads the line with `Parser`. Stages are separated by `>`. A stage can hold branches. A bad line gives an error and an empty result.
- `FlowCatalog` lists the known steps. Each entry names a command (for example `git.diff` runs `review_changes`) or a node (for example `pr.context` uses `NodeGatherContext`). `DefaultFlowCatalog()` returns the built-in list.
- `FlowFromDsl()` parses the line and builds a `FlowGraph` with a `Builder`. It sets the start node's `asks` value to `branch`.
- `FlowToDsl()` goes the other way. It writes the line from the graph and can add warnings for steps it cannot express.
- `NodePlaceholder` is a stand-in node that does nothing when it runs.

## Who uses it
- `RSCore/Agent/RedSquirrelFlowLint.cpp` -> `FlowFromDsl()` to check a flow line.
- `RSCore/Agent/RedSquirrelPresetLibrary.cpp` -> `FlowToDsl()` to save presets.
- `RSCore/Cli/RedSquirrelCliFlows.cpp` -> `FlowToDsl()` and `FlowFromDsl()` on the command line.

## Watch out for
- A new step in `FlowCatalog` must name a real command or node. Check the name with grep first.
- `ParseFlowDsl()` returns an empty sequence on any error. Check the error text before using the result.
- Template text such as `{{question}}` and `{{param}}` is filled in later. Change those markers only after checking the flow runner.
- The DSL text is part of saved flows, so changing the syntax breaks old lines.
