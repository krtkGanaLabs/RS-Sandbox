#pragma once

#include <array>
#include <string>

#include "GUI_RedSquirrelMascot.h"
#include "GUI_RedSquirrelSettings.h"
#include "RedSquirrelChatTimeline.h"

namespace redsquirrel
{
	enum class ChatMode { Ask, Build };

	// The chat window: messages with phases and decisions, the pills and the input.
	// UI thread only; all work goes through the bridge and returns as events.
	class GUI_RedSquirrelChat
	{
	public:
		GUI_RedSquirrelChat(RedSquirrelBridge& bridge, const GUI_RedSquirrelSettings& settings);

		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);

		// Take back or bring back the newest approved step (Ctrl+Z, Ctrl+Y).
		void Undo();
		void Redo();
		bool CanUndo() const;

	private:
		void DrawMessages(const RedSquirrelTheme& theme);
		void DrawUserBubble(const RedSquirrelTheme& theme, const ChatEntry& entry);
		void DrawReply(const RedSquirrelTheme& theme, const ChatEntry& entry, size_t index);
		void DrawDecision(const RedSquirrelTheme& theme, const PendingDecision& decision, size_t index);
		void DrawPills(const RedSquirrelTheme& theme);
		void DrawInput(const RedSquirrelTheme& theme);
		void Send();
		void Decide(const char* decision);
		void OnRunFinished(const Event& event);
		void UpdateMascot(double now);
		void HandleShortcuts();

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
		bool historyBusy = false;   // an undo or redo is on its way
		double idleAfter = 0.0;
	};
}
