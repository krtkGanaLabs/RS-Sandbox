#include <gtest/gtest.h>

#include "RedSquirrelIntegrationModel.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	TestExpectation ItModelAxis(const std::string& axis, const std::string& expected, const std::string& tolerance, const std::string& atStep = {})
	{
		TestExpectation expectation;
		expectation.kind = ExpectationKind::AxisPosition;
		expectation.subject = axis;
		expectation.expected = expected;
		expectation.tolerance = tolerance;
		expectation.atStep = atStep;
		return expectation;
	}

	TestObservation ItModelRun(const std::string& endState = "Done")
	{
		TestObservation observation;
		observation.ran = true;
		observation.endState = endState;
		return observation;
	}

	ExpectationResult ItModelJudge(const TestExpectation& expectation, const TestObservation& observation, const RowValues& row = {}, const TestCaseSpec& test = {})
	{
		return EvaluateExpectation(expectation, 0, test, observation, row);
	}
}

TEST(IntegrationModel, AxisPositionPassesInsideAndOnTheEdgeOfTheTolerance)
{
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["X"] = { 350.002, true, "Idle" };
	const TestExpectation expectation = ItModelAxis("X", "350", "0.002");
	EXPECT_EQ(ItModelJudge(expectation, observation).verdict, CheckVerdict::Pass);   // exactly on the edge
	observation.axesAtEnd["X"].position = 349.998;
	EXPECT_EQ(ItModelJudge(expectation, observation).verdict, CheckVerdict::Pass);   // the other edge
	observation.axesAtEnd["X"].position = 350.0021;
	const ExpectationResult outside = ItModelJudge(expectation, observation);
	EXPECT_EQ(outside.verdict, CheckVerdict::Fail);
	EXPECT_EQ(outside.actual, "350.0021");
	EXPECT_NE(outside.expected.find("350"), std::string::npos);
	EXPECT_NE(outside.expected.find("0.002"), std::string::npos);
	EXPECT_NE(outside.detail.find("off by"), std::string::npos);
}

TEST(IntegrationModel, DecimalRoundingDoesNotMoveTheEdge)
{
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["X"] = { 1.1, true, "Idle" };
	EXPECT_EQ(ItModelJudge(ItModelAxis("X", "1.0", "0.1"), observation).verdict, CheckVerdict::Pass);   // 1.1 - 1.0 is 0.10000000000000009
	EXPECT_EQ(ItModelJudge(ItModelAxis("X", "1.0", "0.0999"), observation).verdict, CheckVerdict::Fail);
	EXPECT_EQ(ItModelJudge(ItModelAxis("X", "1.0", ""), observation).verdict, CheckVerdict::Fail);   // no tolerance: exact
}

TEST(IntegrationModel, AxisPositionAtANamedStepReadsThatStepNotTheEnd)
{
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["Z"] = { 0.0, true, "Idle" };
	observation.axesAtStep["Lift"]["Z"] = { 12.5, true, "Moving" };
	EXPECT_EQ(ItModelJudge(ItModelAxis("Z", "12.5", "0.01", "Lift"), observation).verdict, CheckVerdict::Pass);
	EXPECT_EQ(ItModelJudge(ItModelAxis("Z", "12.5", "0.01"), observation).verdict, CheckVerdict::Fail);   // at the end it is 0
	const ExpectationResult missing = ItModelJudge(ItModelAxis("Z", "1", "0", "Nowhere"), observation);
	EXPECT_EQ(missing.verdict, CheckVerdict::Fail);
	EXPECT_EQ(missing.actual, "no reading");
}

TEST(IntegrationModel, AxisPositionWithoutReadableAxesIsSkippedNotFailed)
{
	TestObservation observation = ItModelRun();
	observation.unavailable.insert("axes.state");
	const ExpectationResult result = ItModelJudge(ItModelAxis("X", "1", "0"), observation);
	EXPECT_EQ(result.verdict, CheckVerdict::Skipped);
	EXPECT_NE(result.detail.find("axes.state"), std::string::npos);
}

TEST(IntegrationModel, DataValueEqualsRangeAndComparisons)
{
	TestObservation observation = ItModelRun();
	observation.data["Valve1.state"] = "Open";
	observation.data["Gantry.speed"] = "12.5 mm/s";
	TestExpectation equals;
	equals.kind = ExpectationKind::DataValue;
	equals.subject = "Valve1.state";
	equals.expected = "Open";
	EXPECT_EQ(ItModelJudge(equals, observation).verdict, CheckVerdict::Pass);
	equals.expected = "Closed";
	const ExpectationResult wrong = ItModelJudge(equals, observation);
	EXPECT_EQ(wrong.verdict, CheckVerdict::Fail);
	EXPECT_EQ(wrong.actual, "Open");
	EXPECT_EQ(wrong.expected, "Valve1.state == Closed");

	TestExpectation range;
	range.kind = ExpectationKind::DataValue;
	range.subject = "Gantry.speed";
	range.op = "range";
	range.minimum = "12.5";
	range.maximum = "20";
	EXPECT_EQ(ItModelJudge(range, observation).verdict, CheckVerdict::Pass);   // the minimum itself is inside
	range.minimum = "12.6";
	EXPECT_EQ(ItModelJudge(range, observation).verdict, CheckVerdict::Fail);
	range.minimum = "";
	range.maximum = "12.4";
	EXPECT_EQ(ItModelJudge(range, observation).verdict, CheckVerdict::Fail);   // open below, closed above
	range.maximum = "";
	EXPECT_EQ(ItModelJudge(range, observation).verdict, CheckVerdict::Pass);   // open both ways: any number

	TestExpectation least = range;
	least.op = ">=";
	least.expected = "12.5";
	EXPECT_EQ(ItModelJudge(least, observation).verdict, CheckVerdict::Pass);
	least.op = ">";
	EXPECT_EQ(ItModelJudge(least, observation).verdict, CheckVerdict::Fail);

	TestExpectation missing = equals;
	missing.subject = "Nothing.here";
	EXPECT_EQ(ItModelJudge(missing, observation).verdict, CheckVerdict::Fail);
	missing.op = "exists";
	EXPECT_EQ(ItModelJudge(missing, observation).verdict, CheckVerdict::Fail);
	missing.subject = "Valve1.state";
	EXPECT_EQ(ItModelJudge(missing, observation).verdict, CheckVerdict::Pass);

	observation.unavailable.insert("data.get");
	EXPECT_EQ(ItModelJudge(equals, observation).verdict, CheckVerdict::Skipped);
}

TEST(IntegrationModel, LogCleanFailsOnErrorsAndOnWarningsOnlyWhenAsked)
{
	TestObservation observation = ItModelRun();
	observation.log = { { "INFO", "started" }, { "WARN", "slow encoder" } };
	TestExpectation clean;
	clean.kind = ExpectationKind::LogClean;
	EXPECT_EQ(ItModelJudge(clean, observation).verdict, CheckVerdict::Pass);   // a WARN is fine unless asked
	clean.noWarnings = true;
	EXPECT_EQ(ItModelJudge(clean, observation).verdict, CheckVerdict::Fail);
	clean.allow = { "slow encoder" };
	EXPECT_EQ(ItModelJudge(clean, observation).verdict, CheckVerdict::Pass);   // a known line
	observation.log.push_back({ "ERROR", "axis X following error" });
	const ExpectationResult failed = ItModelJudge(clean, observation);
	EXPECT_EQ(failed.verdict, CheckVerdict::Fail);
	EXPECT_EQ(failed.actual, "1 line");
	EXPECT_NE(failed.detail.find("following error"), std::string::npos);
	clean.allow.push_back("following error");
	EXPECT_EQ(ItModelJudge(clean, observation).verdict, CheckVerdict::Pass);
	observation.unavailable.insert("log.tail");
	EXPECT_EQ(ItModelJudge(clean, observation).verdict, CheckVerdict::Skipped);
}

TEST(IntegrationModel, NodePathReachedAndNotReached)
{
	TestObservation observation = ItModelRun();
	observation.nodePath = { { "Main/Home", 10 }, { "Main/Move/Approach", 20 } };
	TestExpectation reached;
	reached.kind = ExpectationKind::NodePath;
	reached.subject = "Main/Move";
	EXPECT_EQ(ItModelJudge(reached, observation).verdict, CheckVerdict::Pass);   // a parent of a node reached
	reached.subject = "Main/Mo";
	EXPECT_EQ(ItModelJudge(reached, observation).verdict, CheckVerdict::Fail);   // not a prefix of a name
	TestExpectation notReached = reached;
	notReached.subject = "Main/Error branch";
	notReached.reached = false;
	EXPECT_EQ(ItModelJudge(notReached, observation).verdict, CheckVerdict::Pass);
	notReached.subject = "Main/Home";
	const ExpectationResult wrong = ItModelJudge(notReached, observation);
	EXPECT_EQ(wrong.verdict, CheckVerdict::Fail);
	EXPECT_EQ(wrong.actual, "reached");
	observation.unavailable.insert("process.trace");
	EXPECT_EQ(ItModelJudge(notReached, observation).verdict, CheckVerdict::Skipped);
}

TEST(IntegrationModel, TimingUsesTheLimitTheStepOrTheBudget)
{
	TestObservation observation = ItModelRun();
	observation.totalMilliseconds = 1200;
	observation.stepMilliseconds["Move"] = 300;
	TestExpectation timing;
	timing.kind = ExpectationKind::Timing;
	timing.maximum = "1200";
	EXPECT_EQ(ItModelJudge(timing, observation).verdict, CheckVerdict::Pass);   // on the limit
	timing.maximum = "1199";
	const ExpectationResult over = ItModelJudge(timing, observation);
	EXPECT_EQ(over.verdict, CheckVerdict::Fail);
	EXPECT_EQ(over.actual, "1200 ms");
	timing.subject = "Move";
	timing.maximum = "400";
	EXPECT_EQ(ItModelJudge(timing, observation).verdict, CheckVerdict::Pass);
	timing.subject = "Nothing";
	EXPECT_EQ(ItModelJudge(timing, observation).verdict, CheckVerdict::Fail);

	TestExpectation budgeted;
	budgeted.kind = ExpectationKind::Timing;
	TestCaseSpec test;
	EXPECT_EQ(ItModelJudge(budgeted, observation, {}, test).verdict, CheckVerdict::Skipped);   // no budget, no baseline
	test.baselineMilliseconds = 1000;
	EXPECT_EQ(EffectiveBudgetMilliseconds(test), 1200);   // the baseline plus 20 %
	EXPECT_EQ(ItModelJudge(budgeted, observation, {}, test).verdict, CheckVerdict::Pass);
	test.baselineMilliseconds = 999;
	EXPECT_EQ(ItModelJudge(budgeted, observation, {}, test).verdict, CheckVerdict::Fail);   // 999 * 1.2 rounds up to 1199
	test.budgetMilliseconds = 5000;
	EXPECT_EQ(EffectiveBudgetMilliseconds(test), 5000);   // a stated budget wins
}

TEST(IntegrationModel, EndStateExpectsDoneOrAnExpectedFailure)
{
	TestExpectation endState;
	EXPECT_EQ(ItModelJudge(endState, ItModelRun("Done")).verdict, CheckVerdict::Pass);
	EXPECT_EQ(ItModelJudge(endState, ItModelRun("Error")).verdict, CheckVerdict::Fail);
	endState.expected = "Error";   // a negative test
	EXPECT_EQ(ItModelJudge(endState, ItModelRun("Error")).verdict, CheckVerdict::Pass);
	EXPECT_EQ(ItModelJudge(endState, ItModelRun("Failed")).verdict, CheckVerdict::Pass);   // Failed and Error are one class
	EXPECT_EQ(ItModelJudge(endState, ItModelRun("Done")).verdict, CheckVerdict::Fail);
	TestObservation never;
	EXPECT_EQ(ItModelJudge(endState, never).verdict, CheckVerdict::Fail);
}

TEST(IntegrationModel, RowReferencesStandInForExpectedValues)
{
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["X"] = { 350.001, true, "Idle" };
	const TestExpectation expectation = ItModelAxis("X", "row.target", "row.tolerance mm");
	const RowValues row = { { "target", "350 mm" }, { "tolerance", "0.002" } };
	EXPECT_EQ(ItModelJudge(expectation, observation, row).verdict, CheckVerdict::Pass);
	const RowValues tight = { { "target", "350" }, { "tolerance", "0.0005" } };
	EXPECT_EQ(ItModelJudge(expectation, observation, tight).verdict, CheckVerdict::Fail);
	EXPECT_EQ(ItModelJudge(expectation, observation, {}).verdict, CheckVerdict::Fail);   // no such row: the text is no number
	EXPECT_EQ(ResolveRowText(" row.target ", row), "350 mm");
	EXPECT_EQ(ResolveRowText("plain", row), "plain");
}

TEST(IntegrationModel, TheTestPassesOnlyWhenEveryExpectationPasses)
{
	TestCaseSpec test;
	test.expectations = { ItModelAxis("X", "10", "0.1"), ItModelAxis("Y", "5", "0.1") };
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["X"] = { 10.0, true, "Idle" };
	observation.axesAtEnd["Y"] = { 5.0, true, "Idle" };
	CaseEvaluation evaluation = EvaluateCase(test, observation);
	EXPECT_TRUE(evaluation.Passed());
	EXPECT_EQ(evaluation.passed, 2);
	observation.axesAtEnd["Y"].position = 6.0;
	evaluation = EvaluateCase(test, observation);
	EXPECT_FALSE(evaluation.Passed());
	EXPECT_EQ(evaluation.overall, CheckVerdict::Fail);
	ASSERT_EQ(evaluation.results.size(), 2u);
	EXPECT_EQ(evaluation.results[0].verdict, CheckVerdict::Pass);   // each one passes or fails on its own
	EXPECT_EQ(evaluation.results[1].verdict, CheckVerdict::Fail);
	EXPECT_EQ(evaluation.results[1].index, 1u);
	// A skipped one alone is not a pass either.
	TestObservation blind = ItModelRun();
	blind.unavailable.insert("axes.state");
	evaluation = EvaluateCase(test, blind);
	EXPECT_EQ(evaluation.overall, CheckVerdict::Skipped);
	EXPECT_FALSE(evaluation.Passed());
	EXPECT_EQ(evaluation.skipped, 2);
}

TEST(IntegrationModel, ATestWithoutExpectationsStillHasToEndDone)
{
	const TestCaseSpec test;
	EXPECT_TRUE(EvaluateCase(test, ItModelRun("Done")).Passed());
	EXPECT_FALSE(EvaluateCase(test, ItModelRun("Error")).Passed());
}

TEST(IntegrationModel, NumbersTakeAUnitAndNothingElse)
{
	double value = 0.0;
	EXPECT_TRUE(ParseNumberText(" 350 mm ", value));
	EXPECT_DOUBLE_EQ(value, 350.0);
	EXPECT_TRUE(ParseNumberText("-12.5\xC2\xB0", value));
	EXPECT_DOUBLE_EQ(value, -12.5);
	EXPECT_FALSE(ParseNumberText("", value));
	EXPECT_FALSE(ParseNumberText("abc", value));
	EXPECT_FALSE(ParseNumberText("1.2.3", value));
	EXPECT_FALSE(ParseNumberText("inf", value));
	EXPECT_EQ(FormatNumber(350.0), "350");
	EXPECT_EQ(FormatNumber(0.002), "0.002");
}

TEST(IntegrationModel, ExpectationsKeepEveryFieldThroughJson)
{
	TestCaseSpec test;
	test.name = "Move X";
	test.tags = { "motion" };
	test.target = "MoveX";
	test.precondition.homedAxes = { "X", "Y" };
	test.precondition.config = "Config A";
	test.inputs = { { "Motion", "Speed", "row.speed" } };
	test.budgetMilliseconds = 4000;
	test.baselineMilliseconds = 3000;
	TestExpectation log;
	log.kind = ExpectationKind::LogClean;
	log.noWarnings = true;
	log.allow = { "known" };
	TestExpectation path;
	path.kind = ExpectationKind::NodePath;
	path.subject = "A/B";
	path.reached = false;
	TestExpectation data;
	data.kind = ExpectationKind::DataValue;
	data.subject = "Obj.f";
	data.op = "range";
	data.minimum = "1";
	data.maximum = "2";
	test.expectations = { ItModelAxis("X", "row.target", "0.002", "Lift"), log, path, data };
	const Json json = TestCaseToJson(test);
	const TestCaseSpec back = TestCaseFromJson(json);
	EXPECT_EQ(TestCaseToJson(back), json);
	EXPECT_EQ(back.expectations.size(), 4u);
	EXPECT_EQ(back.expectations[0].atStep, "Lift");
	EXPECT_FALSE(back.expectations[2].reached);
	EXPECT_TRUE(back.expectations[1].noWarnings);
	EXPECT_EQ(back.inputs[0].value, "row.speed");
	EXPECT_EQ(back.precondition.config, "Config A");
	EXPECT_EQ(back.baselineMilliseconds, 3000);
	TestExpectation unknown;
	std::string problem;
	EXPECT_FALSE(ExpectationFromJson({ { "kind", "nonsense" } }, unknown, problem));
	EXPECT_NE(problem.find("nonsense"), std::string::npos);
	EXPECT_FALSE(ExpectationFromJson(Json::object(), unknown, problem));
}

TEST(IntegrationModel, ATestSavedBeforeLoadsItsAssertsAsExpectations)
{
	// The shape the editor stores today: nodes with a kind, a text and properties; no expectations.
	const Json saved = Json::parse(R"({
		"name": "MoveAbs X within tolerance", "tags": ["motion"],
		"nodes": [
			{ "kind": "Setup", "text": "Sim", "properties": {}, "steps": [] },
			{ "kind": "Call", "text": "Home X", "axis": "X", "properties": { "Verb": "Home", "Axes": "X, Y" }, "steps": [] },
			{ "kind": "Call", "text": "MoveAbs X to row.target", "axis": "X", "properties": { "Verb": "MoveAbs", "Axis": "X", "Target": "row.target mm", "Process": "MoveX" }, "steps": [] },
			{ "kind": "Assert", "text": "X.position == target ±0.002", "properties": {}, "steps": [] },
			{ "kind": "Assert", "text": "Move time ≤ row.maxMs", "properties": {}, "steps": [] },
			{ "kind": "Assert", "text": "No alarm", "properties": {}, "steps": [] },
			{ "kind": "Teardown", "text": "Clear errors", "properties": {}, "steps": [] }
		] })");
	std::vector<std::string> notes;
	const TestCaseSpec test = TestCaseFromJson(saved, { "target", "maxMs" }, &notes);
	EXPECT_EQ(test.name, "MoveAbs X within tolerance");
	EXPECT_TRUE(test.precondition.simulationOn);
	ASSERT_EQ(test.precondition.homedAxes.size(), 2u);
	EXPECT_EQ(test.precondition.homedAxes[1], "Y");
	EXPECT_EQ(test.target, "MoveX");
	ASSERT_EQ(test.expectations.size(), 3u);
	EXPECT_EQ(test.expectations[0].kind, ExpectationKind::AxisPosition);
	EXPECT_EQ(test.expectations[0].subject, "X");
	EXPECT_EQ(test.expectations[0].expected, "row.target");
	EXPECT_EQ(test.expectations[0].tolerance, "0.002");
	EXPECT_EQ(test.expectations[1].kind, ExpectationKind::Timing);
	EXPECT_EQ(test.expectations[1].maximum, "row.maxMs");
	EXPECT_EQ(test.expectations[2].kind, ExpectationKind::DataValue);
	EXPECT_EQ(test.expectations[2].subject, "alarm");
	EXPECT_EQ(test.expectations[2].expected, "none");
	ASSERT_EQ(notes.size(), 1u);
	EXPECT_NE(notes[0].find("3 assert"), std::string::npos);
	// And the converted test is judged like a new one.
	TestObservation observation = ItModelRun();
	observation.axesAtEnd["X"] = { 100.001, true, "Idle" };
	observation.totalMilliseconds = 500;
	observation.data["alarm"] = "none";
	const RowValues row = { { "target", "100" }, { "maxMs", "800" } };
	EXPECT_TRUE(EvaluateCase(test, observation, row).Passed());
	observation.data["alarm"] = "E42";
	EXPECT_FALSE(EvaluateCase(test, observation, row).Passed());
}

TEST(IntegrationModel, AStoredTestWithoutNodesOrExpectationsLoadsEmpty)
{
	const TestCaseSpec test = TestCaseFromJson(Json::parse(R"({ "name": "bare" })"));
	EXPECT_EQ(test.name, "bare");
	EXPECT_TRUE(test.expectations.empty());
	EXPECT_TRUE(EvaluateCase(test, ItModelRun()).Passed());
	EXPECT_EQ(TestCaseFromJson(Json(5)).name, "test");   // not an object: a plain default
}
