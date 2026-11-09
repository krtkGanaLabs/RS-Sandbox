---
kind: imported
title: RedSquirrel: the Atlas page Sonnet wrote in rs-html
date: 2026-11-09
---

<rs-card size="wide" title="RedSquirrel">
<p><b>RedSquirrel</b> is a C++ code assistant for large C++ codebases. A local index (tree-sitter, SQLite) does the heavy lifting; models (Claude, Copilot, a local chat-completions server) are only asked what the index cannot answer.</p>
<p>It runs as a standalone Dear ImGui app, as an APACE plugin, and as <code>rs</code> / <code>rs mcp</code> for CLI agents.</p>
<p class="muted">367 files with code · 456 classes · 29 parts</p>
</rs-card>

<div class="grid">

<rs-card size="half" title="Where to start">
<p>Program entry points:</p>
<ul>
<li><rs-link page="file:RSCore/Cli/RedSquirrelCliMain.cpp">RSCore/Cli/RedSquirrelCliMain.cpp</rs-link></li>
<li><rs-link page="file:ui/imgui/main.cpp">ui/imgui/main.cpp</rs-link></li>
<li><rs-link page="file:ui/imgui/standalone_host.cpp">ui/imgui/standalone_host.cpp</rs-link></li>
<li><rs-link page="file:ui/imgui/tools/graphshot.cpp">ui/imgui/tools/graphshot.cpp</rs-link>, <rs-link page="file:ui/imgui/tools/panelshot.cpp">panelshot.cpp</rs-link> and <rs-link page="file:ui/imgui/tools/shot.cpp">shot.cpp</rs-link></li>
</ul>
<p>Functions that bring the most together:</p>
<ul>
<li><rs-code name="redsquirrel::GUI_RedSquirrelMainWindow::DrawWindows">DrawWindows</rs-code> (60 functions)</li>
<li><rs-code name="redsquirrel::GUI_RedSquirrelMainWindow::Start">Start</rs-code> (58 functions)</li>
<li><rs-code name="redsquirrel::RedSquirrelCoreSession::Open">Open</rs-code> (42 functions)</li>
</ul>
</rs-card>

<rs-card size="half" title="What to keep in mind">
<p class="ok"><b>Good to know</b></p>
<ul>
<li class="ok">62 test files in the repository.</li>
<li class="ok"><rs-code name="RedSquirrelTheme">RedSquirrelTheme</rs-code> is what the rest of <code>ui/imgui</code> uses most: one place to read first.</li>
<li class="ok"><code>RSCore/Common</code> depends on nothing above it.</li>
</ul>
<p class="warn"><b>Watch</b></p>
<ul>
<li class="warn"><rs-code name="redsquirrel::GUI_RedSquirrelFlowEditor::DrawCanvas">DrawCanvas</rs-code>: 324 lines in one function.</li>
<li class="warn"><rs-code name="redsquirrel::GUI_RedSquirrelReviewPanel::DrawSideBySide">DrawSideBySide</rs-code>: 321 lines in one function.</li>
<li class="warn"><code>GUI_RedSquirrelMainWindow.cpp</code> changed in 10 of the last 40 commits.</li>
<li class="warn"><code>GUI_RedSquirrelWidgets.cpp</code> changed in 9 of the last 40 commits.</li>
</ul>
</rs-card>

<rs-card size="small" title="ui/imgui">
<p>The Dear ImGui app. <code>main.cpp</code> opens a GLFW and OpenGL 3 window, so it builds on Windows, Linux and macOS. <code>RedSquirrelBridge</code> starts RSCore. 103 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Common">
<p>Used by <code>RSCore</code>, <code>RSCore/Agent</code>, <code>RSCore/Chat</code> and 12 more; it needs no other part. 9 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Overview">
<p>Used by <code>RSCore</code>, <code>RSCore/Chat</code>, <code>RSCore/Command</code> and 4 more. 26 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Index">
<p>Used by <code>RSCore</code>, <code>RSCore/Review</code>, <code>RSCore/Storage</code> and 2 more. 21 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Storage">
<p>Used by <code>RSCore</code>, <code>RSCore/Chat</code>, <code>RSCore/Cli</code> and 7 more. 28 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Flow">
<p>Used by <code>RSCore</code>, <code>RSCore/Agent</code>, <code>RSCore/Chat</code> and 2 more. 11 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Llm">
<p>Used by <code>RSCore/Agent</code>, <code>RSCore/Chat</code>, <code>RSCore/Cli</code> and 7 more. 19 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Chat">
<p>Used by <code>RSCore/Cli</code>, <code>RSCore/Tests</code> and <code>ui/imgui</code>. 6 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Retrieval">
<p>Used by <code>RSCore/Chat</code>, <code>RSCore/Cli</code>, <code>RSCore/Command</code> and 3 more. 11 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Git">
<p>Used by <code>RSCore/Chat</code>, <code>RSCore/Cli</code>, <code>RSCore/Command</code> and 6 more. 6 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Command">
<p>Used by <code>RSCore/Chat</code>, <code>RSCore/Cli</code>, <code>RSCore/Mcp</code> and 2 more. 15 files.</p>
</rs-card>

<rs-card size="small" title="RSCore/Tests">
<p>Nothing else includes it. 52 files.</p>
</rs-card>

</div>
