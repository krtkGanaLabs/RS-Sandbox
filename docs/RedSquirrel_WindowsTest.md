# RedSquirrel – Windows functionality test

A checklist for the first full test on Windows (VS 2026, MSVC). Tick each line; write down what failed and the message.

## 1. Build

```powershell
cd D:\0_Code\CodeAnalysis_Agentic\RedSquirrel
cmake -S RSCore -B build -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=$PWD\third_party\sqlite
cmake --build build --config Release
build\Release\RSCoreTests.exe

cmake -S ui/imgui -B build-ui -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=$PWD\third_party\sqlite `
      -DGLFW_DIR=<path to APACE's GLFW source, or third_party\glfw> -DREDSQUIRREL_BUILD_TESTS=ON
cmake --build build-ui --config Release
build-ui\Release\RedSquirrelTests.exe
```

- [ ] RSCore builds without warnings (warnings are errors) and all core tests pass
- [ ] The UI builds and all UI tests pass (git must be on the PATH for the git and review tests)

## 2. Command line (`build\Release\rs.exe`)

- [ ] `rs --repo <repo> index` reports files, symbols and edges; a second run is quick and changes nothing
- [ ] `rs --repo <repo> search_symbols Home` and `callers <Class::Method>` give sensible answers
- [ ] `rs --repo <repo> explain_view view=impact target=<Class::Method>` and `format=html > impact.html` (open it: picture, no scripts)
- [ ] `rs --repo <repo> review_changes base=main` on a feature branch lists touched functions and callers
- [ ] `rs --repo <repo> host claude` and `host copilot` show the files; `write` saves them

## 3. App (`build-ui\Release\RedSquirrelApp.exe`)

- [ ] Window opens with the icon; resizing, minimising and docking work
- [ ] Open a repository: indexing runs in the background, the Explorer shows the solution (or folders)
- [ ] Code viewer: colours, outline, click a citation or a node to jump to a line
- [ ] Atlas: module map; Explain call flow, impact, class tree, include cycles; Open in browser
- [ ] Chat: `/explain impact <function>` draws a card; clicking a node opens the code
- [ ] Settings → Models: add, edit, Check, Save; switch the kind to M365 Copilot and the Tools box greys out
- [ ] With a key set: Ask a question (answer streams, citations); Build a small change (plan → approve → diff → approve → commit on `llmgen/…`); Undo and Redo
- [ ] A second conversation runs while the first waits for a decision; the badges show it
- [ ] Trace window shows the steps of a finished run

## 4. Host stub (`RedSquirrelHostStub.exe`)

- [ ] The RedSquirrel menu appears in the host's menu bar and its windows dock like in APACE
