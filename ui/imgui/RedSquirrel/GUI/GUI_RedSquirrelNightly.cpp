#include "GUI_RedSquirrelNightly.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelGreyed.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelBenchNodes.h"   // kTestBenchNotInBuild
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelNightlyDemo.h"
#include "RedSquirrelNightlyStatic.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPendingWork.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelTriageDemo.h"
#include "RedSquirrelTriageSources.h"
#include "imgui.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront: the report page stays in front

namespace redsquirrel
{
	namespace
	{
		constexpr int kStepCount = 5;
		const char* const kStepTitles[kStepCount] = { "Build", "Run suites", "Static analysis", "Scale benchmark", "Morning report" };

		std::string Counts(const NightlyReport& report)
		{
			std::string text;
			if (report.FailedCount() > 0)
				text += std::to_string(report.FailedCount()) + " failed";
			if (report.FlakyCount() > 0)
				text += (text.empty() ? "" : ", ") + std::to_string(report.FlakyCount()) + " flaky";
			return text.empty() ? std::string("no failures") : text;
		}

		ChipState StateOf(const std::string& overall)
		{
			return overall == kNightlyPassed ? ChipState::Ok : overall == kNightlyFailed ? ChipState::Bad : ChipState::Warn;
		}

		std::string Seconds(double seconds)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.1f s", seconds);
			return text;
		}
	}

	GUI_RedSquirrelNightly::GUI_RedSquirrelNightly() = default;

	GUI_RedSquirrelNightly::~GUI_RedSquirrelNightly()
	{
		ClearNightlyFlowHost();
		if (running && task != 0)
			TaskHub::Instance().Cancel(task);   // the job holds its own state, so it may finish after this object
	}

	NightlyTime GUI_RedSquirrelNightly::Now() const
	{
		return clockOverride ? *clockOverride : NightlyNow();
	}

	NightlyStore GUI_RedSquirrelNightly::Store() const
	{
		return NightlyStore(DefaultDataFolder() / (demo ? "nightly-demo" : "nightly"));
	}

	namespace
	{
		// The Nightly settings as a configuration. Any thread (the flow preset reads it on its own); openRepository is the window's.
		NightlyConfig ReadNightlyConfig(const std::string& started, const std::string& openRepository, const std::filesystem::path& storeRoot)
		{
			NightlyConfig config;
			const auto setting = [](const char* key) { return RedSquirrelCapabilities::Setting(key); };
			const std::string tier = setting("nightly_tier");
			config.tier = NightlyTierRank(tier) >= 0 ? tier : std::string("nightly");
			config.useInstalledBuild = setting("nightly_build_mode") != "command";
			config.buildCommand = setting("nightly_build_command");
			config.steps = ParseNightlySteps(setting("nightly_steps"));
			const std::string repo = setting("nightly_repo");
			config.repoRoot = !repo.empty() ? FromUtf8(repo) : FromUtf8(openRepository);
			config.appExe = NightlyRunningExecutable();
			config.buildFolder = config.appExe.parent_path();
			if (!config.useInstalledBuild)
				if (const std::filesystem::path built = BuildFolderOfCommand(SplitCommandLine(config.buildCommand), config.repoRoot); !built.empty())
					config.buildFolder = built;
			config.outFolder = NightlyStore(storeRoot).FolderFor(started);
			config.workFolder = DefaultDataFolder() / "nightly-work";
			const std::string bench = setting("nightly_testbench_config");
			config.testBenchConfig = bench.empty() ? std::filesystem::path() : FromUtf8(bench);
			config.testBenchSuites = SplitNightlyList(setting("nightly_testbench_suites"));
			const std::string llama = setting("nightly_llama_folder");
			config.llamaFolder = llama.empty() ? std::filesystem::path() : FromUtf8(llama);
			const std::string bash = setting("nightly_git_bash");
			config.gitBash = bash.empty() ? std::filesystem::path() : FromUtf8(bash);
			config.gtestFilter = setting("nightly_gtest_filter");
			return config;
		}

		NightlyPlan RealPlan(NightlyConfig config)
		{
			NightlyRealParts parts;
			if (config.StepOn("static"))
			{
				// The static step judges what is new against the previous report; the reports are read here, in the task, not on every frame.
				const std::filesystem::path root = config.outFolder.parent_path();
				config.previousStaticKeys = PreviousStaticKeysFile(root, NightlyStore(root).Load());
				parts.staticAnalysis = MakeNightlyStaticStep(config);
			}
			return BuildRealNightlyPlan(config, parts);
		}
	}

	NightlyConfig GUI_RedSquirrelNightly::ReadConfig(const std::string& started) const
	{
		return ReadNightlyConfig(started, repositoryRoot ? repositoryRoot() : std::string(), Store().Root());
	}

	void GUI_RedSquirrelNightly::InstallFlowHost()
	{
		const std::shared_ptr<FlowShared> shared = flowShared;
		const std::filesystem::path root = Store().Root();
		NightlyFlowHost host;
		host.begin = [shared]() -> std::string
		{
			if (shared->busy.exchange(true))
				return "A nightly run is already on.";
			std::lock_guard<std::mutex> lock(shared->mutex);
			shared->started = FormatNightlyTime(NightlyNow());
			return {};
		};
		host.makePlan = [shared, root]
		{
			std::string started, repository;
			{
				std::lock_guard<std::mutex> lock(shared->mutex);
				started = shared->started;
				repository = shared->openRepository;
			}
			return RealPlan(ReadNightlyConfig(started, repository, root));
		};
		host.previous = [root]() -> std::optional<NightlyReport>
		{
			const std::vector<NightlyReport> kept = NightlyStore(root).Load();
			const NightlyReport* baseline = NightlyBaseline(kept);
			return baseline != nullptr ? std::optional<NightlyReport>(*baseline) : std::nullopt;
		};
		host.keep = [shared, root](NightlyReport& report)
		{
			{
				std::lock_guard<std::mutex> lock(shared->mutex);
				report.started = shared->started;
			}
			report.manual = true;
			NightlyStore(root).Save(report);
			{
				std::lock_guard<std::mutex> lock(shared->mutex);
				shared->finished = report;
			}
			shared->busy = false;
		};
		host.release = [shared] { shared->busy = false; };
		SetNightlyFlowHost(std::move(host));
	}

	void GUI_RedSquirrelNightly::LoadSchedule()
	{
		schedule = NightlySchedule();
		schedule.enabled = RedSquirrelCapabilities::Setting("nightly_enabled") == "on";
		schedule.minuteOfDay = ParseTimeOfDay(RedSquirrelCapabilities::Setting("nightly_time")).value_or(150);
		schedule.days = ParseNightlyDays(RedSquirrelCapabilities::Setting("nightly_days")).value_or(0x1Fu);
		schedule.since = ParseNightlyTime(RedSquirrelCapabilities::Setting("nightly_since"));
		std::snprintf(timeText, sizeof(timeText), "%s", FormatTimeOfDay(schedule.minuteOfDay).c_str());
	}

	void GUI_RedSquirrelNightly::SaveSchedule()
	{
		RedSquirrelCapabilities::SetSetting("nightly_enabled", schedule.enabled ? "on" : "off");
		RedSquirrelCapabilities::SetSetting("nightly_time", FormatTimeOfDay(schedule.minuteOfDay));
		RedSquirrelCapabilities::SetSetting("nightly_days", FormatNightlyDays(schedule.days));
		RedSquirrelCapabilities::SetSetting("nightly_since", schedule.since ? FormatNightlyTime(*schedule.since) : std::string());
	}

	void GUI_RedSquirrelNightly::Refresh()
	{
		reports = Store().Load();
		lastReport.reset();
		if (!reports.empty())
			lastReport = reports.front();
	}

	std::optional<NightlyTime> GUI_RedSquirrelNightly::LastRunTime() const
	{
		return lastReport ? ParseNightlyTime(lastReport->started) : std::nullopt;
	}

	void GUI_RedSquirrelNightly::Start()
	{
		InstallFlowHost();
		LoadSchedule();
		Refresh();
		lastTick = Now();
		StartupCheck();
	}

	void GUI_RedSquirrelNightly::StartupCheck()
	{
		caughtUp = false;
		if (running || !NightlyCatchUp(schedule, Now(), LastRunTime()))
			return;
		// A night was missed while the app was closed: run once now, however many nights passed.
		if (!StartRun(false, true).empty())
			caughtUp = false;
	}

	std::string GUI_RedSquirrelNightly::StartRun(bool manual, bool caughtUpRun)
	{
		if (running)
		{
			notice = "A nightly run is already on.";
			return notice;
		}
		const std::string started = FormatNightlyTime(Now());
		std::function<NightlyPlan()> makePlan;
		std::filesystem::path commitRepo;   // the revision tested is recorded in the report (failure triage reads it)
		if (demo)
		{
			const std::shared_ptr<std::atomic<double>> speed = secondsPerSuite;
			makePlan = [speed] { return NightlyDemoPlan([speed] { return speed->load(); }); };
		}
		else
		{
			const NightlyConfig config = ReadConfig(started);
			if (config.repoRoot.empty())
			{
				notice = "Open a repository first, or set nightly_repo: the Nightly check tests a repository.";
				return notice;
			}
			// The plan is made inside the task: finding the test programs walks the build folder.
			makePlan = [config] { return RealPlan(config); };
			commitRepo = config.repoRoot;
		}
		if (flowShared->busy.exchange(true))
		{
			notice = "A nightly run is already on.";
			return notice;
		}
		const NightlyStore store = Store();
		const std::optional<NightlyReport> baseline = NightlyBaseline(reports) != nullptr ? std::optional<NightlyReport>(*NightlyBaseline(reports)) : std::nullopt;
		auto state = std::make_shared<Run>();
		notice.clear();
		caughtUp = caughtUpRun;
		status = "Running";
		running = true;
		run = state;
		SubmitOptions options;
		options.lane = TaskLane::Background;
		options.key = "nightly.check";
		options.logAction = true;
		options.actionSource = (manual ? ActionSource::Person : ActionSource::Background);
		task = TaskHub::Instance().Submit("Nightly check", TaskKind::Flow,
			[state, makePlan, baseline, store, started, manual, caughtUpRun, commitRepo](TaskContext& context)
			{
				try
				{
					static const std::atomic<bool> never{ false };
					const std::atomic<bool>& cancel = context.CancelFlag() != nullptr ? *context.CancelFlag() : never;
					const NightlyPlan plan = makePlan();
					NightlyReport report = RunNightly(plan, baseline ? &*baseline : nullptr, cancel,
						[&state, &context](int step, int total, const std::string& title)
						{
							state->step = step;
							context.Progress(step, total, title);
						});
					report.started = started;
					report.manual = manual;
					report.caughtUp = caughtUpRun;
					report.commit = TriageGitRevision(commitRepo, "HEAD");
					store.Save(report);
					std::lock_guard<std::mutex> lock(state->mutex);
					state->finished = std::move(report);
				}
				catch (...)
				{
					context.Fail("The Nightly check stopped on an error");
				}
				state->over = true;
			},
			options);
		TaskInfo info;
		if (TaskHub::Instance().Find(task, info))
			lane = info.lane == TaskLane::Background ? "Background" : TaskLaneName(info.lane);
		return {};
	}

	std::string GUI_RedSquirrelNightly::RunNow()
	{
		return StartRun(true, false);
	}

	std::string GUI_RedSquirrelNightly::Cancel()
	{
		if (!running || task == 0)
			return "No nightly run is on";
		TaskHub::Instance().Cancel(task);
		return {};
	}

	void GUI_RedSquirrelNightly::Collect()
	{
		// The flow preset "Nightly check" runs the same check from the Flows place; its report lands here.
		NightlyFlowTick();
		if (repositoryRoot)
		{
			const std::string open = repositoryRoot();
			std::lock_guard<std::mutex> lock(flowShared->mutex);
			flowShared->openRepository = open;
		}
		if (!running)
		{
			std::optional<NightlyReport> flowReport;
			{
				std::lock_guard<std::mutex> lock(flowShared->mutex);
				flowReport.swap(flowShared->finished);
			}
			if (flowReport)
			{
				Refresh();
				status = flowReport->overall == kNightlyPassed ? "Done" : flowReport->overall == kNightlyFailed ? "Failed" : kNightlyStopped;
			}
			else if (flowShared->busy.load() && NightlyFlowIsLive())
				status = "Running";
			else if (flowShared->busy.load() && !NightlyFlowIsLive() && status == "Running")
				flowShared->busy = false;   // the flow ended without a report: do not hold the next run back
		}
		if (!running || !run)
			return;
		std::optional<NightlyReport> report;
		{
			std::lock_guard<std::mutex> lock(run->mutex);
			report = run->finished;
		}
		if (!report)
		{
			TaskInfo info;
			const bool gone = task != 0 && TaskHub::Instance().Find(task, info) && IsFinished(info.state);
			if (!run->over.load() && !gone)
				return;
			// The task ended without a report: stopped before it started, or an error.
			running = false;
			flowShared->busy = false;
			status = info.state == TaskState::Cancelled ? "Stopped by you" : "Failed";
			run.reset();
			return;
		}
		running = false;
		flowShared->busy = false;
		run.reset();
		Refresh();
		status = report->overall == kNightlyPassed ? "Done" : report->overall == kNightlyFailed ? "Failed" : kNightlyStopped;
	}

	void GUI_RedSquirrelNightly::Tick()
	{
		const NightlyTime now = Now();
		if (now < lastTick)
		{
			lastTick = now;   // the clock went back
			return;
		}
		if (now == lastTick)
			return;
		if (schedule.enabled && !running)
		{
			// The app drives the schedule: when a due time passes while it is open, the check starts.
			const std::optional<NightlyTime> due = NightlyLastDue(schedule, now);
			if (due && lastTick < *due)
				StartRun(false, false);
		}
		lastTick = now;
	}

	void GUI_RedSquirrelNightly::Frame()
	{
		Collect();
		Tick();
	}

	// ---- The click script's controls ----------------------------------------------------------------------------------
	std::string GUI_RedSquirrelNightly::DemoWorld()
	{
		if (running)
			return "A nightly run is on";
		demo = true;
		std::error_code ignored;
		std::filesystem::remove_all(Store().Root(), ignored);   // a clean set of nights: the first run has no night before it
		schedule = NightlySchedule();
		SaveSchedule();
		std::snprintf(timeText, sizeof(timeText), "%s", FormatTimeOfDay(schedule.minuteOfDay).c_str());
		secondsPerSuite->store(0.5);
		status = "Idle";
		notice.clear();
		caughtUp = false;
		reportOpen = false;
		shown.reset();
		dismissedSeq = 0;
		lane = "none";
		lastTick = Now();
		Refresh();
		return {};
	}

	std::optional<NightlyReport> GUI_RedSquirrelNightly::ReportBySeq(int seq) const
	{
		for (const NightlyReport& report : reports)   // newest first
			if (seq == 0 || report.seq == seq)
				return report;
		return std::nullopt;
	}

	std::string GUI_RedSquirrelNightly::TriageReason() const
	{
		if (!lastReport)
			return "There is no Nightly report yet.";
		if (lastReport->FailedCount() == 0)
			return "The newest Nightly report has no failed test.";
		return std::string();
	}

	bool GUI_RedSquirrelNightly::OpenReportSeq(int seq)
	{
		const std::optional<NightlyReport> report = ReportBySeq(seq);
		if (!report)
			return false;
		shown = *report;
		reportOpen = true;
		triageNotice.clear();
		summaryNotice.clear();
		return true;
	}

	std::string GUI_RedSquirrelNightly::SummaryReason() const
	{
		return (reports.empty() ? std::string("There is no Nightly report yet.") : std::string());
	}

	std::string GUI_RedSquirrelNightly::StubFailedNight(const std::string& repoRoot, const std::string& failedRef, bool laterNights)
	{
		if (running)
			return "A nightly run is on";
		DemoWorld();   // the demo store, emptied
		// The two git calls and the report files run on the background queue (the script's next step waits for them); the list of
		// reports is read again on the UI thread when they are written.
		PendingWork::Post([this, repoFolder = FromUtf8(repoRoot), failedRef, laterNights, storeRoot = Store().Root()]() -> PendingWork::Continuation
		{
			TriageDemoCommits commits;
			commits.green = TriageGitRevision(repoFolder, "origin/master");
			commits.failed = TriageGitRevision(repoFolder, failedRef);
			if (commits.green.empty())
				commits.green = "aaaaaaa000000000000000000000000000000000";
			if (commits.failed.empty())
				commits.failed = "bbbbbbb111111111111111111111111111111111";
			const std::string problem = TriageWriteDemoReports(storeRoot, commits, laterNights);
			return [this, problem]
			{
				if (!problem.empty())
					Log(LogLevel::Warning, "Seeding the failed night: " + problem);
				Refresh();
			};
		});
		return std::string();
	}

	std::string GUI_RedSquirrelNightly::SetClock(const std::string& text)
	{
		if (text == "real")
			clockOverride.reset();
		else if (const std::optional<NightlyTime> time = ParseNightlyTime(text))
			clockOverride = *time;
		else
			return "Not a time: " + text + " (use 2026-11-15T21:00 or real)";
		lastTick = Now();   // a jump of the clock is not a due time passing
		return {};
	}

	std::string GUI_RedSquirrelNightly::SetSchedule(const std::string& time, const std::string& days, const std::string& enabled)
	{
		NightlySchedule next = schedule;
		if (!time.empty())
		{
			const std::optional<int> minutes = ParseTimeOfDay(time);
			if (!minutes)
				return "Not a time of day: " + time + " (use 02:30)";
			next.minuteOfDay = *minutes;
		}
		if (!days.empty())
		{
			const std::optional<unsigned> mask = ParseNightlyDays(days);
			if (!mask)
				return "Not a list of days: " + days + " (use Mon,Tue,Wed)";
			next.days = *mask;
		}
		if (!enabled.empty())
			next.enabled = (enabled == "yes" || enabled == "on" || enabled == "true");
		if (next.enabled && !schedule.enabled)
			next.since = Now();   // nights before it was switched on are not missed
		schedule = next;
		std::snprintf(timeText, sizeof(timeText), "%s", FormatTimeOfDay(schedule.minuteOfDay).c_str());
		SaveSchedule();
		lastTick = Now();
		return {};
	}

	std::string GUI_RedSquirrelNightly::SetStubSpeed(const std::string& mode)
	{
		if (mode != "fast" && mode != "slow")
			return "Speed is fast or slow";
		secondsPerSuite->store(mode == "slow" ? 2.0 : 0.5);
		return {};
	}

	std::string GUI_RedSquirrelNightly::Configure(const std::string& tier, const std::string& steps, const std::string& repo, const std::string& build, const std::string& gtest)
	{
		if (running)
			return "A nightly run is on";
		if (demo)
			return "The demo suites are loaded; the real check is not in use";
		if (!tier.empty() && NightlyTierRank(tier) < 0)
			return "Tier is fast, merge, full or nightly";
		if (!build.empty() && build != "installed" && build != "command")
			return "Build is installed or command";
		if (!steps.empty() && steps != "none" && ParseNightlySteps(steps).empty())
			return "Steps are a list of unit, ui, testbench, static, scale (or none)";
		std::string repository = repo;
		if (repo == "app")
		{
			repository.clear();
			std::filesystem::path folder = NightlyRunningExecutable().parent_path();
			std::error_code error;
			for (int up = 0; up < 8 && !folder.empty(); ++up, folder = folder.parent_path())
			{
				if (std::filesystem::is_regular_file(folder / "tests" / "ui" / "suite.json", error))
				{
					repository = ToUtf8(folder);
					break;
				}
				if (folder == folder.parent_path())
					break;
			}
			if (repository.empty())
				return "No repository with tests/ui/suite.json above the app";
		}
		if (!tier.empty())
			RedSquirrelCapabilities::SetSetting("nightly_tier", tier);
		if (!build.empty())
			RedSquirrelCapabilities::SetSetting("nightly_build_mode", build);
		if (!steps.empty())
			RedSquirrelCapabilities::SetSetting("nightly_steps", steps == "none" ? std::string() : FormatNightlySteps(ParseNightlySteps(steps)));
		if (!repository.empty())
			RedSquirrelCapabilities::SetSetting("nightly_repo", repository);
		if (!gtest.empty())
			RedSquirrelCapabilities::SetSetting("nightly_gtest_filter", gtest == "all" ? std::string() : gtest);   // "all" clears it
		return {};
	}

	std::string GUI_RedSquirrelNightly::RestartApp()
	{
		if (running)
			return "A nightly run is on";
		status = "Idle";
		notice.clear();
		reportOpen = false;
		dismissedSeq = 0;
		lastTick = Now();
		Refresh();
		StartupCheck();
		return {};
	}

	// ---- State and the Home card ---------------------------------------------------------------------------------------
	nlohmann::json GUI_RedSquirrelNightly::StateJson() const
	{
		const std::optional<NightlyTime> next = NightlyNextRun(schedule, Now());
		return { { "nightly_status", status }, { "nightly_failed", lastReport ? lastReport->FailedCount() : 0 },
			{ "nightly_flaky", lastReport ? lastReport->FlakyCount() : 0 }, { "nightly_step", running && run ? run->step.load() : 0 },
			{ "nightly_lane", lane }, { "nightly_network", "no" }, { "nightly_pushed", "no" }, { "nightly_ado", "no" },
			{ "nightly_next", next ? FormatNightlyTime(*next) : std::string("off") }, { "nightly_catchup", caughtUp ? "yes" : "no" },
			{ "nightly_runs", reports.size() } };
	}

	HomeNightly GUI_RedSquirrelNightly::HomeCard() const
	{
		HomeNightly card;
		if (!lastReport || lastReport->seq == dismissedSeq)
			return card;
		card.show = true;
		card.overall = lastReport->overall;
		card.started = lastReport->started;
		card.failed = lastReport->FailedCount();
		card.flaky = lastReport->FlakyCount();
		for (const NightlyTestRef& test : lastReport->failed)
			if (card.failedNames.size() < 3)
				card.failedNames.push_back(test.name);
		for (const NightlyTestRef& test : lastReport->flaky)
			if (card.flakyNames.size() < 3)
				card.flakyNames.push_back(test.name);
		card.caughtUp = caughtUp;
		card.running = running;
		return card;
	}

	// ---- Tests > Nightly -----------------------------------------------------------------------------------------------
	std::string GUI_RedSquirrelNightly::StepNote(int index) const
	{
		if (!demo)
		{
			const NightlyConfig config = ReadConfig(std::string());
			if (running)
			{
				const int step = run ? run->step.load() : 0;
				const bool on = index == 0 ? !config.useInstalledBuild : index == 1 ? (config.StepOn("unit") || config.StepOn("ui") || config.StepOn("testbench"))
					: index == 2 ? config.StepOn("static") : index == 3 ? config.StepOn("scale") : true;
				if (!on)
					return "off";
				return index + 1 < step ? "done" : index + 1 == step ? "running" : "waiting";
			}
			if (lastReport && index < static_cast<int>(lastReport->steps.size()))
			{
				const NightlyStepReport& step = lastReport->steps[static_cast<std::size_t>(index)];
				return step.state == "passed" ? "done" : step.state + (step.note.empty() ? "" : ", " + step.note);
			}
			switch (index)
			{
			case 0: return config.useInstalledBuild ? "off, the installed build is used" : "runs the build command";
			case 1:
			{
				std::string parts;
				for (const auto& [id, name] : { std::pair<const char*, const char*>{ "unit", "unit tests" }, { "ui", "click-through tests" }, { "testbench", "TestBench suites" } })
					if (config.StepOn(id))
						parts += (parts.empty() ? "" : ", ") + std::string(name) + (std::string(id) == "unit" && !config.gtestFilter.empty() ? " (filter " + config.gtestFilter + ")" : std::string());
				return parts.empty() ? "off" : parts + " (" + config.tier + " tier)";
			}
			case 2: return config.StepOn("static") ? "on the branch" : "off";
			case 3: return config.StepOn("scale") ? "on, needs the generated repository" : "off";
			default: return "always runs, even after Cancel";
			}
		}
		if (running)
		{
			if (index == 0 || index == 3)
				return "off";   // the build and the scale run are off in this plan
			const int step = run ? run->step.load() : 0;
			return index + 1 < step ? "done" : index + 1 == step ? "running" : "waiting";
		}
		if (lastReport && index < static_cast<int>(lastReport->steps.size()))
		{
			const NightlyStepReport& step = lastReport->steps[static_cast<std::size_t>(index)];
			return step.state == "passed" ? "done" : step.state + (step.note.empty() ? "" : ", " + step.note);
		}
		switch (index)
		{
		case 0: return "off, the installed build is used";
		case 1: return demo ? "5 stub suites" : "the suites of Tests > Integration";
		case 2: return demo ? "stub" : "on the branch";
		case 3: return "off, needs the generated repository";
		default: return "always runs, even after Cancel";
		}
	}

	void GUI_RedSquirrelNightly::DrawSchedule(const RedSquirrelTheme& theme)
	{
		if (!BeginSectionCard(theme, "##nightlySchedule", "Schedule", {}, ICON_FA_MOON))
		{
			EndSectionCard();
			return;
		}
		bool on = schedule.enabled;
		if (SwitchRow(theme, "##nightlyOn", "Start by itself", "While RedSquirrel is open, at this time on the days picked. Nothing runs if the app is closed.", &on))
		{
			SetSchedule(std::string(), std::string(), on ? "yes" : "no");
		}
		SectionLabel(theme, "Time");
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
		if (ImGui::InputText("##nightlyTime", timeText, sizeof(timeText)))
			timeEdited = true;
		if (timeEdited && !ImGui::IsItemActive())
		{
			timeEdited = false;
			if (const std::optional<int> minutes = ParseTimeOfDay(timeText))
				SetSchedule(FormatTimeOfDay(*minutes), std::string(), std::string());
			else
				std::snprintf(timeText, sizeof(timeText), "%s", FormatTimeOfDay(schedule.minuteOfDay).c_str());
		}
		SectionLabel(theme, "Days");
		for (int day = 0; day < 7; ++day)
		{
			const bool picked = (schedule.days & (1u << day)) != 0;
			const std::string label = std::string(NightlyDayName(day)) + "##nightlyDay" + std::to_string(day);
			if (day > 0)
				ImGui::SameLine();
			if (DrawPill(theme, label.c_str(), picked ? TintedPill(theme, Token::Accent, 0.35f) : TintedPill(theme, Token::TextMuted, 0.1f)))
			{
				const unsigned toggled = schedule.days ^ (1u << day);
				if (toggled != 0)
					SetSchedule(std::string(), FormatNightlyDays(toggled), std::string());
			}
		}
		ImGui::Spacing();
		const std::optional<NightlyTime> next = NightlyNextRun(schedule, Now());
		KeyValue(theme, "Next run", next ? FormatNightlyDay(*next) : std::string("Off"));
		KeyValue(theme, "Last run", lastReport ? lastReport->started + "  " + lastReport->overall + ", " + Counts(*lastReport) : std::string("Never: press Run now"));
		ImGui::Spacing();
		if (PrimaryButton(theme, "Run now##nightlyRun"))
			RunNow();
		if (running)
		{
			ImGui::SameLine();
			if (SecondaryButton(theme, "Cancel##nightlyCancel"))
				Cancel();
		}
		if (lastReport)
		{
			ImGui::SameLine();
			if (SecondaryButton(theme, "Open report##nightlyOpen"))
				OpenReport();
		}
		if (!notice.empty())
			InfoBanner(theme, ChipState::Warn, notice.c_str());
		EndSectionCard();
	}

	void GUI_RedSquirrelNightly::DrawTextSetting(const RedSquirrelTheme& theme, const char* label, const char* key, int slot, const char* hint)
	{
		SectionLabel(theme, label);
		const std::string id = std::string("##nightlyText") + key;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint(id.c_str(), hint, settingTexts[slot], sizeof(settingTexts[slot])))
			settingEdited[slot] = true;
		if (settingEdited[slot] && !ImGui::IsItemActive())
		{
			settingEdited[slot] = false;
			RedSquirrelCapabilities::SetSetting(key, settingTexts[slot]);
		}
	}

	void GUI_RedSquirrelNightly::DrawSettings(const RedSquirrelTheme& theme)
	{
		if (!settingTextsLoaded)
		{
			settingTextsLoaded = true;
			const char* const keys[kTextSlots] = { "nightly_build_command", "nightly_testbench_config", "nightly_testbench_suites", "nightly_llama_folder", "nightly_git_bash", "nightly_gtest_filter" };
			for (int slot = 0; slot < kTextSlots; ++slot)
				std::snprintf(settingTexts[slot], sizeof(settingTexts[slot]), "%s", RedSquirrelCapabilities::Setting(keys[slot]).c_str());
		}
		if (!BeginSectionCard(theme, "##nightlySettings", "What the check runs", {}, ICON_FA_SLIDERS))
		{
			EndSectionCard();
			return;
		}
		const NightlyConfig config = ReadConfig(std::string());
		SectionLabel(theme, "Click-through tier (includes the lower tiers)");
		static const char* const tiers[] = { "fast", "merge", "full", "nightly" };
		int tier = (std::max)(0, NightlyTierRank(config.tier));
		if (SegmentedControl(theme, "##nightlyTier", tiers, 4, &tier, ImGui::GetContentRegionAvail().x))
			RedSquirrelCapabilities::SetSetting("nightly_tier", tiers[tier]);
		SectionLabel(theme, "Build");
		static const char* const builds[] = { "Use the installed build", "Run the build command" };
		int build = config.useInstalledBuild ? 0 : 1;
		if (SegmentedControl(theme, "##nightlyBuild", builds, 2, &build, ImGui::GetContentRegionAvail().x))
			RedSquirrelCapabilities::SetSetting("nightly_build_mode", build == 0 ? "installed" : "command");
		if (!config.useInstalledBuild)
			DrawTextSetting(theme, "Build command", "nightly_build_command", 0, "cmake --build out/build/x64-release --config Release");
		SectionLabel(theme, "Steps");
		const struct { const char* id; const char* label; } steps[] = { { "unit", "Unit tests" }, { "ui", "Click-through" }, { "testbench", "TestBench" },
			{ "static", "Static analysis" }, { "scale", "Scale benchmark" } };
		// The TestBench step and its two settings are shown but greyed, with the reason, in a build without TestBench.
#ifdef REDSQUIRREL_WITH_TESTBENCH
		const FeatureState benchState{ true, "" };
#else
		const FeatureState benchState{ false, kTestBenchNotInBuild };
#endif
		bool first = true;
		for (const auto& step : steps)
		{
			const bool isBench = (std::string(step.id) == "testbench");
			const bool on = config.StepOn(step.id) && (!isBench || benchState.allowed);
			const std::string label = std::string(step.label) + "##nightlyStep" + step.id;
			if (!first)
				ImGui::SameLine();
			first = false;
			if (isBench)
				BeginGreyed(benchState);
			const bool clicked = DrawPill(theme, label.c_str(), on ? TintedPill(theme, Token::Accent, 0.35f) : TintedPill(theme, Token::TextMuted, 0.1f));
			if (isBench)
				EndGreyed(benchState);
			if (clicked)
			{
				std::set<std::string> next = config.steps;
				if (on)
					next.erase(step.id);
				else
					next.insert(step.id);
				RedSquirrelCapabilities::SetSetting("nightly_steps", FormatNightlySteps(next));
			}
		}
		BeginGreyed(benchState);
		DrawTextSetting(theme, "TestBench config (bench.json)", "nightly_testbench_config", 1, benchState.allowed ? "empty: the TestBench step is skipped" : benchState.reason);
		DrawTextSetting(theme, "TestBench suites", "nightly_testbench_suites", 2, benchState.allowed ? "empty: the suites of the session Nightly" : benchState.reason);
		EndGreyed(benchState);
		DrawTextSetting(theme, "llama.cpp folder (for the llama and world scripts)", "nightly_llama_folder", 3, "empty: those scripts are skipped");
		DrawTextSetting(theme, "git bash (for the script fixtures)", "nightly_git_bash", 4, "empty: the usual place");
		DrawTextSetting(theme, "Unit test filter (--gtest_filter)", "nightly_gtest_filter", 5, "empty: all unit tests, e.g. Nightly*:Axis.*");
		EndSectionCard();
	}

	void GUI_RedSquirrelNightly::DrawSection(const RedSquirrelTheme& theme)
	{
		PageHeader(theme, ICON_FA_MOON, "Nightly check",
			"One check that runs by itself every night inside RedSquirrel. The answer waits on Home in the morning. Everything stays on this PC.");
		BeginCardColumns(theme, "##nightlyCols");
		NextCardCell();
		DrawSchedule(theme);
		NextCardCell();
		const ChipState chip = running ? ChipState::Info : status == "Failed" ? ChipState::Bad : status == "Idle" ? ChipState::Neutral : status == kNightlyStopped ? ChipState::Warn : ChipState::Ok;
		if (BeginSectionCard(theme, "##nightlySteps", "Steps", { { status, chip } }, ICON_FA_PLAY))
		{
			for (int index = 0; index < kStepCount; ++index)
			{
				KeyValue(theme, kStepTitles[index], StepNote(index));
				if (!running && lastReport && index < static_cast<int>(lastReport->steps.size()))
					for (const NightlyStepReport& part : lastReport->steps[static_cast<std::size_t>(index)].parts)
						KeyValue(theme, ("    " + part.title).c_str(), part.state + (part.note.empty() ? "" : ", " + part.note));
			}
			ImGui::Spacing();
			if (running)
			{
				const int step = run ? (std::max)(1, run->step.load()) : 1;
				char progress[32];
				std::snprintf(progress, sizeof(progress), "Step %d of %d", step, kStepCount);
				ImGui::TextUnformatted(progress);
			}
			else if (status == kNightlyStopped)
				ImGui::TextUnformatted("Stopped by you");
			if (caughtUp)
				ImGui::TextUnformatted("Caught up: a night missed while the app was closed ran once at start.");
		}
		EndSectionCard();
		EndCardColumns();
		if (!demo)
			DrawSettings(theme);
		if (BeginSectionCard(theme, "##nightlyPast", "Past nights", {}, ICON_FA_FILE_LINES))
		{
			if (reports.empty())
				EmptyState(theme, ICON_FA_MOON, "No nights yet. Press Run now above, or leave the app open at the scheduled time: the first report appears here.");
			for (std::size_t index = 0; index < reports.size() && index < 8; ++index)
			{
				// One click opens that night's report.
				ImGui::PushID(reports[index].seq);
				if (Link(theme, "##pastNight", (reports[index].started + "   " + reports[index].overall + "   " + Counts(reports[index])).c_str()))
					OpenReportSeq(reports[index].seq);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open the report of %s", reports[index].started.c_str());
				ImGui::PopID();
			}
		}
		EndSectionCard();
	}

	// ---- The report page -----------------------------------------------------------------------------------------------
	void GUI_RedSquirrelNightly::DrawReport(const RedSquirrelTheme& theme)
	{
		if (!reportOpen || !shown)
			return;
		const NightlyReport& report = *shown;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 size((std::min)(viewport->WorkSize.x - theme.metrics.Scaled(80.0f), theme.metrics.Scaled(1040.0f)),
			(std::min)(viewport->WorkSize.y - theme.metrics.Scaled(60.0f), theme.metrics.Scaled(700.0f)));
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - size.x) * 0.5f, viewport->WorkPos.y + (viewport->WorkSize.y - size.y) * 0.5f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(size, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(16.0f), theme.metrics.Scaled(14.0f)));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ToVec4(theme.Get(Token::Surface1)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
		if (ImGui::Begin("###RedSquirrel/NightlyReport", nullptr, flags))
		{
			const StyleScope style(theme);
			if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			TitleText(theme, "Morning report");
			ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
			if (IconOnlyButton(ICON_FA_XMARK "##nightlyClose", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				reportOpen = false;
			StateChip(theme, report.overall.c_str(), StateOf(report.overall));
			ImGui::SameLine();
			ImGui::Text("%s, took %s%s", report.started.c_str(), Seconds(report.seconds).c_str(), report.manual ? ", Run now" : "");
			int passed = 0, failed = 0, flaky = 0;
			for (const NightlySuiteReport& suite : report.suites)
			{
				passed += suite.passed;
				failed += suite.failed;
				flaky += suite.flaky;
			}
			ImGui::Text("%d passed, %d failed, %d flaky in %d suites", passed, failed, flaky, static_cast<int>(report.suites.size()));
			{
				if (MotionButton("Summarize"))
				{
					summaryNotice = summaryHandler ? summaryHandler(report.seq) : std::string("The Nightly summary is not available here.");
					if (summaryNotice.empty())
						reportOpen = false;   // the job is open in the Jobs place
				}
				ImGui::SameLine();
				TextDisabledWrapped("One card: what changed since the previous night, flaky tests, timings, commits in range. Reads only; nothing leaves this PC.");
				if (!summaryNotice.empty())
					ImGui::TextWrapped("%s", summaryNotice.c_str());
			}
			if (report.FailedCount() > 0)
			{
				if (MotionButton("Triage failures"))
				{
					triageNotice = triageHandler ? triageHandler(report.seq) : std::string("Failure triage is not available here.");
					if (triageNotice.empty())
						reportOpen = false;   // the job is open in the Jobs place
				}
				ImGui::SameLine();
				TextDisabledWrapped("Groups the failures, checks for known flaky tests, ranks the suspect commits and drafts bug reports. Reads only; nothing leaves this PC.");
				if (!triageNotice.empty())
					ImGui::TextWrapped("%s", triageNotice.c_str());
			}
			ImGui::Spacing();

			const auto openLog = [this, &report, &theme](const char* id, const std::string& relative)
			{
				if (Link(theme, id, relative.c_str()))
				{
					std::string failure;
					OpenWithSystem(Store().Root() / report.folder / std::filesystem::path(relative), failure);
				}
			};
			bool anyLog = false;
			for (const NightlySuiteReport& suite : report.suites)
				anyLog = anyLog || !suite.log.empty();
			SectionLabel(theme, "Suites");
			if (ImGui::BeginTable("##nightlySuites", anyLog ? 7 : 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
			{
				// Suite and Passed (which also holds a skip reason) stretch; the small ones fit their content.
				ImGui::TableSetupColumn("Suite", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				ImGui::TableSetupColumn("Tier", ImGuiTableColumnFlags_WidthFixed);
				ImGui::TableSetupColumn("Passed", ImGuiTableColumnFlags_WidthStretch, 5.0f);
				ImGui::TableSetupColumn("Failed", ImGuiTableColumnFlags_WidthFixed);
				ImGui::TableSetupColumn("Flaky", ImGuiTableColumnFlags_WidthFixed);
				ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("1234.5 s").x + 2.0f * ImGui::GetStyle().CellPadding.x);
				if (anyLog)
					ImGui::TableSetupColumn("Log", ImGuiTableColumnFlags_WidthFixed);
				ImGui::TableHeadersRow();
				// Failed suites first, then flaky ones, then the rest in the order they ran.
				std::vector<const NightlySuiteReport*> ordered;
				for (const NightlySuiteReport& suite : report.suites)
					ordered.push_back(&suite);
				std::stable_sort(ordered.begin(), ordered.end(), [](const NightlySuiteReport* left, const NightlySuiteReport* right)
				{
					const auto rank = [](const NightlySuiteReport& item) { return (item.failed > 0 ? 0 : item.flaky > 0 ? 1 : 2); };
					return rank(*left) < rank(*right);
				});
				for (const NightlySuiteReport* picked : ordered)
				{
					const NightlySuiteReport& suite = *picked;
					ImGui::PushID(suite.name.c_str());
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					FittedText(suite.name, ImGui::GetContentRegionAvail().x);   // a long suite name is cut with its tooltip
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(suite.tier.c_str());
					if (suite.waiting || !suite.skipReason.empty())
					{
						ImGui::TableNextColumn();
						ImGui::TextWrapped("%s", suite.waiting ? (suite.skipReason.empty() ? "waiting for approval" : suite.skipReason.c_str()) : ("skipped: " + suite.skipReason).c_str());
						ImGui::PopID();
						continue;
					}
					ImGui::TableNextColumn();
					ImGui::Text("%d", suite.passed);
					ImGui::TableNextColumn();
					ImGui::Text("%d", suite.failed);
					ImGui::TableNextColumn();
					ImGui::Text("%d", suite.flaky);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(Seconds(suite.seconds).c_str());
					if (anyLog)
					{
						ImGui::TableNextColumn();
						if (!suite.log.empty())
							openLog(("##log" + suite.name).c_str(), suite.log);
						if (!suite.rerunLog.empty())
						{
							ImGui::SameLine();
							openLog(("##rerunlog" + suite.name).c_str(), suite.rerunLog);
						}
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			if (report.suites.empty())
				TextDisabledWrapped("No suite ran in this report.");
			ImGui::Spacing();

			bool anyStepDetail = false;
			for (const NightlyStepReport& step : report.steps)
				anyStepDetail = anyStepDetail || !step.parts.empty() || !step.log.empty();
			if (anyStepDetail)
			{
				SectionLabel(theme, "Steps and their logs");
				if (ImGui::BeginTable("##nightlyStepsTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
				{
					ImGui::TableSetupColumn("Step", ImGuiTableColumnFlags_WidthFixed);
					ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("1234.5 s").x + 2.0f * ImGui::GetStyle().CellPadding.x);
					ImGui::TableSetupColumn("Log", ImGuiTableColumnFlags_WidthFixed);
					ImGui::TableHeadersRow();
					const auto row = [&](const NightlyStepReport& step, bool part)
					{
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted((std::string(part ? "    " : "") + step.title).c_str());
						ImGui::TableNextColumn();
						ImGui::TextWrapped("%s", (step.state + (step.note.empty() ? "" : ", " + step.note)).c_str());
						for (const std::string& detail : step.details)
							ImGui::TextWrapped("  %s", detail.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(Seconds(step.seconds).c_str());
						ImGui::TableNextColumn();
						if (!step.log.empty())
							openLog(("##steplog" + step.id).c_str(), step.log);
					};
					for (const NightlyStepReport& step : report.steps)
					{
						row(step, false);
						for (const NightlyStepReport& part : step.parts)
							row(part, true);
					}
					ImGui::EndTable();
				}
				ImGui::Spacing();
			}
			if (ImGui::BeginTable("##nightlyNew", 2, ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableNextColumn();
				SectionLabel(theme, "New since last night");
				if (report.newFailures.empty())
					TextDisabledWrapped("No new failures.");
				for (const NightlyTestRef& test : report.newFailures)
					ImGui::TextWrapped("%s  (%s)", test.name.c_str(), test.suite.c_str());
				ImGui::TableNextColumn();
				SectionLabel(theme, "Flaky tests");
				if (report.flaky.empty())
					TextDisabledWrapped("No flaky tests.");
				for (const NightlyTestRef& test : report.flaky)
					ImGui::TextWrapped("%s  (%s): failed, then passed on rerun", test.name.c_str(), test.suite.c_str());
				ImGui::EndTable();
			}
			ImGui::Spacing();
			if (ImGui::BeginTable("##nightlyMore", 3, ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableNextColumn();
				SectionLabel(theme, "Freezes");
				if (report.freezes.empty())
					TextDisabledWrapped("None found.");
				for (const std::string& line : report.freezes)
					ImGui::TextWrapped("%s", line.c_str());
				ImGui::TableNextColumn();
				SectionLabel(theme, "Screenshots awaiting approval");
				if (report.screenshots.empty())
					TextDisabledWrapped("None.");
				for (const std::string& line : report.screenshots)
					ImGui::TextWrapped("%s", line.c_str());
				ImGui::TableNextColumn();
				SectionLabel(theme, "Slow steps");
				if (report.slowSteps.empty())
					TextDisabledWrapped("None against the night before.");
				for (const NightlySlowStep& slow : report.slowSteps)
					ImGui::TextWrapped("%s: %s against %s", slow.name.c_str(), Seconds(slow.seconds).c_str(), Seconds(slow.baseline).c_str());
				ImGui::EndTable();
			}
			ImGui::Spacing();
			SectionLabel(theme, "Files");
			TextDisabledWrapped("Written on this PC, in the app data folder: nightly/%s/report.md and report.json. Nothing was sent anywhere.", report.folder.c_str());
		}
		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}
}
