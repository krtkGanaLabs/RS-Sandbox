#pragma once

#include "RedSquirrelHtmlBlocks.h"

#include <functional>
#include <map>
#include <memory>

#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelAgentPage.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelFolderSummary.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelBridge.h"
#include "GUI_RedSquirrelReviewCards.h"
#include "RedSquirrelDiffModel.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class GUI_RedSquirrelCodeOverlays;
	struct OutlineEntry
	{
		std::string name;
		std::string kind;
		int line = 0;
		int endLine = 0;
		std::string description;              // one line, made from the code (or the author's comment)
		std::string source;                   // comment, structure
		bool small = false;                   // folds with the other small functions of its class
		std::vector<MarkdownBlock> blocks;    // the description, parsed once
		std::vector<DiffRow> body;            // a function's lines, cut from the file when it is first opened
		bool bodyReady = false;
		bool open = false;                    // its row under "Inside" shows the flow, the paths or the code
		int view = 0;                         // opened: 0 flow, 1 how you get here, 2 code
		bool flowReady = false;
		int flowBranches = 0;
		GraphFigure flow;
		GraphView flowCanvas;
		bool pathsAsked = false;
		bool pathsReady = false;
		std::vector<std::vector<MarkdownBlock>> paths;   // one line each: `main` › `init` › ... › name
		std::string pathsNote;
	};

	// A line that hands work to another thread or wakes one.
	struct ThreadNote
	{
		int line = 0;
		std::vector<MarkdownBlock> blocks;   // "Line 99 hands `RunAnt` to another thread."
	};

	// Where the code panel is: a file, summary or code, the line shown, the function opened in the summary.
	struct CodePlace
	{
		std::string relPath;
		int view = 0;
		int line = 0;
		std::string opened;
		bool operator==(const CodePlace& other) const
		{
			return relPath == other.relPath && view == other.view && line == other.line && opened == other.opened;
		}
	};

	// A Markdown file: its Summary is the page itself, read as a document.
	bool IsDocument(const std::string& relPath);
	std::string AgentHandoff(const std::string& question, const std::string& context);   // the question and its context, for any agent
	std::string PlainText(const std::vector<MarkdownBlock>& blocks);

	struct CodeTab
	{
		std::string relPath;
		std::vector<DiffRow> rows;
		std::vector<OutlineEntry> outline;
		std::string error;
		bool loading = true;
		bool detailPending = false;   // the code is shown; its summary (outline, map, page) is still being read
		bool detailSkipped = false;   // that read was dropped for a newer file: asked again when the tab is shown
		bool reloadPending = false;   // the index saw it change while it was loading
		bool truncated = false;
		int scrollToLine = 0;
		int highlightLine = 0;
		int view = 0;   // 0: summary (each part with its line), 1: the code
		std::vector<MarkdownBlock> document;   // a Markdown file, read once its lines arrive
		std::vector<HtmlCard> htmlCards;       // an HTML file, through the rs-html schema
		std::vector<std::string> htmlRemoved;
		bool documentRead = false;
		std::vector<ThreadNote> threads;
		CodeLines picked;
		FileMap map;
		AtlasPage page;                                     // the file's Atlas page: who uses it, what it uses
		std::set<std::string> shownInFull;                  // groups and cards opened past their first rows
		std::unordered_map<std::string, size_t> entryOf;   // a function's name -> its outline entry
		std::string expandName;                             // a box clicked in the picture: open this row and scroll to it
		std::string lastOpened;                             // the function opened last in the summary, for back and forward
		std::string appliedPlace = "\x01";                  // the place last applied; "\x01" forces the next one
		bool summaryShowAll = false;                        // the Summary shows its lists in full (the digest stays on top)
		int usesView = 0;                                   // who uses it and what it uses: 0 cards, 1 diagram
		bool usesReady = false;
		GraphFigure usesFigure;
		GraphView usesCanvas;
		bool jobsReady = false;      // "How it works": one row per job, who calls in, the functions, what they run
		GraphFigure jobsFigure;
		GraphView jobsCanvas;
		std::vector<MarkdownBlock> storyBlocks;   // the file in sentences, from its map
		bool scrollToExpand = false;
		bool folder = false;           // a folder: its own summary instead of a file's
		FolderSummary folderSummary;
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
		// Inside the reader (the side panel): one file at a place: "" its summary, "code:N" its code at line N,
		// "fn:Name" its summary with that function open. Moving to another place goes through `go`, so the reader's
		// tab keeps the history; Open() goes through `openElsewhere`, so every file opens in the reader.
		void DrawFile(const RedSquirrelTheme& theme, const std::string& relPath, const std::string& place);
		void SetGo(std::function<void(const std::string&, const std::string&)> to) { go = std::move(to); }
		// Draws a file's written text as the lead of its summary, under its title; false when there is none.
		void SetWrittenLead(std::function<bool(const RedSquirrelTheme&, const std::string&)> lead) { writtenLead = std::move(lead); }
		void SetOpenElsewhere(std::function<void(const std::string&, int)> open) { openElsewhere = std::move(open); }
		// The context rail and the gutter marks, shared with the PR diff.
		void SetOverlays(GUI_RedSquirrelCodeOverlays* shared) { overlays = shared; }
		// The function or class around a line of a file already open here; empty when none is known.
		std::string SymbolAt(const std::string& relPath, int line) const;
		// A file the index saw change: an open tab reads it again (its code, outline and page); others wait until opened.
		void Reload(const std::string& relPath);
		// Back and forward: where the panel is now (empty when no file is shown), and going back to a place.
		std::optional<CodePlace> CurrentPlace() const;
		void Restore(const CodePlace& place);
		// For the ui state: the tab drawn last is a folder's summary.
		bool FolderShown() const;

	private:
		void DrawTab(const RedSquirrelTheme& theme, CodeTab& tab);
		void DrawSummary(const RedSquirrelTheme& theme, CodeTab& tab);
		void DrawFolder(const RedSquirrelTheme& theme, CodeTab& tab);
		void DrawPicked(const RedSquirrelTheme& theme, CodeTab& tab);
		void Go(CodeTab& tab, const std::string& place);
		static void ApplyPlace(CodeTab& tab, const std::string& place);
		CodeTab& TabFor(const std::string& relPath);
		void DrawFileCard(const RedSquirrelTheme& theme, CodeTab& tab, const AtlasSection& section, float width);
		void DrawInsideRow(const RedSquirrelTheme& theme, CodeTab& tab, const FileMapRow& row, OutlineEntry* entry);
		void DrawOpenedFunction(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry);
		void DrawFlow(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry);
		void DrawPaths(const RedSquirrelTheme& theme, CodeTab& tab, OutlineEntry& entry);
		void EnsureBody(const CodeTab& tab, OutlineEntry& entry) const;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		std::string repoId;
		std::vector<CodeTab> tabs;
		std::string selectRelPath;    // tab to bring to front on the next frame
		std::string shownRelPath;     // the tab drawn last frame
		bool showOutline = true;
		bool focusWindow = false;
		ImFont* codeFont = nullptr;
		std::function<void(const std::string&)> showInAtlas;
		std::function<void(const std::string&, const std::string&)> go;
		std::function<bool(const RedSquirrelTheme&, const std::string&)> writtenLead;
		std::function<void(const std::string&, int)> openElsewhere;
		GUI_RedSquirrelCodeOverlays* overlays = nullptr;
		// The agent page of a file (.redsquirrel/atlas/<path>.md), read once per file on the background queue and drawn from the
		// snapshot; a null entry means the file has no page. The Summary shows it as a card.
		void DrawAgentPage(const RedSquirrelTheme& theme, const std::string& relPath, float width);
		std::map<std::string, std::shared_ptr<const LoadedAgentPage>> agentPages;
		std::set<std::string> agentPagesAsked;
		double copiedAt = -10.0;   // when "Copy to agent" was last pressed, for its short confirmation
	};
}
