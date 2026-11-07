#pragma once

#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	// The chat completions wire format (/chat/completions), spoken by Copilot-style endpoints, local
	// servers (llama.cpp server) and most other model servers. Pure functions, so tests need no network.
	struct ChatCompletionsFormat
	{
		static HttpRequest Request(const ChatRequest& request, const ProviderSettings& settings, const std::string& apiKey);
		static Json Body(const ChatRequest& request, const ProviderSettings& settings);
		static ModelTurn Turn(const Json& response);   // a reply that was not streamed

		// Collects one streamed reply from its chunks.
		class Stream
		{
		public:
			void Add(const Json& chunk, const TextHandler& onText);
			ModelTurn Finish();

		private:
			struct PendingCall
			{
				ToolCall call;
				std::string arguments;   // a JSON string that arrives in pieces
			};
			std::vector<PendingCall> calls;   // by the chunk's tool call index
			ModelTurn turn;
		};
	};
}
