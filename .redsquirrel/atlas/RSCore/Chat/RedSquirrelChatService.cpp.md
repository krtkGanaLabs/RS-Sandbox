---
source: RSCore/Chat/RedSquirrelChatService.cpp
sha256: 5a26e85c7ed5ce856b2f567549c17e8218ecb5b313e95c9f75c17dafb4aeca84
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelChatService.cpp
**In one line:** Runs chat conversations as flow runs, and keeps their events, approvals and history.

## How it works
- `Send()` starts a flow run for a conversation, or sends a note to a run that is already going. A run that is waiting or paused refuses the message with `SendOutcome::Busy`.
- `Prepare()` builds the `ActiveRun` and its services. `FillServices()` shares tools, commands and the repository with each run.
- `Describe()` turns a run's state into a `ChatEvent`. A `Waiting` event shows the plan or diff. A `Finished` event takes the answer and saves it to the conversation.
- `Push()` queues events under `eventsMutex`. `TakeEvents()` hands them to the UI.
- `Decide()`, `Continue()`, `Cancel()`, `PauseAfterStep()` and `Reopen()` control a run. `Retire()` removes a finished run.
- `StartEditorRun()` runs a flow from the editor. It can be a dry run, with breakpoints and a log of tool calls.

## Who uses it
- `ui/imgui/RedSquirrel/Core/RedSquirrelCoreSession.cpp` -> creates the service, then calls `SetProviders()` and `SetModelParts()`.
- `RSCore/Cli/RedSquirrelCliChat.cpp` -> creates its own service.
- `RSCore/Chat/RedSquirrelChatOnce.cpp` -> `RunChatOnce()` uses it for one question.

## Watch out for
- Destroying a run joins its thread. Do that outside `mutex`. `Retire()` and the destructor already do this.
- A run that waits for approval stays saved, so `Reopen()` can resume it later.
- A new run replaces the current run for a conversation, but the old one stays until its last event is taken.
- `History()` and `Describe()` write to the conversation store, so keep their order when you change them.
