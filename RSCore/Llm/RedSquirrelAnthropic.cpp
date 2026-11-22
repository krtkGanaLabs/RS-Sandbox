#include "RedSquirrelAnthropic.h"

namespace redsquirrel
{
	namespace
	{
		const Json Ephemeral = { { "type", "ephemeral" } };

		// Usage fields arrive at the start and again at the end; later values replace earlier ones.
		void ReadUsage(const Json& usage, TokenUsage& into)
		{
			if (!usage.is_object())
				return;
			into.input = usage.value("input_tokens", into.input);
			into.output = usage.value("output_tokens", into.output);
			into.cacheWrite = usage.value("cache_creation_input_tokens", into.cacheWrite);
			into.cacheRead = usage.value("cache_read_input_tokens", into.cacheRead);
		}

		Json MessageBlocks(const ChatMessage& message)
		{
			Json blocks = Json::array();
			if (message.role == ChatRole::Tool)
			{
				blocks.push_back({ { "type", "tool_result" }, { "tool_use_id", message.toolCallId },
					{ "content", message.content }, { "is_error", message.isError } });
				return blocks;
			}
			if (!message.content.empty())
				blocks.push_back({ { "type", "text" }, { "text", message.content } });
			for (const ToolCall& call : message.toolCalls)
				blocks.push_back({ { "type", "tool_use" }, { "id", call.id }, { "name", call.name }, { "input", call.arguments } });
			return blocks;
		}
	}

	Json AnthropicFormat::Body(const ChatRequest& request, const ProviderSettings& settings)
	{
		Json body = { { "model", settings.model }, { "max_tokens", request.maxTokens }, { "temperature", request.temperature } };
		if (!request.system.empty())
		{
			Json system = { { "type", "text" }, { "text", request.system } };
			if (settings.cachePrompt)
				system["cache_control"] = Ephemeral;
			body["system"] = Json::array({ system });
		}

		// Roles must alternate, so tool results that follow each other share one user message.
		Json messages = Json::array();
		for (const ChatMessage& message : request.messages)
		{
			const std::string role = message.role == ChatRole::Assistant ? "assistant" : "user";
			Json blocks = MessageBlocks(message);
			if (!messages.empty() && messages.back()["role"] == role)
			{
				for (Json& block : blocks)
					messages.back()["content"].push_back(std::move(block));
				continue;
			}
			messages.push_back({ { "role", role }, { "content", std::move(blocks) } });
		}
		body["messages"] = std::move(messages);

		if (!request.tools.empty())
		{
			Json tools = Json::array();
			for (const ToolSchema& tool : request.tools)
				tools.push_back({ { "name", tool.name }, { "description", tool.description }, { "input_schema", tool.parameters } });
			if (settings.cachePrompt)
				tools.back()["cache_control"] = Ephemeral;   // caches every tool before it as well
			body["tools"] = std::move(tools);
		}
		if (settings.stream)
			body["stream"] = true;
		return body;
	}

	HttpRequest AnthropicFormat::Request(const ChatRequest& request, const ProviderSettings& settings, const std::string& apiKey)
	{
		HttpRequest http;
		http.url = JoinUrl(settings.baseUrl, "v1/messages");
		http.headers = { { "content-type", "application/json" }, { "anthropic-version", "2023-06-01" }, { "x-api-key", apiKey } };
		http.body = Body(request, settings).dump(-1, ' ', false, Json::error_handler_t::replace);
		http.timeoutSeconds = settings.timeoutSeconds;
		return http;
	}

	ModelTurn AnthropicFormat::Turn(const Json& response)
	{
		ModelTurn turn;
		for (const Json& block : response.value("content", Json::array()))
		{
			const std::string type = block.value("type", "");
			if (type == "text")
				turn.text += block.value("text", "");
			else if (type == "tool_use")
				turn.toolCalls.push_back({ block.value("id", ""), block.value("name", ""), block.value("input", Json::object()) });
		}
		turn.stopReason = response.value("stop_reason", "");
		ReadUsage(response.value("usage", Json()), turn.usage);
		return turn;
	}

	void AnthropicFormat::Stream::Add(const Json& event, const TextHandler& onText)
	{
		const std::string type = event.value("type", "");
		if (type == "message_start")
		{
			ReadUsage(event.value("message", Json::object()).value("usage", Json()), turn.usage);
		}
		else if (type == "content_block_start")
		{
			const std::size_t index = event.value("index", std::size_t{ 0 });
			if (blocks.size() <= index)
				blocks.resize(index + 1);
			const Json& block = event.at("content_block");
			if (block.value("type", "") == "tool_use")
			{
				blocks[index].isTool = true;
				blocks[index].call.id = block.value("id", "");
				blocks[index].call.name = block.value("name", "");
			}
		}
		else if (type == "content_block_delta")
		{
			const std::size_t index = event.value("index", std::size_t{ 0 });
			const Json& delta = event.at("delta");
			const std::string deltaType = delta.value("type", "");
			if (deltaType == "text_delta")
			{
				const std::string text = delta.value("text", "");
				turn.text += text;
				if (onText)
					onText(text);
			}
			else if (deltaType == "input_json_delta" && index < blocks.size())
			{
				blocks[index].arguments += delta.value("partial_json", "");
			}
		}
		else if (type == "message_delta")
		{
			turn.stopReason = event.value("delta", Json::object()).value("stop_reason", turn.stopReason);
			ReadUsage(event.value("usage", Json()), turn.usage);
		}
		else if (type == "error")
		{
			turn.error = "The model server stopped: " + event.value("error", Json::object()).value("message", std::string("unknown error"));
		}
	}

	ModelTurn AnthropicFormat::Stream::Finish()
	{
		for (Block& block : blocks)
		{
			if (!block.isTool)
				continue;
			if (!block.arguments.empty())
			{
				block.call.arguments = Json::parse(block.arguments, nullptr, false);
				if (block.call.arguments.is_discarded())
				{
					turn.error = "The model sent arguments for " + block.call.name + " that are not JSON";
					block.call.arguments = Json::object();
				}
			}
			turn.toolCalls.push_back(std::move(block.call));
		}
		blocks.clear();
		return std::move(turn);
	}
}
