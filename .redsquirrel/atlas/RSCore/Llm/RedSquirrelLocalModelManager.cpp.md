---
source: RSCore/Llm/RedSquirrelLocalModelManager.cpp
sha256: 4a8f2b9dc73e402e57c74debbeece5d0f5170d8dc602e1edfe5ed9fdf9540316
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelLocalModelManager.cpp
**In one line:** Starts, watches and restarts the local model server, and blocks any model request that does not go to this PC.

## How it works
- `LocalModelManager::Start()` and `Stop()` change a status (`Starting`, `Ready`, `Failed`, `Stopped`) and a generation number under `mutex`. Then they queue a job on `TaskHub`.
- `StartJob()` stops the old backend, starts the new one, and polls `/health` until the model answers or `loadSeconds` runs out.
- `WatchLoop()` runs on its own thread. It checks that the process is alive and polls `/health` every `healthSeconds`. Repeated misses set `Failed`.
- `HandleCrash()` restarts the model once per `restartWindowSeconds`. A second crash in that window sets `Failed`.
- `LoopbackOnlyTransport` wraps the HTTP client. It refuses any URL that is not `127.0.0.1` or `localhost`, as checked by `IsLoopbackUrl()`.
- `ProcessBackend` runs `llama-server` through `LocalModelServer`. Its `guard` thread stops the server if the cancel flag is set during load.

## Who uses it
- `RSCore/Agent/RedSquirrelAgentLoopNode.cpp` -> reads `services->localModel` to send model calls.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp` -> `Shared()`, `StateJson()`, `UseBackend()`, `State()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelSettings.cpp` -> start and stop of the local model.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelChat.cpp` -> model status for the chat panel.
- `RSCore/Storage/RedSquirrelAppSettings.cpp` -> the local model settings.

## Watch out for
- The destructor waits for every job in flight (`jobsInFlight`). A job that never runs would block it.
- Only one model runs at a time. `StartJob()` stops the old backend first.
- A `Start` while already `Starting` is ignored.
- Keep `IsLoopbackUrl()` strict. The tests check that remote, userinfo and IPv6 addresses are refused.
