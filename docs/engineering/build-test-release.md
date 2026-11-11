# Build, test, release

## Build
- CMake 3.20+. Top-level `CMakeLists.txt` adds `ui/imgui`, which adds `RSCore`. Presets in `CMakePresets.json`: `x64-debug`, `x64-release`, `x64-release-apace`, `linux-release`, `vs-standalone`, `vs-apace` (613ba27, 1a0086d).
- Windows: Visual Studio 2022 with its CMake and Ninja. `tools/solutions.cmd` writes two Visual Studio solutions: `out\vs-standalone\RedSquirrel.sln` (own third-party libraries) and `out\vs-apace\RedSquirrel.sln` (ImGui, GLFW and SQLite from APACE next to the repository). Run it again after a pull that adds or removes files.
- Options: `REDSQUIRREL_USE_APACE_LIBRARIES`, `REDSQUIRREL_WITH_DREY`, `REDSQUIRREL_WITH_TESTBENCH`, `REDSQUIRREL_BUILD_TESTS`, `REDSQUIRREL_DEMO_DATA`.
- Embedded assets: fonts, badge PNGs and other files are compiled in with `redsquirrel_embed` (`ui/imgui/CMakeLists.txt`). Badge PNGs come from the SVG with `python3 -I tools/badge_png.py`.
- Flow presets are copied next to the app after it builds (9a67ee8, 34a7ebd).

## Tests
- `RSCoreTests` (GoogleTest, `RSCore/Tests/`): 458 pass, 1 skip (no PowerShell on Linux). Fixtures in `RSCore/Tests/Fixtures`.
- Click scripts, `tests/ui/*.rsui`: the app plays them with `RedSquirrelApp.exe --script tests\ui\smoke.rsui --shots out\ui-shots` (8f14075). Steps are `click`, `expect item`, `do <action id>`, `expect state`, `screenshot`; they wait up to `timeout` seconds. Scripts: smoke, tour, layout, home, pr, git, replay, sessions, tests, settings, integration, prchecks, prcontext, glue, glue2, actions, data, flowlib, flowdesigner, folder, guidelines, places, probe, sync.
- Fixtures for scripts are shell files: `tests/ui/fixtures/replay_repo.sh`, `tests/ui/guidelines_repo.sh`.
- Screenshot harness ("uishot"): a Linux build of the app with the click runner, used for the final screenshot sweep. It lives outside the repository on the workstation; its location is not recorded here.
- Known script failures that predate recent work: `places` line 13 and `integration` "1 fail" (see [status](../STATUS.md)).

## MSVC loop and laptop workflow
1. Features are built on the workstation under Linux.
2. A separate chat builds with MSVC and sends back `fix(msvc)` commits. Zips for that loop go to `_beta_zips/msvc` on the workstation (outside the repository).
3. Laptop fixes are delivered as patch files plus one PowerShell line that applies them; the laptops run PowerShell under AllSigned, so scripts are plain `.cmd` (comment in `tools/package_beta.cmd`).

## Beta packaging
`tools\package_beta.cmd` (7c89e14): reads the version from `RSCore/Common/RedSquirrelVersion.h`, builds `x64-release` into its own folder with `REDSQUIRREL_DEMO_DATA=OFF` (d51933a), builds `RedSquirrelApp` and `RedSquirrelCli`, stages the programs, runtime DLLs and `docs/beta`, runs a privacy scan (refuses on private words, secrets or files that must stay home), and zips to `out\beta\RedSquirrel_<version>-beta.zip`. Quick start for testers: [beta/QuickStart.md](../beta/QuickStart.md).

## Releases and tags
The version lives in `RedSquirrelVersion.h` and shows in the window title, Settings and `rs --version` (bc80069). A release is a `chore(release): <version>` commit plus a tag `v<version>`. Tags v0.9.0 to v0.9.11-b exist on the workstation; the mapping to commits is in [changes/releases.md](../changes/releases.md).
