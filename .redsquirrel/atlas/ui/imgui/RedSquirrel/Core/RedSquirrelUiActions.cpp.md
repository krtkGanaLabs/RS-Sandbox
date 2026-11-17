---
source: ui/imgui/RedSquirrel/Core/RedSquirrelUiActions.cpp
sha256: 697baeacf612368ca18fa2c9a39ac05e5c6aab1faf1a5b3ecdb2402b68eb83cc
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelUiActions.cpp
**In one line:** Lets commands and agents run named actions of the app window by id, with checks on who may run what.

## How it works
- `UiActionHub::Register()` stores actions by id. It drops any action with an argument whose name contains `key`, `token`, `secret` or `password`.
- Actions have a class (`UiActionClass::Read`, `Navigate`, `Change` or `Approve`). `Refusal()` checks the class against the caller: `Approve` needs a person, and `Change` needs a person or an approval.
- `RunNow()` finds the action, checks the refusal rules and the `enabled` test, and checks the arguments. Then it calls the action's `run`.
- `Call()` and `CallState()` put the work in a queue. `Submit()` waits for the window to run it through `Pump()`, with a timeout.
- `AddUiActionCommands()` adds the `ui_actions`, `ui_do`, `ui_do_approved`, `ui_state` and `ui_wait_for` commands.

## Who uses it
- `ui/imgui/RedSquirrel/Core/RedSquirrelCoreSession.cpp` -> calls `AddUiActionCommands()` and owns the hub.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp` -> calls `Attach()` and `Pump()` each frame.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp` -> registers the window's actions.
- `ui/imgui/RedSquirrel/Tests/RedSquirrelUiActionsTests.cpp` -> runs `Pump()` on a thread and checks `Refusal()`.

## Watch out for
- `Pump()` must run on the UI thread. If it stops, every `Call()` times out.
- A job that timed out is marked `abandoned` and skipped, but a job already running still finishes.
- Actions with secret-like argument names are dropped without an error. A new action with such a name will not appear.
- The queue holds at most `kQueueLimit` (32) requests.
