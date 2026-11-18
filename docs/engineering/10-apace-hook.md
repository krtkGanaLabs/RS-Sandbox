# Hooking RedSquirrel into APACE

Status: the host stub and the hosted-assistant class exist. Running inside APACE is part of Phase 2 and needs APACE's own build; it is not in the Phase 1 zip.

RedSquirrel runs inside another ImGui program the same way it runs on its own. The host keeps its window, its frame, its menu bar and its dock space. RedSquirrel adds its windows and one menu.

## What the host links

- `RedSquirrelUI`, which brings in `RedSquirrelChat`, `RedSquirrelTheme`, `RedSquirrelGearLog` and RSCore.
- The embedded fonts are optional. RedSquirrel draws with the host's font when it is given none.
- `RedSquirrelHostStub` (`ui/imgui/standalone_host.cpp`) is a 50-line host that works like APACE. Start from it.

## The three calls

```cpp
#include "GUI_RedSquirrelHostedAssistant.h"

redsquirrel::GUI_RedSquirrelHostedAssistant assistant;   // once, after ImGui::CreateContext()
assistant.SetCodeFont(monoFont);                          // optional

// every frame, inside the host's frame:
if (ImGui::BeginMenu("RedSquirrel")) { assistant.DrawMenuContents(); ImGui::EndMenu(); }
assistant.DrawWindows();
```

- Destroy `assistant` before the ImGui context. Its members shut down in order: the windows first, RSCore last.
- Call it from the UI thread only. RSCore runs its work on its own threads and posts the results back. Nothing the host draws ever waits on it.

## What changes inside a host

| | Standalone (`RedSquirrelApp`) | Hosted (APACE) |
|---|---|---|
| Menu and header | Its own header bar (repo, branch, View, Settings) | Items in the host's "RedSquirrel" menu |
| Colours of the window | Sets the whole app's style | Leaves the host's style alone; only RedSquirrel's windows use its look |
| Dark or light | Settings > Appearance | Follows the host: it reads the host's window colour |
| Layout | Its own dock space with a default layout | Side bar, chat and reader open side by side the first time; after that the host's `.ini` places them, and they dock anywhere in the host |
| Back / forward | ‹ › in the side bar, Alt+Left/Right, mouse side buttons | The same |

## Settings and data

- Settings live in RedSquirrel's own `config.toml` and `ui.toml`, outside APACE's settings.
- The index lives in its own SQLite file. Paths are under Settings > Storage.
- RedSquirrel does not analyse APACE's own source unless someone opens that folder as a repository.

## Later: guardrails inside APACE

The MCP server (`rs mcp`) and its checks (the read-only tool list, motion gating, approvals that only a person can give, and rejecting CR/LF/NUL in arguments) live in RSCore. For APACE to use them for its own AI features, they would move into a small library that the host calls directly. That work is listed in `../design/RedSquirrel_SourceOfTruth.md`.
