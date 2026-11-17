#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelActivityLog.h"
#include "RedSquirrelAsyncSnapshot.h"
#include "RedSquirrelAdoSync.h"
#include "RedSquirrelAdoWebView2.h"
#include "RSCore.h"
#include "RedSquirrelQuickModel.h"
#include "RedSquirrelUiCommands.h"
#include "RedSquirrelUiActions.h"
#include "RedSquirrelRemoteTools.h"
#include "RedSquirrelChatService.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelPromptContexts.h"
#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelAnswerAtlasCards.h"

namespace redsquirrel
{
	// What the UI holds for the open repository: RSCore, the code commands, the flows, the models
	// and the chat. Opening another repository replaces all of it. No ImGui, UI thread only; the
	// chat service it hands out may be used from any thread.
	class RedSquirrelCoreSession
	{
	public:
		RedSquirrelCoreSession() = default;
		~RedSquirrelCoreSession();
		RedSquirrelCoreSession(const RedSquirrelCoreSession&) = delete;
		RedSquirrelCoreSession& operator=(const RedSquirrelCoreSession&) = delete;

		// Starts RSCore when the host has not, opens the folder as a repository and keeps its index
		// up to date in the background. The settings are used only when this starts RSCore.
		bool Open(const std::filesystem::path& root, std::string& error, const CoreSettings& settings = {});
		void Close();
		bool IsOpen() const { return chat != nullptr; }

		const std::string& RepositoryId() const { return repository.id; }
		const std::filesystem::path& Root() const { return root; }
		// The team's prompt contexts (in the repository) and the person's own (in the data folder).
		PromptContextStore Contexts() const;
		// Offline meaning search: a question answered from the index, no model ("ask"). Safe off the UI thread.
		MeaningAnswer AskOffline(const std::string& question) const;
		// The Atlas cards for the code an answer is about, from the index ("answer_cards"); unknown keys give none. Safe off the UI thread.
		std::vector<AtlasMiniCard> AnswerAtlasCards(const std::vector<std::string>& keys) const;
		std::filesystem::path PersonalPhrasebook() const;   // where taught question shapes go
		ChatService& Chat() { return *chat; }
		ConversationStore& Conversations() { return RSCore::Instance().Conversations(); }
		const CommandRegistry& Commands() const { return *commands; }
		// What commands asked the window to show since the last frame. UI thread.
		std::vector<UiRequest> TakeUiRequests() { return uiRequests->TakeAll(); }
		UiActionHub& UiActions() { return *uiActions; }   // every important button as an action, by id
		// The flows (built in, the team's, the person's). Listed from disk on a worker, at most twice a second: this is
		// called while drawing, and returns the last listing at once (a saved flow shows within half a second).
		std::vector<FlowEntry> Flows() const;
		const FlowLibrary& FlowFiles() const { return *flows; }   // load, save and the node types, for the flow editor
		// For a worker that outlives a call: keeps the flows and their node types alive when the session moves on.
		std::shared_ptr<const FlowLibrary> SharedFlows() const { return flows; }
		std::shared_ptr<const FlowRegistry> SharedRegistry() const { return registry; }

		// The models: saved in RSCore's config, or the defaults until something is saved. Saving
		// checks the list, keeps it, and gives it to the chat for runs started from then on.
		// RSCore must be running (the bridge starts it); a repository need not be open.
		std::vector<ProviderSettings> Providers();
		std::string SaveProviders(const Json& rows);   // a reason when the list cannot be used
		// The model for quick tasks (titles, commit messages, the Auto flow), by provider name; empty is
		// none. Saved in the app config. Quick() is null when there is none.
		void SetQuickModel(const std::string& providerName);
		void SetStrongModel(const std::string& providerName);
		void ApplyModelMode();   // after RedSquirrelCapabilities::SetMode: offline drops every provider and the quick model   // empty: the standard model plans too
		// Where the activity log writes its day files (empty before Open): the Usage page reads them.
		std::filesystem::path ActivityFolder() const { return activity ? activity->Folder() : std::filesystem::path(); }
		// How much the activity log keeps from now on; saved as log_detail. UI thread.
		void SetLogDetail(ActivityDetail detail);
		std::string QuickModelName() const;
		std::string StrongModelName() const;
		std::shared_ptr<const QuickModel> Quick() const { return quickModel->Get(); }
		// The model that writes the Atlas texts: the small one when it is set, else the first; null offline.
		std::shared_ptr<const ChatProvider> WriterProvider() const;
		std::vector<std::string> ProviderNames();

		// Azure DevOps for the PR panel, read only: null when the repository's remote is not on Azure DevOps. UI thread.
		ado::AdoSync* Ado() { return adoSync.get(); }
		bool AdoOnPrem() const { return adoOnPrem; }   // origin is an on-premises Azure DevOps Server: recognised, not read
		void SetAdoMode(ado::AdoSyncMode mode);   // saved as ado_sync; No sync closes the browser
		ado::AdoSyncMode ChosenAdoMode() const;   // the ado_sync setting, whatever the model mode
		bool AdoHeldOffline() const;              // offline: the sync stays off until connected
		// Refresh on a person's click: one read now, also with the sync off or held offline (the reader starts
		// for it if it was closed). False when there is nothing to read with.
		bool RefreshAdoOnce();
		void ShowAdoSignIn();                     // the sign-in window, when the reader is signed out
		void SignOutOfAdo();                      // clears the browser profile and forgets the copy
		// Opens Azure DevOps again from the settings as they are now: for ado_* settings restored after the session opened. UI thread, like Ado().
		void ReopenAdo();

	private:
		void OpenAdo(const std::filesystem::path& dataFolder);
		bool adoOnPrem = false;
		bool adoReplay = false;   // recorded replies stand in for the network: no browser is needed
		void ApplyAdoMode(ado::AdoSyncMode mode);
		void ApplyModelParts();
		void BuildProviders();

		bool startedCore = false;
		bool providersLoaded = false;
		std::vector<ProviderSettings> providerSettings;
		RepositoryRecord repository;
		std::filesystem::path root;
		// Destroyed bottom up: the chat stops its runs before the tools and models they use go away.
		std::unique_ptr<CodeSearch> search;
		std::unique_ptr<GraphQueries> graph;
		std::unique_ptr<CommandRegistry> commands;
		std::shared_ptr<ToolRegistry> tools;
		std::shared_ptr<ToolRegistry> actions;   // what Tool steps run: read-only commands, and changes after a person approved
		std::vector<std::shared_ptr<McpClient>> remoteClients;   // other MCP servers, behind their tiers
		std::shared_ptr<ActivityLog> activity;                   // commands, runs and decisions
		std::shared_ptr<UiRequestQueue> uiRequests = std::make_shared<UiRequestQueue>();
		std::shared_ptr<UiActionHub> uiActions = std::make_shared<UiActionHub>();
		std::shared_ptr<QuickModelHolder> quickModel = std::make_shared<QuickModelHolder>();   // read by flows too
		std::shared_ptr<FlowRegistry> registry;
		std::shared_ptr<FlowLibrary> flows;
		mutable AsyncSnapshot<std::vector<FlowEntry>> flowList;   // Flows(): the last listing
		mutable std::atomic<long long> flowListAskedAt{ 0 };      // steady clock, milliseconds
		std::vector<std::shared_ptr<const ChatProvider>> providers;
		std::unique_ptr<ChatService> chat;
		std::unique_ptr<ado::AdoStore> adoStore;
		std::shared_ptr<ado::AdoReaderHolder> adoReader = std::make_shared<ado::AdoReaderHolder>();
		std::unique_ptr<ado::AdoSync> adoSync;   // after the store and the reader: it goes first
		std::filesystem::path adoDataFolder;     // the data folder OpenAdo was given, for ReopenAdo
		std::filesystem::path adoProfile;        // the reader's browser profile
		std::string adoOrganisation;
	};
}
