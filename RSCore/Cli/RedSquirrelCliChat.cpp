#include "RedSquirrelCliChat.h"

#include <cstdlib>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelProviderConfig.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	CliChatOptions ParseChatValues(const std::vector<std::string>& values)
	{
		CliChatOptions options;
		for (const std::string& value : values)
		{
			const std::size_t equals = value.find('=');
			const std::string name = equals == std::string::npos ? std::string() : value.substr(0, equals);
			if (name == "flow")
				options.flow = value.substr(equals + 1);
			else if (name == "model")
				options.model = value.substr(equals + 1);
			else if (name == "timeout")
			{
				const int seconds = std::atoi(value.c_str() + equals + 1);
				if (seconds <= 0)
					options.error = "timeout is a number of seconds";
				options.timeoutSeconds = seconds;
			}
			else
				options.question += (options.question.empty() ? "" : " ") + value;   // the words of the question
		}
		if (options.question.empty() && options.error.empty())
			options.error = "Ask something: rs chat \"Who calls Axis::Home?\" [flow=Ask] [model=<name>] [timeout=300]";
		return options;
	}

	std::vector<std::shared_ptr<const ChatProvider>> CliProviders(RSCore& core, std::shared_ptr<HttpTransport> transport)
	{
		std::vector<std::shared_ptr<const ChatProvider>> providers;
		if (ReadSetting(core.AppConfig(), "model_mode") != "connected")
			return providers;   // offline: nothing leaves this PC
		std::vector<ProviderSettings> settings = core.Settings().providers;
		if (const std::optional<std::string> saved = core.AppConfig().Get("providers"))
		{
			const Json rows = Json::parse(*saved, nullptr, false);
			ProvidersFromJson(rows, settings);   // an unusable list leaves the defaults
		}
		for (const ProviderSettings& provider : settings)
			providers.push_back(std::make_shared<ChatProvider>(provider, transport));
		return providers;
	}

	ChatOnceResult RunCliChat(const CliChatSources& sources, std::vector<std::shared_ptr<const ChatProvider>> providers,
		const CliChatOptions& options)
	{
		// What agents may call: the code tools and the views the app gives them, those this build has.
		std::vector<std::string> agentTools = CodeCommandNames();
		for (const char* name : { "explain_view", "review_changes", "change_set" })
			if (sources.commands.Find(name) != nullptr)
				agentTools.push_back(name);
		auto tools = std::make_shared<ToolRegistry>();
		AddCommandTools(*tools, sources.commands, agentTools, { "cli:agent", CommandTier::Navigate, {}, {} });

		// What Tool steps may run: read-only commands only. Nothing is changed from a terminal run.
		std::vector<std::string> flowTools;
		for (const Command* command : sources.commands.List())
			if (command->tier == CommandTier::Navigate && command->area != "remote" && command->area != "ui")
				flowTools.push_back(command->name);
		auto actions = std::make_shared<ToolRegistry>();
		AddCommandTools(*actions, sources.commands, flowTools, { "cli:flow", CommandTier::Navigate, {}, {} });

		FlowRegistry registry;
		RegisterAgentNodes(registry);
		const FlowLibrary flows(registry, sources.root / sources.core.Settings().index.sharedIndexFolder / "flows", sources.dataFolder / "Flows");

		ChatService chat(ChatSetup{ sources.repository.id, sources.root, sources.core.Conversations(), sources.core.FlowRuns(), flows,
			{ sources.search, sources.graph, sources.core.Files(), sources.core.Symbols(), sources.core.Settings().retrieval, nullptr },
			std::move(providers), tools, actions, 3000, sources.activity, &sources.commands, "cli:flow" });
		chat.SetModelParts({ { "small", ReadSetting(sources.core.AppConfig(), "quick_model") }, { "standard", std::string() },
			{ "strong", ReadSetting(sources.core.AppConfig(), "strong_model") } });

		const ConversationRecord conversation = sources.core.Conversations().Create(sources.repository.id,
			"rs chat: " + options.question.substr(0, 60));
		return RunChatOnce(chat, conversation.id, options.flow, options.question, options.model, std::chrono::seconds(options.timeoutSeconds));
	}
}
