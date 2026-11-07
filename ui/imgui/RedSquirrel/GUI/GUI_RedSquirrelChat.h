#pragma once

#include <array>
#include <functional>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelMascot.h"
#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelSettings.h"
#include "RedSquirrelChatTimeline.h"

namespace redsquirrel
{
	// A file the next question starts with: pinned by the person or used earlier in the chat.
	struct ContextFile
	{
		std::string relPath;
		bool pinned = false;
		bool edited = false;
	};

	enum class ChatMode { Ask, Build };

	// The chat window: messages with phases and decisions, the pills and the input.
	// UI thread only; all work goes through the bridge and returns as events.
	class GUI_RedSquirrelChat
	{
	public:
		GUI_RedSquirrelChat(RedSquirrelBridge& bridge, const GUI_RedSquirrelSettings& settings);

		void SetRepository(const std::string& repoId);
		void OpenConversation(const std::string& id);
		void StartNewConversation();
		const std::string& ConversationId() const { return conversationId; }
		bool IsBusy() const { return timeline.IsBusy(); }
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);

		// Take back or bring back the newest approved step (Ctrl+Z, Ctrl+Y).
		void Undo();
		void Redo();
		bool CanUndo() const;

		// Font for diffs; null keeps the current font.
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// Puts a question into the input for the person to edit and send.
		void Prefill(const std::string& text);
		// Gives a file to the current conversation as context.
		void PinFile(const std::string& relPath);
		// Where a citation chip opens its file.
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		void SetOpenDiff(std::function<void(const std::string&, const std::vector<DiffFile>&)> open) { openDiff = std::move(open); }
		void SetOpenTrace(std::function<void(const std::string&)> open) { openTrace = std::move(open); }
		const std::string& SelectedModel() const { return selectedModel; }

	private:
		void DrawMessages(const RedSquirrelTheme& theme);
		void DrawUserBubble(const RedSquirrelTheme& theme, const ChatEntry& entry);
		void DrawReply(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index);
		void DrawDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index);
		void DrawPills(const RedSquirrelTheme& theme);
		void DrawContextRow(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index, float width);
		void DrawContextChips(const RedSquirrelTheme& theme);
		void RefreshContext();
		void DrawFileChips(const RedSquirrelTheme& theme, const std::vector<Citation>& files, float width);
		void DrawInput(const RedSquirrelTheme& theme);
		void Send();
		void Decide(const char* decision);
		void OnRunFinished(const Event& event);
		void ShowDecision(const Json& interrupt);
		void ResetView();
		void UpdateMascot(double now);
		void HandleShortcuts();
		const std::vector<MarkdownBlock>& MarkdownFor(size_t index, const std::string& text);

		RedSquirrelBridge& bridge;
		const GUI_RedSquirrelSettings& settings;
		RedSquirrelChatTimeline timeline;
		std::string repoId;
		std::string conversationId;
		std::string pendingQuestion;     // waiting for the conversation to be created
		std::string selectedModel;       // provider:model, empty = default profile
		ChatMode mode = ChatMode::Ask;
		std::array<char, 8192> input{};
		std::array<char, 1024> revisionNote{};
		bool scrollToBottom = false;
		GUI_RedSquirrelMascot mascot;
		bool wasBusy = false;
		bool stopping = false;
		std::vector<ContextFile> pinnedFiles;
		std::vector<ContextFile> workingFiles;
		bool historyBusy = false;   // an undo or redo is on its way
		bool focusInput = false;
		std::function<void(const std::string&, int)> openFile;
		std::function<void(const std::string&, const std::vector<DiffFile>&)> openDiff;
		std::function<void(const std::string&)> openTrace;
		ImFont* codeFont = nullptr;
		std::map<size_t, PlanView> plans;                                   // by timeline entry
		std::unordered_map<std::string, std::vector<DiffFile>> diffs;      // by proposal id
		struct ParsedText { size_t length = 0; std::vector<MarkdownBlock> blocks; };
		std::unordered_set<size_t> openContext;                             // replies showing their starting files
		std::unordered_map<size_t, ParsedText> markdown;                    // by timeline entry
		double idleAfter = 0.0;
	};
}
