---
source: ui/imgui/RedSquirrel/Core/RedSquirrelCoreSession.cpp
sha256: 90d68ea4fee9582fe160dd4d0c3da32e6fa6c4710765fccea79f5a8d9df9ab05
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelCoreSession.cpp
**In one line:** Owns everything open for one repository (search, graph, commands, chat, model providers, Azure DevOps sync) and switches it to another repository without freezing the UI.

## How it works
- `BeginOpen()` posts the work to a `LatestWinsWorker`. The worker builds a whole new session in `OpenState()`, which opens the repository, starts indexing and registers the command sets.
- `TakeOpened()` runs on the UI thread. It moves the new parts in with `AdoptState()`, then hands the old session to a background thread to close.
- `Open()` is the blocking form: it calls `BeginOpen()`, waits, then calls `TakeOpened()`.
- Model setup: `ApplyModelMode()` rebuilds the providers. `SetQuickModel()` and `ApplyModelParts()` set the small, standard and strong model roles. The quick model is only built when `RedSquirrelCapabilities::Mode()` is connected.
- `AskOffline()` answers without a model, using meaning search.
- `OpenAdo()`, `ApplyAdoMode()` and `RefreshAdoOnce()` manage the Azure DevOps sync.
- `CloseState()` shuts parts down in a set order: ADO sync, chat, then the rest.

## Who uses it
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelNavigator.cpp` -> opens and switches repositories.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelChat.cpp` -> chat calls.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelSettings.cpp` -> model and sync settings.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelAdoViews.cpp` -> Azure DevOps sign-in and sync.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelTestEditor.cpp` -> session access for tests.
- `ui/imgui/RedSquirrel/Tests/RedSquirrelCoreSessionTests.cpp` and `RedSquirrelAsyncOpenTests.cpp` -> open and switch behavior.

## Watch out for
- The command callbacks hold a pointer to the session that shows them (`self`). `AdoptState()` must update it, or settings go to the old session.
- The destructor waits for the open thread first, since it reads shared parts.
- A failed open clears `requestedRoot`, so the same folder can be tried again.
- New command sets go in `OpenState()`. Agent-visible ones also go in `agentTools`.
