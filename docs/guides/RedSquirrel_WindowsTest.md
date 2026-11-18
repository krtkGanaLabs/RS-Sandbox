> History: kept for reference, superseded by the [Windows test suite](../testing/windows-suite.md) and the [beta quick start](../beta/QuickStart.md). This hand checklist predates the place rail, the Chains wording, the Phase 1 offline build and the queue that now builds and tests on Windows.

# RedSquirrel – Windows functionality test

A checklist for the first full test on Windows (VS 2026, MSVC). Tick each line; write down what failed and the message.
Type the commands into a console one by one; nothing here is a script file. `docs/progress/RedSquirrel_UIChecklist.md` has the full list of UI elements.

## 1. Build

Command Prompt (cmd.exe):

```bat
cd /d D:\0_Code\CodeAnalysis_Agentic\RedSquirrel
cmake -S RSCore -B build -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=%CD%\third_party\sqlite
cmake --build build --config Release
build\Release\RSCoreTests.exe

cmake -S ui/imgui -B build-ui -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=%CD%\third_party\sqlite ^
      -DGLFW_DIR=<path to APACE's GLFW source, or third_party\glfw> -DREDSQUIRREL_BUILD_TESTS=ON
cmake --build build-ui --config Release
build-ui\Release\RedSquirrelTests.exe
```

PowerShell: the same lines, with `$PWD` for `%CD%`, a backtick for `^`, and `cd` without `/d`.

- [ ] RSCore builds without warnings (warnings are errors) and all core tests pass (166 on Linux)
- [ ] The UI builds and all UI tests pass (git must be on the PATH for the git and review tests)
- [ ] The APACE project (`integration/apace/APACE_RedSquirrel/APACE_RedSquirrel.vcxproj`) builds with the new files (HomeScreen, MemoryPanel, FlowCommands)

## 2. Command line (`build\Release\rs.exe`)

- [ ] `rs --repo <repo> index` reports files, symbols and edges; a second run is quick and changes nothing
- [ ] `rs --repo <repo> search_symbols Home` and `callers <Class::Method>` give sensible answers
- [ ] `rs --repo <repo> explain_view view=impact target=<Class::Method>` and `format=html > impact.html` (open it: picture, no scripts)
- [ ] `rs --repo <repo> review_changes base=main` on a feature branch lists touched functions and callers
- [ ] `rs --repo <repo> list_flows` lists the built-in flows; the ones that need a model say so
- [ ] `rs --repo <repo> run_flow "Review page" question=<branch>` prints the review page with no model
- [ ] `rs --repo <repo> run_flow Review question=<branch>` stops at the agent step and prints its instructions and inputs
- [ ] `rs --repo <repo> host claude` and `host copilot` show the files; `write` saves them
- [ ] `rs --repo <repo> remember text="..." path=<file>`, then `recall`; edit the file and `recall` marks it stale; `forget <id>`
- [ ] `rs --repo <repo> handoff_save title=... text=... files=<file>`, edit the file, `handoff_load` says "changed since"
- [ ] `rs --repo <repo> export_report title=Test text="..." views=module_map,call_flow:<function> > test.rsreport.md`: opens in VS Code's preview with the pictures
- [ ] `rs log level full`, run a command, `rs log` shows its answer; the file in `Activity` holds `"sealed":"dpapi:..."`, not the answer; `rs log level summary`
- [ ] `rs settings` lists the settings (including `companion` and `show_model_flows`); `rs log pack days=30` merges older days

## 3. App (`build-ui\Release\RedSquirrelApp.exe`), offline

Screenshots without clicking: `build-ui\Release\RedSquirrelApp.exe --tour shots` opens each place in turn (Home, Atlas, the last page, PR, the review of the checked-out branch, Memory, Flows, Settings, the pill), saves `shots\01-home.png` ... `09-pill.png` and quits. It uses your repository, layout and mode; switch the mode in Settings and run it again for the connected views.


- [ ] Window opens with the icon on Home: squirrel in the middle, greeting, one card with search, repositories, Go to, Continue
- [ ] Header: Home ← → on the left, Atlas | PR | Memory in the middle, mode chip, counts, Flows, View, Settings on the right
- [ ] Open a repository from Home: indexing runs in the background (activity tray shows it), the navigator shows Chats | Files | Projects
- [ ] Companion in the navigator corner: phase chip, aura per phase; the shrink button turns it into a pill in the same place and back; the setting is remembered
- [ ] No scrollbars anywhere; the wheel scrolls whatever is under the mouse; Shift+wheel scrolls sideways (wide diff, wide tables)
- [ ] No sentence runs past its panel or card edge at any window width; card titles show their last part with the full name on hover
- [ ] Atlas first view: recent cards and the module map; a symbol page with family chips, code in colour, Page | In its file, Copy for agent
- [ ] Code viewer: empty state shows recent files; colours, outline, click a citation or a node to jump to a line
- [ ] PR first view: branch cards and Reviewed lately; open a branch: wide side-by-side diff (red/green, ‹ › between functions), checks below, Copy for agent
- [ ] Memory: notes and prompt contexts (header/footer); edits survive a restart (autosave)
- [ ] Flows button: the Flows page opens where the reader is; Review page runs offline; "Show flows that need a model" switch hides/shows the rest
- [ ] Flows editor: drag nodes, link green to blue pin, right-click add/remove, change an instruction, Save for me
- [ ] Settings opens as a page: switches, Appearance (light/dark), Changes → Activity log Full and back
- [ ] Pull is greyed out, Push is locked; fetch runs only when the repo is quiet
- [ ] An MCP server started with `npx` in `mcp-servers.json` starts (it goes through cmd.exe)

## 4. App, connected (Phase 2: needs a key)

- [ ] Settings → Models: add, edit, Check, Save; switch the kind to M365 Copilot and the Tools box greys out
- [ ] Chat in the centre: empty state shows "Ask about your code" and Try cards; the companion follows the chat's phase
- [ ] Ask a question (answer streams, citations); Build a small change (plan → approve → diff → approve → commit on `llmgen/…`); Undo and Redo
- [ ] A second conversation runs while the first waits for a decision; the badges show it
- [ ] Trace window shows the steps of a finished run
- [ ] Ask "open the file that defines <function> and draw who calls it": the code view opens it and the Atlas draws the impact picture
- [ ] Flows opens as an overlay right of the navigator; the chat's flow picker shows a saved flow and it runs

## 5. Host stub (`RedSquirrelHostStub.exe`)

- [ ] The RedSquirrel menu appears in the host's menu bar and its windows dock like in APACE
