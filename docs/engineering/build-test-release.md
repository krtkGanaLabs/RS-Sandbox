# Build, test, release

## Build
- CMake 3.20+. Top-level `CMakeLists.txt` adds `ui/imgui`, which adds `RSCore`. Presets in `CMakePresets.json`: `x64-debug`, `x64-release`, `x64-release-apace`, `linux-release`, `vs-standalone`, `vs-apace` (613ba27, 1a0086d).
- Windows: Visual Studio 2022 with its CMake and Ninja. `tools/solutions.cmd` writes two Visual Studio solutions: `out\vs-standalone\RedSquirrel.sln` (own third-party libraries) and `out\vs-apace\RedSquirrel.sln` (ImGui, GLFW and SQLite from APACE next to the repository). Run it again after a pull that adds or removes files.
- Options: `REDSQUIRREL_USE_APACE_LIBRARIES`, `REDSQUIRREL_WITH_DREY`, `REDSQUIRREL_WITH_TESTBENCH`, `REDSQUIRREL_BUILD_TESTS`, `REDSQUIRREL_DEMO_DATA` (ON; the beta package sets OFF), `REDSQUIRREL_WITH_MCP_SERVER` (OFF; turns on `rs mcp`, `rs mcp-agent` and `rs host`; a programmer sets it by hand, see the IMPORTANT comment at the option), `REDSQUIRREL_WITH_ADO_READER` (ON; OFF builds without the Edge WebView2 reader). Planned for Phase 2: `REDSQUIRREL_WITH_REMOTE_PROVIDERS` (OFF) and a local-model flag.
- Embedded assets: fonts, badge PNGs and other files are compiled in with `redsquirrel_embed` (`ui/imgui/CMakeLists.txt`). Badge PNGs come from the SVG with `python3 -I tools/badge_png.py`.
- Flow presets are copied next to the app after it builds (9a67ee8, 34a7ebd).

## Tests
- `RSCoreTests` (GoogleTest, `RSCore/Tests/`): 1326 pass (0.9.19). `RedSquirrelTests` (UI logic): 120 pass. `RedSquirrelGearRecorderTests`: 5 pass. Fixtures in `RSCore/Tests/Fixtures`.
- Click scripts, `tests/ui/*.rsui`: the app plays them with `RedSquirrelApp.exe --script tests\ui\smoke.rsui --shots out\ui-shots` (8f14075). Steps are `click`, `expect item`, `do <action id>`, `expect state`, `screenshot`; they wait up to `timeout` seconds. There are 71 scripts, all listed in `tests/ui/suite.json` with tier, maker and time limit (see [windows suite](../testing/windows-suite.md) for tiers, freeze watch and golden pictures).
- Fixtures for scripts are shell files: `tests/ui/fixtures/replay_repo.sh`, `tests/ui/guidelines_repo.sh`.
- Screenshot harness ("uishot"): a Linux build of the app with the click runner, used for the final screenshot sweep. It lives outside the repository on the workstation; its location is not recorded here.
- Open test items are listed in [status](../STATUS.md).

## MSVC loop and laptop workflow
1. Features are built and tested on the Windows workstation. A queue of watchers builds, runs the unit tests in shards and plays the click scripts. Parallel work is merged once and the full tier runs on the merged tree.
2. Earlier, MSVC fixes came back from a separate chat as `fix(msvc)` commits. Zips for that loop went to `_beta_zips/msvc` on the workstation (outside the repository).
3. The laptop gets a zip. It has no build and no PowerShell (PowerShell runs under AllSigned there): unzip, then run `RedSquirrelApp.exe`. The zip holds no `.ps1`, `.cmd` or `.bat` file.

## Beta packaging
`tools\package_beta.cmd` (7c89e14): reads the version from `RSCore/Common/RedSquirrelVersion.h`, builds `x64-release` into its own folder with `REDSQUIRREL_DEMO_DATA=OFF` (d51933a), builds `RedSquirrelApp` and `RedSquirrelCli`, stages the programs, runtime DLLs and `docs/beta`, runs a privacy scan (refuses on private words, secrets or files that must stay home), and zips to `out\beta\RedSquirrel_<version>-beta.zip`. Quick start for testers: [beta/QuickStart.md](../beta/QuickStart.md).

## Releases and tags
The version lives in `RedSquirrelVersion.h` and shows in the window title, Settings and `rs --version` (bc80069). A release is a `chore(release): <version>` commit plus a tag `v<version>`. Tags v0.9.0 to v0.9.19 exist on the workstation (v0.9.18 and v0.9.19 are local only); the mapping to commits is in [changes/releases.md](../changes/releases.md).
