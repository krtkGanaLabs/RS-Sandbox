# RedSquirrel in APACE

RedSquirrel joins APACE as a **static plugin** (the APACEPlugins pattern): a static library the
executable links, which registers itself through `StaticPluginRegistry`.

## Gates

| Gate | Where |
|---|---|
| Developer variant only | Only the developer variant's `APACE.vcxproj` links `RedSquirrelPlugin.lib`. Customer variants never contain the code. |
| Licence feature | `RedSquirrelPlugin::IsAllowed()`: `LicenseManager::IsValid()` and `HasFeature("ai_assistant")`, checked every frame. The `ai_assistant` feature has to be issued in the licence; APACE already gates `no_password` the same way. |
| Human approval | Every edit is a proposal; nothing is written before a person approves it. Applied steps land on an `llmgen/` branch, one commit each. |

## Setting it up

1. Generate a plugin project named `RedSquirrel` with `Template\create_plugin.py` in APACEPlugins.
2. Replace its `src` with the files in `RedSquirrelPlugin/src`.
3. Add RedSquirrel's UI sources to the plugin project, so they compile with APACE's flags and
   **APACE's ImGui** (the same 1.93.0 WIP docking build): everything listed under `RedSquirrelUI`,
   `RedSquirrelChat`, `RedSquirrelTheme` and `RedSquirrelGearLog` in `ui/imgui/CMakeLists.txt`.
   Do not add ImGui's own `.cpp` files or the GLFW/OpenGL backends; APACE already has them. APACE's
   `imconfig.h` defines `IM_VEC2_CLASS_EXTRA` and `IM_VEC4_CLASS_EXTRA`, so these sources must see
   APACE's `imconfig.h`, never RedSquirrel's copy of ImGui.
4. Include paths: RedSquirrel's `ui/imgui` folders as in `RedSquirrelUI` and `RedSquirrelChat`, `RSCore`
   and its folders, nlohmann/json. Link `RSCore.lib`, built from `RSCore/` with
   `-DSQLITE_DIR=<APACE>/ExternalLibraries/src/SQLite -DSQLITE_FROM_HOST=ON`: RSCore then uses only the
   header and links against the SQLite that `ExternalLibraries` already compiles, so the executable
   does not get two copies. Build RSCore as Debug for APACE Debug and Release for Release (APACE uses
   C++20, v143, `/MDd` and `/MD`).
5. Fonts: generate the two embedded font headers once (CMake target `RedSquirrelEmbeddedAssets`) and
   add their folder to the include path. APACE merges Font Awesome 7 like RedSquirrel, so the icons match.
6. In the developer variant's `APACE.vcxproj` only:
   `<AdditionalOptions>/WHOLEARCHIVE:RedSquirrelPlugin.lib %(AdditionalOptions)</AdditionalOptions>`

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
