#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	using Json = nlohmann::json;

	// Vendor-neutral conversation types. A provider turns them into its own wire format and back;
	// nothing outside Llm/ sees a vendor format.
	struct ToolCall
	{
		std::string id;
		std::string name;
		Json arguments = Json::object();
	};

	enum class ChatRole { User, Assistant, Tool };

	struct ChatMessage
	{
		ChatRole role = ChatRole::User;
		std::string content;
		std::vector<ToolCall> toolCalls;   // an assistant turn that calls tools
		std::string toolCallId;            // a tool result answers one call
		bool isError = false;              // a tool result that failed
	};

	// What the model is told about a tool; parameters is a JSON schema.
	struct ToolSchema
	{
		std::string name;
		std::string description;
		Json parameters = Json::object();
	};

	struct TokenUsage
	{
		int input = 0;
		int output = 0;
		int cacheWrite = 0;
		int cacheRead = 0;
	};

	struct ChatRequest
	{
		std::string system;   // kept apart so the stable prefix stays identical between turns and can be cached
		std::vector<ChatMessage> messages;
		std::vector<ToolSchema> tools;
		int maxTokens = 2048;
		double temperature = 0.2;
	};

	// Receives the model's text while it is written.
	using TextHandler = std::function<void(std::string_view text)>;

	struct ModelTurn
	{
		std::string text;
		std::vector<ToolCall> toolCalls;
		std::string stopReason;   // the provider's own value, for traces
		TokenUsage usage;
		std::string error;        // empty on success
	};
}
