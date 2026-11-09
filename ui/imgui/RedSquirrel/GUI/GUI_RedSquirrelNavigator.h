#pragma once

#include <array>
#include <functional>
#include <utility>

#include "imgui.h"
#include <string>
#include <unordered_set>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelCodeViewer.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelExplorerTree.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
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
		// "Parsing 120 of 191 files", "Resolving links": what the run is doing, for the progress line.
		std::string Describe() const;

		bool running = false;
		int filesParsed = 0;
		int filesTotal = 0;
		std::string stage;   // queued, scanning, parsing, documents, resolving, graph, completed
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
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		const std::string& RepositoryId() const { return repoId; }
		const RepositoryRow* CurrentRepository() const;
		const IndexStatusView& Index() const { return index; }
		const std::vector<RepositoryRow>& Repositories() const { return repositories; }
		void Open(const std::string& id) { SelectRepository(id); }
		void AskForRepository() { active = NavigatorSection::Projects; wantOpenRepository = true; }   // shows the "Open a repository" dialog
		// The companion's place: between the section and the foot, `height` tall. Drawn by the window, given its size.
		void SetCompanion(std::function<void(ImVec2)> draw, float height) { drawCompanion = std::move(draw); companionHeight = height; }
		void SetGoHome(std::function<void()> home) { goHome = std::move(home); }
		void SetCompanionHeight(float height) { companionHeight = height; }

	private:
		bool wantOpenRepository = false;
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
		void DrawExplorerNode(const RedSquirrelTheme& theme, const ExplorerNode& node, int depth, bool forceOpen);
		void DrawMemory(const RedSquirrelTheme& theme);
		void RebuildExplorer();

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
		std::array<bool, static_cast<size_t>(NavigatorSection::Count)> poppedOut{};
		std::string focusWindow;

		std::string repoId;
		std::vector<RepositoryRow> repositories;
		std::vector<ConversationRow> conversations;
		std::vector<MemoryRow> memory;
		IndexStatusView index;
		double nextIndexPoll = 0.0;

		std::vector<ExplorerSolutionInput> solutions;
		std::vector<std::string> looseFiles;
		std::vector<std::string> allFiles;
		ExplorerNode explorerTree;
		ExplorerNode explorerShown;        // explorerTree, filtered by the search
		std::unordered_set<std::string> expanded;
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
