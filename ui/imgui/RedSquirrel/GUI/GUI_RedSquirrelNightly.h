#pragma once

// Nightly flows (docs/plans/nightly.md) in the window: the Nightly section of the Tests place (schedule, steps, Run now, Cancel,
// past nights), the Morning report card on Home and the report page. The logic is RSCore's (schedule, run model, report files);
// this class runs the check on the task hub's Background lane, keeps the timer, and answers the ui actions nightly.* and the
// nightly_* state keys of the click script tests/ui/nightly.rsui. Nothing leaves this PC: no network, nothing pushed, nothing
// written to Azure DevOps. UI thread only, apart from the run itself.

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "GUI_RedSquirrelHomeScreen.h"
#include "RedSquirrelNightly.h"
#include "RedSquirrelNightlyNode.h"
#include "RedSquirrelNightlyReal.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	class GUI_RedSquirrelNightly
	{
	public:
		GUI_RedSquirrelNightly();
		~GUI_RedSquirrelNightly();

		// Once, after the settings are loaded: reads the schedule and the kept reports, then the startup catch-up check.
		void Start();
		// Every frame: picks up a finished run, drives the timer.
		void Frame();
		void DrawSection(const RedSquirrelTheme& theme);   // Tests > Nightly
		void DrawReport(const RedSquirrelTheme& theme);    // the report page, over the window, while it is open
		HomeNightly HomeCard() const;
		nlohmann::json StateJson() const;                  // nightly_* keys

		// The buttons and ui actions. Each returns empty when done, else the short message.
		std::string RunNow();
		std::string Cancel();
		void OpenReport() { if (lastReport) { shown = *lastReport; reportOpen = true; triageNotice.clear(); summaryNotice.clear(); } }
		// The Morning report page of the kept report with this seq (0: the newest). False when there is none.
		bool OpenReportSeq(int seq);
		void Dismiss() { if (lastReport) dismissedSeq = lastReport->seq; }
		bool Running() const { return running; }

		// Failure triage (docs/plans/triage.md): the "Triage failures" button of the report page calls this with the report's seq; it starts the job and
		// returns "" or why it did not start. The reports the job reads are the ones under StoreRoot().
		void SetTriageHandler(std::function<std::string(int)> handler) { triageHandler = std::move(handler); }
		std::filesystem::path StoreRoot() const { return Store().Root(); }
		// Bench (docs/plans/bench.md) keeps its reports in this store and uses the same report page, triage and summary.
		NightlyStore ReportStore() const { return Store(); }
		void ReloadReports() { Refresh(); }
		std::string TriageReport(int seq) { return (triageHandler ? triageHandler(seq) : std::string("Failure triage is not available here.")); }
		std::string SummarizeReport(int seq) { return (summaryHandler ? summaryHandler(seq) : std::string("The Nightly summary is not available here.")); }
		// The kept report with this seq (0: the newest), from memory; nothing when there is none. "" or why Triage failures cannot start now.
		std::optional<NightlyReport> ReportBySeq(int seq) const;
		std::string TriageReason() const;
		// Nightly summary (docs/plans/nightlysummary.md): the "Summarize" button of the report page calls this with the report's seq; it starts the job and returns "" or why it did not.
		void SetSummaryHandler(std::function<std::string(int)> handler) { summaryHandler = std::move(handler); }
		std::string SummaryReason() const;   // "" or why Summarize cannot start now (there is no report)
		// do "agent.stub_nightly_fail": the demo store holds five seeded reports, the newest failed (RedSquirrelTriageDemo.h); their commits are
		// origin/master and story/2201-retrigger-review of the open repository when it has them. Returns "" or why not.
		// laterNights: two more failed nights after them (seven reports) for the Nightly summary walk.
		// failedRef: the commit of the newest (failed) report; do "agent.stub_bisect nightly=yes" gives the tip of its seeded branch.
		std::string StubFailedNight(const std::string& repoRoot, const std::string& failedRef = "story/2201-retrigger-review", bool laterNights = false);

		// The folder of the open repository: what the real check tests unless the setting nightly_repo names another.
		void SetRepositoryRoot(std::function<std::string()> provider) { repositoryRoot = std::move(provider); }

		// For the click script: the demo suite set, a fixed clock, the schedule, the stub speed and a simulated start of the app.
		std::string DemoWorld();
		std::string SetClock(const std::string& text);                 // ISO local time, or "real"
		std::string SetSchedule(const std::string& time, const std::string& days, const std::string& enabled);
		std::string SetStubSpeed(const std::string& mode);             // fast | slow
		std::string RestartApp();
		// What the real check runs, set like the Tests > Nightly settings: tier, steps (e.g. static,ui), repo (a folder, or app: the repository above the running
		// executable that has tests/ui/suite.json) and build (installed or command). An empty argument leaves that setting alone.
		std::string Configure(const std::string& tier, const std::string& steps, const std::string& repo, const std::string& build, const std::string& gtest = std::string());

	private:
		// What the flow preset "Nightly check" shares with this window: one run at a time (busy), the repository the window has open,
		// and the report a flow run kept. Held by the host the flow's nodes call, so it outlives any one frame.
		struct FlowShared
		{
			std::mutex mutex;
			std::string openRepository;
			std::string started;
			std::optional<NightlyReport> finished;
			std::atomic<bool> busy{ false };
		};
		void InstallFlowHost();
		struct Run
		{
			std::mutex mutex;
			std::optional<NightlyReport> finished;
			std::atomic<int> step{ 0 };
			std::atomic<bool> over{ false };
		};
		NightlyTime Now() const;
		NightlyStore Store() const;
		std::string StartRun(bool manual, bool caughtUpRun);
		void Collect();
		void Tick();
		void StartupCheck();
		void SaveSchedule();
		void LoadSchedule();
		void Refresh();
		std::optional<NightlyTime> LastRunTime() const;
		std::string StepNote(int index) const;
		void DrawSchedule(const RedSquirrelTheme& theme);
		void DrawSettings(const RedSquirrelTheme& theme);
		void DrawTextSetting(const RedSquirrelTheme& theme, const char* label, const char* key, int slot, const char* hint);
		NightlyConfig ReadConfig(const std::string& started) const;

		NightlySchedule schedule;
		bool demo = false;
		std::optional<NightlyTime> clockOverride;
		NightlyTime lastTick;
		std::shared_ptr<std::atomic<double>> secondsPerSuite = std::make_shared<std::atomic<double>>(0.5);
		std::string status = "Idle";           // Idle, Running, Done, Failed, Stopped by you
		std::string notice;
		std::string lane = "none";
		bool running = false;
		bool caughtUp = false;                 // this start of the app ran the missed night
		TaskId task = 0;
		std::shared_ptr<Run> run;
		std::vector<NightlyReport> reports;    // newest first
		std::optional<NightlyReport> lastReport;
		std::optional<NightlyReport> shown;    // the report page
		bool reportOpen = false;
		int dismissedSeq = 0;
		char timeText[8] = "02:30";
		bool timeEdited = false;
		std::function<std::string()> repositoryRoot;
		std::function<std::string(int)> triageHandler;
		std::string triageNotice;
		std::function<std::string(int)> summaryHandler;
		std::string summaryNotice;
		std::shared_ptr<FlowShared> flowShared = std::make_shared<FlowShared>();
		static constexpr int kTextSlots = 6;
		char settingTexts[kTextSlots][512] = {};   // the text settings being edited: build command, bench config, bench suites, llama folder, git bash, gtest filter
		bool settingEdited[kTextSlots] = {};
		bool settingTextsLoaded = false;
	};
}
