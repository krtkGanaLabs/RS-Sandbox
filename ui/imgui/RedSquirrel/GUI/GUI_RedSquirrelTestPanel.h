#pragma once

#include <string>

#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The Tests window: TestBench's sessions, suites and tests with their trust (draft, approved, changed),
	// Approve and Run for a person, the last run's step log with its screenshots, statistics, the bench's
	// environment (shown, never edited) and the nightly schedule line. Everything goes through the test_*
	// commands; nothing here reads or writes TestBench's files except bench.json, read for display.
	class GUI_RedSquirrelTestPanel
	{
	public:
		explicit GUI_RedSquirrelTestPanel(RedSquirrelBridge& bridge) : bridge(bridge) {}
		void Draw(const RedSquirrelTheme& theme, bool* open);
		void OnEvent(const Event& event);
		void Refresh();
		// Everything shown belongs to one repository: on a switch it is cleared and read again for the new one.
		void SetRepository(const std::string& id);

	private:
		void DrawSuite(const RedSquirrelTheme& theme, const Json& suite);
		void DrawRun(const RedSquirrelTheme& theme, const Json& run);
		void DrawStatistics(const RedSquirrelTheme& theme, const std::string& suite);

		RedSquirrelBridge& bridge;
		std::string repoId;           // answers for another repository are dropped
		Json suites = Json::array();
		Json statistics = Json::array();
		Json history = Json::array();
		Json lastRun;                 // the run started here, or the newest one from history for the chosen suite
		std::string chosen;           // the suite on the right
		std::string running;          // the suite being run, else empty
		std::string message;          // the last error or answer, one line
		std::string environment;      // from bench.json, for display
		bool loaded = false;
		bool nightly = false;         // shows the schedule line for the chosen suite
	};
}
