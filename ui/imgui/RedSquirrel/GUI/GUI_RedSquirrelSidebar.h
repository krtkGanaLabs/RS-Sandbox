#pragma once

#include <array>
#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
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

	struct IndexProgress
	{
		bool running = false;
		int filesParsed = 0;
		int filesTotal = 0;
		std::string status;
		std::string error;
	};

	// Left panel: repository and index, conversations, memory. UI thread only.
	class GUI_RedSquirrelSidebar
	{
	public:
		GUI_RedSquirrelSidebar(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);

		void Start();
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		const std::string& RepositoryId() const { return repoId; }

	private:
		void SelectRepository(const std::string& id);
		void DrawRepositoryCard(const RedSquirrelTheme& theme);
		void DrawConversationsCard(const RedSquirrelTheme& theme);
		void DrawMemoryCard(const RedSquirrelTheme& theme);
		const RepositoryRow* CurrentRepository() const;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		std::string repoId;
		std::vector<RepositoryRow> repositories;
		std::vector<ConversationRow> conversations;
		std::vector<MemoryRow> memory;
		IndexProgress index;
		double nextIndexPoll = 0.0;
		bool showArchived = false;
		std::array<char, 1024> openPath{};
		std::array<char, 128> openName{};
		std::array<char, 256> memoryQuery{};
	};
}
