#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RSCore.h"
#include "RedSquirrelActivityLog.h"
#include "RedSquirrelChatOnce.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelSearch.h"

namespace redsquirrel
{
	// rs chat "<question>" [flow=Ask] [model=<name>] [timeout=300]: one question through a flow with its model
	// steps, the way the app runs it, for a person at a terminal, scripts and AnswerEval.
	struct CliChatOptions
	{
		std::string question;
		std::string flow = "Ask";
		std::string model;        // a provider name; empty: the flow's parts and the default
		int timeoutSeconds = 300;
		std::string error;
	};

	CliChatOptions ParseChatValues(const std::vector<std::string>& values);

	// The models the app would use: the saved list (Settings → Models), else the defaults. Empty when offline.
	std::vector<std::shared_ptr<const ChatProvider>> CliProviders(RSCore& core, std::shared_ptr<HttpTransport> transport);

	struct CliChatSources
	{
		RSCore& core;
		RepositoryRecord repository;
		std::filesystem::path root;
		std::filesystem::path dataFolder;
		const CommandRegistry& commands;
		CodeSearch& search;
		GraphQueries& graph;
		std::shared_ptr<ActivityLog> activity;
	};

	// Builds the chat like the app: the read-only code tools for agents, only read-only steps for flows (an
	// approval stops the run here; a person decides in the app), the team's and your flows. Runs one question.
	ChatOnceResult RunCliChat(const CliChatSources& sources, std::vector<std::shared_ptr<const ChatProvider>> providers,
		const CliChatOptions& options);
}
