# RedSquirrel

A C++ code assistant for large C++ codebases. A local index (tree-sitter, SQLite) does the heavy
lifting; models (Claude, Copilot, a local chat-completions server) are only asked what the index cannot answer.
Runs as a standalone Dear ImGui app, as an APACE plugin, and as `rs` / `rs mcp` for CLI agents.

## Layout

- `RSCore/` – the core: index, retrieval, flows, agents, models, chat, commands, `rs` CLI and MCP server.
- `ui/imgui/` – the ImGui front end (standalone app and APACE plugin), on RSCore.
- `integration/apace/` – the APACE static plugin.
- `docs/design/RedSquirrel_SourceOfTruth.md` – decisions, status and roadmap.

## Build (Windows, VS 2026)

Third-party sources live in `third_party/` (see its README); SQLite is the 3.50.4 amalgamation.

```powershell
# Core, CLI and core tests
cmake -S RSCore -B build -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=$PWD\third_party\sqlite
cmake --build build --config Release
build\Release\RSCoreTests.exe

# UI (builds RSCore too; the same on Linux and macOS without -G/-A)
cmake -S ui/imgui -B build-ui -G "Visual Studio 18 2026" -A x64 -DSQLITE_DIR=$PWD\third_party\sqlite -DGLFW_DIR=<APACE ExternalLibraries>\glfw -DREDSQUIRREL_BUILD_TESTS=ON
cmake --build build-ui --config Release
build-ui\Release\RedSquirrelTests.exe
build-ui\Release\RedSquirrelApp.exe
```

Model keys are read from environment variables named in Settings → Models.
