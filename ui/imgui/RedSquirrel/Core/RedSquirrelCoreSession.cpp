#include "RedSquirrelCoreSession.h"

#include <system_error>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	RedSquirrelCoreSession::~RedSquirrelCoreSession()
	{
		Close();
		if (startedCore)
			RSCore::Instance().Stop();
	}

	void RedSquirrelCoreSession::Close()
	{
		chat.reset();   // first: stops the runs while their tools and models still exist
		providers.clear();
		flows.reset();
		registry.reset();
		tools.reset();
		commands.reset();
		graph.reset();
		search.reset();
		repository = {};
		root.clear();
	}

	bool RedSquirrelCoreSession::Open(const std::filesystem::path& folder, std::string& error, const CoreSettings& settings)
	{
		std::error_code fileError;
		const std::filesystem::path canonical = std::filesystem::weakly_canonical(folder, fileError);
		if (fileError || !std::filesystem::is_directory(canonical, fileError))
		{
			error = "Not a folder: " + ToUtf8(folder);
			return false;
		}
		if (IsOpen() && canonical == root)
			return true;
		Close();

		RSCore& core = RSCore::Instance();
		if (!core.IsRunning())
		{
			core.Start(settings);
			startedCore = true;
		}
		root = canonical;
		repository = core.Repositories().Upsert(ToUtf8(root.filename()), ToUtf8(root));
		core.Indexing().Start(repository.id);   // in the background; the chat works on what is there
		core.Indexing().Watch(repository.id);

		const CoreSettings& active = core.Settings();
		const std::filesystem::path dataFolder = active.storage.databaseFile.parent_path();
		search = std::make_unique<CodeSearch>(core.GetDatabase(), core.Files(), core.Symbols());
		graph = std::make_unique<GraphQueries>(core.GetDatabase(), active.retrieval.minEdgeConfidence);
		commands = std::make_unique<CommandRegistry>(CommandScope{ repository.id, root }, std::make_shared<ActivityLog>(dataFolder / "Activity"));
		AddCodeCommands(*commands, { *search, *graph, core.Files(), core.Symbols(), repository.id, root, active.retrieval.chunkContextLines });
		tools = std::make_shared<ToolRegistry>();
		AddCommandTools(*tools, *commands, CodeCommandNames(), { "agent", CommandTier::Navigate, {}, {} });

		registry = std::make_unique<FlowRegistry>();
		RegisterAgentNodes(*registry);
		flows = std::make_unique<FlowLibrary>(*registry, root / active.index.sharedIndexFolder / "flows", dataFolder / "Flows");

		std::shared_ptr<HttpTransport> transport(MakeSystemTransport());
		for (const ProviderSettings& provider : active.providers)
			providers.push_back(std::make_shared<ChatProvider>(provider, transport));

		chat = std::make_unique<ChatService>(ChatSetup{ repository.id, root, core.Conversations(), core.FlowRuns(), *flows,
			{ *search, *graph, core.Files(), core.Symbols(), active.retrieval, nullptr }, providers, tools });
		return true;
	}

	std::vector<std::string> RedSquirrelCoreSession::ProviderNames() const
	{
		std::vector<std::string> names;
		for (const std::shared_ptr<const ChatProvider>& provider : providers)
			names.push_back(provider->Settings().name);
		return names;
	}
}
