#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelSyntaxSpans.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "RedSquirrelHtmlBlocks.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// The side panel: tabs of Atlas pages next to the chat. Each tab keeps its own back-and-forward history; links inside
	// a page move forward in their tab, while the chat and the Explorer open a tab (or show the one already open).
	// The Atlas: one page per question, for a person rather than a model. The overview says what the repository is
	// and how its parts depend on each other; a module lists its files; a file says who uses it and what it uses;
	// a class says where it sits in its family and what each derived class changes; a function shows its code,
	// what it can run and who calls it. The Explorer is the tree; the bar on top says where you are.
	class GUI_RedSquirrelAtlas
	{
	public:
		GUI_RedSquirrelAtlas(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);
		~GUI_RedSquirrelAtlas();
		GUI_RedSquirrelAtlas(const GUI_RedSquirrelAtlas&) = delete;
		GUI_RedSquirrelAtlas& operator=(const GUI_RedSquirrelAtlas&) = delete;
		// After an index run: the files whose pages were refreshed (changed, added or removed), so the code panel reads them again.
		void SetFilesChanged(std::function<void(const std::vector<std::string>&)> changed) { filesChanged = std::move(changed); }
		std::size_t Refreshes() const { return refreshes; }   // pages dropped by change events so far, for the ui state

		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// A picture asked for elsewhere (the chat): call_flow, impact and class_tree open that symbol's page.
		void Explain(const std::string& kind, const std::string& target);
		// Opens a page in a tab: overview, module, file or symbol. The tab already showing it comes forward instead.
		void Open(const std::string& kind, const std::string& name);
		// A name from a sentence or the chat: a path opens the file, anything else the symbol.
		void OpenName(const std::string& name);
		bool Visible() const { return visible; }
		// The reader: files are pages too. A file's page is drawn by the code panel's summary and code views, through this.
		using FileRenderer = std::function<void(const RedSquirrelTheme&, const std::string& relPath, const std::string& place)>;
		void SetFileRenderer(FileRenderer render) { fileRenderer = std::move(render); }
		// A file in a tab (the one showing it, or a new one), at a line when line > 0.
		void OpenFile(const std::string& relPath, int line);
		// Moves the active tab to a place in a file ("" summary, "code:N", "fn:Name"), keeping the way back.
		void GoTo(const std::string& relPath, const std::string& place);
		// Back (-1) and forward (+1) in the active tab: the app's back and forward.
		void Step(int step);
		bool CanStep(int step);
		void Show() { visible = true; }
		void OpenPage(const std::string& key) { visible = true; OpenTab(key); }
		// A session's tab group: the open tabs are put away under the old id and the new id's come back (an Overview
		// for a group never seen). The strip wears the session's colour. At most kTabLimit tabs; the oldest goes.
		void UseGroup(const std::string& id, unsigned int colour);
		// The branch a session works on: its overlay is built on the TaskHub (again when asked later, reading only what
		// moved), and then the pages of what it changed are its own while every other page stays the global one.
		void SetSessionSource(const std::string& sessionId, const std::string& branch);
		// Files and symbols the session in front owns (its overlay); for the ui state and the tests.
		std::size_t SessionOwnedCount() const;
		std::size_t SessionPageCount() const;
		// Per session of this repository: the Code section it showed last and the pages in its tabs, for
		// UserData/sessions.json. Restore puts back the groups not open yet; the one in front keeps what it has.
		Json SessionsState() const;
		void RestoreSessionsState(const Json& saved);
		void ReopenClosedTab();
		static constexpr std::size_t kTabLimit = 8;
		// Opens a note or team page (note:<id>, team:<id>) in its editor.
		void EditNote(const std::string& key);
		// The file of the page on show (a file, or where a symbol is written), for the side bar to select.
		std::string CurrentPath();
		// What another panel is showing, taken in quietly: the active tab moves there without bringing the Atlas forward,
		// so switching to the Atlas shows it.
		void FollowKey(const std::string& key);
		// The review on show in the PR panel: its files and functions get a badge here, and the badge opens it.
		// The notebook and open tabs from the work state, after a restart or a crash.
		void RestoreWork();
		void SetOpenKey(std::function<void(const std::string&)> open) { openKey = std::move(open); }
		std::uint64_t Opened() const { return opened; }   // counts pages opened, so the window can bring the Atlas forward
		void SetReviewMarks(const std::string& branch, std::set<std::string> files, std::set<std::string> functions,
			std::function<void(const std::string&)> openReview);
		void Hide() { visible = false; }
		// What each session's change touches, for the link rules: inside a session a file or symbol it did not change
		// opens as the global page (a grey "Global" chip on its tab); a Global page of something a session changed shows
		// a banner whose "Open in" switches to that session on purpose.
		struct SessionChanges
		{
			std::string id;          // the session's id
			std::string label;       // "!1174", or the branch
			unsigned int colour = 0;
			std::set<std::string> files;
			std::set<std::string> functions;
			std::size_t findings = 0;
			bool checked = false;    // the PR checks ran on it
		};
		void SetSessionChanges(std::vector<SessionChanges> changes) { sessionChanges = std::move(changes); }
		// The banner's "Open in": the session to switch to and the page to show there, taken once by the window.
		bool TakeSessionOpen(std::string& sessionId, std::string& key);
		void AskSessionOpen(const std::string& sessionId, const std::string& key) { pendingSession = sessionId; pendingKey = key; }
		// "session" when the active session changed the page in front, "global" for a file or symbol it did not touch,
		// "" in Global or for other pages. The banner's session on a Global page, else empty.
		std::string PageScope();
		std::string ChangedElsewhere();
		// A page the Atlas has read (null until the core answered); asks for it the first time.
		const AtlasPage* PageFor(const std::string& key) { return Page(key); }
		// The overview's dependency picture for another page (Home); true when a module button opened its page here.
		bool DrawLayersFor(const RedSquirrelTheme& theme, const AtlasPage& page);
		bool Writing() const { return writing > 0; }   // a model is writing Atlas texts
		// The Code place's sections over the window: Atlas (the tabs), Walkthrough, Code view, Survey and Wiki.
		enum Section { SectionAtlas = 0, SectionWalkthrough, SectionCode, SectionSurvey, SectionWiki, SectionCount };
		int CurrentSection() const { return section; }
		void WalkMove(int delta) { walkDelta += delta; visible = true; section = SectionWalkthrough; }   // applied where the steps are known
		std::size_t WalkStepNumber() const { return walkStep + 1; }
		std::size_t WalkStepCount() const { return walkCount; }
		std::string CurrentPageKey() { return Current(); }
		std::size_t TabCount() const { return tabs.size(); }
		// The page each tab shows now, for Home's Continue.
		std::vector<std::string> TabKeys() const
		{
			std::vector<std::string> keys;
			for (const Tab& tab : tabs)
				if (tab.at < tab.history.size())
					keys.push_back(tab.history[tab.at]);
			return keys;
		}
		void ShowSection(int which) { visible = true; section = which; }
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		// Survey reads the newest whole-repository run from the Tests place's reports; its buttons switch to Tests
		// (run: start the checks over the repository there).
		void SetReportsFolder(std::function<std::filesystem::path()> folder) { reportsFolder = std::move(folder); }
		void SetOpenTests(std::function<void(bool run)> open) { openTests = std::move(open); }

	private:
		UiCall uiCall;   // buttons run the registered actions through it
		static std::string Key(const std::string& kind, const std::string& name);
		static std::string BaseKey(const std::string& key);   // without the "@place" of a file key
		const AtlasPage* Page(const std::string& key);   // asks the core the first time
		struct Tab
		{
			int id = 0;
			std::vector<std::string> history;   // pages opened in this tab, for back and forward
			std::size_t at = 0;
			int view = 0;                       // a function's callers, flowchart or impact
			std::map<std::size_t, float> scrollAt;   // each history entry's scroll, so back and forward land where you were
			float restoreScroll = -1.0f;        // set when a page comes up: where to scroll once it is tall enough; -1 none
			int restoreWait = 0;
			std::size_t shownAt = static_cast<std::size_t>(-1);
			std::string shownKey;
		};

		Tab* Active();
		std::string Current();
		void Navigate(const std::string& key);   // in the active tab
		void OpenTab(const std::string& key);
		static std::string KeyForName(const std::string& name);
		void DrawTabs(const RedSquirrelTheme& theme);
		void Follow(const AtlasRow& row);

		void DrawBar(const RedSquirrelTheme& theme);
		void DrawPage(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawSentences(const RedSquirrelTheme& theme, const std::vector<std::string>& sentences, float width);
		void DrawRows(const RedSquirrelTheme& theme, const AtlasSection& section);
		void DrawSections(const RedSquirrelTheme& theme, const std::vector<const AtlasSection*>& sections);
		void DrawLayers(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawFamily(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawGrid(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawCode(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawUses(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawFlowchart(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawImpact(const RedSquirrelTheme& theme, const AtlasPage& page);
		void PushCode() const;
		void PopCode() const;

		// The home page (the overview) as the repository's notebook: its header with Import, Copy to agent and
		// Export, the good aspects and what to watch, the notes, the recent pages, the results of the line at
		// the bottom. In GUI_RedSquirrelAtlasHome.cpp.
		void DrawHomeHeader(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawRecentCards(const RedSquirrelTheme& theme);
		void DrawHomeTail(const RedSquirrelTheme& theme, const AtlasPage& page, const std::vector<const AtlasSection*>& sections);
		void DrawNotebookLine(const RedSquirrelTheme& theme);
		void DrawPartCards(const RedSquirrelTheme& theme, const AtlasSection& parts);
		// A note as a page: "note:<id>" is yours, "team:<id>" the team's (the repository's .redsquirrel/atlas).
		void DrawNotePage(const RedSquirrelTheme& theme, const std::string& id, bool team);
		// The team's pages: .redsquirrel/atlas, or one of its groups (a folder in it, such as krka_opus). A team page id may
		// name its group first: "krka_opus/<id>".
		NoteStore TeamNotes(const std::string& group = {}) const;
		std::vector<std::string> TeamGroups() const;
		// The lists of notes and team pages the Home page and the tab labels show, read on the background queue (a list opens every
		// file of the folder) and taken here when they arrive, never in a frame. Written by the same thread that draws.
		struct NoteListings
		{
			std::vector<NoteInfo> mine;
			std::vector<std::pair<std::string, std::vector<NoteInfo>>> team;   // "" is the root of .redsquirrel/atlas, then each group
		};
		const NoteListings& Listings() const;      // asks for a fresh read about every second, returns the last one taken
		void InvalidateListings();                 // a note was saved, changed or removed: read again at the next frame
		mutable NoteListings noteListings;
		mutable double noteListingsAt = -100.0;
		mutable bool noteListingsReading = false;
		// Import: a page from the clipboard or a file, kept for you or for the team; opens in a tab.
		void DrawImportButton(const RedSquirrelTheme& theme);
		void ImportPage(const std::string& file, const std::string& text);
		std::array<char, 1024> importPath{};
		int importPlace = 0;   // 0 for you, 1 for the team
		void RunNotebook(const std::string& line);
		std::string HomeMarkdown(const AtlasPage& page) const;
		std::string NoteTitle(const std::string& id, bool team = false) const;
		void Remember(const std::string& key);
		// Texts a model wrote (GUI_RedSquirrelAtlasWriting.cpp).
		bool CanWrite();
		void LoadWritten();
		void AskWriting(const std::string& scope);
		void OnWritten(const Event& event);
		void DrawWritten(const RedSquirrelTheme& theme, const std::vector<std::pair<std::string, int>>& wanted);   // id, span (0: its own)
		void DrawWritingQuestion(const RedSquirrelTheme& theme);
		void DrawOverviewWriting(const RedSquirrelTheme& theme);
		// The pages as dashboards (GUI_RedSquirrelAtlasDashboard.cpp): the overview's tiles, module map, entry points,
		// hotspots and recent changes; a module's tiles, how it connects and its main classes.
		void DrawOverviewDashboard(const RedSquirrelTheme& theme, const AtlasPage& page, float width);
		void DrawModuleMap(const RedSquirrelTheme& theme, const AtlasPage& page, float height);
		void DrawHotspots(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawModuleDashboard(const RedSquirrelTheme& theme, const AtlasPage& page, float width);
		void DrawConnections(const RedSquirrelTheme& theme, const std::string& module, const AtlasSection* usedBy, const AtlasSection* uses);
		// The written overview as the page's lead, with an accent bar and who wrote it; false when there is none.
		bool DrawLead(const RedSquirrelTheme& theme);
		bool DrawLeadText(const RedSquirrelTheme& theme, const AtlasWritten* text);
	public:
		// A file's written text as the lead of its summary page (the code panel draws the page); false when there is none.
		bool DrawFileLead(const RedSquirrelTheme& theme, const std::string& relPath);
	private:
		const std::string* PartLine(const std::string& module) const;
		AtlasWrittenStore written;
		std::set<std::string> writeRequested;   // scopes asked this session
		int writing = 0;
		bool questionDismissed = false;
		std::string writeError;
		void KeepNotebook();
		struct NotebookEntry
		{
			std::string line;
			std::string text;
			std::string error;
			bool pending = true;
			std::vector<MarkdownBlock> blocks;
		};
		std::vector<NotebookEntry> notebook;
		std::array<char, 512> notebookInput{};
		bool focusNotebook = false;
		std::vector<std::string> recent;            // keys opened lately, newest first
		std::vector<std::pair<std::string, std::string>> modulePages;   // title, markdown: for "Everything"
		bool modulePagesAsked = false;
		std::map<std::string, std::vector<MarkdownBlock>> noteBlocks;   // note id -> parsed
		std::map<std::string, std::pair<std::vector<HtmlCard>, std::vector<std::string>>> htmlCards;   // rs-html pages: cards, what was taken out
		std::string editingNote;   // the note page being edited (its key), empty when none
		std::string noteDraft;
		std::string homeMessage;
		std::function<void(const std::string&)> openKey;
		std::uint64_t opened = 0;
		std::string codeSyntaxFor;   // the function whose colours are below
		std::vector<std::vector<SyntaxSpan>> codeSyntax;
		std::set<std::string> expandedSections;   // page#section opened with "Show all"
		std::string reviewBranch;
		std::set<std::string> reviewFiles;
		std::set<std::string> reviewFunctions;
		std::function<void(const std::string&)> openReview;
		int ReviewCount(const std::string& module) const;    // changed files under a module
		std::vector<SessionChanges> sessionChanges;
		// The index's change events: the handler runs on the index thread and only queues; Draw takes them on the UI
		// thread and drops just the pages they touch (a file, its symbols, the pages built from them).
		struct ChangeInbox
		{
			std::mutex mutex;
			std::vector<IndexChange> changes;
		};
		std::shared_ptr<ChangeInbox> inbox = std::make_shared<ChangeInbox>();
		int subscription = 0;
		void Subscribe();
		void TakeChanges();
		std::function<void(const std::vector<std::string>&)> filesChanged;
		std::size_t refreshes = 0;
		std::string pendingSession;
		std::string pendingKey;
		bool ChangedIn(const SessionChanges& changes, const std::string& key) const;
		const SessionChanges* ChangesOf(const std::string& id) const;
		const SessionChanges* ChangedBy(const std::string& key) const;   // the first session that changed it
		bool IsGlobalHere(const std::string& key) const;                  // a file or symbol the group's session left alone
		void DrawChangedBanner(const RedSquirrelTheme& theme);
		bool ReviewBadge(const RedSquirrelTheme& theme, const AtlasRow& row);   // draws it after a row; true when clicked

		// The sections (GUI_RedSquirrelAtlasSections.cpp).
		int section = SectionCode;
		std::map<std::string, int> sectionByGroup;   // the section each session showed last
		void DrawSectionSwitch(const RedSquirrelTheme& theme);
		void DrawWalkthrough(const RedSquirrelTheme& theme);
		void DrawCodeView(const RedSquirrelTheme& theme);
		void DrawSurvey(const RedSquirrelTheme& theme);
		void DrawWiki(const RedSquirrelTheme& theme);
		// Walkthrough: the main parts in the overview's order; the steps read are kept per repository in the work state.
		void LoadWalk();
		void KeepWalk();
		std::string walkFor;   // the repository the progress below belongs to
		std::size_t walkStep = 0;
		int walkDelta = 0;
		std::size_t walkCount = 0;
		std::set<std::string> walkDone;
		// Code view: the file opened last (and its line), drawn by the code panel.
		std::string lastFile;
		int lastLine = 0;
		// Survey: the newest whole-repository static run, read again when a newer report appears.
		struct SurveySummary
		{
			bool found = false;
			std::string file;
			std::string scope;
			std::string started;
			int files = 0;
			int lines = 0;
			int findings = 0;
			double seconds = 0.0;
			std::vector<std::pair<std::string, int>> categories;   // most findings first
			std::vector<std::pair<std::string, int>> severities;
			std::vector<std::pair<std::string, int>> topFiles;
		};
		void ReadSurvey();
		SurveySummary survey;
		double surveyReadAt = -100.0;
		std::uint64_t surveyGeneration = 0;        // grows with the repository; a read for an older one is dropped
		std::filesystem::path surveyFolder;        // the reports folder the shown survey was read from
		bool surveyReading = false;                // a read is on the background queue
		std::set<std::string> surveyNotWhole;      // branch and folder runs already parsed once (file@time)
		std::function<std::filesystem::path()> reportsFolder;
		std::function<void(bool)> openTests;
		// Wiki: the Markdown files of the wiki folder (a setting), the one shown, the pinned guidelines.
		std::filesystem::path WikiRoot() const;
		void ScanWiki();
		std::array<char, 512> wikiFolderInput{};
		bool wikiInputLoaded = false;
		std::string wikiScannedFor;
		std::vector<std::string> wikiFiles;   // relative to the wiki folder, with '/', sorted
		std::string wikiShown;
		std::string wikiBlocksFor;
		std::vector<MarkdownBlock> wikiBlocks;
		std::string wikiMessage;
		std::set<std::string> wikiClosedFolders;
		std::string wikiRestoredFor = "-";   // the repository whose wiki state was read back

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		ImFont* codeFont = nullptr;
		std::string repoId;
		std::function<void(const std::string&, int)> openFile;
		FileRenderer fileRenderer;

		std::map<std::string, AtlasPage> pages;   // by Key
		std::set<std::string> asked;
		// The session overlays: what each owns, and its own pages (only for those; the rest are `pages`, shared).
		struct SessionOwned
		{
			std::set<std::string> files;
			std::set<std::string> symbols;
			std::string branch;
			std::string headCommit;   // the overlay's; a session page built for another head is dropped
			double askedAt = -1.0;
		};
		std::map<std::string, SessionOwned> sessionOwned;
		std::map<std::string, std::map<std::string, AtlasPage>> sessionPages;
		bool OwnedBySession(const std::string& sessionId, const std::string& key) const;
		std::vector<Tab> tabs;
		struct TabGroup { std::vector<Tab> tabs; int activeTab = 0; std::vector<std::string> closed; };
		std::map<std::string, TabGroup> groups;
		std::string group = "global";
		unsigned int groupColour = 0;
		std::vector<std::string> closedTabs;   // keys of closed tabs, newest last, for Reopen
		int activeTab = 0;                        // a Tab::id
		int nextTabId = 1;
		bool selectActive = false;                // the code chose the tab; tell the tab bar once
		bool visible = true;
		std::array<char, 256> find{};

		std::string familyFor;          // the class whose family diagram is built
		GraphFigure familyFigure;
		GraphView familyCanvas;
		std::string flowFor;
		GraphFigure flowFigure;
		GraphView flowCanvas;
		int flowBranches = 0;
		int flowSteps = 0;

		bool explaining = false;
		std::string explainedFor;
		ExplainView explained;
		GraphFigure explainFigure;
		GraphView explainCanvas;
		std::string mermaid;
		std::string message;
	};
}
