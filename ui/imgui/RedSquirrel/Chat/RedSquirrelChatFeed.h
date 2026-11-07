#pragma once

#include <string>

#include "RedSquirrelChatService.h"
#include "RedSquirrelChatTimeline.h"

namespace redsquirrel
{
	// Turns the chat events of one conversation (RSCore's ChatService) into what the timeline shows:
	// phase pills from the flow's steps, streamed text, tool calls as step details, plan and diff
	// cards for approvals. No ImGui, so it is tested on its own. UI thread only.
	class RedSquirrelChatFeed
	{
	public:
		explicit RedSquirrelChatFeed(RedSquirrelChatTimeline& timeline) : timeline(timeline) {}

		// True when the chat should scroll to the newest line.
		bool Apply(const ChatEvent& event);
		// The run waits, paused or ended, so the person can act again.
		static bool EndsWork(ChatEventKind kind);

	private:
		RedSquirrelChatTimeline& timeline;
		std::string currentNode;   // the step a tool call or note belongs to
	};

	// The approval card for a waiting run: a plan when the approval is about a plan, else a change.
	PendingDecision DecisionFromEvent(const ChatEvent& event);
}
