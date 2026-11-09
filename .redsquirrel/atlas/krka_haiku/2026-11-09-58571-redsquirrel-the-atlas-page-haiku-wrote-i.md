---
kind: imported
title: RedSquirrel: the Atlas page Haiku wrote in rs-html
date: 2026-11-09
---

<rs-card size="wide" title="RedSquirrel">
<p>A C++ code assistant for large C++ codebases. A local index built with tree-sitter and SQLite does the heavy lifting, and models such as Claude, Copilot or a local chat-completions server are only asked what the index cannot answer.</p>
<p>It runs as a standalone Dear ImGui app, as an APACE plugin, and as <code>rs</code> / <code>rs mcp</code> for CLI agents. The repository has <b>367</b> files with code, <b>456</b> classes and <b>29</b> parts.</p>
</rs-card>
<div class="grid">
<rs-card size="half" title="Where to start">
<p>Begin with the entry points <rs-link page="file:RSCore/Cli/RedSquirrelCliMain.cpp">RSCore/Cli/RedSquirrelCliMain.cpp</rs-link> and <rs-link page="file:ui/imgui/main.cpp">ui/imgui/main.cpp</rs-link>, then read <rs-code name="redsquirrel::RedSquirrelCoreSession::Open">RedSquirrelCoreSession::Open</rs-code>.</p>
<p><rs-code name="redsquirrel::GUI_RedSquirrelMainWindow::Start">GUI_RedSquirrelMainWindow::Start</rs-code> brings 58 functions together, so it is a good second stop for the GUI.</p>
</rs-card>
<rs-card size="half" title="What to keep in mind">
<p><span class="warn">Watch</span> <rs-code name="redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas">DrawCanvas</rs-code> and <rs-code name="redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide">DrawSideBySide</rs-code>: each runs past 320 lines in one function.</p>
<p>The file <rs-link page="file:ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp">GUI_RedSquirrelMainWindow.cpp</rs-link> changed in 10 of the last 40 commits.</p>
<p class="ok">The repository has 62 test files, and <rs-code name="RedSquirrelTheme">RedSquirrelTheme</rs-code> is the one place to read first for the GUI.</p>
</rs-card>
<rs-card size="small" title="ui/imgui">
<p>The Dear ImGui front end, where <code>main.cpp</code> opens the window and <rs-code name="RedSquirrelTheme">RedSquirrelTheme</rs-code> is used most.</p>
</rs-card>
<rs-card size="small" title="RSCore/Overview">
<p>Used by <code>RSCore</code> and several other parts; key classes are <rs-code name="Builder">Builder</rs-code>, <rs-code name="NoteStore">NoteStore</rs-code> and <rs-code name="AtlasWrittenStore">AtlasWrittenStore</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Tests">
<p>52 test files that nothing else includes; key classes are <rs-code name="IndexPipelineTest">IndexPipelineTest</rs-code>, <rs-code name="Repository">Repository</rs-code> and <rs-code name="ChatTest">ChatTest</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Index">
<p>21 files; key classes are <rs-code name="Walker">Walker</rs-code>, <rs-code name="Resolution">Resolution</rs-code> and <rs-code name="IndexPipeline">IndexPipeline</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Storage">
<p>28 files; key classes are <rs-code name="Statement">Statement</rs-code>, <rs-code name="Connection">Connection</rs-code> and <rs-code name="Database">Database</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Flow">
<p>11 files; key classes are <rs-code name="FlowRun">FlowRun</rs-code>, <rs-code name="FlowNode">FlowNode</rs-code> and <rs-code name="FlowGraph">FlowGraph</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Llm">
<p>19 files; key classes are <rs-code name="RecordedTransport">RecordedTransport</rs-code>, <rs-code name="ChatProvider">ChatProvider</rs-code> and <rs-code name="QuickModel">QuickModel</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Chat">
<p>6 files; key classes are <rs-code name="ChatService">ChatService</rs-code>, <rs-code name="Phrasebook">Phrasebook</rs-code> and <rs-code name="PromptContextStore">PromptContextStore</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Retrieval">
<p>11 files; key classes are <rs-code name="GraphQueries">GraphQueries</rs-code>, <rs-code name="CodeSearch">CodeSearch</rs-code> and <rs-code name="CodeSlicer">CodeSlicer</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Git">
<p>6 files; key classes are <rs-code name="GitWorkspace">GitWorkspace</rs-code>, <rs-code name="ChildProcess">ChildProcess</rs-code> and <rs-code name="GitWatcher">GitWatcher</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Command">
<p>15 files; key classes are <rs-code name="CommandRegistry">CommandRegistry</rs-code>, <rs-code name="CommandResult">CommandResult</rs-code> and <rs-code name="ActivityLog">ActivityLog</rs-code>.</p>
</rs-card>
<rs-card size="small" title="RSCore/Common">
<p>9 files that depend on no other part; key classes are <rs-code name="Mailbox">Mailbox</rs-code>, <rs-code name="Sha256">Sha256</rs-code> and <rs-code name="Blake2b">Blake2b</rs-code>.</p>
</rs-card>
</div>
