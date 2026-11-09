---
kind: imported
title: RedSquirrel: the Atlas as Sonnet wrote it
date: 2026-11-09
---

# RedSquirrel: the Atlas as Sonnet wrote it

> [!NOTE] Study run
> Written by Claude Sonnet from the index's facts alone: one Atlas request, 15 places, stored through RedSquirrel's own Atlas writer.

## What this repository is

`RedSquirrel` is a C++ code assistant for large C++ codebases: a local index built with tree-sitter and SQLite answers most questions, and models such as Claude or Copilot are asked only what the index cannot. It runs as a standalone Dear ImGui app, as an APACE plugin, and as `rs` / `rs mcp` for CLI agents. The code has 367 files, 456 classes and 29 parts.

## Where to start

Begin with the program entry points `ui/imgui/main.cpp` and `RSCore/Cli/RedSquirrelCliMain.cpp`, then read `redsquirrel::RedSquirrelCoreSession::Open`, which brings 42 functions together. In `ui/imgui`, `RedSquirrelTheme` is the one place to read first.

## Keep in mind

`redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas` and `redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide` run over 320 lines each, and `GUI_RedSquirrelMainWindow.cpp` changed in 10 of the last 40 commits.

## Main parts

- **RSCore/Chat**: Chat around `ChatService`, `Phrasebook` and `PromptContextStore`, used by `RSCore/Cli`, `RSCore/Tests` and `ui/imgui`.
- **RSCore/Command**: Commands through `CommandRegistry`, `CommandResult` and `ActivityLog`, used by `RSCore/Chat`, `RSCore/Cli` and `RSCore/Mcp`.
- **RSCore/Common**: Base utilities such as `Mailbox`, `Sha256` and `Blake2b`; it needs no other part.
- **RSCore/Flow**: Flow graphs with `FlowRun`, `FlowNode` and `FlowGraph`, building on `RSCore/Common` and `RSCore/Storage`.
- **RSCore/Git**: Git and process helpers `GitWorkspace`, `ChildProcess` and `GitWatcher`, used by nine other parts.
- **RSCore/Index**: Indexing with `Walker`, `Resolution` and `IndexPipeline`, building on `RSCore/Common`, `RSCore/Overview` and `RSCore/Storage`.
- **RSCore/Llm**: Model access through `ChatProvider`, `QuickModel` and `RecordedTransport`, used by ten other parts.
- **RSCore/Overview**: Holds `Builder`, `NoteStore` and `AtlasWrittenStore`, and is used by `RSCore`, `RSCore/Chat` and `RSCore/Command`.
- **RSCore/Retrieval**: Code lookup with `GraphQueries`, `CodeSearch` and `CodeSlicer`, building on `RSCore/Storage`.
- **RSCore/Storage**: Database layer built around `Statement`, `Connection` and `Database`, used by ten other parts.
- **RSCore/Tests**: Test code that nothing else includes, with `IndexPipelineTest`, `Repository` and `ChatTest`.
- **ui/imgui**: The Dear ImGui app: `main.cpp` opens a GLFW and OpenGL 3 window, and `RedSquirrelBridge` starts RSCore.
