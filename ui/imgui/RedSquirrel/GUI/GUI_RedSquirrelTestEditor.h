#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelUiCall.h"
#include "GUI_RedSquirrelApaceLink.h"   // empty without the APACE link
#include "nlohmann/json.hpp"

#include "GUI_RedSquirrelFlowEditor.h"
#include "GUI_RedSquirrelTestEngine.h"
#include "RedSquirrelIntegrationVerified.h"
#include "GUI_RedSquirrelTestProcesses.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// One step of a keyword node: "Call MoveAbs", "Wait Done", "Log TimeProfiler mark".
	struct IntegrationStep
	{
		std::string action;
		std::string value;
	};

	// A node of a test flow: Setup, Call, WaitEvent, And, Assert, Teardown. Asserts right after an And belong to it.
	struct IntegrationNode
	{
		std::string kind;
		std::string text;
		std::vector<std::pair<std::string, std::string>> properties;
		std::vector<IntegrationStep> steps;   // a Call that is a keyword: its ordered steps
		bool underAnd = false;
		std::string axis;                     // the axis a Call moves, for the Approval in Real and the results grid
	};

	struct IntegrationTest
	{
		std::string name;
		std::vector<std::string> tags;
		std::string status = "not run";        // pass, fail, not run
		std::vector<IntegrationNode> nodes;
		std::vector<std::string> verbs;        // the hook verbs it calls
		std::vector<std::string> handlers;     // the code those verbs reach
		std::vector<std::string> files;        // the source files of those handlers, for "affected by this change"
		bool failsInSample = false;            // the stub run fails its last Assert
		// The integration engine's view of the test. A test saved before the engine has none: its Assert steps are read as expectations
		// whenever it runs (ownsExpectations false). The first edit of its expectations, precondition, target or inputs makes the list
		// the test's own (true), and the engine runs `spec` from then on; the Assert steps stay on the canvas but no longer count.
		bool ownsExpectations = false;
		TestCaseSpec spec;                     // name and tags stay in the test itself
		int baselineMilliseconds = 0;          // "Make this run the baseline": the run time the next budget is worked out from
	};

	struct IntegrationSuite
	{
		std::string name;
		std::string source;   // the suite file, or "sample"
		std::vector<IntegrationTest> tests;
		std::vector<std::string> columns;               // the data table: one run per row
		std::vector<std::vector<std::string>> rows;
		std::vector<DataColumn> columnDefs;             // the columns' roles (input, expected, tolerance, note), by name; a column without one is an input
		std::vector<std::string> rowLabels;             // optional name of a row ("edge: above max"), in the order of the rows
		std::vector<PlanStep> setup = DefaultSetupPlan();       // the fixed Setup block of the set
		std::vector<PlanStep> teardown = DefaultTeardownPlan(); // the fixed Teardown block of the set
		bool shuffle = false;                           // run in a random order, to show hidden dependencies
		std::string lastRunState = "not run";           // green, red, dirty, not run: the badge in Test Sets
		std::string lastRunAt;                          // local time of that run
	};

	// A verb of the remote-control hook and the handler it reaches; motion verbs need an Approval in Real.
	struct IntegrationVerb
	{
		std::string name;
		std::string kind;      // read, motion, stop, process, config
		std::string handler;
		std::string file;
	};

	// Tests › Integration: Editor (Test Sets, the test as a flow on the flow editor's canvas, the Inspector, the Data Table, a run bar), Run (the step
	// log, the results grid, the timing chart) and Coverage (verbs reached, tests affected by the branch, untested handlers).
	// On stub data until the Test nodes and the hook's verb catalogue exist: a run is simulated and never touches a machine.
	class GUI_RedSquirrelTestEditor
	{
	public:
		void SetRepository(const std::filesystem::path& folder);
		void SetBranch(const std::string& name, std::function<std::vector<std::string>()> files);
		void SetOpenTestBench(std::function<void()> open) { openTestBench = std::move(open); }
		// Show as playbook: the generated playbook of a set opens in the Playbooks editor by its name.
		void SetOpenPlaybook(std::function<void(const std::string&)> open) { openPlaybook = std::move(open); }
		// The session the test flows are saved in (as draft flows) and run with; without one the canvas stays empty.
		void SetSession(RedSquirrelCoreSession* sessionToUse);
		GUI_RedSquirrelFlowEditor* FlowCanvas() { return testFlow.get(); }   // the canvas in test mode, for the flow.* ui actions
		void Draw(const RedSquirrelTheme& theme);
		// The suites into UserData/test-suites.json when they changed; once a second at most, also while hidden.
		void Keep(bool now = false);
		// ui actions: the Editor, Run, Coverage or Processes page; a run of the open suite in Sim (Real is refused).
		static const std::vector<std::string>& PageNames();
		void ShowPage(int which) { page = which; }
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		int Page() const { return page; }
#ifdef REDSQUIRREL_WITH_APACE_LINK
		bool RealMode() const { return false; }   // the link build has no Real: that button is "APACE (simulation)"
#else
		bool RealMode() const { return mode == 1; }
#endif
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// Link mode (only in a build with the APACE link): the two sample suites that run APACE processes are added when
		// missing, the named one is opened and the mode becomes Link. Returns why not, or nothing.
		std::string UseLinkSuite(const std::string& suiteName);
		// The last Link run as a report (Tests > Reports): drawn there; true when Export was clicked. Nothing is written here.
		bool DrawLinkReport(const RedSquirrelTheme& theme);
		std::string LinkReportMarkdown() const;
#endif
		std::string RunSuite();
		std::size_t SuiteCount() const { return suites.size(); }
		bool RunFinished() const { return hasRun && current.finished; }

	private:
		UiCall uiCall;   // buttons run the registered actions through it
		struct RunStep
		{
			int suite = 0;
			int test = 0;
			int node = -1;          // -1: a row of its own (an Approval, the test's result)
			std::string text;
			std::string result;     // pass, fail, approval, info
			int milliseconds = 0;
			std::string axis;
			bool timed = false;     // drawn in the timing chart
		};
		struct RunRecord
		{
			int number = 0;
			std::string label;
			bool real = false;      // a plan for Real: nothing ran
			bool link = false;      // ran through the APACE link (only in a build with it)
			bool engineOnly = false; // run by the integration engine against APACE (simulation) alone: no step log of the stub
			std::vector<RunStep> steps;
			double startedAt = 0.0;
			double seconds = 0.0;
			bool finished = false;
			std::vector<std::pair<int, int>> tests;
		};

		void Load();
		void DrawEditor(const RedSquirrelTheme& theme);
		void DrawSets(const RedSquirrelTheme& theme);
		void DrawFlowCanvas(const RedSquirrelTheme& theme, IntegrationTest& test);
		void ShowTestFlow(IntegrationTest& test);
		void SaveDraft();
		void DropDrafts();
		std::string DraftName(const IntegrationSuite& suite, const IntegrationTest& test) const;
		void PumpRunQueue();
		void DrawDataTable(const RedSquirrelTheme& theme, IntegrationSuite& suite);
		void DrawInspector(const RedSquirrelTheme& theme, IntegrationTest& test);
		// The Expectations tab: the precondition, what the test runs, its inputs and its expectations with expected and actual values.
		void DrawExpectations(const RedSquirrelTheme& theme, IntegrationSuite& suite, IntegrationTest& test, const TestCaseSpec& shown);
		// The Setup and Teardown blocks of the set, with the shuffle switch.
		void DrawPlans(const RedSquirrelTheme& theme, IntegrationSuite& suite);
		// The newest engine run's result for a test of the shown set (the picked row, else a failing one); null when none.
		const TestRunResult* ResultFor(const IntegrationSuite& suite, const std::string& testName) const;
		// The engine part of the Run page: the "left APACE dirty" banner, the results matrix and the run picked in it.
		void DrawDirtyBanner(const RedSquirrelTheme& theme);
		void DrawEngineResults(const RedSquirrelTheme& theme);
		void DrawEngineRunDetail(const RedSquirrelTheme& theme, const TestRunResult& result);
		void MakeRunTheBaseline();
		// Show as playbook, Verified, and reading the playbook back when it is saved in the Playbooks editor.
		void ShowAsPlaybook(IntegrationSuite& suite);
		void PollPlaybookReadBack(double now);
		void ReadPlaybookBack(const std::string& suiteName, const std::string& mainText, const std::string& setupText, const std::string& teardownText);
		void DrawPlaybookBar(const RedSquirrelTheme& theme, IntegrationSuite& suite);
		void RecordPlaybookRun(const IntegrationSuite& suite, const EngineRunView& view);
		void RefreshPlaybookVersions();
		void SaveVerified();
		EnginePlaybooks PlaybooksForRun() const;
		void DrawRunBar(const RedSquirrelTheme& theme);
		void DrawRun(const RedSquirrelTheme& theme);
		void DrawCoverage(const RedSquirrelTheme& theme);
		void DrawTiming(const RedSquirrelTheme& theme, const RunRecord& run);
		void StartRun(const std::vector<std::pair<int, int>>& tests, const std::string& label);
		RunRecord Plan(const std::vector<std::pair<int, int>>& tests, const std::string& label, bool real) const;
		void Tick();
		// The integration engine (RSCore/Integration) runs the expectations of a set on a task; the page reads what it published.
		bool StartEngine(const std::vector<std::pair<int, int>>& tests, const std::string& label, EngineTarget target, bool onlyOwned);
		bool EngineSettled() const;
		void ApplyEngineVerdicts();
		void RememberRunBadges();
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// A run through the APACE link: one test at a time, a step of the machine per frame, nothing blocks.
		struct LinkRun
		{
			bool active = false;
			std::size_t at = 0;            // which of current.tests
			int phase = 0;                 // 0 start, 1 the checked run, 2 wait for the end, 3 reset
			double phaseStarted = 0.0;
			std::string process;
			std::shared_ptr<const ApaceRunReport> reportBefore;   // the chain's report before this test asked for its own
		};
		LinkRun linkRun;
		std::string revealStep;        // a failed step clicked in the step log: picked and put in view on the canvas
		double revealUntil = 0.0;
		std::string linkSuiteWanted;   // the link sample suite to open; kept so a reload of the suites opens it again
		bool ApplyLinkSuite();
		struct LinkVerdict
		{
			std::string process;
			std::string verdict;   // pass, fail; empty while it runs
			std::string node;      // the APACE node that ended in an error
			std::string error;     // APACE's error text, or why the test could not run
			int milliseconds = 0;
		};
		struct LinkReport
		{
			int number = 0;        // 0: no Link run yet
			std::string suite;
			std::string target;
			std::vector<LinkVerdict> tests;
			bool finished = false;
		};
		LinkReport linkReport;
		double linkTestStarted = 0.0;
		void AddLinkSamples();     // the Link header's button: the sample suites, once
		void UseSmokeSuite();      // the Link header's button: the one-process suite to run before a demo
		void KeepLinkSuite(const IntegrationSuite& suite, bool replace);
		std::vector<IntegrationSuite> linkAdded;   // what the two buttons added, so a reload of the suites keeps it
		bool TickLink();   // true when the link run is over
#endif
		void DraftFromTemplate(const IntegrationVerb& verb);
		std::vector<std::pair<int, int>> Affected() const;
		IntegrationTest* Selected();

		GUI_RedSquirrelTestEngine engine;                      // one engine run at a time, on a task
		std::shared_ptr<const EngineRunView> engineView;       // the newest run the page shows (read once a frame)
		std::uint64_t engineShownVersion = 0;
		bool engineBound = false;                              // the current run has an engine run beside it
		int engineSuite = -1;                                  // the suite that engine run is of
		// The generated playbook of a set that is shown in Playbooks: its files and the text last written or read, to see a save there.
		struct ShownPlaybook
		{
			std::string main;
			std::string setup;
			std::string teardown;
			std::filesystem::path mainFile;
			std::filesystem::path setupFile;
			std::filesystem::path teardownFile;
			std::string mainText;
			std::string setupText;
			std::string teardownText;
		};
		std::map<std::string, ShownPlaybook> shownPlaybooks;   // by the set's name
		bool playbookPollBusy = false;
		double playbookPolledAt = -10.0;
		VerifiedPlaybooks verified;                            // green runs and approvals, kept in UserData/test-suites.json
		std::map<std::string, std::string> playbookVersions;   // playbook name -> current version, for the Verified check
		bool playbookVersionsAsked = false;
		std::function<void(const std::string&)> openPlaybook;
		RedSquirrelCoreSession* session = nullptr;
		std::unique_ptr<GUI_RedSquirrelFlowEditor> testFlow;   // the canvas and runner, in test mode
		std::string shownFlowKey;                              // which test the canvas holds
		std::pair<int, int> shownFlowTest{ -1, -1 };
		double draftEditedAt = -1.0;                           // when the open flow was first edited and not yet saved
		std::vector<std::pair<int, int>> runQueue;             // the tests of a Sim run still to go through the flow runner
		std::size_t runQueueAt = 0;
		bool queueStarted = false;
		std::filesystem::path root;
		bool loaded = false;
		bool sample = true;
		std::string branch;
		std::function<std::vector<std::string>()> changedFiles;
		std::function<void()> openTestBench;
		std::vector<IntegrationSuite> suites;
		// The Real plan runs every test of the suite as a simulated flow: drawn each frame it froze the window, so it is
		// kept and made again only when the suite changes (its tests, their steps and verbs).
		struct PlanCache;
		std::shared_ptr<PlanCache> realPlanCache;
		std::vector<IntegrationVerb> verbs;
		int page = 0;            // Editor, Run, Coverage, Processes
		GUI_RedSquirrelTestProcesses processes;   // the APACE process catalog and Draft tests
		int centreTab = 0;       // Canvas, Data Table, Expectations, Setup and Teardown
		int resultRow = -1;      // the data table row whose result the Expectations tab shows; -1: the first failing one
		std::size_t resultIndexShown = static_cast<std::size_t>(-1);   // the run picked in the results matrix (an index into the run's results)
		// The Generate menu of the Data Table.
		std::string generateColumn = "target";
		std::string generateProblem;
		std::string newColumnName;
		double generateStart = 0.0;
		double generateStop = 100.0;
		double generateStep = 10.0;
		double generateMinimum = 0.0;
		double generateMaximum = 400.0;
		double generateOutside = 0.0;   // 0: a thousandth of the span
		int mode = 0;            // Sim, Real; Link (2) only in a build with the APACE link
		int suiteIndex = 0;
		int testIndex = 0;
		int nodeIndex = 0;
		std::string tagFilter;
		std::string statusFilter;   // Test Sets: "" every test, "fail" the failed ones, "not run" the ones not run yet
		std::string notice;
		bool noticeWarns = false;
		bool compareBaseline = false;
		int runs = 0;
		RunRecord current;       // the last run, or the one ticking
		bool hasRun = false;
		bool edited = false;        // the suites differ from the files or the sample: edits are kept
		bool keptOnce = false;
		double keptAt = -10.0;
		nlohmann::json keptSuites;
	};
}
