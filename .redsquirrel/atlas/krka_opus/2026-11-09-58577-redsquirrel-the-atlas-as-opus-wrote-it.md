---
kind: imported
title: RedSquirrel: the Atlas as Opus wrote it
date: 2026-11-09
---

# RedSquirrel: the Atlas as Opus wrote it

> [!NOTE] Study run
> Written by Claude Opus from the index's facts alone: one Atlas request, 15 places, stored through RedSquirrel's own Atlas writer.

## What this repository is

RedSquirrel is a C++ code assistant for large C++ codebases: a local index built with tree-sitter and SQLite does the heavy lifting, and models such as Claude, Copilot or a local chat-completions server are only asked what the index cannot answer. It runs as a standalone Dear ImGui app, as an APACE plugin, and as `rs` / `rs mcp` for CLI agents. The repository holds 367 files with code, 456 classes and 29 parts, and `RSCore/Common` sits underneath 15 of them.

## Where to start

Begin with `RSCore/Cli/RedSquirrelCliMain.cpp` or `ui/imgui/main.cpp`, then `redsquirrel::GUI_RedSquirrelMainWindow::Start` and `redsquirrel::RedSquirrelCoreSession::Open`, which tie together 58 and 42 functions. `RedSquirrelTheme` is what the rest of `ui/imgui` uses most, and `RSCore/Common` depends on nothing above it.

## Keep in mind

`redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas` and `redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide` each hold over 320 lines in one function, so change them in small steps. `GUI_RedSquirrelMainWindow.cpp` and `GUI_RedSquirrelWidgets.cpp` changed in 10 and 9 of the last 40 commits, so check recent history first.

## Main parts

- **RSCore/Chat**: `ChatService` with `Phrasebook` and `PromptContextStore`, drawing on nine parts; used by `RSCore/Cli` and `ui/imgui`.
- **RSCore/Command**: Commands registered in `CommandRegistry` that return a `CommandResult`, with an `ActivityLog`; used by `RSCore/Mcp` and `RSCore/Cli`.
- **RSCore/Common**: The shared base used by 15 parts, with `Mailbox`, `Sha256` and `Blake2b`; it needs no other part.
- **RSCore/Flow**: Flow graphs built from `FlowNode` into a `FlowGraph` and executed as a `FlowRun`, used by five parts.
- **RSCore/Git**: Git access through `GitWorkspace`, `GitWatcher` and `ChildProcess`, used by nine parts and needing only `RSCore/Common`.
- **RSCore/Index**: Walks and resolves the code into the index through `IndexPipeline`, `Walker` and `Resolution`, storing via `RSCore/Storage`.
- **RSCore/Llm**: Talks to the models through `ChatProvider` and `QuickModel`, with `RecordedTransport` for recorded exchanges; used by ten parts.
- **RSCore/Overview**: Builds the overview with `Builder` and keeps notes in `NoteStore` and written Atlas texts in `AtlasWrittenStore`.
- **RSCore/Retrieval**: Code search and graph queries through `CodeSearch`, `GraphQueries` and `CodeSlicer`, reading from `RSCore/Storage`.
- **RSCore/Storage**: The SQLite layer behind the index, with `Database`, `Connection` and `Statement`, used by ten parts.
- **RSCore/Tests**: The 52 test files, such as `IndexPipelineTest` and `ChatTest`, covering 15 parts; nothing else includes it.
- **ui/imgui**: The Dear ImGui front end: `main.cpp` opens a GLFW and OpenGL 3 window and `RedSquirrelBridge` starts `RSCore`.
