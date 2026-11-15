#pragma once

// A stand-in for llama-server that lives in the process: no socket, no model. It answers /health and streams canned, deterministic
// chat completions at a fixed pace, behind the same HttpTransport and LocalModelBackend interfaces as the real thing. The acceptance
// walk (do "model.fake_server") and the tests use it; the real model is checked by hand.

#include <atomic>
#include <memory>
#include <string>

#include "RedSquirrelHttp.h"
#include "RedSquirrelLocalModelManager.h"

namespace redsquirrel
{
	class FakeLlamaServer
	{
	public:
		struct Options
		{
			int loadMillis = 1200;   // from Start to listening
			int tokenMillis = 40;    // between two streamed words
		};
		FakeLlamaServer() = default;
		explicit FakeLlamaServer(Options options) : options(options) {}

		const Options options{};
		std::atomic<bool> alive{ false };
		std::atomic<int> port{ 0 };
		std::atomic<int> requests{ 0 };

		// The deterministic answer for a question (matched on words in it), the same text every time.
		static std::string CannedAnswer(const std::string& question);
	};

	std::unique_ptr<LocalModelBackend> MakeFakeLlamaBackend(std::shared_ptr<FakeLlamaServer> server);
	std::shared_ptr<HttpTransport> MakeFakeLlamaTransport(std::shared_ptr<FakeLlamaServer> server);
}
