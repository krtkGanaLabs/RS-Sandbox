#include "RedSquirrelChatCompletions.h"

namespace redsquirrel
{
	namespace
	{
		// Input counts only the tokens that were not read from the cache, as with Anthropic.
		void ReadUsage(const Json& usage, TokenUsage& into)
		{
			if (!usage.is_object())
				return;
			const int prompt = usage.value("prompt_tokens", 0);
			const Json details = usage.value("prompt_tokens_details", Json::object());
			into.cacheRead = details.is_object() ? details.value("cached_tokens", 0) : 0;
			into.input = prompt - into.cacheRead;
			into.output = usage.value("completion_tokens", 0);
		}

		// Arguments are a JSON string; some local servers send the object itself.
		std::string ArgumentsText(const Json& arguments)
		{
			if (arguments.is_string())
				return arguments.get<std::string>();
			return arguments.is_null() ? std::string() : arguments.dump();
		}

		Json ParseArguments(const std::string& text, const std::string& toolName, std::string& error)
		{
			if (text.empty())
				return Json::object();
			Json arguments = Json::parse(text, nullptr, false);
			if (!arguments.is_discarded())
				return arguments;
			error = "The model sent arguments for " + toolName + " that are not JSON";
			return Json::object();
		}

		Json Message(const ChatMessage& message)
		{
			if (message.role == ChatRole::Tool)
				return { { "role", "tool" }, { "tool_call_id", message.toolCallId },
					{ "content", message.isError ? "Error: " + message.content : message.content } };
			if (message.role == ChatRole::User)
				return { { "role", "user" }, { "content", message.content } };

			Json assistant = { { "role", "assistant" } };
			assistant["content"] = message.content.empty() ? Json() : Json(message.content);
			if (!message.toolCalls.empty())
			{
				Json calls = Json::array();
				for (const ToolCall& call : message.toolCalls)
					calls.push_back({ { "id", call.id }, { "type", "function" },
						{ "function", { { "name", call.name }, { "arguments", call.arguments.dump(-1, ' ', false, Json::error_handler_t::replace) } } } });
				assistant["tool_calls"] = std::move(calls);
			}
			return assistant;
		}
	}

	Json ChatCompletionsFormat::Body(const ChatRequest& request, const ProviderSettings& settings)
	{
		Json messages = Json::array();
		if (!request.system.empty())
			messages.push_back({ { "role", "system" }, { "content", request.system } });
		for (const ChatMessage& message : request.messages)
			messages.push_back(Message(message));

		Json body = { { "model", settings.model }, { "max_tokens", request.maxTokens },
			{ "temperature", request.temperature }, { "messages", std::move(messages) } };
		if (!request.tools.empty())
		{
			Json tools = Json::array();
			for (const ToolSchema& tool : request.tools)
				tools.push_back({ { "type", "function" },
					{ "function", { { "name", tool.name }, { "description", tool.description }, { "parameters", tool.parameters } } } });
			body["tools"] = std::move(tools);
		}
		if (settings.stream)
		{
			body["stream"] = true;
			body["stream_options"] = { { "include_usage", true } };
		}
		return body;
	}

	HttpRequest ChatCompletionsFormat::Request(const ChatRequest& request, const ProviderSettings& settings, const std::string& apiKey)
	{
		HttpRequest http;
		http.url = JoinUrl(settings.baseUrl, "chat/completions");
		http.headers = { { "content-type", "application/json" } };
		if (!apiKey.empty())
			http.headers.push_back({ "authorization", "Bearer " + apiKey });
		http.body = Body(request, settings).dump(-1, ' ', false, Json::error_handler_t::replace);
		http.timeoutSeconds = settings.timeoutSeconds;
		return http;
	}

	ModelTurn ChatCompletionsFormat::Turn(const Json& response)
	{
		ModelTurn turn;
		const Json choices = response.value("choices", Json::array());
		if (!choices.empty())
		{
			const Json& choice = choices.front();
			const Json message = choice.value("message", Json::object());
			if (message.contains("content") && message["content"].is_string())
				turn.text = message["content"].get<std::string>();
			for (const Json& call : message.value("tool_calls", Json::array()))
			{
				const Json function = call.value("function", Json::object());
				const std::string name = function.value("name", "");
				turn.toolCalls.push_back({ call.value("id", ""), name,
					ParseArguments(ArgumentsText(function.value("arguments", Json())), name, turn.error) });
			}
			if (choice.contains("finish_reason") && choice["finish_reason"].is_string())
				turn.stopReason = choice["finish_reason"].get<std::string>();
		}
		ReadUsage(response.value("usage", Json()), turn.usage);
		return turn;
	}

	void ChatCompletionsFormat::Stream::Add(const Json& chunk, const TextHandler& onText)
	{
		if (chunk.contains("error"))
		{
			turn.error = "The model server stopped: " + chunk["error"].value("message", std::string("unknown error"));
			return;
		}
		ReadUsage(chunk.value("usage", Json()), turn.usage);   // the last chunk, with include_usage
		const Json choices = chunk.value("choices", Json::array());
		if (choices.empty())
			return;
		const Json& choice = choices.front();
		if (choice.contains("finish_reason") && choice["finish_reason"].is_string())
			turn.stopReason = choice["finish_reason"].get<std::string>();

		const Json delta = choice.value("delta", Json::object());
		if (delta.contains("content") && delta["content"].is_string())
		{
			const std::string text = delta["content"].get<std::string>();
			turn.text += text;
			if (onText && !text.empty())
				onText(text);
		}
		for (const Json& piece : delta.value("tool_calls", Json::array()))
		{
			const std::size_t index = piece.value("index", calls.size());
			if (calls.size() <= index)
				calls.resize(index + 1);
			PendingCall& pending = calls[index];
			if (piece.contains("id") && piece["id"].is_string())
				pending.call.id = piece["id"].get<std::string>();
			const Json function = piece.value("function", Json::object());
			if (function.contains("name") && function["name"].is_string())
				pending.call.name = function["name"].get<std::string>();
			pending.arguments += ArgumentsText(function.value("arguments", Json()));
		}
	}

	ModelTurn ChatCompletionsFormat::Stream::Finish()
	{
		for (PendingCall& pending : calls)
		{
			if (pending.call.name.empty())
				continue;
			pending.call.arguments = ParseArguments(pending.arguments, pending.call.name, turn.error);
			turn.toolCalls.push_back(std::move(pending.call));
		}
		calls.clear();
		return std::move(turn);
	}
}
