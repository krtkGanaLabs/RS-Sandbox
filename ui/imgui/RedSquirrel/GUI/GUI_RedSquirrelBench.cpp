#include "GUI_RedSquirrelBench.h"

#include <algorithm>
#include <cfloat>
#include <cstdlib>
#include <cstdio>
#include <thread>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		std::string Seconds(double value)
		{
			char buffer[32];
			std::snprintf(buffer, sizeof(buffer), "%.1f s", value);
			return buffer;
		}

		ChipState ChipOf(BenchLaneState laneState)
		{
			switch (laneState)
			{
			case BenchLaneState::Running: return ChipState::Info;
			case BenchLaneState::Passed: return ChipState::Ok;
			case BenchLaneState::Failed: return ChipState::Bad;
			case BenchLaneState::Stopped: return ChipState::Warn;
			default: return ChipState::Neutral;
			}
		}

		// The elapsed time of a lane: a running lane counts on from the last change.
		double ElapsedOf(const BenchRun& run, const BenchLane& lane)
		{
			if (lane.state != BenchLaneState::Running)
				return lane.seconds;
			return (std::max)(lane.seconds, std::chrono::duration<double>(std::chrono::steady_clock::now() - run.began).count() - lane.startOffset);
		}

		std::string LaneKey(const std::string& id)
		{
			return "bench_lane_" + id;
		}
	}

	GUI_RedSquirrelBench::GUI_RedSquirrelBench() = default;

	GUI_RedSquirrelBench::~GUI_RedSquirrelBench()
	{
		if (running && task != 0)
			TaskHub::Instance().Cancel(task);
	}

	BenchSettings GUI_RedSquirrelBench::ReadSettings(const std::string& started) const
	{
		const std::filesystem::path repo = FromUtf8(hooks.repositoryRoot ? hooks.repositoryRoot() : std::string());
		BenchSettings settings = ReadBenchSettings([](const char* key) { return RedSquirrelCapabilities::Setting(key); }, repo, DefaultDataFolder());
		settings.started = started;
		settings.runId = "bench-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 100000000);
		settings.reportFolder = hooks.store().FolderFor(started);
		if (stub)
		{
			// The scripted executor: no compiler, a scratch folder of its own, a short wait per phase so a lane can be seen running.
			const std::filesystem::path scratch = DefaultDataFolder() / "bench" / "stub";
			settings = BenchStubSettings(settings, scratch, 0.6);
		}
		return settings;
	}

	std::string GUI_RedSquirrelBench::RunAll()
	{
		return RunPlan(Plan{});
	}

	bool GUI_RedSquirrelBench::BuildConfigured() const
	{
		return (stub || !RedSquirrelCapabilities::Setting("bench_build_command").empty() || !RedSquirrelCapabilities::Setting("nightly_build_command").empty()
			|| !RedSquirrelCapabilities::Setting("bench_build_folder").empty());
	}

	std::string GUI_RedSquirrelBench::RunPlan(const Plan& plan)
	{
		if (running)
			return (notice = "A Bench run is already on.");
		if (!hooks.store || !hooks.repositoryRoot)
			return (notice = "Bench is not available here.");
		if (hooks.repositoryRoot().empty())
			return (notice = "Open a repository first: Bench builds and tests a repository.");
		const std::string started = hooks.now ? hooks.now() : std::string("now");
		BenchSettings settings = ReadSettings(started);
		if (!plan.onlyFilter.empty())
		{
			settings.onlyFilter = plan.onlyFilter;   // a test filter: those tests, in the shards, nothing else
			settings.scripts.clear();
			settings.tier.clear();
		}
		if (!plan.scripts.empty())
		{
			settings.scripts = plan.scripts;         // a click script: the scripts lane alone
			settings.tier.clear();
			settings.scriptsOnly = true;
		}
		if (!plan.onlyFilter.empty() || !plan.scripts.empty())
			settings.buildCommand.clear();           // a card runs what is built; it does not start a build of its own
		if (settings.buildCommand.empty() && settings.programs.empty())
		{
			std::error_code ignored;
			if (!std::filesystem::is_directory(settings.buildFolder, ignored))
				return (notice = "Set a build command in Bench settings (or nightly_build_command): there is nothing built yet to test.");
		}
		const NightlyStore store = hooks.store();
		const std::optional<NightlyReport> baseline = hooks.newestReport ? hooks.newestReport() : std::nullopt;
		const auto run = std::make_shared<State>();
		state = run;
		shown.reset();
		shownVersion = 0;
		notice.clear();
		running = true;
		everRan = true;
		startedAt = started;
		reportSeq = 0;
		reportKind.clear();
		BenchRun first;
		first.state = "Running";
		first.began = std::chrono::steady_clock::now();
		run->board.Publish(std::make_shared<const BenchRun>(first));
		SubmitOptions options;
		options.lane = TaskLane::Background;
		options.key = "bench.run";
		options.logAction = true;   // a run the person started: one action log entry when it ends
		task = TaskHub::Instance().Submit(plan.title.empty() ? std::string("Bench: build and test") : plan.title, TaskKind::Checks,
			[run, settings, store, baseline](TaskContext& context)
			{
				try
				{
					static const std::atomic<bool> never{ false };
					const std::atomic<bool>& cancel = context.CancelFlag() != nullptr ? *context.CancelFlag() : never;
					BenchOutcome outcome = RunBench(settings, baseline ? &*baseline : nullptr, cancel,
						[&run, &context](const BenchRun& value)
						{
							run->board.Publish(std::make_shared<const BenchRun>(value));
							context.Progress(value.TestCount(), 0, value.state);
						});
					const std::filesystem::path folder = BenchSaveReport(store, outcome.report, outcome.run);
					outcome.run.reportSeq = folder.empty() ? 0 : outcome.report.seq;
					run->reportKind = outcome.report.kind;
					run->reportSeq = outcome.run.reportSeq;
					run->board.Publish(std::make_shared<const BenchRun>(outcome.run));
				}
				catch (...)
				{
					context.Fail("The Bench run stopped on an error");
				}
				run->over = true;
			},
			options);
		lane = "Background";
		return {};
	}

	std::string GUI_RedSquirrelBench::Cancel()
	{
		if (!running || task == 0)
			return "No Bench run is on";
		TaskHub::Instance().Cancel(task);
		return {};
	}

	std::string GUI_RedSquirrelBench::ArmStub()
	{
		if (running)
			return "A Bench run is on";
		stub = true;
		return {};
	}

	void GUI_RedSquirrelBench::Frame()
	{
		if (state->board.Version() != shownVersion)
		{
			shownVersion = state->board.Version();
			shown = state->board.Get();
		}
		if (running && state->over.load())
		{
			running = false;
			reportSeq = state->reportSeq.load();
			reportKind = state->reportKind;
			if (reportSeq > 0 && hooks.reportsChanged)
				hooks.reportsChanged();   // the Nightly object reads the store again, so Open report finds it
			shown = state->board.Get();
		}
	}

	nlohmann::json GUI_RedSquirrelBench::StateJson() const
	{
		nlohmann::json json = { { "bench_state", shown ? shown->state : std::string("Idle") }, { "bench_lanes", shown ? shown->lanes.size() : 0 },
			{ "bench_shards", shown ? shown->shards : 0 }, { "bench_tests", shown ? shown->TestCount() : 0 }, { "bench_failed", shown ? shown->failed : 0 },
			{ "bench_slowest_first", shown && !shown->slowest.empty() ? shown->slowest.front().name : std::string() },
			{ "bench_report_kind", reportKind }, { "bench_report_seq", reportSeq }, { "bench_lane", lane }, { "bench_stub", stub ? "yes" : "no" },
			{ "bench_network", "no" }, { "bench_pushed", "no" }, { "bench_source_changed", shown && shown->sourceChanged ? "yes" : "no" },
			{ "bench_suggested_shards", shown ? shown->suggestion.shards : 0 } };
		if (shown)
			for (const BenchLane& item : shown->lanes)
				json[LaneKey(item.id)] = BenchLaneStateName(item.state);
		return json;
	}

	void GUI_RedSquirrelBench::DrawTextSetting(const RedSquirrelTheme& theme, const char* label, const char* key, int slot, const char* hint)
	{
		SectionLabel(theme, label);
		const std::string id = std::string("##benchText") + key;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint(id.c_str(), hint, settingTexts[slot], sizeof(settingTexts[slot])))
			settingEdited[slot] = true;
		if (settingEdited[slot] && !ImGui::IsItemActive())
		{
			settingEdited[slot] = false;
			RedSquirrelCapabilities::SetSetting(key, settingTexts[slot]);
		}
	}

	void GUI_RedSquirrelBench::DrawSettings(const RedSquirrelTheme& theme)
	{
		if (!settingTextsLoaded)
		{
			settingTextsLoaded = true;
			const char* const keys[kTextSlots] = { "bench_build_command", "bench_build_folder", "bench_test_programs", "bench_shards", "bench_serial_filter", "bench_scripts", "bench_script_parallel" };
			for (int slot = 0; slot < kTextSlots; ++slot)
				std::snprintf(settingTexts[slot], sizeof(settingTexts[slot]), "%s", RedSquirrelCapabilities::Setting(keys[slot]).c_str());
		}
		if (BeginSectionCard(theme, "##benchSettings", "Settings", {}, ICON_FA_SLIDERS))
		{
			DrawTextSetting(theme, "Build command", "bench_build_command", 0, "empty: the Nightly build command, e.g. cmake --build out/build/x64-release --config Release");
			DrawTextSetting(theme, "Build folder", "bench_build_folder", 1, "empty: <app data>/bench/<repository>/build (never your own build folder)");
			DrawTextSetting(theme, "Test programs", "bench_test_programs", 2, "RSCoreTests, RedSquirrelTests, *Tests (names or globs)");
			DrawTextSetting(theme, "Shards", "bench_shards", 3, "empty: min(4, cores / 2)");
			DrawTextSetting(theme, "Serial-only tests", "bench_serial_filter", 4, "SyncTest.*:LocalModelManager.*:TaskHub*  (- for none)");
			DrawTextSetting(theme, "Click scripts", "bench_scripts", 5, "a tier (fast, merge, full, nightly) or script names; empty: none");
			DrawTextSetting(theme, "Scripts at a time", "bench_script_parallel", 6, "2");
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelBench::DrawSection(const RedSquirrelTheme& theme)
	{
		PageHeader(theme, ICON_FA_GAUGE_HIGH, "Bench",
			"One click: build in a folder of its own, run the unit tests as parallel shards, then the serial-only tests. Reads your code, never changes it. Everything stays on this PC.");
		const BenchRun* run = shown.get();
		const ChipState chip = running ? ChipState::Info : !run ? ChipState::Neutral : run->state == "Failed" ? ChipState::Bad : run->state == kNightlyStopped ? ChipState::Warn : ChipState::Ok;
		if (BeginSectionCard(theme, "##benchBoard", "Board", { { run ? run->state : std::string("Idle"), chip } }, ICON_FA_PLAY))
		{
			if (PrimaryButton(theme, "Run all##benchRun", !running))
				RunAll();
			if (running)
			{
				ImGui::SameLine();
				if (SecondaryButton(theme, "Cancel##benchCancel"))
					Cancel();
			}
			if (!notice.empty())
				InfoBanner(theme, ChipState::Warn, notice.c_str());
			ImGui::Spacing();
			if (!everRan || run == nullptr || run->lanes.empty())
			{
				const int planned = (std::max)(1, RedSquirrelCapabilities::Setting("bench_shards").empty() ? DefaultBenchShards(std::thread::hardware_concurrency()) : std::atoi(RedSquirrelCapabilities::Setting("bench_shards").c_str()));
				const std::string line = running ? std::string("Starting: the lanes appear in a moment.") : "Never run. Press Run all: build, then the tests as " + std::to_string(planned) + " shards in parallel, then the serial-only tests.";
				EmptyState(theme, ICON_FA_GAUGE_HIGH, line.c_str());
			}
			else
			{
				// The answer first: how the last run ended, how many tests, how long, and when it began.
				if (!running)
				{
					const int count = run->TestCount();
					char answer[160];
					if (run->failed > 0)
						std::snprintf(answer, sizeof(answer), "%d of %d tests failed", run->failed, count);
					else if (count > 0)
						std::snprintf(answer, sizeof(answer), "%s %d %s passed", count == 1 ? "The" : "All", count, count == 1 ? "test" : "tests");
					else
						std::snprintf(answer, sizeof(answer), "No test ran");
					ImGui::TextColored(ToVec4(theme.Get(run->failed > 0 ? Token::Error : count > 0 ? Token::Success : Token::TextMuted)), "%s", answer);
					if (!startedAt.empty())
						TextDisabledWrapped("Run of %s, %s", startedAt.c_str(), Seconds(run->wallSeconds).c_str());
					ImGui::Spacing();
				}
				// Failed tests before the lanes: the thing to look at first. A long name is cut with its tooltip.
				if (!run->failedTests.empty())
				{
					SectionLabel(theme, "Failed tests");
					for (const BenchTest& test : run->failedTests)
					{
						ImGui::PushID(test.name.c_str());
						ImGui::Bullet();
						FittedText(test.name + "  (" + test.program + ")", ImGui::GetContentRegionAvail().x);
						ImGui::PopID();
					}
					ImGui::Spacing();
				}
				if (ImGui::BeginTable("##benchLanes", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
				{
					ImGui::TableSetupColumn("Lane", ImGuiTableColumnFlags_WidthStretch, 3.0f);
					ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed);
					ImGui::TableSetupColumn("Progress", ImGuiTableColumnFlags_WidthStretch, 4.0f);
					ImGui::TableSetupColumn("Elapsed", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("1234.5 s").x + 2.0f * ImGui::GetStyle().CellPadding.x);
					ImGui::TableHeadersRow();
					for (const BenchLane& item : run->lanes)
					{
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(item.title.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(BenchLaneStateName(item.state));
						ImGui::TableNextColumn();
						if (item.total > 0)
						{
							const float fraction = static_cast<float>(item.done) / static_cast<float>(item.total);
							char label[64];
							std::snprintf(label, sizeof(label), "%d of %d", item.done, item.total);
							ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0.0f), label);
						}
						else
							ImGui::TextDisabled("%s", item.note.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(Seconds(ElapsedOf(*run, item)).c_str());
					}
					ImGui::EndTable();
				}
				ImGui::Spacing();
				SectionLabel(theme, "Totals");
				char totals[160];
				std::snprintf(totals, sizeof(totals), "%d passed, %d failed, %d skipped", run->passed, run->failed, run->skipped);
				ImGui::TextUnformatted(totals);
				const double wall = running ? std::chrono::duration<double>(std::chrono::steady_clock::now() - run->began).count() : run->wallSeconds;
				KeyValue(theme, "Wall time", Seconds(wall));
				KeyValue(theme, "Test time", Seconds(run->testSeconds));
				if (!running && run->wallSeconds > 0.0 && run->testSeconds > 0.0)
				{
					char speed[32];
					std::snprintf(speed, sizeof(speed), "%.1fx", run->testSeconds / run->wallSeconds);
					KeyValue(theme, "Faster than one lane", speed);
				}
				if (!run->commit.empty())
					KeyValue(theme, "Tested commit", run->commit.substr(0, 10));
				if (run->sourceChanged)
					InfoBanner(theme, ChipState::Bad, "The source changed while Bench ran: Bench never changes it, so something else did.");
				if (!run->message.empty())
					InfoBanner(theme, ChipState::Warn, run->message.c_str());
				if (!run->slowest.empty())
				{
					ImGui::Spacing();
					SectionLabel(theme, "Slowest tests");
					for (const BenchTest& test : run->slowest)
					{
						ImGui::PushID(test.name.c_str());
						FittedText(Seconds(test.seconds) + "   " + test.name, ImGui::GetContentRegionAvail().x);
						ImGui::PopID();
					}
				}
				if (!run->suggestion.text.empty())
				{
					ImGui::Spacing();
					SectionLabel(theme, "Learned from past runs");
					ImGui::TextWrapped("%s", run->suggestion.text.c_str());
					for (const BenchTest& test : run->suggestion.slow)
						TextDisabledWrapped("slow: %s (%s on average)", test.name.c_str(), Seconds(test.seconds).c_str());
				}
				if (!running && reportSeq > 0)
				{
					ImGui::Spacing();
					if (SecondaryButton(theme, "Open report##benchOpen") && hooks.openReport)
						hooks.openReport(reportSeq);
					if (run->failed > 0)
					{
						ImGui::SameLine();
						if (SecondaryButton(theme, "Triage failures##benchTriage") && hooks.triage)
							notice = hooks.triage(reportSeq);
					}
					ImGui::SameLine();
					if (SecondaryButton(theme, "Summarize##benchSummarize") && hooks.summarize)
						notice = hooks.summarize(reportSeq);
				}
			}
		}
		EndSectionCard();
		DrawSettings(theme);
	}
}
