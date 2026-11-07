#include "RedSquirrelProvider.h"

#include <cstdlib>
#include <utility>

#include "RedSquirrelAnthropic.h"
#include "RedSquirrelChatCompletions.h"
#include "RedSquirrelM365Copilot.h"

namespace redsquirrel
{
	namespace
	{
		ModelTurn Failed(std::string reason)
		{
			ModelTurn turn;
			turn.error = std::move(reason);
			return turn;
		}
	}

	std::string ReadEnvironment(const std::string& name)
	{
		if (name.empty())
			return {};
#ifdef _WIN32
		char* value = nullptr;
		std::size_t length = 0;
		if (_dupenv_s(&value, &length, name.c_str()) != 0 || value == nullptr)
			return {};
		std::string text(value);
		std::free(value);
		return text;
#else
		const char* value = std::getenv(name.c_str());
		return value != nullptr ? std::string(value) : std::string();
#endif
	}

	std::string ErrorFromReply(int status, const std::string& body)
	{
		std::string message;
		const Json reply = Json::parse(body, nullptr, false);
		if (reply.is_object() && reply.contains("error"))
		{
			const Json& error = reply["error"];
			if (error.is_object() && error.contains("message") && error["message"].is_string())
				message = error["message"].get<std::string>();
			else if (error.is_string())
				message = error.get<std::string>();
		}
		if (message.empty())
			message = body.substr(0, 300);
		return ("The model server answered " + std::to_string(status) + (message.empty() ? "" : ": " + message));
	}

	ChatProvider::ChatProvider(ProviderSettings settings, std::shared_ptr<HttpTransport> transport)
		: settings(std::move(settings)), transport(std::move(transport))
	{
	}

	ModelTurn ChatProvider::Complete(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const
	{
		if (!transport)
			return Failed("No transport for " + settings.name);
		if (settings.kind == ProviderKind::Anthropic)
			return CompleteWith<AnthropicFormat>(request, onText, cancel);
		if (settings.kind == ProviderKind::M365Copilot)
			return CompleteWithM365(request, onText, cancel);
		return CompleteWith<ChatCompletionsFormat>(request, onText, cancel);
	}

	ModelTurn ChatProvider::CompleteWithM365(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const
	{
		const std::string token = ReadEnvironment(settings.apiKeyEnv);
		if (token.empty())
			return Failed("Set the environment variable " + (settings.apiKeyEnv.empty() ? std::string("for the token") : settings.apiKeyEnv) +
				" to a Microsoft Graph access token for " + settings.name);
		const RetryPolicy retries{ settings.maxRetries, 1.0 };
		const HttpResponse created = PostWithRetries(*transport, M365CopilotFormat::CreateConversation(settings, token), nullptr, cancel, retries);
		if (!created.error.empty() || created.status < 200 || created.status >= 300)
			return Failed(created.error.empty() ? ErrorFromReply(created.status, created.body) : created.error);
		const Json conversation = Json::parse(created.body, nullptr, false);
		const std::string conversationId = conversation.is_object() ? conversation.value("id", "") : std::string();
		if (conversationId.empty())
			return Failed("M365 Copilot did not start a conversation");
		const std::string zone = ReadEnvironment("TZ");   // where "tomorrow" is; UTC unless the machine says
		const HttpResponse answered = PostWithRetries(*transport,
			M365CopilotFormat::Chat(settings, token, conversationId, M365CopilotFormat::Prompt(request), zone.empty() ? "UTC" : zone), nullptr,
			cancel, retries);
		if (!answered.error.empty() || answered.status < 200 || answered.status >= 300)
			return Failed(answered.error.empty() ? ErrorFromReply(answered.status, answered.body) : answered.error);
		ModelTurn turn = M365CopilotFormat::Turn(Json::parse(answered.body, nullptr, false));
		if (turn.error.empty() && onText)
			onText(turn.text);   // no streaming here: the whole answer at once
		return turn;
	}

	template <typename Format>
	ModelTurn ChatProvider::CompleteWith(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const
	{
		const std::string apiKey = ReadEnvironment(settings.apiKeyEnv);
		if (!settings.apiKeyEnv.empty() && apiKey.empty())
			return Failed("Set the environment variable " + settings.apiKeyEnv + " to the API key for " + settings.name);

		const HttpRequest http = Format::Request(request, settings, apiKey);
		const RetryPolicy retries{ settings.maxRetries, 1.0 };

		typename Format::Stream stream;
		SseReader reader;
		std::string streamError;
		ChunkHandler onChunk;
		if (settings.stream)
		{
			onChunk = [&](std::string_view chunk)
			{
				reader.Feed(chunk, [&](std::string_view data)
				{
					const Json event = Json::parse(data, nullptr, false);
					if (event.is_discarded())
						return;
					try
					{
						stream.Add(event, onText);
					}
					catch (const Json::exception& problem)
					{
						streamError = std::string("The model server sent an event that could not be read: ") + problem.what();
					}
				});
				return (streamError.empty() && (cancel == nullptr || !cancel->load(std::memory_order_acquire)));
			};
		}

		const HttpResponse response = PostWithRetries(*transport, http, onChunk, cancel, retries);
		if (cancel != nullptr && cancel->load(std::memory_order_acquire))
			return Failed("Cancelled");
		if (!response.error.empty())
			return Failed(response.error);
		if (response.status < 200 || response.status >= 300)
			return Failed(ErrorFromReply(response.status, response.body));
		if (!streamError.empty())
			return Failed(streamError);

		if (settings.stream)
			return stream.Finish();

		const Json reply = Json::parse(response.body, nullptr, false);
		if (!reply.is_object())
			return Failed("The model server sent a reply that is not JSON");
		try
		{
			return Format::Turn(reply);
		}
		catch (const Json::exception& problem)
		{
			return Failed(std::string("The model server sent a reply that could not be read: ") + problem.what());
		}
	}
}
