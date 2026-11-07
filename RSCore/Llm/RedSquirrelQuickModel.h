#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelProvider.h"

namespace redsquirrel
{
	// Short, optional tasks for a fast model, usually a local one: a title, a commit message, which flow
	// fits a message. Each has a time budget and gives nothing rather than make anyone wait; the
	// caller then uses its own rule, so RedSquirrel works the same without it. Blocks for at most
	// the budget: call it off the UI thread. Safe from several threads.
	class QuickModel
	{
	public:
		QuickModel(ProviderSettings settings, std::shared_ptr<HttpTransport> transport,
			std::chrono::milliseconds budget = std::chrono::milliseconds(2500));

		// The model's one-line answer, or nothing when it failed or ran out of time.
		std::optional<std::string> Ask(const std::string& instructions, const std::string& text, int maxTokens = 48) const;

		std::string Title(const std::string& question) const;
		std::string CommitMessage(const std::string& summary, const std::vector<std::string>& files) const;
		std::string ChooseFlow(const std::string& message) const;   // "Ask" or "Build"
		const std::string& Name() const { return name; }

	private:
		ChatProvider provider;
		std::string name;
	};

	// The rules used when there is no quick model, or it gave nothing usable.
	std::string TitleFallback(const std::string& question);
	std::string FlowByKeywords(const std::string& message);

	// The quick model a session uses now; set from the UI thread, read from any thread (flows apply diffs).
	class QuickModelHolder
	{
	public:
		void Set(std::shared_ptr<const QuickModel> model);
		std::shared_ptr<const QuickModel> Get() const;

	private:
		mutable std::mutex mutex;
		std::shared_ptr<const QuickModel> model;
	};
}
