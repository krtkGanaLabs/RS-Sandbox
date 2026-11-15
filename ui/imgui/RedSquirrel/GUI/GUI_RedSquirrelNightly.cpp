#include "GUI_RedSquirrelNightly.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelNightlyDemo.h"
#include "RedSquirrelPaths.h"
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
		if (!demo)
		{
			notice = "There are no suites to run yet: the Nightly check runs the suites of Tests > Integration once they are set up here.";
			return notice;
		}
		const std::shared_ptr<std::atomic<double>> speed = secondsPerSuite;
		NightlyPlan plan = NightlyDemoPlan([speed] { return speed->load(); });
		const NightlyStore store = Store();
		const std::optional<NightlyReport> baseline = NightlyBaseline(reports) != nullptr ? std::optional<NightlyReport>(*NightlyBaseline(reports)) : std::nullopt;
		const std::string started = FormatNightlyTime(Now());
		auto state = std::make_shared<Run>();
		notice.clear();
		caughtUp = caughtUpRun;
		status = "Running";
		running = true;
		run = state;
		SubmitOptions options;
		options.lane = TaskLane::Background;
		options.key = "nightly.check";
		task = TaskHub::Instance().Submit("Nightly check", TaskKind::Flow,
			[state, plan, baseline, store, started, manual, caughtUpRun](TaskContext& context)
			{
				try
				{
					static const std::atomic<bool> never{ false };
					const std::atomic<bool>& cancel = context.CancelFlag() != nullptr ? *context.CancelFlag() : never;
					NightlyReport report = RunNightly(plan, baseline ? &*baseline : nullptr, cancel,
						[&state, &context](int step, int total, const std::string& title)
						{
							state->step = step;
							context.Progress(step, total, title);
						});
					report.started = started;
					report.manual = manual;
					report.caughtUp = caughtUpRun;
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
			status = info.state == TaskState::Cancelled ? "Stopped by you" : "Failed";
			run.reset();
			return;
		}
		running = false;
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
		KeyValue(theme, "Last run", lastReport ? lastReport->started + "  " + lastReport->overall : std::string("Never"));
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
				KeyValue(theme, kStepTitles[index], StepNote(index));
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
		if (BeginSectionCard(theme, "##nightlyPast", "Past nights", {}, ICON_FA_FILE_LINES))
		{
			if (reports.empty())
				EmptyState(theme, ICON_FA_MOON, "No nights yet: the first report appears here after a run.");
			for (std::size_t index = 0; index < reports.size() && index < 8; ++index)
				ImGui::Text("%s   %s   %s", reports[index].started.c_str(), reports[index].overall.c_str(), Counts(reports[index]).c_str());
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
			ImGui::Spacing();

			SectionLabel(theme, "Suites");
			if (ImGui::BeginTable("##nightlySuites", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("Suite", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				ImGui::TableSetupColumn("Tier", ImGuiTableColumnFlags_WidthStretch, 1.5f);
				ImGui::TableSetupColumn("Passed");
				ImGui::TableSetupColumn("Failed");
				ImGui::TableSetupColumn("Flaky");
				ImGui::TableSetupColumn("Time");
				ImGui::TableHeadersRow();
				for (const NightlySuiteReport& suite : report.suites)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(suite.name.c_str());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(suite.tier.c_str());
					if (suite.waiting)
					{
						ImGui::TableNextColumn();
						ImGui::TextUnformatted("waiting for approval");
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
				}
				ImGui::EndTable();
			}
			if (report.suites.empty())
				TextDisabledWrapped("No suite ran in this report.");
			ImGui::Spacing();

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
