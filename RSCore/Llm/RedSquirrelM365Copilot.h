#pragma once

#include <string>

#include "RedSquirrelChat.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	// Microsoft 365 Copilot through the Microsoft Graph Chat API (beta): create a conversation, then
	// chat in it. Text only: no tools, no system prompt, grounded in the person's own M365 content.
	// The key variable holds a delegated Entra access token for Microsoft Graph, e.g. from
	// "az account get-access-token --resource https://graph.microsoft.com". Pure functions.
	struct M365CopilotFormat
	{
		// The whole request as one message: the instructions first, then the conversation.
		static std::string Prompt(const ChatRequest& request);
		static HttpRequest CreateConversation(const ProviderSettings& settings, const std::string& token);
		static HttpRequest Chat(const ProviderSettings& settings, const std::string& token, const std::string& conversationId,
			const std::string& text, const std::string& timeZone);
		// The reply: the text of the last message.
		static ModelTurn Turn(const Json& response);
	};
}
