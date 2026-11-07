#pragma once

#include <atomic>
#include <memory>
#include <string>

#include "RedSquirrelChat.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	// One model endpoint behind the neutral chat types. Complete blocks, so it runs on the agent's
	// thread, never the UI thread. Safe to call from several threads when the transport is.
	class ChatProvider
	{
	public:
		ChatProvider(ProviderSettings settings, std::shared_ptr<HttpTransport> transport);

		// onText receives the text while it is written (when streaming); cancel stops between pieces.
		ModelTurn Complete(const ChatRequest& request, const TextHandler& onText = nullptr, const std::atomic<bool>* cancel = nullptr) const;

		const ProviderSettings& Settings() const { return settings; }

	private:
		ModelTurn CompleteWithM365(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const;
		template <typename Format>
		ModelTurn CompleteWith(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const;

		ProviderSettings settings;
		std::shared_ptr<HttpTransport> transport;
	};

	// The value of an environment variable, empty when it is not set.
	std::string ReadEnvironment(const std::string& name);

	// A readable reason from a failed reply: the server's own message when it sent one.
	std::string ErrorFromReply(int status, const std::string& body);
}
