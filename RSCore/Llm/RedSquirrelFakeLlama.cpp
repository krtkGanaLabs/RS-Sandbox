#include "RedSquirrelFakeLlama.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <chrono>
#include <sstream>
#include <thread>
#include <vector>

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool Has(const std::string& text, const char* part)
		{
			return text.find(part) != std::string::npos;
		}

		// Sleeps in short slices; false when cancelled or the server went away.
		bool Wait(int millis, const FakeLlamaServer& server, const std::atomic<bool>* cancel)
		{
			for (int waited = 0; waited < millis; waited += 10)
			{
				if ((cancel != nullptr && cancel->load(std::memory_order_acquire)) || !server.alive.load())
					return false;
				std::this_thread::sleep_for(std::chrono::milliseconds((std::min)(10, millis - waited)));
			}
			return true;
		}

		class FakeBackend : public LocalModelBackend
		{
		public:
			explicit FakeBackend(std::shared_ptr<FakeLlamaServer> server) : server(std::move(server)) {}

			bool Start(const LocalModelSettings& settings, std::string& error, const std::atomic<bool>& cancel) override
			{
				server->alive = false;
				if (error = LocalModelProblem(settings); !error.empty())
					return false;
				server->port = settings.port;
				for (int waited = 0; waited < server->options.loadMillis; waited += 10)
				{
					if (cancel.load(std::memory_order_acquire))
					{
						error = "Stopped while the model was loading";
						return false;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}
				server->alive = true;
				return true;
			}
			void Stop() override { server->alive = false; }
			bool Alive() const override { return server->alive.load(); }
			void Crash() override { server->alive = false; }

		private:
			std::shared_ptr<FakeLlamaServer> server;
		};

		class FakeTransport : public HttpTransport
		{
		public:
			explicit FakeTransport(std::shared_ptr<FakeLlamaServer> server) : server(std::move(server)) {}

			HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
			{
				++server->requests;
				// http://127.0.0.1:<port>/<path>
				const std::size_t hostStart = request.url.find("://");
				const std::size_t pathStart = hostStart == std::string::npos ? std::string::npos : request.url.find('/', hostStart + 3);
				const std::string authority = hostStart == std::string::npos ? std::string()
					: request.url.substr(hostStart + 3, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart - 3);
				const std::string path = pathStart == std::string::npos ? std::string("/") : request.url.substr(pathStart);
				const std::size_t colon = authority.find(':');
				const int port = colon == std::string::npos ? 80 : std::atoi(authority.c_str() + colon + 1);
				if (!server->alive.load() || port != server->port.load())
					return { 0, {}, "could not connect" };
				if (path == "/health")
					return { 200, "{\"status\":\"ok\"}", {} };
				if (path.find("/chat/completions") == std::string::npos)
					return { 404, "{\"error\":{\"message\":\"not found\"}}", {} };

				const Json body = Json::parse(request.body, nullptr, false);
				std::string question;
				if (body.is_object())
					for (const Json& message : body.value("messages", Json::array()))
						if (message.value("role", std::string()) == "user" && message.contains("content") && message["content"].is_string())
							question = message["content"].get<std::string>();
				const std::string answer = FakeLlamaServer::CannedAnswer(question);
				std::vector<std::string> words;
				std::istringstream reader(answer);
				for (std::string word; reader >> word;)
					words.push_back(word);
				const int promptTokens = static_cast<int>(std::count(question.begin(), question.end(), ' ')) + 1;

				if (!onChunk)
				{
					Json reply = { { "choices", Json::array({ { { "message", { { "role", "assistant" }, { "content", answer } } }, { "finish_reason", "stop" } } }) },
						{ "usage", { { "prompt_tokens", promptTokens }, { "completion_tokens", static_cast<int>(words.size()) } } } };
					return { 200, reply.dump(), {} };
				}
				const auto send = [&](const Json& event) { return onChunk("data: " + event.dump() + "\n\n"); };
				for (std::size_t index = 0; index < words.size(); ++index)
				{
					if (!Wait(server->options.tokenMillis, *server, cancel))
						return { 200, {}, server->alive.load() ? "cancelled" : "connection lost" };
					const std::string piece = words[index] + (index + 1 < words.size() ? " " : "");
					if (!send({ { "choices", Json::array({ { { "index", 0 }, { "delta", { { "content", piece } } } } }) } }))
						return { 200, {}, {} };
				}
				send({ { "choices", Json::array({ { { "index", 0 }, { "delta", Json::object() }, { "finish_reason", "stop" } } }) } });
				send({ { "choices", Json::array() }, { "usage", { { "prompt_tokens", promptTokens }, { "completion_tokens", static_cast<int>(words.size()) } } } });
				onChunk("data: [DONE]\n\n");
				return { 200, {}, {} };
			}

		private:
			std::shared_ptr<FakeLlamaServer> server;
		};
	}

	std::string FakeLlamaServer::CannedAnswer(const std::string& question)
	{
		const std::string text = Lower(question);
		if (Has(text, "batch is decoded"))
			return "A batch is decoded in steps. First llama_decode checks the batch and splits it into smaller ubatches. Then it builds the compute graph "
				"for the context and runs that graph on the backend. Then it copies the logits out of the output buffer. Then it moves the KV cache on by "
				"the number of tokens that were decoded. At the end it returns zero, or a positive number when no KV slot was free for the batch.";
		if (Has(text, "review finding. explain it"))
		{
			// Uses only names that the prompt itself holds: the rule and the file.
			const auto after = [&](const std::string& label)
			{
				const std::size_t at = question.find(label);
				if (at == std::string::npos)
					return std::string();
				const std::size_t from = at + label.size();
				return question.substr(from, question.find('\n', from) - from);
			};
			const std::string rule = after("Rule: ");
			const std::string file = after("File: ");
			const std::string severity = Lower(after("Severity: "));
			return std::string(severity == "error" ? "1" : (severity == "note" ? "3" : "2")) + " | The rule " + rule + " is broken at " + file + ", so the author should look at it.";
		}
		if (Has(text, "llama_decode"))
			return "llama_decode runs one batch of tokens through the model and writes the logits for the next token. It returns zero when the whole batch was decoded.";
		if (Has(text, "llama_batch"))
			return "llama_batch holds the input of one decode call: the token ids, the pos of each token, the seq_id of each token and a flag that asks for logits.";
		if (Has(text, "frees") && Has(text, "llama_context"))
			return "llama_free releases a llama_context. Newer code can also call llama_context_destroy to do the same.";
		return "This is a stand-in model. It only knows a few questions about llama.cpp.";
	}

	std::unique_ptr<LocalModelBackend> MakeFakeLlamaBackend(std::shared_ptr<FakeLlamaServer> server)
	{
		return std::make_unique<FakeBackend>(std::move(server));
	}

	std::shared_ptr<HttpTransport> MakeFakeLlamaTransport(std::shared_ptr<FakeLlamaServer> server)
	{
		return std::make_shared<FakeTransport>(std::move(server));
	}
}
