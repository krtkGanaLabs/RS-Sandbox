#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "imgui.h"
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "RedSquirrelAsyncSnapshot.h"
#include "GUI_RedSquirrelCodeViewer.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelExplorerTree.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class GUI_RedSquirrelSessions;
	enum class NavigatorSection { Chats, Projects, Explorer, Memory, Count };

	struct RepositoryRow
	{
		std::string id;
		std::string name;
		std::string rootPath;
		std::string lastIndexed;
		int files = 0;
		int symbols = 0;
	};

	struct ConversationRow
	{
		std::string id;
		std::string title;
		std::string updatedAt;
		bool archived = false;
		std::string session = "global";   // the session it was started in; chats from before belong to Global
		std::string localTime;            // updatedAt (UTC) as local "YYYY-MM-DD HH:MM"; empty when unreadable
	};

	struct MemoryRow
	{
		std::string content;
		std::string scope;
		std::string kind;
		bool stale = false;
	};

	struct IndexStatusView
	{
		// "Parsing 120 of 191 files", "Linking calls · 1 min 05 s": what the run is doing, for the progress line. The
		// steps after parsing have no count, so they say how long they have run: a run that is working shows it.
		std::string Describe() const;
		// The bar: parsed files out of all while parsing; below 0 (a moving bar) in the steps without a count.
		float Fraction() const;

		bool running = false;
		bool stopping = false;   // Stop was asked; the run ends at its next safe point
		bool queued = false;     // in the line behind other repositories
		int ahead = 0;           // while queued: the runs ahead of it
		int filesParsed = 0;
		int filesTotal = 0;
		int done = 0;    // the current stage's count: files parsed, linked or whose links are saved
		int total = 0;
		std::string stage;   // queued, scanning, parsing, documents, resolving, graph, completed
		double stageSince = -1.0;   // ImGui time the stage started; below 0 unknown
		std::string error;
	};

	// The left side: Chats | Files | Memory on top, the chosen one below, and the Atlas, the flows and the settings at
	// the foot. Files is the open project (switch it from its picker) and its tree. Any section can be popped out into
	// its own dockable window and put back. UI thread only.
	class GUI_RedSquirrelNavigator
	{
	public:
		// Picking a branch in the Files tab reviews it (the PR panel).
		void SetReviewBranch(std::function<void(const std::string&)> review) { reviewBranch = std::move(review); }
		// Where "Show in Atlas" on a file goes.
		void SetShowInAtlas(std::function<void(const std::string&)> show) { showInAtlas = std::move(show); }
		// The links at the foot of the side bar.
		void SetOpenAtlas(std::function<void()> open) { openAtlas = std::move(open); }
		void SetOpenFlows(std::function<void()> open) { openFlows = std::move(open); }
		// The app's back and forward: `step` is -1 or +1; `can` says whether that step exists.
		void SetHistory(std::function<void(int)> go, std::function<bool(int)> can) { goHistory = std::move(go); canHistory = std::move(can); }
		GUI_RedSquirrelNavigator(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat, GUI_RedSquirrelCodeViewer& code,
			RedSquirrelCoreSession& session, std::function<void()> openSettings);

		void Start();
		// The file on show elsewhere (the Atlas, the PR, a chat card): its folders open and its row is selected and scrolled to.
		void Reveal(const std::string& relPath);
		void RefreshConversations();   // from RSCore, where the chat keeps them
		// The sessions the chats list under: Global first, then each with its colour dot.
		void SetSessions(const GUI_RedSquirrelSessions* list) { sessionList = list; }
		// For the ui state: session id -> chats under it (archived left out).
		std::vector<std::pair<std::string, std::size_t>> ChatsBySession() const;
		std::string ChatIdFor(const std::string& idOrTitle) const;   // the ask.chat.open action; empty when none
		void Draw(const RedSquirrelTheme& theme);
		void PollIndex() { ReadIndexState(); }   // every frame, also while the side bar is not drawn (Home): the index status reads from it
		void OnEvent(const Event& event);
		const std::string& RepositoryId() const { return repoId; }
		const RepositoryRow* CurrentRepository() const;
		const IndexStatusView& Index() const { return index; }
		const std::vector<RepositoryRow>& Repositories() const { return repositories; }
		// For the screen state (app_ready, repo_open, index_ready): the startup list has arrived; a repository is open; no index run
		// is active on it and it has an index. A script's `wait ready [index]` waits for these before it acts.
		bool RepositoriesLoaded() const { return repositoriesLoaded; }
		bool RepositoryOpen() const { return (!repoId.empty() && CurrentRepository() != nullptr); }
		bool IndexReady() const;
		void Open(const std::string& id) { SelectRepository(id); }
		// Opening a folder: the system's folder picker where there is one (Windows), else the "Open a repository" popup.
		void AskForRepository();
		// The companion's place: between the section and the foot, `height` tall. Drawn by the window, given its size.
		void SetCompanion(std::function<void(ImVec2)> draw, float height) { drawCompanion = std::move(draw); companionHeight = height; }
		void SetGoHome(std::function<void()> home) { goHome = std::move(home); }
		void SetCompanionHeight(float height) { companionHeight = height; }
		// Which place the side bar serves: 0 both (hosted), 1 Code (the solution tree only), 2 Ask (the chats only).
		void SetPlaceMode(int mode) { placeMode = mode; }

	private:
		bool wantOpenRepository = false;
		bool repositoriesLoaded = false;   // the first repository list has arrived
		std::function<void(ImVec2)> drawCompanion;
		float companionHeight = 0.0f;
		std::function<void()> goHome;
		void SelectRepository(const std::string& id);
		void DrawSection(const RedSquirrelTheme& theme, NavigatorSection section, bool poppedOut);
		void DrawHeader(const RedSquirrelTheme& theme, NavigatorSection section, bool poppedOut);
		void DrawChats(const RedSquirrelTheme& theme);
		void DrawProjects(const RedSquirrelTheme& theme);
		void DrawFiles(const RedSquirrelTheme& theme);
		void DrawOpenRepositoryPopup(const RedSquirrelTheme& theme);
		void DrawCurrentProject(const RedSquirrelTheme& theme, const RepositoryRow& row);
		void DrawFoot(const RedSquirrelTheme& theme);
		void DrawExplorer(const RedSquirrelTheme& theme);
		struct VisibleRow
		{
			const ExplorerNode* node = nullptr;
			int depth = 0;
		};
		void DrawExplorerRow(const RedSquirrelTheme& theme, const ExplorerNode& node, int depth, bool forceOpen);
		void CollectVisibleRows(const ExplorerNode& node, int depth, bool forceOpen, std::vector<VisibleRow>& rows) const;
		// The rows on show, kept between frames: a tree of hundreds of thousands of nodes is walked again only when what it shows
		// changed (a folder opened or closed, a new tree, the search). Valid only while explorerShown is held.
		std::vector<VisibleRow> visibleRows;
		bool visibleRowsValid = false;
		bool visibleRowsSearching = false;   // the search state the rows were collected under
		void DrawMemory(const RedSquirrelTheme& theme);
		void RebuildExplorer();     // new inputs or view: builds the tree again, in the background
		void FilterExplorer();      // the search changed: filters the tree, in the background
		void StartExplorerBuild(bool rebuildTree);

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		GUI_RedSquirrelCodeViewer& code;
		RedSquirrelCoreSession& session;
		std::function<void()> openSettings;
		std::function<void(const std::string&)> showInAtlas;
		std::function<void()> openAtlas;
		std::function<void()> openFlows;
		std::function<void(int)> goHistory;
		std::function<bool(int)> canHistory;
		float footDrawnHeight = 0.0f;

		NavigatorSection active = NavigatorSection::Chats;
		int placeMode = 0;
		std::array<bool, static_cast<size_t>(NavigatorSection::Count)> poppedOut{};
		std::string focusWindow;

		std::string repoId;
		std::vector<RepositoryRow> repositories;
		// The chat list is read from the database on a worker (RefreshConversations asks; the list shows the last one until
		// the new one is there). Adopted before every use.
		struct ConversationList
		{
			std::string repoId;
			std::vector<ConversationRow> rows;
		};
		void AdoptConversations() const;
		mutable AsyncSnapshot<ConversationList> conversationsLoad;
		mutable std::uint64_t conversationsSeen = 0;
		mutable std::vector<ConversationRow> conversations;
		const GUI_RedSquirrelSessions* sessionList = nullptr;
		std::set<std::string> foldedChatSessions;   // sessions whose chats are folded in the Ask side bar
		std::vector<MemoryRow> memory;
		IndexStatusView index;

		// The inputs are shared and never changed once set, so a build on UiBackground reads them without a copy and without a lock.
		std::shared_ptr<const std::vector<ExplorerSolutionInput>> solutions = std::make_shared<const std::vector<ExplorerSolutionInput>>();
		std::shared_ptr<const std::vector<std::string>> looseFiles = std::make_shared<const std::vector<std::string>>();
		std::shared_ptr<const std::vector<std::string>> allFiles = std::make_shared<const std::vector<std::string>>();
		// The trees are built off the UI thread (UiBackground) and handed back with ToUi; the last one stays on show meanwhile.
		std::shared_ptr<const ExplorerNode> explorerTree = std::make_shared<const ExplorerNode>();
		std::shared_ptr<const ExplorerNode> explorerShown = explorerTree;   // explorerTree, filtered by the search
		std::uint64_t explorerGeneration = 0;   // a build whose generation is not the latest is dropped when it arrives
		// The latest generation, readable from the worker: a build that is already behind a newer one does not start (a search typed
		// quickly would otherwise filter the whole tree once per key).
		std::shared_ptr<std::atomic<std::uint64_t>> explorerLatest = std::make_shared<std::atomic<std::uint64_t>>(0);
		bool explorerBuilding = false;          // a build is on its way
		bool explorerTreeStale = false;         // the inputs changed and their tree is not here yet
		bool listingFiles = false;              // the file list was asked for and has not arrived
		bool solutionPending = false;           // the solution was asked for and has not arrived
		std::shared_ptr<int> lifetime = std::make_shared<int>(0);   // jobs hold a weak copy: a result for a gone navigator is dropped
		bool ExplorerLoading() const { return (explorerBuilding || listingFiles || solutionPending); }
		std::unordered_set<std::string> expanded;

		// The workspace: the local folder that holds the repositories (D:\Code with InternalDevTools\RedSquirrel, APACE,
		// APACECore ...). A pill at the top that opens on hover into its folders and repositories; added ones carry
		// their own accent, the rest can be added with a click. Below it the loaded repository as a smaller pill.
		struct WorkspaceRepository
		{
			std::string name;
			std::string path;
			std::string id;   // empty: on disk, not added yet
		};
		struct WorkspaceGroup
		{
			std::string name;   // the folder between the workspace and the repositories; "" for those right under it
			std::vector<WorkspaceRepository> repositories;
		};
		std::string WorkspaceFolder() const;
		void ScanWorkspace();
		void DrawWorkspace(const RedSquirrelTheme& theme);
		void DrawMissingRepository(const RedSquirrelTheme& theme, const RepositoryRow& row);
		void DrawLoadedRepository(const RedSquirrelTheme& theme, const RepositoryRow& row);
		Token RepositoryAccent(const std::string& id) const;   // its colour, in the order it was added
		void QueueIndexing(const std::string& id);
		void ReadIndexState();   // from the index's in-memory snapshot, every frame; never waits on the database
		std::vector<WorkspaceGroup> workspace;
		std::uint64_t workspaceGeneration = 0;   // a scan that is not the latest is dropped when it arrives
		std::string scannedFor;            // the folder and repository count the scan was made for
		float workspaceOpen = 0.0f;        // 0 closed, 1 open: eased toward the hover
		ImVec2 workspaceMin{}, workspaceMax{};   // the pill and its panel last frame, to stay open while the mouse is on either
		bool workspacePopupOpen = false;   // a popup of the panel was open last frame: the panel stays out under it
		float loadedOpen = 0.0f;
		ImVec2 loadedMin{}, loadedMax{};
		std::array<char, 1024> workspaceInput{};
		std::set<std::string> updating;       // repositories sent to update (at start, or one by one); RSCore runs them in turn
		double nextUpdatingCheck = 0.0;
		bool startQueued = false;
		std::string selectedPath;   // the file on show, highlighted in the tree
		bool revealPending = false; // its folders are still to open (the tree may not be built yet)
		bool scrollToSelected = false;
		bool folderView = false;
		bool chatsBelow = false;   // the lower part of Files: the solution tree, or the chats (connected)

		bool showArchived = false;
		std::array<char, 1024> openPath{};
		std::array<char, 128> openName{};
		std::array<char, 128> chatQuery{};
		std::array<char, 128> explorerQuery{};
		std::array<char, 256> memoryQuery{};
		std::function<void(const std::string&)> reviewBranch;
	};
}
