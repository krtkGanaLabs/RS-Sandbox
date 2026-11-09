#pragma once

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelBridge.h"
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

		RedSquirrelBridge& bridge;
		std::string repoId;
		Kind kind = Kind::None;
		std::string selected;
		PromptContext editing;
		std::string noteText;              // the note being edited
		bool notePreview = true;
		void DrawPrompts(const RedSquirrelTheme& theme);   // recent prompts, then the person's own cards
		std::array<char, 96> cardTitle{};
		std::array<char, 4096> cardText{};
		int cardKind = 0;   // the card being added: 0 a prompt, 1 a header, 2 a footer
		double copiedAt = -10.0;
		std::vector<MarkdownBlock> noteBlocks;
		std::vector<MarkdownBlock> chatBlocks;
		std::string message;
		std::function<void(const std::string&)> openKey;
		ImFont* codeFont = nullptr;
	};
}
