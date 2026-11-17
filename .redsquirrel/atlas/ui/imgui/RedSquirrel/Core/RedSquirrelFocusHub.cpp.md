---
source: ui/imgui/RedSquirrel/Core/RedSquirrelFocusHub.cpp
sha256: 28f0a96ddf72360396b88b190cc4ac35a3b4260899e9f7ba5ad869cde3952294
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelFocusHub.cpp
**In one line:** Holds which repository, branch or pull request the UI is focused on, and keeps that state fresh without running git on the UI thread.

## How it works
- `FocusWorker` is one background thread with a queue. Every request (`OpenRepository`, `SelectBranch`, `SelectPullRequest`, `Clear`, `Open`, `Tick`) is pushed onto it and runs in order.
- The worker owns the `state` member (a `FocusState`). The UI thread never touches it.
- After each change, the worker copies `state->Current()` into `published` under `mutex`. `Snapshot()` returns that copy to any thread.
- `Tick(now)` asks for a refresh about every 4 seconds (`kRefreshSeconds`), but only when the worker is idle (`Busy()` is false).
- `Open("pr:<id>")` loads the pull request from the ADO store. `Open("branch:<name>")` and `Open("repo")` call the other functions.
- A successful branch or pull request selection emits a `branch.focused` event on `GuideEventBus`.

## Who uses it
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelGitPlace.cpp` -> `Snapshot()`, `SelectBranch()`, `OpenRepository()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp` -> `Snapshot()`, `Clear()`, `Tick()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp` -> `Snapshot()`, `SelectBranch()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelNavigator.cpp` -> `OpenRepository()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelReviewPanel.cpp` -> `Open()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelPrPages.cpp` -> `Snapshot()`.

## Watch out for
- `Instance()` creates the worker after the hub, so the worker is destroyed (and joined) first. Keep that order.
- `published` is the only data the UI may read. `state` must stay on the worker thread.
- `Tick()` skips the refresh while the worker is busy, so a slow git call delays the next refresh.
- `Open("chat:<id>")` does nothing yet.
