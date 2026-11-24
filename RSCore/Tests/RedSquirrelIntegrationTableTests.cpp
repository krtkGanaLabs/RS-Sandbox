#include <limits>
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>

#include "RedSquirrelIntegrationResults.h"
#include "RedSquirrelIntegrationSimulator.h"

using namespace redsquirrel;

namespace
{
	// X moves to the parameter Motion/Target, which must lie between 0 and 100.
	struct ItTableMachine
	{
		SimulatorBackend backend;

		ItTableMachine()
		{
			backend.AddAxis("X");
			backend.DefineParam("Motion", "Target", "10");
			SimulatedStep move;
			move.name = "Move";
			move.axis = "X";
			move.targetParam = "Motion/Target";
			move.hasLimits = true;
			move.minimum = 0.0;
			move.maximum = 100.0;
			move.milliseconds = 50;
			backend.AddProcess({ "MoveX", { move } });
			backend.MarkClean();
		}
	};

	// One test, driven by the table: the input column "target" is written to Motion/Target, the expected column "position" and
	// the tolerance column "tolerance" fill the expectation labelled "position".
	TestSetSpec ItTableSet()
	{
		TestSetSpec set;
		set.name = "Table";
		TestCaseSpec test;
		test.name = "Move X";
		test.target = "MoveX";
		test.precondition.homedAxes = { "X" };
		TestExpectation position;
		position.kind = ExpectationKind::AxisPosition;
		position.subject = "X";
		position.label = "position";
		test.expectations = { position };
		set.tests = { test };
		set.table.EnsureColumn("target", ColumnRole::Input, "Motion/Target");
		set.table.EnsureColumn("position", ColumnRole::Expected, "position");
		set.table.EnsureColumn("tolerance", ColumnRole::Tolerance, "position");
		return set;
	}

	void ItTableRow(TestSetSpec& set, const std::string& label, const std::string& target, const std::string& position, const std::string& tolerance)
	{
		const std::size_t row = set.table.AddRow(label);
		set.table.SetCell(row, "target", target);
		set.table.SetCell(row, "position", position);
		set.table.SetCell(row, "tolerance", tolerance);
	}
}

TEST(IntegrationTable, ARangeCountsFromStartToStopWithoutDrift)
{
	std::string problem;
	std::vector<std::string> values = GenerateRangeValues(0.0, 10.0, 2.5, problem);
	EXPECT_EQ(problem, "");
	EXPECT_EQ(values, (std::vector<std::string>{ "0", "2.5", "5", "7.5", "10" }));
	values = GenerateRangeValues(0.0, 1.0, 0.1, problem);
	ASSERT_EQ(values.size(), 11u);   // 0.1 added ten times is not 1.0; start + n * step is
	EXPECT_EQ(values[3], "0.3");
	EXPECT_EQ(values[10], "1");
	values = GenerateRangeValues(5.0, -5.0, -5.0, problem);   // downwards
	EXPECT_EQ(values, (std::vector<std::string>{ "5", "0", "-5" }));
	values = GenerateRangeValues(0.0, 9.0, 4.0, problem);   // the stop is not on a step: it is not reached
	EXPECT_EQ(values, (std::vector<std::string>{ "0", "4", "8" }));
	values = GenerateRangeValues(3.0, 3.0, 1.0, problem);
	EXPECT_EQ(values, (std::vector<std::string>{ "3" }));
}

TEST(IntegrationTable, ABadRangeGivesNothingAndSaysWhy)
{
	std::string problem;
	EXPECT_TRUE(GenerateRangeValues(0.0, 10.0, 0.0, problem).empty());
	EXPECT_NE(problem.find("zero"), std::string::npos);
	EXPECT_TRUE(GenerateRangeValues(0.0, 10.0, -1.0, problem).empty());
	EXPECT_NE(problem.find("away"), std::string::npos);
	EXPECT_TRUE(GenerateRangeValues(0.0, 1.0e9, 1.0, problem, 100).empty());
	EXPECT_NE(problem.find("the most is 100"), std::string::npos);
	EXPECT_TRUE(GenerateRangeValues(0.0, std::numeric_limits<double>::infinity(), 1.0, problem).empty());
}

TEST(IntegrationTable, EdgeValuesAreTheLimitsZeroAndJustOutside)
{
	std::string problem;
	std::vector<EdgeValue> edges = GenerateEdgeValues(-10.0, 10.0, 0.5, problem);
	ASSERT_EQ(edges.size(), 5u);
	EXPECT_EQ(edges[0].label, "min");
	EXPECT_EQ(edges[0].value, "-10");
	EXPECT_TRUE(edges[0].insideLimit);
	EXPECT_EQ(edges[1].value, "10");
	EXPECT_EQ(edges[2].label, "zero");
	EXPECT_TRUE(edges[2].insideLimit);
	EXPECT_EQ(edges[3].value, "-10.5");
	EXPECT_FALSE(edges[3].insideLimit);
	EXPECT_EQ(edges[4].value, "10.5");
	EXPECT_FALSE(edges[4].insideLimit);
	// Zero is listed once, and outside when the limits do not hold it.
	edges = GenerateEdgeValues(0.0, 100.0, 1.0, problem);
	ASSERT_EQ(edges.size(), 4u);
	EXPECT_EQ(edges[0].value, "0");
	EXPECT_EQ(edges[2].label, "below min");
	edges = GenerateEdgeValues(5.0, 50.0, 1.0, problem);
	ASSERT_EQ(edges.size(), 5u);
	EXPECT_EQ(edges[2].label, "zero");
	EXPECT_FALSE(edges[2].insideLimit);
	EXPECT_TRUE(GenerateEdgeValues(10.0, 1.0, 1.0, problem).empty());
	EXPECT_NE(problem.find("above the maximum"), std::string::npos);
	EXPECT_TRUE(GenerateEdgeValues(0.0, 1.0, 0.0, problem).empty());
	EXPECT_DOUBLE_EQ(DefaultOutsideStep(0.0, 100.0), 0.1);
	EXPECT_DOUBLE_EQ(DefaultOutsideStep(5.0, 5.0), 1.0);
}

TEST(IntegrationTable, GeneratedRowsFillTheTable)
{
	DataTable table;
	std::string problem;
	EXPECT_EQ(AddRowsFromRange(table, "target", 0.0, 20.0, 10.0, problem), 3u);
	EXPECT_EQ(table.rows.size(), 3u);
	EXPECT_EQ(table.Row(1).at("target"), "10");
	EXPECT_EQ(table.RowLabel(1), "target = 10");
	EXPECT_EQ(table.RowLabel(7), "Row 8");
	DataTable edges;
	EXPECT_EQ(AddRowsFromEdges(edges, "target", 0.0, 100.0, 1.0, problem), 4u);
	ASSERT_EQ(edges.rows.size(), 4u);
	EXPECT_EQ(edges.Row(0).at("expectedEnd"), "Done");
	EXPECT_EQ(edges.Row(2).at("expectedEnd"), "Error");   // just below the minimum
	EXPECT_EQ(edges.Row(2).at("target"), "-1");
	EXPECT_EQ(edges.Row(3).at("case"), "above max");
	EXPECT_EQ(edges.RowLabel(3), "target: above max");
	EXPECT_EQ(edges.columns[static_cast<std::size_t>(edges.ColumnIndex("expectedEnd"))].role, ColumnRole::Expected);
	EXPECT_EQ(AddRowsFromRange(table, "target", 5.0, 1.0, 1.0, problem), 0u);   // nothing added, the table stays as it was
	EXPECT_EQ(table.rows.size(), 3u);
}

TEST(IntegrationTable, EveryRowIsOneRunAndTheMatrixShowsTheFailingRow)
{
	ItTableMachine machine;
	TestSetSpec set = ItTableSet();
	ItTableRow(set, "to 25", "25", "25", "0.001");
	ItTableRow(set, "to 40, expected wrong", "40", "41", "0.001");
	ItTableRow(set, "to 60", "60", "60", "0.001");
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 3u);
	EXPECT_TRUE(run.finished);
	EXPECT_EQ(run.results[0].state, RunState::Passed) << run.results[0].detail;
	EXPECT_EQ(run.results[1].state, RunState::Failed);
	EXPECT_EQ(run.results[2].state, RunState::Passed);
	EXPECT_EQ(run.results[1].rowLabel, "to 40, expected wrong");
	// What the failing row says: actual next to expected, for the expectation of that row.
	ASSERT_EQ(run.results[1].evaluation.results.size(), 1u);
	EXPECT_EQ(run.results[1].evaluation.results[0].actual, "40");
	EXPECT_NE(run.results[1].evaluation.results[0].expected.find("41"), std::string::npos);
	// The parameter was written for each row and put back after each.
	EXPECT_EQ(machine.backend.ParamValue("Motion", "Target"), "10");
	for (const TestRunResult& result : run.results)
		EXPECT_TRUE(result.dirtyItems.empty());
	const std::vector<std::string>& calls = machine.backend.Calls();
	EXPECT_EQ(std::count(calls.begin(), calls.end(), "param.set Motion Target 40"), 1);
	EXPECT_EQ(std::count(calls.begin(), calls.end(), "param.set Motion Target 10"), 3);

	const ResultMatrix matrix = BuildResultMatrix(set, run);
	ASSERT_EQ(matrix.cells.size(), 1u);
	ASSERT_EQ(matrix.cells[0].size(), 3u);
	EXPECT_EQ(matrix.rowLabels[1], "to 40, expected wrong");
	EXPECT_TRUE(matrix.cells[0][0].ran);
	EXPECT_EQ(matrix.cells[0][1].state, RunState::Failed);
	EXPECT_EQ(matrix.cells[0][1].failed, 1);
	EXPECT_EQ(matrix.rowFailed, (std::vector<bool>{ false, true, false }));
	EXPECT_EQ(FailedRows(run), (std::vector<int>{ 1 }));
	const TestRunResult* opened = FindRunResult(run, 0, 1);
	ASSERT_NE(opened, nullptr);
	EXPECT_EQ(opened->evaluation.results[0].actual, "40");   // a click on the cell opens this run
	EXPECT_EQ(FindRunResult(run, 0, 5), nullptr);
}

TEST(IntegrationTable, RowsOutsideTheLimitAreNegativeTestsThroughTheExpectedEnd)
{
	ItTableMachine machine;
	TestSetSpec set;
	TestCaseSpec test;
	test.name = "Limits of X";
	test.target = "MoveX";
	test.precondition.homedAxes = { "X" };
	TestExpectation endState;
	endState.expected = "row.expectedEnd";   // Done inside the limits, Error outside
	test.expectations = { endState };
	set.tests = { test };
	set.table.EnsureColumn("target", ColumnRole::Input, "Motion/Target");
	std::string problem;
	ASSERT_EQ(AddRowsFromEdges(set.table, "target", 0.0, 100.0, 1.0, problem), 4u);
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 4u);
	for (const TestRunResult& result : run.results)
		EXPECT_EQ(result.state, RunState::Passed) << result.rowLabel << ": " << result.detail;   // the two outside rows end in the error they should
	EXPECT_EQ(run.results[2].observation.endState, "Error");
	EXPECT_NE(run.results[2].observation.endDetail.find("outside the limits"), std::string::npos);
	EXPECT_TRUE(FailedRows(run).empty());
	EXPECT_EQ(machine.backend.ParamValue("Motion", "Target"), "10");
}

TEST(IntegrationTable, ATestThatIsNotDataDrivenRunsOnceAndAnInputOfItsOwnWins)
{
	ItTableMachine machine;
	TestSetSpec set = ItTableSet();
	ItTableRow(set, "a", "25", "25", "0");
	ItTableRow(set, "b", "30", "30", "0");
	TestCaseSpec once = set.tests[0];
	once.name = "Once";
	once.perRow = false;
	once.inputs = { { "Motion", "Target", "70" } };   // its own input: the column bound to the same parameter does not override it
	once.expectations[0].expected = "70";
	once.expectations[0].label = "other";
	set.tests.push_back(once);
	const std::vector<RunUnit> units = BuildRunUnits(set);
	ASSERT_EQ(units.size(), 3u);
	EXPECT_EQ(units[2].row, -1);
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 3u);
	EXPECT_EQ(run.results[2].state, RunState::Passed) << run.results[2].detail;
	EXPECT_EQ(run.results[2].rowLabel, "");
	const ResultMatrix matrix = BuildResultMatrix(set, run);
	EXPECT_TRUE(matrix.cells[1][0].ran);    // shown in the first column
	EXPECT_FALSE(matrix.cells[1][1].ran);
	TestCaseSpec applied = ApplyRowToTest(set.tests[0], set.table);
	ASSERT_EQ(applied.inputs.size(), 1u);
	EXPECT_EQ(applied.inputs[0].value, "row.target");
	EXPECT_EQ(applied.expectations[0].expected, "row.position");
	EXPECT_EQ(applied.expectations[0].tolerance, "row.tolerance");
	EXPECT_EQ(set.tests[0].inputs.size(), 0u);   // the stored test is not touched
}

TEST(IntegrationTable, ShuffledRowsAreStillEveryRowOnce)
{
	TestSetSpec set = ItTableSet();
	for (int index = 0; index < 5; ++index)
		ItTableRow(set, "r" + std::to_string(index), std::to_string(index * 10), std::to_string(index * 10), "0");
	ItTableMachine machine;
	RunOptions options;
	options.shuffle = true;
	options.seed = 3;
	const SetRunResult run = RunTestSet(set, machine.backend, options);
	ASSERT_EQ(run.results.size(), 5u);
	std::vector<int> rows;
	for (const TestRunResult& result : run.results)
	{
		rows.push_back(result.unit.row);
		EXPECT_EQ(result.state, RunState::Passed) << result.rowLabel << ": " << result.detail;
	}
	std::sort(rows.begin(), rows.end());
	EXPECT_EQ(rows, (std::vector<int>{ 0, 1, 2, 3, 4 }));
}

TEST(IntegrationTable, ARowThatDoesNotExistIsReportedNotRun)
{
	ItTableMachine machine;
	TestSetSpec set = ItTableSet();
	ItTableRow(set, "only", "5", "5", "0");
	const TestRunResult result = RunTestUnit(set, { 0, 9 }, machine.backend);
	EXPECT_EQ(result.state, RunState::SetupFailed);
	EXPECT_NE(result.detail.find("no such row"), std::string::npos);
	EXPECT_TRUE(machine.backend.Calls().empty());   // nothing was touched
}

TEST(IntegrationTable, ColumnRolesKeepTheirNames)
{
	for (const ColumnRole role : { ColumnRole::Input, ColumnRole::Expected, ColumnRole::Tolerance, ColumnRole::Note })
	{
		ColumnRole parsed = ColumnRole::Note;
		EXPECT_TRUE(ParseColumnRole(ColumnRoleName(role), parsed));
		EXPECT_EQ(parsed, role);
	}
	ColumnRole unknown = ColumnRole::Input;
	EXPECT_FALSE(ParseColumnRole("nonsense", unknown));
	const TestCaseSpec once = TestCaseFromJson(nlohmann::json::parse(R"({ "name": "n", "expectations": [], "perRow": false })"));
	EXPECT_FALSE(once.perRow);
}
