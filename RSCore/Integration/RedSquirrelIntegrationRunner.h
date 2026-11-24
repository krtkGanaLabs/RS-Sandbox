#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelIntegrationBackend.h"
#include "RedSquirrelIntegrationSet.h"
#include "RedSquirrelIntegrationVerified.h"

namespace redsquirrel
{
	// Runs a test set against a backend: for every test, Setup, the inputs, the process, the verdict, Teardown. Blocks: run it
	// in a task (TaskHub), never on the UI thread.

	enum class RunState
	{
		Passed,
		Failed,
		Incomplete,            // nothing failed, but an expectation could not be checked (skipped)
		NotRunPrecondition,    // the precondition did not hold; the process did not run
		NotRunUnavailable,     // a message the test needs does not exist yet in this backend
		SetupFailed,           // a Setup step or an input could not be done
		LeftDirty,             // Teardown could not give back a clean state: "left APACE dirty"
		Cancelled,
	};
	const char* RunStateName(RunState state);   // "passed", "failed", "incomplete", "not run: precondition", "not run: unavailable", "setup failed", "left APACE dirty", "cancelled"

	enum class StepOutcome { Done, Skipped, Failed };
	const char* StepOutcomeName(StepOutcome outcome);   // "done", "skipped", "failed"

	// One line of the step log: a Setup or Teardown step, an input, the run.
	struct StepLogEntry
	{
		std::string phase;     // "setup", "inputs", "precondition", "run", "teardown"
		std::string step;      // the step's title
		StepOutcome outcome = StepOutcome::Done;
		std::string detail;
	};

	struct TestRunResult
	{
		RunUnit unit;
		std::string testName;
		std::string rowLabel;                  // the data table row it ran for; empty for a plain run
		std::string playbook;                  // the playbook a step of this test used, and its version, so a changed playbook
		std::string playbookVersion;           // explains a changed result
		RunState state = RunState::Passed;
		std::string detail;                    // why it did not run, or what went wrong
		CaseEvaluation evaluation;
		TestObservation observation;
		std::vector<StepLogEntry> log;
		std::vector<std::string> dirtyItems;   // what APACE still has changed after the Teardown
		bool dirtyUnverified = false;          // app.dirty is not available: the clean state could not be proved
		std::string backend;
	};

	struct SetRunResult
	{
		std::vector<TestRunResult> results;
		std::vector<RunUnit> order;            // the order of the run, shuffled or not
		std::size_t nextPosition = 0;          // the first unit of order that has not run
		bool shuffled = false;
		unsigned seed = 0;                     // the shuffle's seed, to repeat a run
		bool blocked = false;                  // a test left APACE dirty: the next one does not start until a person decides
		std::string blockedBecause;
		bool cancelled = false;
		bool finished = false;                 // every unit ran
	};

	struct RunOptions
	{
		bool shuffle = false;                  // or the set's own flag
		unsigned seed = 0;                     // 0: the set's seed, else 1
		const std::atomic<bool>* cancel = nullptr;
		int processTimeoutMilliseconds = 600000;
		std::function<void(const TestRunResult&)> onResult;   // after every test, from the running thread
		// A test whose target is a playbook runs only when that playbook is Verified in its current version, and then through
		// runPlaybook (the flow runner of the page, which fills the observation like a backend does). Without these a playbook
		// target is not run: nothing is touched.
		const VerifiedPlaybooks* verified = nullptr;
		std::function<std::string(const std::string& playbook)> playbookVersion;   // the current version, "" when there is no such playbook
		std::function<BackendReply(const std::string& playbook, const RowValues& row, int timeoutMilliseconds, TestObservation& observation)> runPlaybook;
	};

	// Runs the set. A test that leaves APACE dirty stops the run (blocked); the person decides, and a call with resumeFrom
	// (the earlier result) goes on with the next test. Not calling it again is the decision to stop.
	SetRunResult RunTestSet(const TestSetSpec& set, IntegrationBackend& backend, const RunOptions& options = {}, const SetRunResult* resumeFrom = nullptr);

	// One unit on its own (Setup, run, Teardown), for "run this test".
	TestRunResult RunTestUnit(const TestSetSpec& set, const RunUnit& unit, IntegrationBackend& backend, const RunOptions& options = {});
}
