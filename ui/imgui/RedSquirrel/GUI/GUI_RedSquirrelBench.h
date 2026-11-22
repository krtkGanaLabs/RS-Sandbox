#pragma once

// Bench (docs/plans/bench.md) in the window: the Bench tab of the Tests place. One click builds in a build folder of its own, runs the unit tests as
// parallel shards, the serial-only tests alone and optional click scripts, and shows one row per lane, totals, the failed tests and the 10 slowest.
// The result is a Nightly-format report (kind "bench") saved in the Nightly store, so Open report, Triage failures and Summarize work on it.
// The logic is RSCore's (RedSquirrelBench.h). The run is one task on the task hub's Background lane; the UI reads a Snapshot<BenchRun> and never
// starts a process or reads a file for Bench. Read-only on the code; nothing leaves this PC. UI thread only, apart from the run itself.

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelBench.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	class GUI_RedSquirrelBench
	{
	public:
		// What Bench needs from the window and from the Nightly object (the store, the report page, triage, the summary).
		struct Hooks
		{
			std::function<std::string()> repositoryRoot;                // the open repository; empty when none
			std::function<NightlyStore()> store;                        // where reports are kept
			std::function<std::optional<NightlyReport>()> newestReport; // the baseline for "new failures"
			std::function<void()> reportsChanged;                       // after a report was saved
			std::function<bool(int)> openReport;                        // the report page of this seq
			std::function<std::string(int)> triage;                     // "" or why not
			std::function<std::string(int)> summarize;                  // "" or why not
			std::function<std::string()> now;                           // "2026-11-17 14:05"
		};
		GUI_RedSquirrelBench();
		~GUI_RedSquirrelBench();
		void SetHooks(Hooks given) { hooks = std::move(given); }

		void Frame();                                   // every frame: picks up a finished run
		void DrawSection(const RedSquirrelTheme& theme);
		nlohmann::json StateJson() const;               // bench_* keys

		// The buttons and ui actions. Each returns empty when done, else the short message.
		std::string RunAll();
		// A My runs card (Tests > Log): the same run on the Background lane, narrowed. onlyFilter: a gtest filter, only those tests run (no serial lane,
		// no click scripts). scripts: only these click scripts run (no unit test lanes). Returns "" or why it did not start.
		struct Plan
		{
			std::string title;                 // the task's name in the Activity drawer and the action log, e.g. "My run: Axis tests"
			std::string onlyFilter;
			std::vector<std::string> scripts;
		};
		std::string RunPlan(const Plan& plan);
		// True when a build command or folder is set (the settings only: no disk is read), or the stub is armed. What My runs needs to offer a card.
		bool BuildConfigured() const;
		std::string Cancel();
		std::string ArmStub();                          // do "bench.stub": the next Run all uses the scripted executor
		bool Running() const { return running; }

	private:
		struct State
		{
			Snapshot<BenchRun> board;
			std::atomic<bool> over{ false };
			std::atomic<int> reportSeq{ 0 };
			std::string reportKind;                     // under mutex-free single write before `over`
		};
		void DrawSettings(const RedSquirrelTheme& theme);
		void DrawTextSetting(const RedSquirrelTheme& theme, const char* label, const char* key, int slot, const char* hint);
		BenchSettings ReadSettings(const std::string& started) const;

		Hooks hooks;
		std::shared_ptr<State> state = std::make_shared<State>();
		std::shared_ptr<const BenchRun> shown;
		std::uint64_t shownVersion = 0;
		bool running = false;
		bool stub = false;
		bool everRan = false;
		std::string startedAt;   // "2026-11-17 14:05": when the run on the board began
		std::string notice;
		std::string lane = "none";
		std::string reportKind;
		int reportSeq = 0;
		TaskId task = 0;
		static constexpr int kTextSlots = 7;
		char settingTexts[kTextSlots][512] = {};
		bool settingEdited[kTextSlots] = {};
		bool settingTextsLoaded = false;
	};
}
