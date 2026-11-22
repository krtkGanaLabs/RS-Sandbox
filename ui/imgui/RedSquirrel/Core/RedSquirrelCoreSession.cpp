#include "RedSquirrelCoreSession.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <string>
#include <utility>
#include "RedSquirrelFlowCommands.h"
#include "RedSquirrelLatestWins.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelGearWalk.h"

#include <filesystem>
#include <system_error>

#include "RedSquirrelAdoCommands.h"
#include "RedSquirrelAdoRecorded.h"
#include "RedSquirrelLibraryCommands.h"
#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "RedSquirrelTestCommands.h"
#endif
#include "RedSquirrelGitCommands.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelReplayCommands.h"
#include "RedSquirrelMemoryCommands.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelSettingsCommands.h"
#include "RedSquirrelAtlasCommands.h"
#include "RedSquirrelAgentCommands.h"
#include "RedSquirrelPrContextCommands.h"
#include "RedSquirrelStaticCommands.h"
#include "RedSquirrelStoryCommands.h"
#include "RedSquirrelViewCommands.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelProviderConfig.h"

namespace redsquirrel
{
	// What the opening thread builds: a whole session of its own, which TakeOpened swaps in when the person still wants it.
	struct RedSquirrelCoreSession::OpenWorker
	{
		struct Outcome
		{
			std::unique_ptr<RedSquirrelCoreSession> staged;
			OpenReport report;
		};
		LatestWinsWorker<Outcome> worker;
	};

	RedSquirrelCoreSession::RedSquirrelCoreSession() = default;

	RedSquirrelCoreSession::~RedSquirrelCoreSession()
	{
		adoOpenTarget->store(nullptr);   // an Azure DevOps answer still on its way finds nobody
		openWorker.reset();   // waits for the opening thread: it reads this session's shared parts
		for (std::future<void>& teardown : reaping)
			if (teardown.valid())
				teardown.wait();   // exit: every replaced session is gone before the core stops
		CloseState();
		if (startedCore || startedCoreByOpen.load())
			RSCore::Instance().Stop();
	}

	std::vector<FlowEntry> RedSquirrelCoreSession::Flows() const
	{
		if (flows == nullptr)
			return {};
		const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		long long asked = flowListAskedAt.load();
		if (now - asked >= 500 && flowListAskedAt.compare_exchange_strong(asked, now))
			flowList.Request([files = flows, files_registry = registry]
			{
				(void)files_registry;   // keeps the node types the flows point into alive while listing
				return std::make_shared<const std::vector<FlowEntry>>(files->List());
			});
		const std::shared_ptr<const std::vector<FlowEntry>> listed = flowList.Get();
		return (listed != nullptr ? *listed : std::vector<FlowEntry>());
	}

	void RedSquirrelCoreSession::Close()
	{
		if (openWorker)
		{
			openWorker->worker.Cancel();
			openWorker->worker.WaitIdle();
			(void)openWorker->worker.Take();
		}
		loading.store(false);
		requestedRoot.clear();
		CloseState();
	}

	void RedSquirrelCoreSession::CloseState()
	{
		adoSync.reset();          // its worker stops before the reader and the store go
		adoReader->Set(nullptr);
		adoStore.reset();
		chat.reset();   // first: stops the runs while their tools and models still exist
		providers.clear();
		flowList.Wait();   // a listing in flight still reads the old flows
		flowList.Publish(std::make_shared<const std::vector<FlowEntry>>());
		flows.reset();
		registry.reset();
		actions.reset();
		tools.reset();
		commands.reset();
		remoteClients.clear();   // after the commands that call them
		graph.reset();
		search.reset();
		repository = {};
		root.clear();
	}

	bool RedSquirrelCoreSession::Open(const std::filesystem::path& folder, std::string& error, const CoreSettings& settings)
	{
		BeginOpen(folder, settings);
		if (!openWorker)
			return true;   // already open on this folder
		openWorker->worker.WaitIdle();
		const std::optional<OpenReport> report = TakeOpened();
		if (report && !report->ok)
		{
			error = report->error;
			return false;
		}
		return true;
	}

	void RedSquirrelCoreSession::BeginOpen(const std::filesystem::path& folder, const CoreSettings& settings)
	{
		if (folder == requestedRoot && (loading.load() || IsOpen()))
			return;   // the same folder again: nothing to do (no file access here, this runs while drawing)
		requestedRoot = folder;
		loading.store(true);
		if (!openWorker)
			openWorker = std::make_unique<OpenWorker>();
		openWorker->worker.Post([this, folder, settings](const LatestWinsWorker<OpenWorker::Outcome>::Cancelled& cancelled)
		{
			OpenWorker::Outcome outcome;
			outcome.report.root = folder;
			outcome.staged = std::make_unique<RedSquirrelCoreSession>();
			RedSquirrelCoreSession& staged = *outcome.staged;
			staged.uiRequests = uiRequests;   // the window holds these: they stay the same objects across repositories
			staged.uiActions = uiActions;
			staged.quickModel = quickModel;
			try
			{
				outcome.report.ok = staged.OpenState(folder, outcome.report.error, settings, cancelled);
			}
			catch (const std::exception& problem)
			{
				// A throw would drop the result: loading would stay on and the page would wait for ever.
				outcome.report.ok = false;
				outcome.report.error = std::string("Opening the repository failed: ") + problem.what();
			}
			catch (...)
			{
				outcome.report.ok = false;
				outcome.report.error = "Opening the repository failed";
			}
			if (staged.startedCore)
			{
				startedCoreByOpen.store(true);   // the window's session stops RSCore at the end, not a dropped one
				staged.startedCore = false;
			}
			return outcome;
		});
	}

	std::optional<RedSquirrelCoreSession::OpenReport> RedSquirrelCoreSession::TakeOpened()
	{
		if (!openWorker)
			return std::nullopt;
		std::optional<OpenWorker::Outcome> outcome = openWorker->worker.Take();
		if (!outcome)
			return std::nullopt;
		AdoptState(*outcome->staged);   // the old repository's parts end up in the staged session
		if (!outcome->report.ok)
			requestedRoot.clear();   // asking again may work
		loading.store(false);
		OpenReport report = outcome->report;
		if (std::exchange(reopenAdoAfterOpen, false))
			ReopenAdo();
		// A teardown still running (a chat run that is slow to stop) must not hold the UI thread: finished ones leave, the rest go on.
		reaping.erase(std::remove_if(reaping.begin(), reaping.end(), [](std::future<void>& teardown)
			{
				return (!teardown.valid() || teardown.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
			}), reaping.end());
		reaping.push_back(std::async(std::launch::async, [old = std::move(outcome->staged)]() mutable
		{
			SetThreadRoleName("session close");
			old.reset();   // stops the old chat's runs and closes its files, off the UI thread
		}));
		return report;
	}

	void RedSquirrelCoreSession::AdoptState(RedSquirrelCoreSession& staged)
	{
		std::swap(repository, staged.repository);
		std::swap(root, staged.root);
		std::swap(search, staged.search);
		std::swap(graph, staged.graph);
		std::swap(commands, staged.commands);
		std::swap(tools, staged.tools);
		std::swap(actions, staged.actions);
		std::swap(remoteClients, staged.remoteClients);
		std::swap(activity, staged.activity);
		std::swap(registry, staged.registry);
		std::swap(flows, staged.flows);
		std::swap(providers, staged.providers);
		std::swap(providerSettings, staged.providerSettings);
		std::swap(providersLoaded, staged.providersLoaded);
		std::swap(chat, staged.chat);
		std::swap(adoStore, staged.adoStore);
		std::swap(adoReader, staged.adoReader);
		std::swap(adoSync, staged.adoSync);
		std::swap(adoDataFolder, staged.adoDataFolder);
		std::swap(adoProfile, staged.adoProfile);
		std::swap(adoOrganisation, staged.adoOrganisation);
		++adoOpenSerial;   // a ReopenAdo task still running was for the old repository
		adoOpening = false;
		const bool wasOnPrem = adoOnPrem;
		adoOnPrem = staged.adoOnPrem;
		staged.adoOnPrem = wasOnPrem;
		const bool wasReplay = adoReplay;
		adoReplay = staged.adoReplay;
		staged.adoReplay = wasReplay;
		// The commands' callbacks point at the session that shows them from now on.
		staged.self->store(this);
		self->store(this);
		// The flow listing lives in each session; the new one's first listing shows at once.
		flowList.Wait();
		flowList.Publish(staged.flowList.Get() != nullptr ? staged.flowList.Get() : std::make_shared<const std::vector<FlowEntry>>());
		flowListAskedAt.store(staged.flowListAskedAt.load());
	}

	bool RedSquirrelCoreSession::OpenState(const std::filesystem::path& folder, std::string& error, const CoreSettings& settings, const std::function<bool()>& cancelled)
	{
		std::error_code fileError;
		const std::filesystem::path canonical = std::filesystem::weakly_canonical(folder, fileError);
		if (fileError || !std::filesystem::is_directory(canonical, fileError))
		{
			error = "Not a folder: " + ToUtf8(folder);
			return false;
		}
		if (cancelled())
		{
			error = "A newer repository was chosen";
			return false;
		}

		RSCore& core = RSCore::Instance();
		if (!core.IsRunning())
		{
			core.Start(settings);
			startedCore = true;
		}
		root = canonical;
		// The bridge registered the folder on its worker already: a read finds it, so this call writes nothing
		// (an INSERT would wait for the writer, 2 s when the database is busy).
		const std::optional<RepositoryRecord> known = core.Repositories().Get(redsquirrel::RepositoryId(ToUtf8(root)));
		repository = known ? *known : core.Repositories().Upsert(ToUtf8(root.filename()), ToUtf8(root));
		if (cancelled())
		{
			error = "A newer repository was chosen";
			return false;
		}
		core.Indexing().Start(repository.id);   // in the background; the chat works on what is there
		core.Indexing().Watch(repository.id);

		const CoreSettings& active = core.Settings();
		const std::filesystem::path dataFolder = active.storage.databaseFile.parent_path();
		search = std::make_unique<CodeSearch>(core.GetDatabase(), core.Files(), core.Symbols());
		graph = std::make_unique<GraphQueries>(core.GetDatabase(), active.retrieval.minEdgeConfidence);
		activity = std::make_shared<ActivityLog>(dataFolder / "Activity");
		activity->SetDetail(ActivityDetailFrom(ReadSetting(core.AppConfig(), "log_detail")));
		commands = std::make_unique<CommandRegistry>(CommandScope{ repository.id, root }, activity);
		AddCodeCommands(*commands, { *search, *graph, core.Files(), core.Symbols(), repository.id, root, active.retrieval.chunkContextLines });
		AddGitCommands(*commands, root, [] {
			return ReadSetting(RSCore::Instance().AppConfig(), "apply_mode");   // Settings > Changes; read on every apply
		}, [holder = quickModel](const std::string& summary, const std::vector<std::string>& files) {
			const std::shared_ptr<const QuickModel> quick = holder->Get();   // the quick model words it, else the template
			return quick ? quick->CommitMessage(summary, files) : CommitMessage(summary, files);
		});
		AddReplayCommands(*commands, root, dataFolder / "UserData");   // the Update branch page's steps, for the Replay branch flows
		AddViewCommands(*commands, { core.GetDatabase(), *graph, repository.id, active.retrieval.minEdgeConfidence, root });
		AddStoryCommands(*commands, { core.GetDatabase(), repository.id, root, active.retrieval.minEdgeConfidence });   // a branch against its story
		AddStaticCommands(*commands, root, dataFolder / "Reports" / ToUtf8(root.filename()));   // the static checks, for flows
		AddAtlasCommands(*commands, { core.GetDatabase(), *graph, repository.id, active.retrieval.minEdgeConfidence, root });
		AddFlowCommands(*commands, root / active.index.sharedIndexFolder / "flows", dataFolder / "Flows", {}, &core.FlowRuns());   // the notebook line runs flows too
		AddAskCommand(*commands, core.GetDatabase(), repository.id, root, dataFolder);   // offline meaning search: the chat without a model
		AddMemoryCommands(*commands, { core.GetDatabase(), core.Files(), repository.id, root, dataFolder });
		AddAdoCommands(*commands, { core.GetDatabase(), repository.id, root });   // the synced copy; no command reaches ADO
		AddLibraryCommands(*commands, { core.GetDatabase(), core.AppConfig(), repository.id });   // specs from document libraries
#ifdef REDSQUIRREL_WITH_TESTBENCH
		AddTestCommands(*commands, { root, TestDataFolder(dataFolder), dataFolder / "Flows" }, false);   // the Tests panel; a person approves and runs
#endif
		if (cancelled())
		{
			error = "A newer repository was chosen";
			return false;   // before the git call and the sync of Azure DevOps
		}
		OpenAdo(dataFolder);
		AddUiCommands(*commands, uiRequests, root);
		AddUiActionCommands(*commands, uiActions);   // the buttons by id; the CLI has no window, so they say they need the app
		AddGearCommands(*commands, DefaultDataFolder() / "Recordings");   // GEAR recordings: list, steps, report, walkthrough, draft test (start/stop stay with the app)
		AddSchemaCommands(*commands);   // the schemas of the files, the same as rs schema
		AddPrContextCommands(*commands, { core.GetDatabase(), repository.id, root, active.retrieval.minEdgeConfidence, GuidelinesReader(core.AppConfig(), root), dataFolder / "Reports" / ToUtf8(root.filename()) });   // the PR packet, also for MCP
		AddAgentCommands(*commands, { core.GetDatabase(), repository.id, root, active.retrieval.minEdgeConfidence, GuidelinesReader(core.AppConfig(), root), dataFolder / "Reports" / ToUtf8(root.filename()) }, dataFolder / "UserData");   // Copy to agent, also for MCP
		AddSettingsCommands(*commands, core.AppConfig(), [holder = self](const std::string& key, const std::string& value) {
			RedSquirrelCoreSession* const owner = holder->load();   // the session that shows these commands, also after the swap
			if (owner == nullptr)
				return;
			if (key == "log_detail" && owner->activity)   // the rest is read where it is used
				owner->activity->SetDetail(ActivityDetailFrom(value));
			else if (key == "quick_model")
				owner->SetQuickModel(value);
			else if (key == "strong_model")
				owner->ApplyModelParts();
			else if (key == "ado_sync")
				owner->ApplyAdoMode(ado::AdoSyncModeFrom(value));
			else if (key == "ado_team" && owner->adoSync)
				owner->adoSync->SetTeam(value);
		});
		std::string remoteError;
		std::vector<std::string> remoteProblems;
		remoteClients = AddRemoteServerCommands(*commands, ReadRemoteServers(root, remoteError), remoteProblems);
		if (!remoteError.empty())
			remoteProblems.push_back(remoteError);
		for (const std::string& problem : remoteProblems)
			Log(LogLevel::Warning, problem);
		std::vector<std::string> agentTools = CodeCommandNames();
		agentTools.push_back("explain_view");   // the short text of a picture; the chat draws the picture itself
		agentTools.push_back("review_changes");   // the Review flow's first step: the branch read without a model
		agentTools.push_back("change_set");       // the branch symbol by symbol, with callers and tests
		agentTools.insert(agentTools.end(), StoryCommandNames().begin(), StoryCommandNames().end());   // the branch against its story, and a PR draft
#ifdef REDSQUIRREL_WITH_TESTBENCH
		agentTools.push_back("test_list");        // the suites and whether they are approved; agents never approve or run
		agentTools.push_back("test_stats");
		agentTools.push_back("test_schema");      // to write a suite the person then imports
#endif
		agentTools.insert(agentTools.end(), UiActionCommandNames().begin(), UiActionCommandNames().end());   // look and navigate; changes need a person
		agentTools.insert(agentTools.end(), UiCommandNames().begin(), UiCommandNames().end());   // show the person a file or a picture
		agentTools.insert(agentTools.end(), AdoCommandNames().begin(), AdoCommandNames().end());   // the synced ADO copy; comments marked as data
		agentTools.insert(agentTools.end(), LibraryCommandNames().begin(), LibraryCommandNames().end());   // specs from the libraries, as data
		for (const Command* remote : commands->List("remote"))
			if (remote->tier == CommandTier::Navigate)   // other servers' read-only tools; moving or changing stays with people
				agentTools.push_back(remote->name);
		tools = std::make_shared<ToolRegistry>();
		AddCommandTools(*tools, *commands, agentTools, { "agent", CommandTier::Navigate, {}, {} });
		// What Tool steps of a flow may run, never offered to a model: every read-only command of this repository, and
		// the few changes a flow makes after a person approved (a step that changes refuses to run before an approval).
		std::vector<std::string> flowTools = { "apply_diff", "create_branch", "import_page", "remember", "handoff_save" };
		flowTools.insert(flowTools.end(), ReplayWriteCommandNames().begin(), ReplayWriteCommandNames().end());   // the Replay branch flows, after an approval
#ifdef REDSQUIRREL_WITH_TESTBENCH
		flowTools.push_back("test_run");   // a test suite's flow runs it after the person approved in the flow
#endif
		for (const Command* command : commands->List())
			if (command->tier == CommandTier::Navigate && command->area != "remote" && command->area != "ui")
				flowTools.push_back(command->name);
		actions = std::make_shared<ToolRegistry>();
		AddCommandTools(*actions, *commands, flowTools, { "flow", CommandTier::Approve, {}, {} });

		registry = std::make_shared<FlowRegistry>();
		RegisterAgentNodes(*registry);
		flows = std::make_shared<FlowLibrary>(*registry, root / active.index.sharedIndexFolder / "flows", dataFolder / "Flows");
		flowList.Wait();
		flowList.Publish(std::make_shared<const std::vector<FlowEntry>>(flows->List()));   // once, at open: the first frame has them
		flowListAskedAt.store(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());

		providersLoaded = false;   // the saved list belongs to this core's database
		BuildProviders();
		SetQuickModel(QuickModelName());

#ifdef REDSQUIRREL_WITH_TESTBENCH
		const std::filesystem::path testDataFolder = TestDataFolder(dataFolder);
#else
		const std::filesystem::path testDataFolder;   // no TestBench in this build: the Test steps have no data folder
#endif
		chat = std::make_unique<ChatService>(ChatSetup{ repository.id, root, core.Conversations(), core.FlowRuns(), *flows,
			{ *search, *graph, core.Files(), core.Symbols(), active.retrieval, nullptr }, providers, tools, actions, 3000, activity, commands.get(), "ui", testDataFolder });   // Command nodes run as the person; the Test and APACE steps use the bench folder
		ApplyModelParts();
		return true;
	}

	std::vector<ProviderSettings> RedSquirrelCoreSession::Providers()
	{
		if (!providersLoaded && RSCore::Instance().IsRunning())
		{
			providerSettings = RSCore::Instance().Settings().providers;
			if (const std::optional<std::string> saved = RSCore::Instance().AppConfig().Get("providers"))
			{
				const Json rows = Json::parse(*saved, nullptr, false);
				if (const std::string problem = ProvidersFromJson(rows, providerSettings); !problem.empty())
					Log(LogLevel::Warning, "The saved model list is not usable (" + problem + "); using the defaults");
			}
			providersLoaded = true;
		}
		return providerSettings;
	}

	std::string RedSquirrelCoreSession::SaveProviders(const Json& rows)
	{
		if (!RSCore::Instance().IsRunning())
			return "RedSquirrel's core is not running";
		std::vector<ProviderSettings> checked;
		if (std::string problem = ProvidersFromJson(rows, checked); !problem.empty())
			return problem;
		RSCore::Instance().AppConfig().Set("providers", ProvidersToJson(checked).dump());
		providerSettings = std::move(checked);
		providersLoaded = true;
		if (IsOpen())
		{
			BuildProviders();
			chat->SetProviders(providers);
		}
		SetQuickModel(QuickModelName());   // its settings may have changed with the list
		return "";
	}

	void RedSquirrelCoreSession::BuildProviders()
	{
		providers.clear();
		if (RedSquirrelCapabilities::Mode() == ModelMode::Offline)
			return;   // offline: no provider exists, so nothing can call a model
		std::shared_ptr<HttpTransport> transport(MakeSystemTransport());
		for (const ProviderSettings& provider : Providers())
			providers.push_back(std::make_shared<ChatProvider>(provider, transport));
	}

	std::vector<std::string> RedSquirrelCoreSession::ProviderNames()
	{
		std::vector<std::string> names;
		for (const ProviderSettings& provider : Providers())
			names.push_back(provider.name);
		return names;
	}

	std::string RedSquirrelCoreSession::QuickModelName() const
	{
		if (!RSCore::Instance().IsRunning())
			return {};
		return ReadSetting(RSCore::Instance().AppConfig(), "quick_model");
	}

	void RedSquirrelCoreSession::SetLogDetail(ActivityDetail detail)
	{
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), "log_detail", ActivityDetailName(detail));
		if (activity)
			activity->SetDetail(detail);
	}

	void RedSquirrelCoreSession::ApplyModelMode()
	{
		BuildProviders();
		if (chat)
			chat->SetProviders(providers);
		SetQuickModel(QuickModelName());
		ApplyAdoMode(ChosenAdoMode());   // offline holds the Azure DevOps sync off; connected brings the person's choice back
	}

	std::string RedSquirrelCoreSession::StrongModelName() const
	{
		if (!RSCore::Instance().IsRunning())
			return {};
		return ReadSetting(RSCore::Instance().AppConfig(), "strong_model");
	}

	void RedSquirrelCoreSession::SetStrongModel(const std::string& providerName)
	{
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), "strong_model", providerName);
		ApplyModelParts();
	}

	// Which provider plays each part in flows: Small is the quick model, Strong its own setting, Standard the default.
	void RedSquirrelCoreSession::ApplyModelParts()
	{
		if (chat)
			chat->SetModelParts({ { "small", QuickModelName() }, { "standard", std::string() }, { "strong", StrongModelName() } });
	}

	MeaningAnswer RedSquirrelCoreSession::AskOffline(const std::string& question) const
	{
		if (!commands)
			return MeaningAnswer{ question, "", "", "Open a repository first.", {}, "", "", {}, "", false };
		const CommandResult result = commands->Run("ask", { { "question", question } }, CommandCaller{ "chat:offline", CommandTier::Navigate, {}, {} });
		if (!result.error.empty())
			return MeaningAnswer{ question, "", "", result.error, {}, "", "", {}, "", false };
		return MeaningAnswerFromJson(result.data);
	}

	std::vector<AtlasMiniCard> RedSquirrelCoreSession::AnswerAtlasCards(const std::vector<std::string>& keys) const
	{
		if (!commands || keys.empty())
			return {};
		const CommandResult result = commands->Run("answer_cards", { { "keys", keys } }, CommandCaller{ "chat:cards", CommandTier::Navigate, {}, {} });
		if (!result.error.empty())
			return {};
		return AtlasMiniCardsFromJson(result.data);
	}

	std::filesystem::path RedSquirrelCoreSession::PersonalPhrasebook() const
	{
		const std::filesystem::path data = RSCore::Instance().IsRunning() ? RSCore::Instance().Settings().storage.databaseFile.parent_path()
			: DefaultDataFolder();
		return (data / "phrasebook.json");
	}

	PromptContextStore RedSquirrelCoreSession::Contexts() const
	{
		const std::filesystem::path data = RSCore::Instance().IsRunning() ? RSCore::Instance().Settings().storage.databaseFile.parent_path()
			: DefaultDataFolder();
		return PromptContextStore(root.empty() ? data / "team-prompt-contexts.json" : root / ".redsquirrel" / "prompt-contexts.json",
			data / "prompt-contexts.json");
	}

	std::shared_ptr<const ChatProvider> RedSquirrelCoreSession::WriterProvider() const
	{
		if (providers.empty())
			return nullptr;
		const std::string small = QuickModelName();
		for (const std::shared_ptr<const ChatProvider>& provider : providers)
			if (provider->Settings().name == small)
				return provider;
		return providers.front();
	}

	void RedSquirrelCoreSession::SetQuickModel(const std::string& providerName)
	{
		if (RSCore::Instance().IsRunning())
			WriteSetting(RSCore::Instance().AppConfig(), "quick_model", providerName);
		ApplyModelParts();
		std::shared_ptr<const QuickModel> model;
		if (!providerName.empty() && RedSquirrelCapabilities::Mode() == ModelMode::Connected)
			for (const ProviderSettings& provider : Providers())
				if (provider.name == providerName)
					model = std::make_shared<QuickModel>(provider, std::shared_ptr<HttpTransport>(MakeSystemTransport()));
		quickModel->Set(std::move(model));
	}

	void RedSquirrelCoreSession::ReopenAdo()
	{
		if (loading.load())
		{
			reopenAdoAfterOpen = true;   // the session that is opening reads the settings as they were; asked again when it is in
			return;
		}
		if (adoDataFolder.empty())
			return;   // the session never got as far as opening Azure DevOps
		adoSync.reset();          // its worker stops before the reader and the store go
		adoReader->Set(nullptr);
		adoStore.reset();
		adoReplay = false;
		// The store load and the git remote lookup run on a keyed task; Ado() stays null (AdoOpening()) until it lands.
		adoOpening = true;
		const unsigned long long serial = ++adoOpenSerial;
		const std::filesystem::path sessionRoot = root;
		const std::string repositoryId = repository.id;
		const std::filesystem::path dataFolder = adoDataFolder;
		const bool heldOffline = AdoHeldOffline();
		const std::shared_ptr<ado::AdoReaderHolder> reader = adoReader;
		const std::shared_ptr<std::atomic<RedSquirrelCoreSession*>> target = adoOpenTarget;
		SubmitOptions options;
		options.key = "ado.open:" + ToUtf8(sessionRoot) + ":" + std::to_string(serial);
		TaskHub::Instance().Submit("Open Azure DevOps", TaskKind::Ado, [=](TaskContext&)
		{
			std::shared_ptr<AdoParts> parts;
			try
			{
				parts = std::make_shared<AdoParts>(BuildAdoParts(sessionRoot, repositoryId, dataFolder, heldOffline, reader));
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("Opening Azure DevOps failed: ") + problem.what());
			}
			catch (...)
			{
				Log(LogLevel::Warning, "Opening Azure DevOps failed: unknown error");
			}
			if (parts == nullptr)
			{
				parts = std::make_shared<AdoParts>();   // nothing built: the panel says "not on Azure DevOps" instead of waiting for ever
				parts->dataFolder = dataFolder;
			}
			UiBackground::Instance().ToUi([target, serial, parts]
			{
				RedSquirrelCoreSession* const owner = target->load();
				if (owner == nullptr || owner->adoOpenSerial != serial)
					return;   // the session is gone, or a newer open or a session swap came after this one
				owner->adoOpening = false;
				owner->InstallAdoParts(std::move(*parts));
			});
		}, options);
	}

	RedSquirrelCoreSession::AdoParts RedSquirrelCoreSession::BuildAdoParts(const std::filesystem::path& root, const std::string& repositoryId, const std::filesystem::path& dataFolder, bool heldOffline, const std::shared_ptr<ado::AdoReaderHolder>& reader)
	{
		AdoParts parts;
		parts.dataFolder = dataFolder;
		const ProcessResult remote = RunProcess("git", { "remote", "get-url", "origin" }, root, {}, std::chrono::seconds(5));
		ado::AdoTarget target = remote.Succeeded() ? ado::TargetFromRemote(remote.output) : ado::AdoTarget{};
		parts.onPrem = remote.Succeeded() && ado::IsOnPremRemote(remote.output);
		RSCore& core = RSCore::Instance();
		ado::AdoFetch replay;   // recorded replies from a local folder stand in for the network (setting ado_replay_folder)
		if (const std::string replayFolder = ReadSetting(core.AppConfig(), "ado_replay_folder"); !replayFolder.empty())
		{
			replay = ado::RecordedFetch(std::filesystem::path(replayFolder));
			Log(LogLevel::Info, "ADO: reading recorded replies from the folder " + replayFolder + " (local files, no network)");
			parts.replay = true;
			if (!target.IsSet())
				target = ado::DemoTarget();   // the folder's replies are recorded for this target
			parts.onPrem = false;
		}
		if (!target.IsSet())
			return parts;   // not on Azure DevOps: the PR panel says so
		parts.targeted = true;
		parts.store = std::make_unique<ado::AdoStore>(core.GetDatabase());
		parts.profile = dataFolder / "WebView2";
		parts.organisation = target.organisation;
		const ado::AdoSyncMode mode = ado::EffectiveAdoSyncMode(ado::AdoSyncModeFrom(ReadSetting(core.AppConfig(), "ado_sync")), heldOffline);
		if (mode != ado::AdoSyncMode::Off && !replay)   // No sync: the browser is never started
			reader->Set(ado::AdoWebReader::Start(parts.profile, parts.organisation));   // null without the WebView2 SDK
		parts.sync = std::make_unique<ado::AdoSync>(*parts.store,
			ado::AdoSyncSetup{ repositoryId, target, ReadSetting(core.AppConfig(), "ado_team"), replay ? replay : ado::FetchThrough(reader) }, mode);
		return parts;
	}

	void RedSquirrelCoreSession::InstallAdoParts(AdoParts parts)
	{
		adoDataFolder = parts.dataFolder;
		adoOnPrem = parts.onPrem;
		adoReplay = parts.replay;
		if (!parts.targeted)
			return;
		adoStore = std::move(parts.store);
		adoProfile = std::move(parts.profile);
		adoOrganisation = std::move(parts.organisation);
		adoSync = std::move(parts.sync);
	}

	void RedSquirrelCoreSession::OpenAdo(const std::filesystem::path& dataFolder)
	{
		InstallAdoParts(BuildAdoParts(root, repository.id, dataFolder, AdoHeldOffline(), adoReader));
	}

	bool RedSquirrelCoreSession::AdoHeldOffline() const
	{
		return false;   // offline means no model: the ADO copy still syncs (owner, 2026-11-17)
	}

	ado::AdoSyncMode RedSquirrelCoreSession::ChosenAdoMode() const
	{
		if (!RSCore::Instance().IsRunning())
			return ado::AdoSyncMode::Off;
		return ado::AdoSyncModeFrom(ReadSetting(RSCore::Instance().AppConfig(), "ado_sync"));
	}

	void RedSquirrelCoreSession::ApplyAdoMode(ado::AdoSyncMode chosen)
	{
		if (!adoSync)
			return;
		const ado::AdoSyncMode mode = ado::EffectiveAdoSyncMode(chosen, AdoHeldOffline());
		adoSync->SetMode(mode);
		if (mode == ado::AdoSyncMode::Off)
			adoReader->Set(nullptr);   // closes the browser once a running call is done
		else if (!adoReplay && !adoReader->Get())
			adoReader->Set(ado::AdoWebReader::Start(adoProfile, adoOrganisation));
	}

	void RedSquirrelCoreSession::SetAdoMode(ado::AdoSyncMode mode)
	{
		WriteSetting(RSCore::Instance().AppConfig(), "ado_sync", ado::AdoSyncModeName(mode));
		ApplyAdoMode(mode);
	}

	bool RedSquirrelCoreSession::RefreshAdoOnce()
	{
		if (!adoSync)
			return false;
		if (adoReplay)
		{
			adoSync->RefreshOnce();
			return true;
		}
		if (!adoReader->Get())
			adoReader->Set(ado::AdoWebReader::Start(adoProfile, adoOrganisation));   // null without the WebView2 SDK
		if (!adoReader->Get())
			return false;
		adoSync->RefreshOnce();
		return true;
	}

	void RedSquirrelCoreSession::ShowAdoSignIn()
	{
		if (const std::shared_ptr<ado::AdoWebReader> reader = adoReader->Get())
			reader->ShowSignIn();
	}

	void RedSquirrelCoreSession::SignOutOfAdo()
	{
		if (const std::shared_ptr<ado::AdoWebReader> reader = adoReader->Get())
			reader->SignOut();
		if (adoSync)
			adoSync->Forget();
	}
}
