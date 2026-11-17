---
source: ui/imgui/RedSquirrel/Core/RedSquirrelCapabilities.cpp
sha256: a279b44c290c9bffa2c4f11c75c252274718e1aae65dffac9a257661c5cfab2d
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelCapabilities.cpp
**In one line:** Decides in one place which parts of the UI are offered for the current model mode (offline or connected).

## How it works
- The mode is a file-local `std::atomic<ModelMode>`, so any thread can read it with `Mode()`. Only the UI thread sets it.
- `Load()` always starts offline, whatever was saved.
- `SetMode()` stores the new mode and, when `RSCore` is running, saves it under the `model_mode` setting.
- `Chat()` and `Handoff()` depend on the mode. `Chat()` is true only when connected. `Handoff()` is true only when offline.
- `ChatPanel()`, `Flows()`, `ModelFlows()` and `ModelSettings()` always return `true`.
- `Setting()` and `SetSetting()` read and write other app settings. They do nothing unless `RSCore` is running.

## Who uses it
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelAtlas.cpp` -> `Chat()`, `ChatPanel()`, `Handoff()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp` -> `Load()`, `Mode()`, `Flows()`, `ChatPanel()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp` -> `SetMode()`, `ModelSettings()`, `Setting()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelFlowEditor.cpp` -> `Mode()`, `ModelFlows()`.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelAtlasSections.cpp` -> `Setting()` and `SetSetting()` for the wiki folder and guidelines.

## Watch out for
- `Setting()` returns an empty string when `RSCore` is not running, so callers must handle empty values.
- `SetMode()` changes the atomic at once, but it saves the setting only when `RSCore` is running.
- The `Load()` comment says the app always starts offline. Changing that default changes what every panel shows on start.
