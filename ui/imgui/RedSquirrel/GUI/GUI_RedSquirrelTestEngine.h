#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelIntegrationJson.h"
#include "RedSquirrelIntegrationResults.h"
#include "RedSquirrelIntegrationRunner.h"
#include "RedSquirrelIntegrationVerified.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelTaskHub.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Tests > Integration, the page's side of the integration test engine (RSCore/Integration): the stored shape of a suite's new
	// parts, a test set made from a stored suite, and one run of a test set on a task of the task hub. No ImGui in here: the page
	// reads what a run published (an immutable EngineRunView) once a frame, the way the other pages read their snapshots.

	enum class EngineTarget { Simulator, Apace };

	// What a run shows the page. A new one is published after every test and at the end; the page never changes one.
	struct EngineRunView
	{
		std::uint64_t number = 0;
		std::string label;
		std::string backendName;
		EngineTarget target = EngineTarget::Simulator;
		TestSetSpec set;                   // the tests that ran (a subset of the suite when only some were chosen)
		SetRunResult run;
		bool finished = false;             // the task is over (every unit ran, or it was stopped, or a test left APACE dirty and the person decided)
		bool stopped = false;              // a person chose Stop after "left APACE dirty", or cancelled
		bool wholeSet = false;             // every test of the suite was in it
		std::string problem;               // the run could not start or ended on an error
		std::vector<std::string> notes;    // what the engine converted or left out when it read the suite
		std::vector<std::string> messagesMissing;   // APACE messages this APACE does not have yet (link runs)
		std::string finishedAt;            // local time, "14:32", empty while it runs
	};

	// The local time as "14:32", for "last run".
	std::string LocalTimeText();

	// ---- The stored shape of the suite's new parts (UserData/test-suites.json, next to the editor's own keys) ----------
	nlohmann::json PlanStepsToJson(const std::vector<PlanStep>& plan);
	std::vector<PlanStep> PlanStepsFromJson(const nlohmann::json& json, const std::vector<PlanStep>& fallback);
	nlohmann::json ColumnDefsToJson(const std::vector<DataColumn>& columns);
	std::vector<DataColumn> ColumnDefsFromJson(const nlohmann::json& json);

	// The engine's test set of a stored suite (the editor's JSON, see SuiteToJson in GUI_RedSquirrelTestEditor.cpp): the data
	// table's columns come with their roles. onlyTests: the names of the tests to keep, empty for all of them.
	TestSetSpec EngineSetFromSuiteJson(const nlohmann::json& suiteJson, const std::set<std::string>& onlyTests, std::vector<std::string>* notes = nullptr);

	// A reason a backend gave for a step it could not do, as the page says it: "needs a newer APACE remote control (param.set)".
	bool IsNotAvailableDetail(const std::string& detail);
	std::string NeedsNewerApaceText(const std::string& detail);
	// The text of a result that did not run or was skipped, ready to show; the detail itself when it is something else.
	std::string ResultDetailText(const std::string& detail);

	// What a test step "Run playbook X" may use: the Verified record and the current version of every playbook the page knows.
	// A step whose playbook is not Verified in its current version does not run (RunTestUnit checks).
	struct EnginePlaybooks
	{
		VerifiedPlaybooks verified;
		std::map<std::string, std::string> versions;   // playbook name -> its current version
	};

	// RedSquirrel's own simulator with the machine the sample suites use (axes X, Y, Z; the process MoveX; the parameter Motion/Target).
	std::unique_ptr<IntegrationBackend> MakeDemoSimulator();

	// One run at a time, on a task of the task hub (never on the UI thread). Start, Continue, Stop and Cancel are UI-thread calls
	// that return at once.
	class GUI_RedSquirrelTestEngine
	{
	public:
		GUI_RedSquirrelTestEngine();
		// False with the problem when nothing could be started (a run is on, no test, no APACE link in this build).
		bool Start(const nlohmann::json& suiteJson, const std::set<std::string>& onlyTests, EngineTarget target, int apacePort, const std::string& label,
			bool wholeSet, const EnginePlaybooks& playbooks, std::string& problem);
		// After "left APACE dirty": the person chose Continue (the run goes on with the next test) or Stop (it ends here).
		void Continue();
		void Stop();
		void Cancel();
		bool Running() const;
		// The newest published run; null before the first Start. Version changes with every publish.
		std::shared_ptr<const EngineRunView> View() const;
		std::uint64_t Version() const;

	private:
		struct State
		{
			Snapshot<EngineRunView> board;
			std::atomic<bool> over{ true };
			std::atomic<bool> cancel{ false };
			std::atomic<std::uint64_t> task{ 0 };
			int port = 0;
			class ApaceLinkClient* linkClient = nullptr;   // the APACE link's one connection (only in a build with the link)
			std::shared_ptr<const EnginePlaybooks> playbooks;
		};
		void Launch(const std::shared_ptr<State>& run, const EngineRunView& first, const SetRunResult* resume);

		std::shared_ptr<State> state;
		std::uint64_t started = 0;
	};
}
