# RedSquirrel in APACE

RedSquirrel joins APACE as a **static plugin** (the APACEPlugins pattern): a static library the
executable links, which registers itself through `StaticPluginRegistry`.

## Gates

| Gate | Where |
|---|---|
| Developer variant only | Only the developer variant's `APACE.vcxproj` links `RedSquirrelPlugin.lib`. Customer variants never contain the code. |
| Licence feature | `RedSquirrelPlugin::IsAllowed()`: `LicenseManager::IsValid()` and `HasFeature("ai_assistant")`. Checked when modules are listed and again every frame. |
| Human approval | Every edit is a proposal; nothing is written before a person approves it. Applied steps land on an `llmgen/` branch, one commit each. |

## Setting it up

1. Generate a plugin project named `RedSquirrel` with `Template\create_plugin.py` in APACEPlugins.
2. Replace its `src` with the files in `RedSquirrelPlugin/src`.
3. Add RedSquirrel's UI sources to the plugin project, so they compile with APACE's flags and
   **APACE's ImGui** (the same 1.93.0 WIP docking build): everything listed under `RedSquirrelUI`,
   `RedSquirrelChat`, `RedSquirrelTheme` and `RedSquirrelGearLog` in `ui/imgui/CMakeLists.txt`.
   Do not add ImGui's own `.cpp` files or the Win32/DX11 backends; APACE already has them.
4. Include paths: RedSquirrel's `ui/imgui` folders as in `RedSquirrelUI`, nlohmann/json, pybind11 and
   the Python headers. Link the Python library. Define `REDSQUIRREL_PYTHON_SRC` to RedSquirrel's `src`,
   or set the `REDSQUIRREL_SRC` environment variable on the machine.
5. Fonts: generate the two embedded font headers once (CMake target `RedSquirrelEmbeddedAssets`) and
   add their folder to the include path.
6. In the developer variant's `APACE.vcxproj` only:
   `<AdditionalOptions>/WHOLEARCHIVE:RedSquirrelPlugin.lib %(AdditionalOptions)</AdditionalOptions>`

## Still open

`RedSquirrelModule` assumes a constructor taking the module name and two `ModuleBase` hooks, a
per-frame GUI hook and a menu hook. Their names are marked `VERIFY`; with `override` in place the
compiler will point at any mismatch. Fill them in from APACE's `ModuleBase.h`.
