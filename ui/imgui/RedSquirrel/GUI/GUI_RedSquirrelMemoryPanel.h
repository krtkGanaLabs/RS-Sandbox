#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelAsyncSnapshot.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelMemoryStore.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelPromptContexts.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// Everything RedSquirrel keeps, in one place, to look at and to edit. Global is the team's, in the repository
	// (prompt contexts and shared Atlas pages, committed like code); Personal is this person's (their prompt contexts,
	// their Atlas notes, what was remembered, chats by day, the notebook). The first view is cards of each kind and
	// the recent work, like every other first view.
	class GUI_RedSquirrelMemoryPanel
	{
	public:
		explicit GUI_RedSquirrelMemoryPanel(RedSquirrelBridge& bridge);
		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme, bool* open);
		void SetCodeFont(ImFont* font) { codeFont = font; }
		void SetOpenKey(std::function<void(const std::string&)> open) { openKey = std::move(open); }
		// The store of prompt contexts for the open repository: team file in it, personal file in the data folder.
		PromptContextStore Contexts() const;
		NoteStore SharedNotes() const;   // the team's Atlas pages, in the repository

	private:
		enum class Kind { None, Context, Note, SharedNote, Fact, Chat, Notebook };
		void DrawTree(const RedSquirrelTheme& theme);
		void DrawHome(const RedSquirrelTheme& theme);
		void DrawContext(const RedSquirrelTheme& theme);
		void DrawNote(const RedSquirrelTheme& theme, bool shared);
		void DrawFact(const RedSquirrelTheme& theme);
		void DrawChat(const RedSquirrelTheme& theme);
		void DrawNotebook(const RedSquirrelTheme& theme);
		void Select(Kind kind, const std::string& id);
		// What the database holds for the open repository (chats, remembered facts): read on a worker, refreshed every two
		// seconds while the panel is drawn and after a change. Drawing only reads the last one.
		struct MemoryDb
		{
			std::string repoId;
			std::vector<ConversationRecord> chats;   // newest first, at most 200
			std::vector<MemoryEntry> facts;          // at most 200
		};
		void RefreshDb();
		const MemoryDb& Db();

		RedSquirrelBridge& bridge;
		std::string repoId;
		Kind kind = Kind::None;
		std::string selected;
		std::array<char, 96> itemFilter{};   // the Open an item filter; kept while the place stays open
		PromptContext editing;
		std::string noteText;              // the note being edited
		bool notePreview = true;
		void DrawPrompts(const RedSquirrelTheme& theme);   // recent prompts, then the person's own cards
		std::array<char, 96> cardTitle{};
		std::string cardText;
		int cardKind = 0;   // the card being added: 0 a prompt, 1 a header, 2 a footer
		double copiedAt = -10.0;
		std::vector<MarkdownBlock> noteBlocks;
		std::vector<MarkdownBlock> chatBlocks;
		AsyncSnapshot<MemoryDb> dbLoad;
		std::shared_ptr<const MemoryDb> dbShown = std::make_shared<const MemoryDb>();
		std::uint64_t dbSeen = 0;
		double dbAskedAt = -100.0;
		struct Transcript
		{
			std::string chatId;
			std::string markdown;
			std::optional<ConversationRecord> record;
		};
		AsyncSnapshot<Transcript> transcriptLoad;   // the chat selected: its record and messages
		std::uint64_t transcriptSeen = 0;
		std::string transcriptFor;
		std::optional<ConversationRecord> chatRecord;
		std::string message;
		std::function<void(const std::string&)> openKey;
		ImFont* codeFont = nullptr;
	};
}
