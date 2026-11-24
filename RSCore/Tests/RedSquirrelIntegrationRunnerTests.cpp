#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>

#include "RedSquirrelIntegrationRunner.h"
#include "RedSquirrelIntegrationSimulator.h"

using namespace redsquirrel;

namespace
{
	// A machine with axes X and Y, a parameter that drives the move, and two processes: one that moves X to the parameter and
	// one that fails in its second step.
	struct ItRunMachine
	{
		SimulatorBackend backend;

		ItRunMachine()
		{
			backend.AddAxis("X");
			backend.AddAxis("Y");
			backend.DefineParam("Motion", "Target", "10");
			backend.DefineParam("Motion", "Speed", "100");
			SimulatedStep move;
			move.name = "Move";
			move.axis = "X";
			move.targetParam = "Motion/Target";
			move.milliseconds = 120;
			move.data = { { "Move.result", "ok" } };
			SimulatedStep done;
			done.name = "Finish";
			done.milliseconds = 30;
			done.log = { { "INFO", "finished" } };
			backend.AddProcess({ "MoveX", { move, done } });
			SimulatedStep breaks;
			breaks.name = "Break";
			breaks.failText = "following error on X";
			backend.AddProcess({ "Breaks", { move, breaks } });
			backend.MarkClean();
		}
	};

	TestCaseSpec ItRunMoveTest(const std::string& name, const std::string& target)
	{
		TestCaseSpec test;
		test.name = name;
		test.target = "MoveX";
		test.precondition.homedAxes = { "X" };
		test.inputs = { { "Motion", "Target", target } };
		TestExpectation position;
		position.kind = ExpectationKind::AxisPosition;
		position.subject = "X";
		position.expected = target;
		position.tolerance = "0.001";
		test.expectations = { TestExpectation{}, position };
		return test;
	}

	std::size_t ItRunIndexOf(const std::vector<std::string>& calls, const std::string& call)
	{
		return static_cast<std::size_t>(std::find(calls.begin(), calls.end(), call) - calls.begin());
	}
}

TEST(IntegrationRunner, ASimplePassRunsSetupInputsProcessAndTeardownInOrder)
{
	ItRunMachine machine;
	machine.backend.SetSimulation(false);   // the machine starts with simulation off, as APACE may
	machine.backend.MarkClean();
	TestSetSpec set;
	set.name = "Moves";
	set.tests = { ItRunMoveTest("Move to 25", "25") };
	machine.backend.SelectProcess("Something");
	machine.backend.MarkClean();
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	const TestRunResult& result = run.results[0];
	EXPECT_EQ(result.state, RunState::Passed) << result.detail;
	EXPECT_TRUE(run.finished);
	EXPECT_TRUE(result.dirtyItems.empty());
	EXPECT_FALSE(result.dirtyUnverified);
	ASSERT_EQ(result.evaluation.results.size(), 2u);
	EXPECT_EQ(result.evaluation.results[1].actual, "25");

	const std::vector<std::string>& calls = machine.backend.Calls();
	EXPECT_LT(ItRunIndexOf(calls, "sim.state"), ItRunIndexOf(calls, "sim.on"));
	EXPECT_LT(ItRunIndexOf(calls, "param.get Motion Target"), ItRunIndexOf(calls, "sim.on"));   // remembered before anything changes
	EXPECT_LT(ItRunIndexOf(calls, "sim.on"), ItRunIndexOf(calls, "process.resetall"));
	EXPECT_LT(ItRunIndexOf(calls, "process.resetall"), ItRunIndexOf(calls, "home X"));
	EXPECT_LT(ItRunIndexOf(calls, "home X"), ItRunIndexOf(calls, "param.set Motion Target 25"));
	EXPECT_LT(ItRunIndexOf(calls, "param.set Motion Target 25"), ItRunIndexOf(calls, "process.run MoveX"));
	EXPECT_LT(ItRunIndexOf(calls, "process.run MoveX"), ItRunIndexOf(calls, "param.set Motion Target 10"));   // the old value goes back
	EXPECT_EQ(calls.back(), "app.dirty");
	// And what was changed is back.
	EXPECT_EQ(machine.backend.ParamValue("Motion", "Target"), "10");
	EXPECT_FALSE(machine.backend.SimulationOn());
	EXPECT_EQ(machine.backend.Selected(), "Something");
}

TEST(IntegrationRunner, TeardownRestoresWhatAFailedRunChanged)
{
	ItRunMachine machine;
	TestSetSpec set;
	TestCaseSpec test = ItRunMoveTest("Breaks half way", "40");
	test.target = "Breaks";
	set.tests = { test };
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	EXPECT_EQ(run.results[0].state, RunState::Failed);
	EXPECT_EQ(run.results[0].evaluation.results[0].actual, "ends Error");
	EXPECT_EQ(run.results[0].evaluation.results[0].detail, "following error on X");
	EXPECT_TRUE(run.results[0].dirtyItems.empty());   // the active execution was reset, the parameter put back
	EXPECT_EQ(machine.backend.ParamValue("Motion", "Target"), "10");
	std::vector<std::string> dirty;
	ASSERT_TRUE(machine.backend.ReadDirty(dirty).ok);
	EXPECT_TRUE(dirty.empty());
}

TEST(IntegrationRunner, AParameterThatCannotBePutBackLeavesAPACEDirtyAndBlocksTheNextTest)
{
	ItRunMachine machine;
	machine.backend.LockParamAfterWrite("Motion", "Target");
	TestSetSpec set;
	set.tests = { ItRunMoveTest("First", "20"), ItRunMoveTest("Second", "30") };
	SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);   // the second one did not start
	EXPECT_EQ(run.results[0].state, RunState::LeftDirty);
	EXPECT_TRUE(run.blocked);
	EXPECT_FALSE(run.finished);
	EXPECT_EQ(run.nextPosition, 1u);
	EXPECT_NE(run.blockedBecause.find("First left APACE dirty"), std::string::npos);
	ASSERT_FALSE(run.results[0].dirtyItems.empty());
	EXPECT_NE(run.results[0].dirtyItems[0].find("Motion/Target"), std::string::npos);
	// The checks themselves still ran and passed: the state is what is wrong.
	EXPECT_TRUE(run.results[0].evaluation.Passed());
	// The person cleans up by hand and decides to go on: the second test runs, and the first one's result is kept.
	machine.backend.UnlockParams();
	machine.backend.ForceParam("Motion", "Target", "10");
	const SetRunResult resumed = RunTestSet(set, machine.backend, RunOptions{}, &run);
	ASSERT_EQ(resumed.results.size(), 2u);
	EXPECT_EQ(resumed.results[0].state, RunState::LeftDirty);
	EXPECT_EQ(resumed.results[1].testName, "Second");
	EXPECT_EQ(resumed.results[1].state, RunState::Passed) << resumed.results[1].detail;
	EXPECT_TRUE(resumed.finished);
	EXPECT_FALSE(resumed.blocked);
}

TEST(IntegrationRunner, APreconditionThatDoesNotHoldMeansNotRunAndTheTeardownStillRuns)
{
	ItRunMachine machine;
	TestSetSpec set;
	set.setup = { { PlanStepKind::RememberState, {} }, { PlanStepKind::SimOn, {} } };   // no homing step
	set.tests = { ItRunMoveTest("Needs homed X", "5") };
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	EXPECT_EQ(run.results[0].state, RunState::NotRunPrecondition);
	EXPECT_NE(run.results[0].detail.find("axis X is not homed"), std::string::npos);
	const std::vector<std::string>& calls = machine.backend.Calls();
	EXPECT_EQ(std::count(calls.begin(), calls.end(), "process.run MoveX"), 0);
	EXPECT_EQ(calls.back(), "app.dirty");   // the Teardown ran
	EXPECT_FALSE(run.blocked);              // not run is not dirty
	EXPECT_TRUE(run.finished);
}

TEST(IntegrationRunner, ASetupStepThatFailsStopsTheTestButNotTheTeardown)
{
	ItRunMachine machine;
	machine.backend.RefuseHoming("X");
	TestSetSpec set;
	set.tests = { ItRunMoveTest("Cannot home", "5") };
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	EXPECT_EQ(run.results[0].state, RunState::SetupFailed);
	EXPECT_NE(run.results[0].detail.find("homing of X was refused"), std::string::npos);
	EXPECT_EQ(machine.backend.Calls().back(), "app.dirty");
}

TEST(IntegrationRunner, MissingApaceMessagesAreSkippedWithTheirNameNotFailed)
{
	// The link backend today: no param.get/set, axes.state, app.dirty and so on.
	ItRunMachine machine;
	for (const BackendFeature feature : AllBackendFeatures())
		machine.backend.SetAvailable(feature, false);
	TestSetSpec set;
	TestCaseSpec plain = ItRunMoveTest("Plain", "5");
	plain.inputs.clear();   // inputs would need param.set
	set.tests = { plain, ItRunMoveTest("With inputs", "5") };
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 2u);
	// The plain test ran; its position check could not be read, so it is incomplete, not failed.
	EXPECT_EQ(run.results[0].state, RunState::Incomplete);
	EXPECT_TRUE(run.results[0].dirtyUnverified);
	EXPECT_EQ(run.results[0].evaluation.results[0].verdict, CheckVerdict::Pass);   // it ended Done
	EXPECT_EQ(run.results[0].evaluation.results[1].verdict, CheckVerdict::Skipped);
	EXPECT_NE(run.results[0].evaluation.results[1].detail.find("axes.state"), std::string::npos);
	// The one with inputs says what it lacks.
	EXPECT_EQ(run.results[1].state, RunState::NotRunUnavailable);
	EXPECT_NE(run.results[1].detail.find("param.set is not available yet"), std::string::npos);
	EXPECT_FALSE(run.blocked);   // an unproved clean state is not a dirty one
	const std::vector<std::string>& calls = machine.backend.Calls();
	EXPECT_EQ(std::count(calls.begin(), calls.end(), "process.run MoveX"), 1);   // only the plain test ran
}

TEST(IntegrationRunner, TheShuffleDependsOnlyOnTheSeedAndKeepsEveryTest)
{
	std::vector<RunUnit> units;
	for (std::size_t test = 0; test < 12; ++test)
		units.push_back({ test, -1 });
	const std::vector<RunUnit> first = ShuffleRunUnits(units, 7);
	const std::vector<RunUnit> again = ShuffleRunUnits(units, 7);
	const std::vector<RunUnit> other = ShuffleRunUnits(units, 8);
	ASSERT_EQ(first.size(), 12u);
	bool same = true;
	bool differs = false;
	std::vector<std::size_t> seen;
	for (std::size_t index = 0; index < first.size(); ++index)
	{
		same = same && (first[index].test == again[index].test);
		differs = differs || (first[index].test != other[index].test);
		differs = differs || (first[index].test != units[index].test);
		seen.push_back(first[index].test);
	}
	EXPECT_TRUE(same);
	EXPECT_TRUE(differs);
	std::sort(seen.begin(), seen.end());
	for (std::size_t test = 0; test < seen.size(); ++test)
		EXPECT_EQ(seen[test], test);   // a permutation
}

TEST(IntegrationRunner, AShuffledRunGivesTheSameVerdictsAsAnOrderedOne)
{
	ItRunMachine ordered;
	ItRunMachine shuffled;
	TestSetSpec set;
	for (int index = 0; index < 6; ++index)
		set.tests.push_back(ItRunMoveTest("Move " + std::to_string(index), std::to_string(10 + index * 5)));
	set.tests[3].expectations[1].expected = "1";   // one that fails: X goes to 25, not 1
	const SetRunResult plainRun = RunTestSet(set, ordered.backend);
	RunOptions options;
	options.shuffle = true;
	options.seed = 99;
	const SetRunResult shuffledRun = RunTestSet(set, shuffled.backend, options);
	EXPECT_TRUE(shuffledRun.shuffled);
	EXPECT_EQ(shuffledRun.seed, 99u);
	ASSERT_EQ(plainRun.results.size(), 6u);
	ASSERT_EQ(shuffledRun.results.size(), 6u);
	for (const TestRunResult& result : shuffledRun.results)
	{
		const auto match = std::find_if(plainRun.results.begin(), plainRun.results.end(), [&result](const TestRunResult& each) { return (each.testName == result.testName); });
		ASSERT_NE(match, plainRun.results.end());
		EXPECT_EQ(match->state, result.state) << result.testName;   // order does not matter: no hidden dependency
	}
	EXPECT_EQ(plainRun.results[3].state, RunState::Failed);
	// The same seed repeats the run's order.
	ItRunMachine repeated;
	const SetRunResult again = RunTestSet(set, repeated.backend, options);
	ASSERT_EQ(again.results.size(), shuffledRun.results.size());
	for (std::size_t index = 0; index < again.results.size(); ++index)
		EXPECT_EQ(again.results[index].testName, shuffledRun.results[index].testName);
}

TEST(IntegrationRunner, CancelStopsBeforeTheNextTest)
{
	ItRunMachine machine;
	TestSetSpec set;
	set.tests = { ItRunMoveTest("A", "1"), ItRunMoveTest("B", "2"), ItRunMoveTest("C", "3") };
	std::atomic<bool> cancel{ false };
	RunOptions options;
	options.cancel = &cancel;
	options.onResult = [&cancel](const TestRunResult&) { cancel.store(true); };
	const SetRunResult run = RunTestSet(set, machine.backend, options);
	EXPECT_EQ(run.results.size(), 1u);
	EXPECT_TRUE(run.cancelled);
	EXPECT_FALSE(run.finished);
	EXPECT_EQ(run.nextPosition, 1u);
}

TEST(IntegrationRunner, TheBackendTakesNoRealMachineSimulationOffRefusesTheRun)
{
	ItRunMachine machine;
	TestSetSpec set;
	set.setup = { { PlanStepKind::RememberState, {} } };   // a plan that forgets sim.on
	set.tests = { ItRunMoveTest("No simulation", "5") };
	machine.backend.SetSimulation(false);
	machine.backend.MarkClean();
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	EXPECT_EQ(run.results[0].state, RunState::NotRunPrecondition);   // the precondition says simulation on
	EXPECT_EQ(run.results[0].detail, "simulation is off");
}

TEST(IntegrationRunner, TheDefaultPlansAreTheSpecsAndKeepTheirNames)
{
	const TestSetSpec set;
	ASSERT_EQ(set.setup.size(), 4u);
	EXPECT_EQ(set.setup[0].kind, PlanStepKind::RememberState);
	EXPECT_EQ(set.setup[1].kind, PlanStepKind::SimOn);
	EXPECT_EQ(set.setup[2].kind, PlanStepKind::ResetAll);
	EXPECT_EQ(set.setup[3].kind, PlanStepKind::HomeAxes);
	ASSERT_EQ(set.teardown.size(), 4u);
	EXPECT_EQ(set.teardown[0].kind, PlanStepKind::RestoreParams);
	EXPECT_EQ(set.teardown[3].kind, PlanStepKind::DirtyCheck);
	for (const PlanStepKind kind : AllPlanStepKinds())
	{
		PlanStepKind parsed = PlanStepKind::DirtyCheck;
		EXPECT_TRUE(ParsePlanStepKind(PlanStepKindName(kind), parsed));
		EXPECT_EQ(parsed, kind);
		EXPECT_FALSE(PlanStepTitle(kind).empty());
	}
}
