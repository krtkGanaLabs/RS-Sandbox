---
kind: imported
title: RedSquirrel: the Atlas page Opus wrote in rs-html
date: 2026-11-09
---

<rs-card size="wide" title="RedSquirrel">
  <p>A C++ code assistant for large C++ codebases. A local index built with tree-sitter and SQLite does the heavy lifting; models such as Claude, Copilot or a local chat-completions server are only asked what the index cannot answer.</p>
  <p>It runs as a standalone Dear ImGui app, as an APACE plugin, and as <code>rs</code> / <code>rs mcp</code> for CLI agents.</p>
  <p class="muted"><span class="pill">367 files with code</span> <span class="pill">456 classes</span> <span class="pill">29 parts</span></p>
</rs-card>

<div class="grid">
  <rs-card size="half" title="Where to start">
    <p>Read a program's main first, then the functions that bring the most together.</p>
    <ul>
      <li><rs-link page="file:RSCore/Cli/RedSquirrelCliMain.cpp">RSCore/Cli/RedSquirrelCliMain.cpp</rs-link> <span class="muted">CLI main</span></li>
      <li><rs-link page="file:ui/imgui/main.cpp">ui/imgui/main.cpp</rs-link> <span class="muted">app main</span></li>
      <li><rs-code name="redsquirrel::GUI_RedSquirrelMainWindow::Start">GUI_RedSquirrelMainWindow::Start</rs-code> <span class="muted">brings 58 functions together</span></li>
      <li><rs-code name="redsquirrel::GUI_RedSquirrelMainWindow::DrawWindows">GUI_RedSquirrelMainWindow::DrawWindows</rs-code> <span class="muted">brings 60 functions together</span></li>
      <li><rs-code name="redsquirrel::RedSquirrelCoreSession::Open">RedSquirrelCoreSession::Open</rs-code> <span class="muted">brings 42 functions together</span></li>
    </ul>
    <p><span class="pill ok">good</span> <rs-code name="RedSquirrelTheme">RedSquirrelTheme</rs-code> is what the rest of <code>ui/imgui</code> uses most, <code>RSCore/Common</code> depends on nothing above it, and there are 62 test files.</p>
  </rs-card>

  <rs-card size="half" title="Keep in mind">
    <p>Long functions and busy files are where changes need the most care.</p>
    <ul>
      <li><span class="pill warn">324 lines</span> <rs-code name="redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas">GUI_RedSquirrelFlowEditor::DrawCanvas</rs-code></li>
      <li><span class="pill warn">321 lines</span> <rs-code name="redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide">GUI_RedSquirrelReviewPanel::DrawSideBySide</rs-code></li>
      <li><span class="pill warn">10 of 40 commits</span> <rs-link page="file:ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp">GUI_RedSquirrelMainWindow.cpp</rs-link></li>
      <li><span class="pill warn">9 of 40 commits</span> <rs-link page="file:ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelWidgets.cpp">GUI_RedSquirrelWidgets.cpp</rs-link></li>
    </ul>
  </rs-card>

  <rs-card size="small" title="ui/imgui">
    <p>The Dear ImGui front end: <code>main.cpp</code> opens a GLFW and OpenGL 3 window and <rs-code name="RedSquirrelBridge">RedSquirrelBridge</rs-code> starts <code>RSCore</code>.</p>
    <p class="muted">103 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Overview">
    <p>Builds the overview with <rs-code name="Builder">Builder</rs-code> and keeps notes in <rs-code name="NoteStore">NoteStore</rs-code> and written Atlas texts in <rs-code name="AtlasWrittenStore">AtlasWrittenStore</rs-code>.</p>
    <p class="muted">26 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Tests">
    <p>Tests such as <rs-code name="IndexPipelineTest">IndexPipelineTest</rs-code> and <rs-code name="ChatTest">ChatTest</rs-code>, covering 15 parts; nothing else includes it.</p>
    <p class="muted">52 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Index">
    <p>Walks and resolves the code into the index through <rs-code name="IndexPipeline">IndexPipeline</rs-code>, <rs-code name="Walker">Walker</rs-code> and <rs-code name="Resolution">Resolution</rs-code>.</p>
    <p class="muted">21 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Storage">
    <p>The SQLite layer behind the index, with <rs-code name="Database">Database</rs-code>, <rs-code name="Connection">Connection</rs-code> and <rs-code name="Statement">Statement</rs-code>, used by ten parts.</p>
    <p class="muted">28 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Flow">
    <p>Flow graphs built from <rs-code name="FlowNode">FlowNode</rs-code> into a <rs-code name="FlowGraph">FlowGraph</rs-code> and executed as a <rs-code name="FlowRun">FlowRun</rs-code>.</p>
    <p class="muted">11 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Llm">
    <p>Talks to the models through <rs-code name="ChatProvider">ChatProvider</rs-code> and <rs-code name="QuickModel">QuickModel</rs-code>, with <rs-code name="RecordedTransport">RecordedTransport</rs-code>; used by ten parts.</p>
    <p class="muted">19 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Chat">
    <p><rs-code name="ChatService">ChatService</rs-code> with <rs-code name="Phrasebook">Phrasebook</rs-code> and <rs-code name="PromptContextStore">PromptContextStore</rs-code>; used by <code>RSCore/Cli</code> and <code>ui/imgui</code>.</p>
    <p class="muted">6 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Retrieval">
    <p>Code search and graph queries through <rs-code name="CodeSearch">CodeSearch</rs-code>, <rs-code name="GraphQueries">GraphQueries</rs-code> and <rs-code name="CodeSlicer">CodeSlicer</rs-code>.</p>
    <p class="muted">11 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Git">
    <p>Git access through <rs-code name="GitWorkspace">GitWorkspace</rs-code>, <rs-code name="GitWatcher">GitWatcher</rs-code> and <rs-code name="ChildProcess">ChildProcess</rs-code>, needing only <code>RSCore/Common</code>.</p>
    <p class="muted">6 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Command">
    <p>Commands registered in <rs-code name="CommandRegistry">CommandRegistry</rs-code> that return a <rs-code name="CommandResult">CommandResult</rs-code>, with an <rs-code name="ActivityLog">ActivityLog</rs-code>.</p>
    <p class="muted">15 files</p>
  </rs-card>

  <rs-card size="small" title="RSCore/Common">
    <p><span class="pill ok">no dependencies</span> The shared base used by 15 parts, with <rs-code name="Mailbox">Mailbox</rs-code>, <rs-code name="Sha256">Sha256</rs-code> and <rs-code name="Blake2b">Blake2b</rs-code>.</p>
    <p class="muted">9 files</p>
  </rs-card>
</div>
