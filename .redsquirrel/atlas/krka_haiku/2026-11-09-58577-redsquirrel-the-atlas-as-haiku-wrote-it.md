---
kind: imported
title: RedSquirrel: the Atlas as Haiku wrote it
date: 2026-11-09
---

# RedSquirrel: the Atlas as Haiku wrote it

> [!NOTE] Study run
> Written by Claude Haiku from the index's facts alone: one Atlas request, 15 places, stored through RedSquirrel's own Atlas writer.

## What this repository is

RedSquirrel is a C++ code assistant for large C++ codebases. A local index built with tree-sitter and SQLite does most of the work, and models such as Claude, Copilot or a local chat-completions server are only asked what the index cannot answer. It runs as a standalone Dear ImGui app, as an APACE plugin, and as `rs` / `rs mcp` for CLI agents. The repository has 367 files with code, 456 classes and 29 parts.

## Where to start

Begin with the entry points `RSCore/Cli/RedSquirrelCliMain.cpp` and `ui/imgui/main.cpp`, then `redsquirrel::RedSquirrelCoreSession::Open`. `RSCore/Common` depends on no other part, so it is a good place for the basic building blocks.

## Keep in mind

Two functions, `redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas` and `redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide`, each run past 320 lines, and `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp` changed in 10 of the last 40 commits.

## Main parts

- **RSCore/Chat**: 6 files; key classes are `ChatService`, `Phrasebook` and `PromptContextStore`.
- **RSCore/Command**: 15 files; key classes are `CommandRegistry`, `CommandResult` and `ActivityLog`.
- **RSCore/Common**: 9 files that depend on no other part; key classes are `Mailbox`, `Sha256` and `Blake2b`.
- **RSCore/Flow**: 11 files; key classes are `FlowRun`, `FlowNode` and `FlowGraph`.
- **RSCore/Git**: 6 files; key classes are `GitWorkspace`, `ChildProcess` and `GitWatcher`.
- **RSCore/Index**: 21 files; key classes are `Walker`, `Resolution` and `IndexPipeline`.
- **RSCore/Llm**: 19 files; key classes are `RecordedTransport`, `ChatProvider` and `QuickModel`.
- **RSCore/Overview**: Used by `RSCore` and several other parts; its key classes are `Builder`, `NoteStore` and `AtlasWrittenStore`.
- **RSCore/Retrieval**: 11 files; key classes are `GraphQueries`, `CodeSearch` and `CodeSlicer`.
- **RSCore/Storage**: 28 files; key classes are `Statement`, `Connection` and `Database`.
- **RSCore/Tests**: 52 test files that nothing else includes; key classes are `IndexPipelineTest`, `Repository` and `ChatTest`.
- **ui/imgui**: The Dear ImGui front end, where `main.cpp` opens the window and `RedSquirrelTheme` is used most across the rest...
