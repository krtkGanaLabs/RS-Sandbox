#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "RedSquirrelChatService.h"

namespace redsquirrel
{
	// One question through a flow, start to end, for a caller without a UI: `rs chat`, scripts, AnswerEval.
	// The run stops at an approval (a person decides in the app), on a failed step, or at the time limit.
	struct ChatOnceResult
	{
		std::string status;   // finished, waiting, paused, cancelled, timeout, busy, unknown_flow
		std::string flow;
		std::string answer;   // the reply; the plan or diff when waiting; why when paused
		std::vector<std::string> steps;   // the steps that ran, in order
		TokenUsage usage;
		std::vector<NodeTokens> nodeTokens;
		int durationMs = 0;
	};

	ChatOnceResult RunChatOnce(ChatService& chat, const std::string& conversationId, const std::string& flow, const std::string& question,
		const std::string& provider = {}, std::chrono::milliseconds timeout = std::chrono::minutes(5));

	Json ChatOnceToJson(const ChatOnceResult& result);

	// "1,234 in · 210 out · 900 cached · 3 model calls" and one line per step; for people reading a terminal.
	std::string ChatOnceUsageText(const ChatOnceResult& result);
}
