#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <cstdint>
#include <thread>
#include <vector>

#include "GUI_RedSquirrelUiCall.h"
#include "nlohmann/json.hpp"

#include "GUI_RedSquirrelCitation.h"
#include "RedSquirrelAsyncSnapshot.h"
#include "GUI_RedSquirrelTestEditor.h"
#include "RedSquirrelAnalysisRunner.h"
#include "RedSquirrelAnalysisSuppressions.h"
#include "RedSquirrelBaseline.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class TaskContext;

	// The Tests place: Static (the checks over a repository, a branch's changed files, a folder or a file, with reports
	// to export), Integration (the TestBench suites and flows) and Reports (every report made, newest first, to open
	// again). It also owns PR & commit (the team's pull request rules on a range of commits), drawn under PR › Git through
	// DrawCommitChecks. The checks run on their own thread and can be stopped. UI thread only, apart from that run.
	class GUI_RedSquirrelTestsPlace
	{
	public:
		GUI_RedSquirrelTestsPlace() = default;
		~GUI_RedSquirrelTestsPlace();
		void SetRepository(const std::string& name, const std::filesystem::path& root);
		void SetBranch(const std::string& branch, std::function<std::vector<std::string>()> changedFiles);
		void SetOpenFile(std::function<void(const std::string& relPath, int line)> open) { openFile = std::move(open); }
		void SetOpenTestBench(std::function<void()> open)
		{
			openTestBench = open;
			testEditor.SetOpenTestBench(std::move(open));
		}
		// Show as playbook (Integration): the generated playbook opens in the Playbooks editor by its name.
		void SetOpenPlaybook(std::function<void(const std::string& name)> open) { testEditor.SetOpenPlaybook(std::move(open)); }
		void Draw(const RedSquirrelTheme& theme, unsigned int dockTarget);
		bool Running() const;   // a run is queued or going on in the task hub
		std::string Progress() const;
		void Cancel();
		void Focus() { focusNext = true; }   // comes to the front of its dock node on the next Draw
		// The Static tab in front; with run, the checks start over the whole repository (as Run the checks would).
		void ShowStatic(bool run);
		// Where the reports and each whole-repository run (static-*.json) are kept.
		std::filesystem::path ReportsFolder() const;
		// The reports follow the open repository by its id, whichever place is in front (the Survey reads them too).
		void SetReportsRepository(const std::string& id, const std::string& name);
		// The Integration editor's suites into UserData now (at exit), not at the next once-a-second keep.
		void KeepEdits() { testEditor.Keep(true); }
		// ui actions. Tabs: static, integration, reports.
		int Tab() const { return tab; }
		void SetTab(int which) { tab = which; focusNext = true; }
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		// The Nightly tab's page (GUI_RedSquirrelNightly), drawn by the main window's object.
		void SetDrawNightly(std::function<void(const RedSquirrelTheme&)> draw) { drawNightly = std::move(draw); }
		// The Bench tab's page (GUI_RedSquirrelBench), drawn by the main window's object.
		void SetDrawBench(std::function<void(const RedSquirrelTheme&)> draw) { drawBench = std::move(draw); }
		// The Log tab's page (GUI_RedSquirrelActionLogTab), drawn by the main window's object. The Reports list reads its folder again after the Log tab exported.
		void SetDrawLog(std::function<void(const RedSquirrelTheme&)> draw) { drawLog = std::move(draw); }
		void NoteReportsChanged() { reportsReadAt = -100.0; reportsListing.clear(); }
		GUI_RedSquirrelTestEditor& Editor() { return testEditor; }
		std::string RunStatic(int scopeIndex, int levelIndex);   // the Run the checks button; empty when started, else why not
		std::string ExportShown(const std::string& format);       // the export chips; the file written, or why not
		std::string ImportReport(const std::string& path);        // the Reports tab's Import
		static std::string ReportsFolderListing(const std::filesystem::path& folder);   // names:sizes; of the files there
		// Tools card: analysers next to the built-in checks. Empty when done, else why not. level: bugs | recommended | full (empty: kept).
		std::string SetTool(const std::string& id, bool on, const std::string& levelName);
		std::string PrepareCompileDbNow();                        // the Prepare compile database button
		std::string ToolsFound() const;                           // ids of the analysers found, comma separated
		std::string AnalysisState() const;                        // idle | running | done
		std::string SaveAsBaseline();                             // the run on show as the branch's baseline; empty when saved, else why not
		void SetBaselineFilter(int which) { baselineFilter = which; }   // 0 all, 1 new, 2 fixed, 3 unchanged
		int BaselineFilter() const { return baselineFilter; }
		bool HasBaseline() { return (CurrentBaseline() != nullptr); }
		bool HasRun() const { return shown != nullptr; }
		// Suppress the analyser finding at this row of the findings on show (scope: line, file or all); empty when saved, else why not.
		std::string SuppressFinding(int row, const std::string& reason, const std::string& scopeName);
		void SetGitUserName(const std::string& name) { gitUserName = name; }   // goes into "by" of a suppression; empty when unknown
		int SuppressedCount() const { return static_cast<int>(suppressedList.size()); }
		// The agent_context arguments for the run on show (Copy to agent): its report and what is new since the baseline. Null without a run.
		nlohmann::json AgentReportArguments() const;
		nlohmann::json ReportAgentArguments(const StaticRun& run) const;
	private:
		mutable std::string agentReportKey;            // the run and baseline the cached arguments are for
		mutable nlohmann::json agentReportArguments;   // built once per run: the report JSON and the compare are not cheap
	public:
		// For Home: the newest run against the checked-out branch's baseline; nothing without a run or a baseline.
		std::optional<BaselineComparison> LastRunAgainstBaseline();
		// The newest run for the code overlays: one just finished (even while Tests is not drawn), else the one on show.
		std::shared_ptr<const StaticRun> LastRun() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return (result ? result : shown);
		}
		std::size_t ReportCount() const { return reportIndex.size(); }
		// PR & commit: the pull request rules (kind "pr") on base..head, from git on a thread of its own. Empty range: the
		// checked-out branch against the base picked (base, else the one found first). Empty when started, else why not.
		std::string RunPrCheck(const std::string& range, const std::string& base = std::string());
		// PR › Git › PR & commit: the base dropdown, the range, the rules and the run on show.
		void DrawCommitChecks(const RedSquirrelTheme& theme) { DrawPullRequest(theme); }
		const std::string& PrBase() const { return prBase; }
		void SetPrBase(const std::string& base) { prBase = base; }   // the Git place's choice; the dropdown here can change it again
		void SetPrBaseChanged(std::function<void(const std::string&)> changed) { prBaseChanged = std::move(changed); }
		// The PR & commit run on show as md, sarif or json under Reports (prcheck-*.<ext>): the file written, or why not.
		std::string ExportPrCheck(const std::string& format);
		bool HasPrCheck() const { return (prShown != nullptr && prShown->error.empty()); }
		bool PrCheckRunning() const;
		void CancelPrCheck();   // the Cancel chip: the run is dropped, a late answer is ignored

	private:
		struct AnalysisUi;                         // the Tools card's shared state (tools found, choices, compile database); in the .cpp
		std::shared_ptr<AnalysisUi> analysisUi;
		void DrawTools(const RedSquirrelTheme& theme);
		void EnsureAnalysisUi();
		void StartLookup(bool findTools);          // tools and compile database, in a background task
		std::vector<AnalysisToolSummary> shownTools;   // what the analysers did in the run on show
		bool shownGuessed = false;                      // ... and whether they ran on guessed flags
		std::vector<AnalysisToolSummary> resultTools;   // under mutex, like result
		bool resultGuessed = false;
		std::atomic<std::uint64_t> analysisTask{ 0 };
		std::atomic<int> runPhase{ 0 };                 // 0 idle, 1 running, 2 done
		UiCall uiCall;   // buttons run the registered actions through it
		std::function<void(const RedSquirrelTheme&)> drawNightly;
		std::function<void(const RedSquirrelTheme&)> drawBench;
		std::function<void(const RedSquirrelTheme&)> drawLog;
		void DrawStatic(const RedSquirrelTheme& theme);
		// Branch scope without a PR review: the branch's C/C++ files from git, read on a thread of their own.
		struct BranchFiles
		{
			std::mutex mutex;
			std::string key;                  // repository|branch it was read for
			std::vector<std::string> files;
			std::string base;                 // the base ref compared with, e.g. origin/master
			bool done = false;
		};
		std::shared_ptr<BranchFiles> branchFiles = std::make_shared<BranchFiles>();
		std::string branchFilesKey;
		double branchFilesAt = -100.0;
		std::vector<std::string> BranchScopeFiles(std::string* baseRef);   // PR review files, else the git list; empty while reading
		bool BranchFilesRead();                                            // the git read for this branch has finished (empty or not)
		float scopeHintHeight = 0.0f;                                      // the tallest scope hint so far: the Run button must not move when the scope default flips
		// Suppressions of analyser findings (.redsquirrel/analysis-suppressions.json) applied to the run on show.
		AnalysisSuppressions suppressions;
		const StaticRun* suppressionsFor = nullptr;
		std::set<const StaticFinding*> suppressedRows;     // findings of the run on show that are hidden
		std::vector<std::pair<const StaticFinding*, std::string>> suppressedList;   // the same in order, with the reason each, for the list
		std::vector<const StaticFinding*> shownRows;       // the findings listed last frame (the index of the ui action)
		int suppressRow = -1;                              // the row whose inline Suppress form is open
		std::string suppressReason;
		int suppressScope = 0;                             // this line, this file, every file
		std::string suppressNotice;
		std::string gitUserName;
		void ApplySuppressions(const StaticRun& run);
		void DrawResults(const RedSquirrelTheme& theme, const StaticRun& run);
		void DrawIntegration(const RedSquirrelTheme& theme);
		void DrawReports(const RedSquirrelTheme& theme);
		void RefreshReports();
		void DrawPacket(const RedSquirrelTheme& theme);
		void DrawPullRequest(const RedSquirrelTheme& theme);
		struct PrCheckOutcome
		{
			StaticRun run;                    // the findings as a run, so the static exporters write them
			std::vector<std::string> notes;   // the rules' notes and what git cut or did not check
			std::string error;                // the range could not be read
			int commits = 0;
		};
		std::string prRange;                  // what the person typed: base..head
		// The bases the checked-out branch can be compared with (upstream, origin/HEAD, main, master, develop) and the one
		// picked; read again when the repository or the branch changes, or on Refresh.
		std::vector<BaseCandidate> prBases;
		std::string prBase;
		std::string prBasesFor;
		// FindBaseCandidates runs several git commands: it is read on the Background lane and adopted by DrawPullRequest, never on the UI thread.
		struct PrBasesBox
		{
			std::mutex mutex;
			std::string forKey;
			std::vector<BaseCandidate> bases;
			bool ready = false;
		};
		std::shared_ptr<PrBasesBox> prBasesBox = std::make_shared<PrBasesBox>();
		bool prBasesLoading = false;
		void ReadPrBases();
		void AdoptPrBases();
		std::function<void(const std::string&)> prBaseChanged;   // a base picked here goes back to the Git place
		// The run is a task on the shared pool. It publishes under mutex only while prGeneration is still its own: a newer
		// run, Cancel, another repository or the place going away moves the generation on.
		std::uint64_t prTask = 0;
		std::shared_ptr<std::atomic<std::uint64_t>> prGeneration = std::make_shared<std::atomic<std::uint64_t>>(0);
		std::atomic<bool> prRunning{ false };
		std::shared_ptr<const PrCheckOutcome> prResult;   // under mutex: the finished run, picked up by Draw
		std::shared_ptr<const PrCheckOutcome> prShown;
		std::string prNotice;
		RulesFileWatch prRulesWatch;
		void DropPrCheck();
		void Start();
		void Join();
		void ReloadRules();
		RuleSet rules = DefaultRules();   // built-in, team, personal; what the level and the runs use
		double rulesReadAt = -100.0;
		AsyncSnapshot<RuleSet> rulesLoad;   // the rules files, read on a worker
		std::uint64_t rulesSeen = 0;
		void AdoptRules();       // takes the rules a worker finished reading
		void ReloadRulesNow();   // reads them and waits: before a run, so it follows the files as they are now
		// The baseline of the checked-out branch (Reports/<repo>/baseline/<branch>.json) and the shown run against it.
		std::string BaselineBranch() const;
		const Baseline* CurrentBaseline();
		std::optional<Baseline> baseline;
		std::string baselineFor;                 // repository|branch the baseline above was read for
		BaselineComparison comparison;
		const StaticRun* compared = nullptr;     // the run the comparison was made for
		std::shared_ptr<const StaticRun> homeRun;   // the run Home's comparison below was made for
		std::string homeBaselineFor;
		BaselineComparison homeComparison;
		int baselineFilter = 0;                  // All, New, Fixed, Unchanged
		std::shared_ptr<const std::vector<std::string>> resultFiles;  // under mutex: the files the finished partial run read
		std::shared_ptr<const std::vector<std::string>> shownFiles;   // and those of the run on show (null: whole repository)
		void Export(std::shared_ptr<const StaticRun> run, const std::string& format);   // serialised and written on a task
		// Heavy report work (a 50k-finding run: serialising, parsing, writing, listing the folder) runs on a Normal TaskHub task; the task
		// returns what to do on the UI thread when it ends, and Draw runs that at the start of the next frame.
		using ReportDone = std::function<void(GUI_RedSquirrelTestsPlace&)>;
		std::string CleanImportPath() const;   // the import field without the quotes Explorer's Copy as path adds
		struct ReportJobs
		{
			std::mutex mutex;
			std::vector<ReportDone> done;
		};
		std::shared_ptr<ReportJobs> reportJobs = std::make_shared<ReportJobs>();
		std::uint64_t reportRefreshTask = 0;
		bool reportRefreshLanding = false;   // a refresh was submitted and its result has not been applied on the UI thread yet
		bool importQueued = false;           // Import was clicked while the list was being read: it runs once the list has set the field
		std::string reportsListingAsked;   // the folder listing the running refresh task was started for
		std::vector<std::uint64_t> reportTasks;   // exports, imports and opens in flight
		std::uint64_t SubmitReportJob(const std::string& title, std::function<ReportDone(TaskContext&)> work, TaskLane lane = TaskLane::Interactive);   // import, open and save are clicks
		void DrainReportJobs();
		bool ReportJobsBusy();
		void OpenReport(const std::string& name, const std::string& kind);
		// Draw-side view model of the run on show, built once per run / filter instead of every frame.
		struct ResultsView
		{
			const StaticRun* run = nullptr;
			std::size_t findings = 0;
			int errors = 0, warnings = 0, notes = 0;
			bool severityDone = false;
			std::vector<const StaticFinding*> kept;
			std::vector<std::pair<std::string, int>> order;
			int baselineFilter = -1;
			std::size_t suppressed = 0;
			const void* comparisonFor = nullptr;
			bool keptDone = false;
		};
		ResultsView view;
		void SetLevel(int index);
		// The three switches of the Static page (Team, My style, Other checks); kept per user in UserData/static-groups.json.
		void ReadGroups();
		void SaveGroups() const;
		void ApplyGroups();   // enabled = the rules of the groups that are on
		// Team, My style, Risky/concurrency/tests, Size, Hygiene: the last three that are off are opt-in (RuleGroupOnByDefault).
		bool groupOn[kRuleGroupCount] = { true, false, true, false, false };
		bool scopeTouched = false;   // the person picked a scope: the default (Branch when it has changes) is not applied again
		// What the branch looked like at its base, for the changed files: tells old findings from new ones when no baseline is saved.
		std::shared_ptr<Baseline> resultImplied;                 // under mutex, with the run it was made for
		std::shared_ptr<const StaticRun> resultImpliedRun;
		bool resultImpliedTried = false;                         // a Branch run that looked: nullptr implied then means the base could not be read
		std::shared_ptr<Baseline> shownImplied;
		const StaticRun* shownImpliedRun = nullptr;
		bool shownImpliedTried = false;
		bool resultShowAll = false;   // under mutex: the run came from a script or the command, so it opens on All
		bool showAllNext = false;     // the next run opens on All (RunStatic), not on New
		bool runShowAll = false;      // the run on screen
		bool showAllRows = false;     // the findings list shows every row, not the top 10
		std::string summaryKey;       // what the top-10 list was made for
		FindingsSummary summaryCache;
		bool byCheckView = false;     // the old By check bars are shown
		const Baseline* ActiveBaseline(const StaticRun& run);   // the saved baseline of the branch, else the one the base ref implies for this run
		bool groupsRead = false;

		std::string repoName;
		std::string repoId;   // the reports folder is keyed by it
		std::filesystem::path root;
		std::string branch;
		std::function<std::vector<std::string>()> changedFiles;
		std::function<void(const std::string&, int)> openFile;
		std::function<void()> openTestBench;
		int tab = 0;          // Static, Integration, Reports, Nightly
		int scope = 0;        // Repository, Branch changes (the default when the branch has changes), Folder or file
		std::string scopePath;
		int level = 1;
		std::set<std::string> enabled;
		bool enabledFromLevel = true;
		std::string filter;   // a check id to show alone; empty for all
		std::string notice;   // the last export, or what went wrong

		std::uint64_t task = 0;   // the run's id in the task hub
		std::vector<std::uint64_t> launched;   // runs started here that may still be in the hub, waited for on the way out
		// Moves on when a run is dropped (a newer run, another repository, the place going away): a finished callback of an
		// older generation leaves everything as it is.
		std::shared_ptr<std::atomic<std::uint64_t>> generation = std::make_shared<std::atomic<std::uint64_t>>(0);
		void DropRun();
		std::atomic<bool> running{ false };
		std::atomic<bool> cancel{ false };
		std::atomic<int> done{ 0 };
		std::atomic<int> total{ 0 };
		mutable std::mutex mutex;
		std::shared_ptr<StaticRun> result;   // under mutex
		std::shared_ptr<StaticRun> shown;    // UI thread: the run on screen
		nlohmann::json reportIndex = nlohmann::json::array();   // the folder's index.json entries, newest first
		std::string reportsListing;                             // names and sizes, to read the folder again only when it changed
		double reportsReadAt = -100.0;
		std::string importPath;
		bool importEdited = false;
		std::string importOffered;   // the path the field was last filled with by the list; anything else in it is the user's
		std::string reportsNotice;
		bool reportsNoticeWarns = false;
		std::shared_ptr<nlohmann::json> shownPacket;            // a packet opened from Reports, shown read-only
		std::string shownPacketFile;
		bool focusNext = false;
		GUI_RedSquirrelTestEditor testEditor;   // Integration: Editor, Run and Coverage
	};
}
