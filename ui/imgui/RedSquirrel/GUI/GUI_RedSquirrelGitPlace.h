#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelBranchReplay.h"
#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelFocus.h"
#include "RedSquirrelGitPlace.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelRequestQueue.h"
#include "RedSquirrelRuleCitation.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

struct ImFont;

namespace redsquirrel
{
	// The Git place, on the rail between PR and Tests: Overview (the repository, the branch, its upstream, ahead and behind,
	// the base found with a dropdown to change it, the files not committed, the backup branches), Update branch (the branch
	// replayed onto the latest main branch), PR & commit (no tab any more: Overview's Check this branch runs the team's pull request rules
	// on the focus branch and shows them in a Checks card; page 2 still draws the Tests place's view for the ui actions), History (the branch's commits against the base, filtered, a click shows the commit) and
	// Branches (local and remote; only local backup/ branches can be deleted, after a confirm). Reading runs freely on the
	// task hub; every write waits for a Confirm. Nothing is ever pushed.
	class GUI_RedSquirrelGitPlace
	{
	public:
		GUI_RedSquirrelGitPlace() = default;
		~GUI_RedSquirrelGitPlace();
		GUI_RedSquirrelGitPlace(const GUI_RedSquirrelGitPlace&) = delete;
		GUI_RedSquirrelGitPlace& operator=(const GUI_RedSquirrelGitPlace&) = delete;

		void SetRepository(const std::filesystem::path& folder);
		void SetBranch(const std::string& name);
		void SetCodeFont(ImFont* font)
		{
			codeFont = font;
			replay.SetCodeFont(font);
		}
		void SetReportsFolder(std::function<std::filesystem::path()> folder) { replay.SetReportsFolder(std::move(folder)); }
		void SetLaunchTests(std::function<void(bool suites)> launch) { replay.SetLaunchTests(std::move(launch)); }
		void SetDrawCommitChecks(std::function<void(const RedSquirrelTheme&)> draw) { drawCommitChecks = std::move(draw); }
		// The base picked here is the one PR & commit checks against.
		void SetBaseChanged(std::function<void(const std::string&)> changed) { baseChanged = std::move(changed); }
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		// Overview › Connections: Azure DevOps as Settings › Connections has it (the token is never shown), and the ways to
		// open those settings and to sync now.
		struct AdoInfo
		{
			bool found = false;        // the remote is an Azure DevOps repository (cloud)
			bool onPrem = false;       // the remote is an on-premises Azure DevOps Server
			bool available = false;    // the repository's remote is on Azure DevOps and a reader is built in
			bool connected = false;    // a sync went through
			std::string where;         // dev.azure.com/<org>/<project>
			bool tokenSet = false;
			std::string lastSync;      // "5 min ago"; empty when never
			std::string error;
			bool syncing = false;
		};
		void SetAdoStatus(std::function<AdoInfo()> status) { adoStatus = std::move(status); }
		void SetOpenConnections(std::function<void()> open) { openConnections = std::move(open); }
		void SetSyncAdo(std::function<bool()> sync) { syncAdo = std::move(sync); }
		void Draw(const RedSquirrelTheme& theme);
		void Focus() { focusNext = true; }

		// ui actions.
		static const std::vector<std::string>& PageNames();   // overview, update, commits, history, branches
		static const std::vector<std::string>& PageChoices();   // the same and "changes" (an alias of commits) for git.page
		int Page() const { return page; }
		void SetPage(int which) { page = which; }
		GUI_RedSquirrelBranchReplay& Replay() { return replay; }
		void Refresh();
		std::string SetBase(const std::string& name);              // empty when it is one of the bases found, else why not
		std::string Base() const;
		void SetHistoryText(const std::string& text);
		std::string ShowCommit(const std::string& hash);           // a commit of the history (a hash or its start); empty when asked
		std::string AskDelete(const std::string& name);            // shows the confirm for a local backup branch; empty when shown
		std::string ConfirmDelete(const std::string& name);        // deletes it on the hub; empty when started
		std::string Fetch(const std::string& remote = std::string());   // git fetch on the hub (Stop in Activity ends it); empty when started
		void StopFetch();
		// Overview › Check this branch: the pull request rules on base..branch of the focus, read on the hub; empty when started, else why not.
		std::string CheckFocusBranch();
		std::string SyncAdo();                                     // the existing Azure DevOps sync, once; empty when asked
		void OpenConnections() { if (openConnections) openConnections(); }
		nlohmann::json StateJson() const;

	private:
		// The pull request rules on the commits of the focus branch against its base: one row per rule, passed or not.
		struct CheckRuleRow
		{
			std::string id;
			std::string title;
			std::string severity;
			RuleCitation citation;   // the rule's source, as Tests > Static shows it
			bool failed = false;
			std::vector<std::string> messages;   // what it found (the first few)
		};
		struct CheckOutcome
		{
			bool ran = false;
			std::string branch;   // the branch it was run for
			std::string base;
			std::string error;    // the range could not be read
			int commits = 0;
			std::vector<CheckRuleRow> rules;
			std::vector<std::string> notes;
		};
		struct Data
		{
			bool loaded = false;
			std::string busy;
			GitOverview overview;
			std::vector<BaseCandidate> bases;
			std::string base;
			std::vector<GitLogEntry> history;
			std::string historyError;
			std::vector<GitBranchRow> branches;
			std::map<std::string, std::pair<int, int>> divergence;   // local branch -> {ahead, behind} of divergenceBase
			std::string divergenceBase;
			std::string branchesError;
			std::string commitHash;
			std::string commitText;
			CheckOutcome checkOutcome;
			std::string notice;
			bool noticeOk = true;
			bool fetching = false;
			std::string fetchOutput;
			std::uint64_t revision = 0;
		};
		using Work = std::function<void(const std::filesystem::path& root, Data& data, TaskContext& context)>;
		struct Shared
		{
			mutable std::mutex mutex;
			Data data;
			TaskId task = 0;
			TaskId fetchTask = 0;       // the running fetch: it has its own task, so the reads of the place never wait behind it
			RequestQueue<Work> queue;   // what was asked while a task ran; started one by one by StartNext
		};
		// Never drops a request: while a task runs it is queued (reads of one kind coalesce, writes keep their order).
		// Returns the reason when it cannot be queued (and shows it in the place), else an empty text.
		std::string Launch(const std::string& title, Work work, const std::string& key = std::string(), bool write = false,
			const std::string& exclusive = std::string(), const std::string& kind = std::string());
		void StartNext();   // starts the next queued request when no task runs; called by Launch and every frame
		void Start(RequestQueue<Work>::Request request);
		std::string refusal;        // why the last request could not be queued
		double refusalAt = 0.0;     // when it was shown (ImGui time), so it fades
		Data Snapshot() const;
		void LoadHistory();
		bool HistoryRead(const Data& data) const;   // the history on show was read for the base and filter now set, and no history read runs or waits
		void DrawOverview(const RedSquirrelTheme& theme, const Data& data);
		void DrawBaseChoice(const RedSquirrelTheme& theme, const Data& data);
		void DrawHistory(const RedSquirrelTheme& theme, const Data& data);
		void DrawCommit(const RedSquirrelTheme& theme, const Data& data);
		void DrawFocusCommits(const RedSquirrelTheme& theme, const FocusData& focus);
		void DrawBranches(const RedSquirrelTheme& theme, const Data& data);
		void DrawRecentBranches(const RedSquirrelTheme& theme, const Data& data, const FocusData& focus);
		void CountStaleBranches(const Data& data);
		void DrawChecks(const RedSquirrelTheme& theme, const Data& data);
		void DrawConnections(const RedSquirrelTheme& theme, const Data& data);

		std::shared_ptr<Shared> shared = std::make_shared<Shared>();
		std::filesystem::path root;
		std::filesystem::path focusOpenedFor;   // the repository the focus hub was last asked to open
		std::string branch;
		int page = 0;
		std::uint64_t staleFor = 0;   // the data revision staleCount was counted for
		int staleCount = 0;           // local branches without a commit for a long time, for the Branches card
		int announcedPage = -1;   // the page Guide me was told about, and the last frame this place drew
		int lastDrawFrame = -10;
		bool focusNext = false;
		char historyText[128] = {};
		std::string wantedCommit;    // the commit picked (full hash), kept across list reloads; its detail is loaded whenever it differs from the one on show
		std::string loadingCommit;
		void PumpCommit();
		std::string historyFor;      // base|text|flags the history on show was read for
		bool firstParent = true;
		bool noMerges = false;
		char branchFilter[96] = {};   // the Branches page's filter; kept when the page or the place is left
		std::string confirmDelete;   // the backup branch whose delete waits for its Confirm
		std::map<std::filesystem::path, std::shared_ptr<Shared>> sharedByRoot;
		std::string announcedBase;   // the base last given to baseChanged
		std::vector<TaskId> launched;
		ImFont* codeFont = nullptr;
		UiCall uiCall;
		std::function<void(const RedSquirrelTheme&)> drawCommitChecks;
		std::function<void(const std::string&)> baseChanged;
		GUI_RedSquirrelBranchReplay replay;
		std::function<AdoInfo()> adoStatus;
		std::function<void()> openConnections;
		std::function<bool()> syncAdo;
		std::string adoNotice;
	};
}
