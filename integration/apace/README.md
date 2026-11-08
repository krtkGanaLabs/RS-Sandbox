# RedSquirrel in APACE

RedSquirrel joins APACE the way APACE's build system intends plugins to: from its own repository, as
a **product variant** of APACE. `APACE_RedSquirrel/APACE_RedSquirrel.vcxproj` has the same shape as
`APACE\APACE\APACE.vcxproj`: it imports `APACE.common.props` (everything APACE builds) and adds
RedSquirrel on top. RedSquirrel registers itself through `StaticPluginRegistry` like any static plugin.

## Gates

| Gate | Where |
|---|---|
| Developer variant only | Only `APACE_RedSquirrel.vcxproj` contains RedSquirrel. Customer variants never name it, so they never contain the code. |
| Licence feature | `RedSquirrelPlugin::IsAllowed()`: `LicenseManager::IsValid()` and `HasFeature("ai_assistant")`, checked every frame. Licences are RSA-signed and bound to one PC; `ai_assistant` has to be added to the licence generator's feature list and issued. |
| Human approval | Every edit is a proposal; nothing is written before a person approves it. Applied steps land on an `llmgen/` branch, one commit each. |

## Folders

```
<repos>\
  APACE\                         APACE (with the changes below)
  RedSquirrel\                   this repository, cloned next to APACE
    integration\apace\
      APACE_RedSquirrel\          the variant project
      RedSquirrelPlugin\src\      the plugin glue (IPlugin, StaticPluginRegistry)
    build-apace\                 RSCore, built against APACE's SQLite and tinyxml2
```

If RedSquirrel is not next to APACE, set the environment variable `APACE_DIR` to the APACE folder.

## Dependencies

| Library | Inside APACE |
|---|---|
| ImGui 1.93.0 WIP docking, GLFW + OpenGL | APACE's |
| nlohmann/json 3.12.0 | APACE's (the same version) |
| SQLite 3.46.1 | APACE's, with `SQLITE_ENABLE_FTS5` added (see below) |
| tinyxml2 9.0 | APACE's |
| Font Awesome 7 | APACE's (the same icons) |
| tree-sitter | RedSquirrel's own, inside `RedSquirrelTreeSitter.lib` |
| WinHTTP, DPAPI, Credential Manager | Windows (`winhttp.lib`, `crypt32.lib`, `advapi32.lib`) |

## Building

1. Make the APACE changes below (FTS5, the two plugin hooks).
2. Build RSCore once per configuration, against APACE's SQLite and tinyxml2 (in a Developer PowerShell,
   from the RedSquirrel folder):
   ```powershell
   $apace = "..\APACE"
   cmake -S RSCore -B build-apace -G "Visual Studio 17 2022" -A x64 `
     -DSQLITE_DIR="$apace\ExternalLibraries\src\SQLite" -DSQLITE_FROM_HOST=ON `
     -DTINYXML2_FROM_HOST="$apace\ExternalLibraries\src\TinyXML2"
   cmake --build build-apace --config Debug --target RSCore
   cmake --build build-apace --config Release --target RSCore
   ```
   This leaves `RSCore.lib` and `RedSquirrelTreeSitter.lib` in `build-apace\Debug` and `build-apace\Release`.
   Only the `RSCore` target: the tests and the `rs` tool link SQLite themselves and are not needed here.
3. Open `integration\apace\APACE_RedSquirrel\APACE_RedSquirrel.vcxproj` in Visual Studio (or add it to a
   solution next to APACE's projects) and build Debug or Release x64. Run it like APACE.

What the variant does with RedSquirrel's files:
- compiles the plugin glue and RedSquirrel's UI sources straight into the executable, so the
  self-registration is always linked (no `/WHOLEARCHIVE` needed for them);
- compiles the two plugin glue files with APACE's precompiled header (forced in), like APACE's own files;
- turns APACE's precompiled header off for RedSquirrel's UI sources (they do not include `pch.h`) and
  adds `/utf-8` and `NOMINMAX`/`WIN32_LEAN_AND_MEAN` for them (APACE's `pch.h` defines both too);
- leaves RedSquirrel's font loader out: inside APACE it draws with APACE's fonts;
- links `RSCore.lib`, `RedSquirrelTreeSitter.lib`, `winhttp.lib` and `crypt32.lib`.

APACE builds with warnings as errors at `/W3`; RedSquirrel's sources build clean at `/W4`. If a
RedSquirrel source reports C4005 (macro redefinition) for `NOMINMAX` or `WIN32_LEAN_AND_MEAN`, an APACE
header it includes defines them too: remove them from that file's `PreprocessorDefinitions`.

## What APACE needs to change

### SQLite with FTS5

RedSquirrel's search index uses FTS5. APACE's SQLite (3.46.1 in `ExternalLibraries`) is compiled
without it, so `ExternalLibraries.vcxproj` needs one preprocessor definition for `sqlite3.c`:
`SQLITE_ENABLE_FTS5`. Nothing else in APACE changes; existing databases keep working.

### Two optional plugin hooks

RedSquirrel is a developer tool, not a Resource, Module or Node: `ModuleBase` is built for machine
modules (action bits, cyclic thread, simulation, collision values) and TopLayer is the operator
canvas. `IPlugin` has no way for a plugin to draw its own windows, so APACE needs two optional,
plugin-agnostic hooks. Every existing plugin keeps working unchanged.

`PluginManager.h`, in `IPlugin`:

```cpp
	/**
	* Optional windows the plugin draws inside APACE's ImGui frame. UI thread, once per frame.
	*/
	virtual void DrawGui() {}

	/**
	* Optional items the plugin adds to APACE's main menu bar. UI thread, inside BeginMainMenuBar.
	*/
	virtual void DrawMenu() {}
```

`PluginManager.h/.cpp`, in `PluginManager`:

```cpp
void PluginManager::DrawAllPluginGui()
{
	for (const auto& plugin : loadedPlugins)
		plugin->DrawGui();
}

void PluginManager::DrawAllPluginMenus()
{
	for (const auto& plugin : loadedPlugins)
		plugin->DrawMenu();
}
```

`IPlugin::DrawGui` and `DrawMenu` must not be `const` (the plugin keeps its UI state).
`GUI.cpp` reaches the manager through `ServiceLocator::GetPluginManager()`, like ModuleManager and
ResourceManager already do.

Where APACE calls them, in `APACEApp/src/GUI/GUI.cpp`:
- `DrawAllPluginGui()`: at the end of the window list in `GUI::DrawGui`, after the ImPlot demo line.
  By then a user is logged in (`DrawGui` returns early before that) and `GUI::Dock` has submitted the
  root dock space, so plugin windows dock like APACE's own.
- `DrawAllPluginMenus()`: in `GUI::Dock`, inside `BeginMainMenuBar`, after APACE's own menus and before
  the status table on the right (simulation speed, FPS, remote control indicator).

Why not an ImGui context hook (as the remote control uses): a `NewFramePost` hook runs before the
login check and before the dock space is submitted, so a plugin would show on the login screen and
its windows could not dock. The two hooks are about ten lines in APACE and keep both checks.

To agree with the APACE team before use.
