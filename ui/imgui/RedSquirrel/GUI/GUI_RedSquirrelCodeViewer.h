#pragma once

#include <functional>

#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelDiffModel.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct OutlineEntry
	{
		std::string name;
		std::string kind;
		int line = 0;
		int endLine = 0;
		std::string description;              // one line, made from the code (or the author's comment)
		std::string source;                   // comment, structure
		std::vector<MarkdownBlock> blocks;    // the description, parsed once
		std::vector<DiffRow> body;            // a function's lines, cut from the file when it is first opened
		bool bodyReady = false;
	};

	struct CodeTab
	{
		std::string relPath;
		std::vector<DiffRow> rows;
		std::vector<OutlineEntry> outline;
		std::string error;
		bool loading = true;
		bool truncated = false;
		int scrollToLine = 0;
		int highlightLine = 0;
		int view = 0;   // 0: summary (each part with its line), 1: the code
	};

	// Read-only code tabs with syntax colours and an outline. UI thread only.
	class GUI_RedSquirrelCodeViewer
	{
	public:
		GUI_RedSquirrelCodeViewer(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);

		void SetRepository(const std::string& repoId);
		void Open(const std::string& relPath, int line = 0);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// Where "Show in Atlas" goes: the side panel's page for the file.
		void SetShowInAtlas(std::function<void(const std::string&)> show) { showInAtlas = std::move(show); }

	private:
		void DrawTab(const RedSquirrelTheme& theme, CodeTab& tab);
		void DrawSummary(const RedSquirrelTheme& theme, CodeTab& tab);

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		std::string repoId;
		std::vector<CodeTab> tabs;
		std::string selectRelPath;    // tab to bring to front on the next frame
		bool showOutline = true;
		bool focusWindow = false;
		ImFont* codeFont = nullptr;
		std::function<void(const std::string&)> showInAtlas;
	};
}
