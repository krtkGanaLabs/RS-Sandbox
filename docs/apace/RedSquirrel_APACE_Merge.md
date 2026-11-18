> History: kept for reference, superseded by [status](../STATUS.md), [phases](../phase1/README.md) and the [APACE hook](../engineering/10-apace-hook.md) page. The version table stops at 0.9.10 and the open issues are from that time. RedSquirrel is for internal development only; running inside APACE is part of Phase 2 and is not in the Phase 1 build.

# RedSquirrel ↔ APACE: master file for the merge

Read this first in any chat that works between the workstation, the work laptop and APACE. Update it whenever we connect
to APACE: add a row to the version table, move fixed issues to "Fixed", and add new ones. Once one version builds and runs
on the work laptop and inside APACE without changes, this file can retire.

Details live in two more files: `claude/RedSquirrel_APACE_Link.md` (how RedSquirrel joins APACE) and
`claude/RedSquirrel_RSGuard_Plan.md` (the guard for the remote-control hook).

## Machines and folders
| Where | Path | Notes |
|---|---|---|
| Workstation | `D:\0_Code\CodeAnalysis_Agentic\RedSquirrel` | git repo; branch `3pc-test`; tags `v0.9.0`…; zips in `EXPORTED\` |
| Work laptop | `D:\CodeBase\repos_APACE\RedSquirrel_X.Y.Z` | unzipped next to `D:\CodeBase\repos_APACE\APACE` |
| GitHub | the private repo `RedSquirrel` | pushed only from the workstation; never the PRIVATE zip |

- Zips are `RedSquirrel_X.Y.Z-FULL.zip` with a folder of the same name inside. Extract with the target
  `D:\CodeBase\repos_APACE` so there is no extra folder level (Windows "Extract All" adds one).
- Open the folder that holds `CMakeLists.txt` and `CMakePresets.json` in Visual Studio.

## Versions
| Version | Tag / commit | What changed | Issues found with it |
|---|---|---|---|
| 0.9.0 | `77ae726` | MSVC build fixes, APACE libraries next to the repo, Open a folder, UI audit | 239 tests pass on the laptop; abort() in Debug; repo path broke after the inner folder was deleted |
| 0.9.1 | `25054b9` | CMakePresets (x64 Debug/Release, Release with APACE, VS solutions), Ask and Atlas as separate views, missing-folder card | — |
| 0.9.2 | `5231992` | PR pages in node pills, Refresh reads ADO once, click-test runner | asking while indexing crashed (DatabaseError) |
| 0.9.3 | `bf57f26` | "Indexing is still running", frames recover from throws, index progress after parsing | — |
| 0.9.4 | `5a2965b` | tour waits for a repository and its index | tour with an empty data folder gave empty pictures |
| 0.9.5 | `860b134` | no white flash, Stop in linking, timings in the log, Ask while linking, many UI fixes | `json.hpp` CMake error after a folder rename; linking 20+ min on `repos_APACE` |
| 0.9.6 | `61f4f8b` | linking without ranking hundreds of candidates (164 s → 38 s on a 4,401-file test), links saved in parts, scanner fix, CMake forgets moved paths | not yet measured on APACE |
| 0.9.7 | `62d1c86` | PR side bar lanes, `tests/ui/pr.rsui` | Windows build not yet run |
| 0.9.8 | `v0.9.8` | new shell: place rail, sessions with tab groups, Activity drawer and squirrel badge; PR Home · My PRs · Reviews; Tests place with static checks (18, tree-sitter), reports and exports (HTML, Markdown, SARIF, JUnit, CSV), `rs static`; repository tree only in Code | Windows build not yet run; click tests `sessions.rsui`, `tests.rsui` new |
| 0.9.9 | `v0.9.9` | beta FlowLogic, FlowAi, TestBenchV2; Code sections, Ask context panel, Settings Performance and keys, Integration editor, PR checks, UserData files and schemas | MSVC not built |
| 0.9.10 | `v0.9.10` | PR context packets with MCP `pr_context`, flow palette groups, Tests Processes, chat tools button, Memory stack, frame guard for hosted windows, linking progress | MSVC not built |

Next: the UI action registry, the flow designer, Memory clean-up; see docs/STATUS.md. 0.10 is the APACE hook,
1.0 is the merge into `main`.

## Open issues
1. **APACE does not build on the laptop:** its new pre-build step runs `generate_alarm_definition_class.ps1`, and the
   company policy (`MachinePolicy AllSigned`) blocks unsigned PowerShell. Not ours; the owning team is fixing it.
   Workaround: a local branch with that commit reverted (`git switch -c local/rs-hook-base` then `git revert <commit>`),
   never pushed; or a branch from before the commit.
2. **Linking time on APACE:** 20+ minutes in 0.9.5 on the whole `repos_APACE` folder (duplicate copies, archives).
   0.9.6 removes the slow path; measure again on `APACE` alone and send the lines from
   `findstr /C:"Index " /C:"Linking:" /C:"Graph:" "%LOCALAPPDATA%\RedSquirrel\redsquirrel.log"`.
3. **abort() in the Debug build:** likely the same DatabaseError (fixed in 0.9.3); confirm with a Debug run.
4. **Windows check of 0.9.2+ not done yet:** the click tests (`tests\ui\smoke.rsui`, `tests\ui\pr.rsui`) have only run
   on Linux.
5. **Home at launch** does not show on Windows.

## Fixed (keep for reference)
- **Visual Studio:**
  - The "Developer PowerShell" defaults to x86, which gave x86 link errors. Use the x64 presets, or the
    "x64 Native Tools Command Prompt".
  - `Launch-VsDevShell.ps1` is blocked by AllSigned. Use cmd.
  - Open the top folder, not `ui\imgui\RedSquirrel`.
  - Delete any `CMakeSettings.json` (it is in `.gitignore`).
  - Don't build `integration/apace/APACE_RedSquirrel.vcxproj` on its own: it needs APACE.sln.
- **CMake:**
  - `cmake` is not on PATH: use VS Open Folder.
  - A forced `SQLITE_DIR`: fixed with the top-level CMakeLists.
  - APACE's ImGui keeps its backends next to `imgui.cpp`: `IMGUI_BACKENDS_DIR`.
  - A cached path pointing at a renamed folder (`NLOHMANN_INCLUDE_DIR`): delete `out\`. Fixed in 0.9.6, which forgets
    such paths.
  - The Delete Cache menu entry being greyed out is fine: just build.
- **MSVC:**
  - NOMINMAX / WIN32_LEAN_AND_MEAN redefinition;
  - `getenv` C4996, replaced by `_dupenv_s` / `ReadEnvironment`;
  - no `std::regex::multiline`;
  - string literals over 16,380 bytes (C2026), split them;
  - raw strings inside gtest macros;
  - C4458 shadowing.
- **PowerShell:**
  - A program in the current folder needs `.\` in front.
  - A window app returns at once: use `Start-Process … -Wait`.
  - `set X=` is cmd syntax; in PowerShell it is `$env:X="…"`.
- **Runtime:**
  - "Open a folder" did nothing (popup ID scope): fixed.
  - A missing repository folder: a card with Locate… and Remove.
  - Asking while indexing crashed: fixed.

## Relative paths next to APACE
- `ui/imgui/CMakeLists.txt`: `APACE_DIR` defaults to `../../../APACE` from `ui/imgui`, which is the `APACE` folder next to
  the RedSquirrel folder. `APACE_LIBRARIES_DIR` is `APACE/ExternalLibraries/src`.
- **Libraries taken from there:**
  - ImGui 1.93 WIP docking, with its backends next to `imgui.cpp`;
  - GLFW prebuilt in `lib-vc2015\glfw3.lib` plus `include`;
  - SQLite (`sqlite3.c`);
  - tinyxml2;
  - nlohmann/json.
  
  `httplib.h` is not in APACE, so it stays RedSquirrel's own.
- **Option `REDSQUIRREL_USE_APACE_LIBRARIES`** (preset `x64-release-apace`): APACE's ImGui first, no
  `third_party` GLFW, SQLite candidates reversed, a fatal error when APACE is missing. Without it,
  RedSquirrel's `third_party` copies are used.
- **Solutions:** `tools\solutions.cmd` makes two: `out\vs-standalone` and `out\vs-apace`.

## The hook (0.10): decided so far
**Variant project:** RedSquirrel carries its own APACE variant,
`integration/apace/APACE_RedSquirrel/APACE_RedSquirrel.vcxproj`. It imports `APACE.common.props` and adds the plugin
library, so APACE gets no project changes for it. The glue compiles with APACE's `pch.h`; RedSquirrel's own sources compile
without it (`/utf-8`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`).

**APACE changes (small, to agree with the APACE team):**
```cpp
// IPlugin: two optional hooks; existing plugins need no change.
class IPlugin
{
public:
    virtual ~IPlugin() = default;
    virtual std::string GetName() const = 0;
    virtual ... GetResources() const = 0;   // as in APACE today
    virtual void DrawGui() {}    // RedSquirrel's windows, after login and after the dock space
    virtual void DrawMenu() {}   // RedSquirrel's menu entry and status light
};

// GUI.cpp
//   GUI::DrawGui: at the end of the window list    -> pluginManager.DrawAllPluginGui();
//   GUI::Dock, inside BeginMainMenuBar, before the right-hand status table -> pluginManager.DrawAllPluginMenus();
```
- A context hook was ruled out: it would run on the login screen and before the dock space.
- Also needed: `SQLITE_ENABLE_FTS5` in `ExternalLibraries.vcxproj`, and `ai_assistant` in the licence generator's
  feature list.

**RS Guard in the remote-control hook (`pump()`, GUI thread):**
```cpp
enum class GuardVerdict { Allow, Ask, Refuse };
using GuardFunction = GuardVerdict (*)(const char* client, const char* line, std::string* reason);
void ApaceRemoteControlSetGuard(GuardFunction guard);   // set from APACEApp, like RegisterVerb
// in pump(): if (!cmd->started) { verdict = guard(cmd->client, cmd->line, &reason); ... }
// refusal reply: "err refused: needs approval at the machine"
```
- Rollout: log-only first, so it always answers Allow and logs; then the verb table route by route; then the motion
  backstop in `AxisBase::TryStartCommand` / `StartCommand`.
- **Verb classes** (full table in the RS Guard plan):
  - read: allow;
  - GUI input: simulation allow, otherwise ask;
  - process edits: simulation allow, otherwise ask, refused while an execution runs;
  - config: ask;
  - motion: simulation, or armed at the machine;
  - Stop: always allowed;
  - unknown: refused.
- The Python MCP stays untouched; changing their C++ file needs the owning team's agreement.

**MCP licence gate (decided 2026-11-11):** `RemoteControl.cpp` opens its listener only when the licence is valid, not
expired and has `mcp_server`; it closes it when the licence is lost. RS Guard (set by the plugin) checks the same
`McpLicence::Allowed()` per command and logs every command and verdict to RedSquirrel's logger. The Python MCP keeps
connecting to APACE; RedSquirrel is not the connector.

## Later: RS Guard and the logger
- **RS Guard:** it moves out of RSCore into a small library (verb table, check, approval queue, log, light) that APACE
  core can link without RedSquirrel's UI.
- **Logger:** compare RedSquirrel's log (`RSCore/Common/RedSquirrelLog`: levels, file, per-step timings) with
  APACE's `Logger.h` (`LOG_*` macros, `APPEND_LOG_ENTRY`) before choosing one. Criteria: thread safety, rotation,
  structured fields (step, seconds, caller), cost when disabled, and how errors surface without crashing or hiding them.
  - Whichever stays, the guard's decisions and the indexer's timings must land in the same log.
  - No change to APACE's logger until the comparison is written down here.

## When we work between systems
1. **On the workstation:** before writing, run `git status` and check that there are no `.git\*.lock` files. Then commit,
   tag, and build the zip into `EXPORTED\`.
2. **On the laptop:**
   1. extract next to APACE;
   2. open the folder in VS;
   3. build x64 Release;
   4. run `RSCoreTests`;
   5. run the click tests.
3. Note every new problem in "Open issues" above, with the version.
4. **Rules:**
   - No code analysis runs on APACE, and APACE eval cases stay private.
   - Commits use `<type>(<scope>): <summary>`, without attribution lines.
   - On the laptop use cmd, not PowerShell scripts.
