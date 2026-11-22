#include "RedSquirrelM365Copilot.h"

namespace redsquirrel
{
	namespace
	{
		std::vector<std::pair<std::string, std::string>> Headers(const std::string& token)
		{
			return { { "Authorization", "Bearer " + token }, { "Content-Type", "application/json" } };
		}
	}

	std::string M365CopilotFormat::Prompt(const ChatRequest& request)
	{
		std::string text;
		if (!request.system.empty())
			text = "Instructions:\n" + request.system + "\n\n";
		for (const ChatMessage& message : request.messages)
		{
			if (message.content.empty())
				continue;
			const char* who = message.role == ChatRole::User ? "" : message.role == ChatRole::Assistant ? "Earlier answer:\n" : "Tool result:\n";
			text += who + message.content + "\n\n";
		}
		while (!text.empty() && text.back() == '\n')
			text.pop_back();
		return text;
	}

	HttpRequest M365CopilotFormat::CreateConversation(const ProviderSettings& settings, const std::string& token)
	{
		return { JoinUrl(settings.baseUrl, "copilot/conversations"), Headers(token), "{}", settings.timeoutSeconds };
	}

	HttpRequest M365CopilotFormat::Chat(const ProviderSettings& settings, const std::string& token, const std::string& conversationId,
		const std::string& text, const std::string& timeZone)
	{
		const Json body = { { "message", { { "text", text } } }, { "locationHint", { { "timeZone", timeZone } } } };
		return { JoinUrl(settings.baseUrl, "copilot/conversations/" + conversationId + "/chat"), Headers(token), body.dump(-1, ' ', false, Json::error_handler_t::replace),
			settings.timeoutSeconds };
	}

	ModelTurn M365CopilotFormat::Turn(const Json& response)
	{
		ModelTurn turn;
		const Json messages = response.is_object() ? response.value("messages", Json::array()) : Json::array();
		if (!messages.is_array() || messages.empty() || !messages.back().is_object())
		{
			turn.error = "M365 Copilot sent no answer";
			return turn;
		}
		turn.text = messages.back().value("text", "");
		turn.stopReason = "end_turn";
		return turn;
	}
}
