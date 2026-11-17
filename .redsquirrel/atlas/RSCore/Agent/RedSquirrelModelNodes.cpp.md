---
source: RSCore/Agent/RedSquirrelModelNodes.cpp
sha256: ed7f84d484c145b814e6fb7a231212f5c6b65123dd648f35b46116e627fa580b
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelModelNodes.cpp
**In one line:** Flow nodes that ask a model one question (Prompt, Classify, Extract, Summarize), and nodes that run a RedSquirrel command or a PowerShell script (Command, Script).

## How it works
- `RegisterModelNodes` adds six node types to a `FlowRegistry`: AI/Prompt, AI/Classify, AI/Extract, AI/Summarize, Tools/Command and Tools/Script.
- The four model nodes all go through `AskModel`, which sends one request without tools and returns the error text if the call fails.
- `NodeClassify` offers up to 8 labels plus an "Unclear" output. It matches the model's answer to a label, first exactly, then by substring.
- `NodeExtract` expects one JSON object, read by `FirstJsonObject`. A missing or empty field goes to the "Missing" output.
- `NodeCommand` refuses the test-suite steps named in `IsSuiteStepOnly`. Approve-tier commands need an approval in the same run, and the command runs with the run's caller, which caps the tier.
- `NodeScript` runs only a `.ps1` file inside the repository, only after an approval in the same run. It uses `RunProcess` with a time limit and keeps the last 8000 characters of output.

## Who uses it
- `RSCore/Agent/RedSquirrelAgentNodes.cpp` -> calls `RegisterModelNodes` to add these node types to the flow registry.
- `RSCore/Flow/RedSquirrelFlowSpecTable.cpp` -> registers `NodePrompt`, `NodeClassify`, `NodeCommand` and `NodeScript` as flow node specs.
- `RSCore/Flow/RedSquirrelFlowDsl.cpp` -> builds `NodePrompt` steps and checks `NodeCommand` steps.
- `RSCore/Agent/RedSquirrelFlowLint.cpp` -> looks at `NodeCommand` nodes.
- `RSCore/Tests/RedSquirrelTestCommandsTests.cpp` -> tests `IsSuiteStepOnly`.

## Watch out for
- `NodeCommand` runs commands as the flow's caller. Changes to the tier check or to `IsSuiteStepOnly` change what a flow may do.
- `NodeScript` checks that the approval value is "yes". Removing that check would let a script run unattended.
- Model calls block the flow's thread and take `context.cancel`, so a cancelled run should stop them.
