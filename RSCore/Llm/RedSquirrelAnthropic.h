#pragma once

#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	// The Anthropic Messages API (/v1/messages). Pure functions, so tests check them without a network.
	struct AnthropicFormat
	{
		static HttpRequest Request(const ChatRequest& request, const ProviderSettings& settings, const std::string& apiKey);
		static Json Body(const ChatRequest& request, const ProviderSettings& settings);
		static ModelTurn Turn(const Json& response);   // a reply that was not streamed

		// Collects one streamed reply from its events.
		class Stream
		{
		public:
			void Add(const Json& event, const TextHandler& onText);
			ModelTurn Finish();

		private:
			struct Block
			{
				bool isTool = false;
				ToolCall call;
				std::string arguments;   // the tool input as it arrives, in JSON pieces
			};
			std::vector<Block> blocks;   // by the event's content block index
			ModelTurn turn;
		};
	};
}
