---
source: RSCore/Flow/RedSquirrelFlowRun.cpp
sha256: fae2d9f574a8c04d9001abecec73f234de9767dfc56faa02ff755898199816e3
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelFlowRun.cpp
**In one line:** Runs one flow on its own thread, one node at a time, and saves the run so a waiting approval survives a restart.

## How it works
- `FlowRun` owns a thread that runs `FlowRun::Loop`. Other threads send commands with `FlowRun::Post`: `Start`, `Resume`, `Decide`, `Continue` and `Cancel`.
- `FlowRun::Loop` takes one command at a time, then calls `Handle` with no lock held, so nodes run outside the mutex.
- `FlowRun::Step` runs the next node. A node can wait for a decision, which sets the run to Waiting, or fail, which pauses it until `Continue`.
- `RunSnapshot::Encode` and `RunSnapshot::Decode` turn the run into text and back. `RunsInDryRun` decides which steps still run in a dry run.
- `FlowRunStore` saves snapshots in the app database, and `LatestOpen` finds a run still waiting or paused.
- `FlowRun::Trace` returns a `NodeTrace` per visit, with inputs and outputs cut to 4000 characters.

## Who uses it
- `RSCore/Chat/RedSquirrelChatService.cpp` -> creates `FlowRun` objects for chat and editor runs.
- `RSCore/Command/RedSquirrelFlowCommands.cpp` -> runs flows for the `run_flow` command, saving checkpoints to `FlowRunStore`.
- `RSCore/Agent/RedSquirrelFlowLint.cpp` -> runs a flow once to check it.
- `RSCore/RSCore.cpp` -> creates the app's `FlowRunStore`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelTestEditor.cpp` -> runs a flow with an event callback.

## Watch out for
- Only the run's thread changes the run's state. Other threads must use `Post`.
- `RunsInDryRun` and `AllowInDryRun` share a set guarded by `dryRunMutex`. A new step type that writes outside the run must not be added to it.
- A saved snapshot must still decode after a change to the node types, or a waiting approval is lost.
- `RunSnapshot::kMostRounds` caps the loop rounds kept for the run view at 2000.
