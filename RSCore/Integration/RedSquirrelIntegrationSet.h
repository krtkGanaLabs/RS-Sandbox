#pragma once

#include <string>
#include <vector>

#include "RedSquirrelIntegrationModel.h"
#include "RedSquirrelIntegrationTable.h"

namespace redsquirrel
{
	// A test set: the tests that share one Setup and one Teardown. Setup and Teardown are plans (lists of steps, editable);
	// the defaults are what the spec asks for:
	//   Setup     remember the simulation state, the selected process and the parameters the inputs change; sim.on;
	//             process.resetall; run the homing for the axes the precondition names
	//   Teardown  put the parameters back; put back the simulation state and the selection; process.resetall; then
	//             app.dirty must be empty
	enum class PlanStepKind { RememberState, SimOn, ResetAll, HomeAxes, RestoreParams, RestoreSimAndSelection, DirtyCheck };
	const char* PlanStepKindName(PlanStepKind kind);   // "remember-state", "sim-on", "reset-all", "home-axes", "restore-params", "restore-sim-and-selection", "dirty-check"
	bool ParsePlanStepKind(const std::string& name, PlanStepKind& kind);
	const std::vector<PlanStepKind>& AllPlanStepKinds();
	// What the editor shows for the step ("Remember the simulation state, the selection and the parameters").
	std::string PlanStepTitle(PlanStepKind kind);

	struct PlanStep
	{
		PlanStepKind kind = PlanStepKind::RememberState;
		std::vector<std::string> axes;   // HomeAxes only: these axes; empty: the axes the test's precondition names
	};

	std::vector<PlanStep> DefaultSetupPlan();
	std::vector<PlanStep> DefaultTeardownPlan();

	struct TestSetSpec
	{
		std::string name;
		std::vector<PlanStep> setup = DefaultSetupPlan();
		std::vector<PlanStep> teardown = DefaultTeardownPlan();
		std::vector<TestCaseSpec> tests;
		DataTable table;                // one run of every test (that is data-driven) per row; no rows: one run
		bool shuffle = false;           // run in a random order, to show hidden dependencies
		unsigned shuffleSeed = 0;       // 0: the run picks 1; the seed used is in the result, so a run can be repeated
	};

	// One run of one test: a test and, for a data-driven test, one row of the set's data table (-1: no row).
	struct RunUnit
	{
		std::size_t test = 0;
		int row = -1;
	};

	// The units of a set in the order of the set: a test once, or once per row of the data table (test by test, row by row).
	std::vector<RunUnit> BuildRunUnits(const TestSetSpec& set);
	// The same units in a random order that depends only on the seed (a Mersenne twister and a plain swap loop, so every
	// platform gives the same order).
	std::vector<RunUnit> ShuffleRunUnits(std::vector<RunUnit> units, unsigned seed);
}
