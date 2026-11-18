# RedSquirrel in APACE: link findings

> Status: parked for Phase 2. The APACE hook is not part of the Phase 1 build, and it needs APACE's own build.

Read by hand from APACE and APACECore (no analysis runs): `GUI.cpp`, `PluginManager.h`, `StaticPluginRegistry.h`, `APACE.vcxproj`, `APACE.common.props`, `AxisCommandTextAdapter.cpp`, `MultiAxis.cpp`, `AxisBase.h`, `ResourceManager.cpp`, `LicenseManager.h`, the licence generator docs and APACECore's build documentation. `integration/apace/README.md` and `APACE_RedSquirrel.vcxproj` match this.

## How RedSquirrel joins
- APACE is built once per product variant. A variant project has the shape of `APACE\APACE\APACE.vcxproj`: it imports `APACE.common.props` and adds plugin libraries, and it may live in another repository. Plugins are meant to live in their own repositories.
- So RedSquirrel's repository carries its own variant, `integration/apace/APACE_RedSquirrel/APACE_RedSquirrel.vcxproj`. APACE gets no project changes.
- The plugin glue matches APACE's interface: `IPlugin` requires only `GetName() const` and `GetResources() const`; `StaticPluginRegistry::Add(factory)` registers it. `GUI.cpp` reaches the manager through `ServiceLocator::GetPluginManager()`.
- The glue compiles with APACE's `pch.h` (forced in); RedSquirrel's UI sources compile without it, with `/utf-8`, `NOMINMAX` and `WIN32_LEAN_AND_MEAN`.

## Dependencies
| Library | Inside APACE |
|---|---|
| ImGui 1.93.0 WIP (19294), GLFW + OpenGL | APACE's (`imconfig.h` adds `IM_VEC2/4_CLASS_EXTRA`) |
| nlohmann/json 3.12.0 | APACE's, the same version |
| SQLite 3.46.1 | APACE's (`SQLITE_FROM_HOST`), needs `SQLITE_ENABLE_FTS5` |
| tinyxml2 9.0 | APACE's (`TINYXML2_FROM_HOST`); RedSquirrel's own is 10.0 |
| Font Awesome 7 | APACE's, the same icons |
| tree-sitter | RedSquirrel's own |
| WinHTTP, DPAPI, Credential Manager | Windows |

Build settings: C++20, v143, `/MDd` / `/MD`, Unicode, `/W3` with warnings as errors, precompiled headers on.

## APACE changes needed
1. `SQLITE_ENABLE_FTS5` in `ExternalLibraries.vcxproj` (RedSquirrel's search index).
2. Two optional `IPlugin` hooks (`DrawGui`, `DrawMenu`) and two calls in `GUI.cpp`: `DrawAllPluginGui()` at the end of the window list in `GUI::DrawGui` (after login, after the dock space); `DrawAllPluginMenus()` in `GUI::Dock` inside `BeginMainMenuBar`, before the right-hand status table. A context hook was ruled out: it would run on the login screen and before the dock space.
3. `ai_assistant` added to the licence generator's feature list (licences are RSA-signed and bound to one PC).

## APACE conventions for RedSquirrel's rules
- `CREATE_THREAD(threadVar, func, ...)` starts a thread: the second argument is the thread function.
- `LOG_*` macros are logging: group as debug output, not as calls.
- `COMBINE_CALLERS(first, second[, third])` joins caller names.
- `CallbackFunctionDone = std::function<void(std::string errorText)>`: callbacks are where call edges go indirect.
- `NodeTypeRegistry` maps node types to creator functions; `ServiceLocator::Get…()`, `ContextScope` and `InjectionScope` are service lookups.
- `pch.h` is included by nearly every file: noise in file-dependency diagrams.
- `APACE.common.props` lists only a few sources through `$(ApaceSourceDir)`; the application's files are listed by name in the `.vcxproj` files. The Solution view expands `$(…)` properties it can resolve.

## Motion backstop
- Every public `AxisBase` command goes through the private `StartCommand`, which calls `TryStartCommand`.
- Both remote paths reach it with a remote caller: `axes.cmd` via `StartAxisCommandFromText`, and `multiaxis.move` via MultiAxis's own thread and `AxisStartAbsAsSubTask`.
- Real axis types: four NuMotion classes and `AxisPMD301` (serial). Gating only NuMotion would miss PMD301.
- The check at the top of `StartCommand` applies only when the axis is not simulated, the caller contains "RemoteControl", the remote session is not armed, and the command is not Stop or Abort.
- Remote GUI clicks arrive with manual callers, so the `pump()` gate stays needed.

## Verb table updates (from the text adapter)
- **Always allowed**: `Stop`, `Abort`.
- **Motion (simulation or armed)**: `StartAbs`, `StartRel`, `StartRef`, `PwrOn`, `PwrOff`, `Commutate`, `StartGear`, `StartContactSearch`, `StartSensorSearch`, `StartDigitalInputSearch`, `StartSoftTouch`, `StartContourMove`, `StartTriggerLine`.
- **Always ask at the machine**: `BrakeRel`, `ResetController`.
- **Simulation: allow; otherwise ask**: `BrakeEng`, `ClearError`.
