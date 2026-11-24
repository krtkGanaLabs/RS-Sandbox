#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Tests > Integration, the engine (no UI): a test case is a process plus expectations. This file holds the model of one
	// test case and how a run is judged against it. The editor's own stored shape (UserData/test-suites.json) keeps working:
	// a test saved before this model existed has "nodes" and no "expectations", and TestCaseFromJson reads its Assert steps
	// as expectations. Every number is kept as text, so a data table cell can stand in for it ("row.target").

	enum class ExpectationKind { EndState, AxisPosition, DataValue, LogClean, NodePath, Timing };
	const char* ExpectationKindName(ExpectationKind kind);   // "end-state", "axis-position", "data-value", "log-clean", "node-path", "timing"
	bool ParseExpectationKind(const std::string& name, ExpectationKind& kind);
	const std::vector<ExpectationKind>& AllExpectationKinds();

	enum class CheckVerdict { Pass, Fail, Skipped };
	const char* CheckVerdictName(CheckVerdict verdict);   // "pass", "fail", "skipped"

	// The cells of one data table row by column name. A text "row.target" is the cell of column "target".
	using RowValues = std::map<std::string, std::string>;

	// One check of a test. Which fields count depends on the kind:
	//   EndState      expected: the state the process ends in, "Done" when empty; "Error" for a negative test
	//   AxisPosition  subject: the axis; expected and tolerance; atStep: a named step, empty for the end of the run
	//   DataValue     subject: "object.field"; op with expected (and tolerance for numbers), or op "range" with minimum / maximum
	//                 (either may be empty: open), or op "exists"
	//   LogClean      noWarnings: WARN lines fail too; allow: lines containing one of these texts are known and ignored
	//   NodePath      subject: the node path; reached: true when it must be reached, false when it must not be
	//   Timing        subject: a step, empty for the whole run; maximum: the limit in ms, empty for the test's budget
	struct TestExpectation
	{
		ExpectationKind kind = ExpectationKind::EndState;
		std::string label;
		std::string subject;
		std::string atStep;
		std::string op = "==";
		std::string expected;
		std::string tolerance;
		std::string minimum;
		std::string maximum;
		bool noWarnings = false;
		std::vector<std::string> allow;
		bool reached = true;
	};

	// What the test needs before it runs; checked first, and a test whose precondition does not hold is "Not run: precondition".
	struct TestPrecondition
	{
		bool simulationOn = true;
		std::vector<std::string> homedAxes;
		std::string config;   // "" : whatever is loaded
		std::string user;     // "" : whoever is logged in
	};

	// A parameter written before the run (param.set <module> <name> <value>) and restored in the teardown.
	struct TestInput
	{
		std::string module;
		std::string name;
		std::string value;   // may be "row.<column>"
	};

	enum class TestTargetKind { Process, Playbook };

	struct TestCaseSpec
	{
		std::string name;
		std::vector<std::string> tags;
		TestTargetKind targetKind = TestTargetKind::Process;
		std::string target;                 // the APACE process, or the playbook's name
		TestPrecondition precondition;
		std::vector<TestInput> inputs;
		std::vector<TestExpectation> expectations;
		int budgetMilliseconds = 0;         // maximum run time; 0: from the baseline
		bool perRow = true;                 // runs once for every row of the set's data table; false: once
		int baselineMilliseconds = 0;       // the last baseline's run time, 0: none yet
	};

	// The budget that counts: the stated one, else the baseline plus 20 %, else 0 (no budget).
	int EffectiveBudgetMilliseconds(const TestCaseSpec& test);

	// ---- What a run observed ------------------------------------------------------------------------------------------
	struct AxisReading
	{
		double position = 0.0;
		bool homed = false;
		std::string state;
	};

	struct ObservedLogLine
	{
		std::string level;   // "ERROR", "WARN", "INFO"
		std::string text;
	};

	struct ObservedNode
	{
		std::string path;
		int milliseconds = 0;
	};

	struct TestObservation
	{
		bool ran = false;
		std::string endState;     // "Done", "Error", ...
		std::string endDetail;
		std::map<std::string, AxisReading> axesAtEnd;
		std::map<std::string, std::map<std::string, AxisReading>> axesAtStep;   // step name -> axis -> reading
		std::map<std::string, std::string> data;                                 // "object.field" -> value
		std::vector<ObservedLogLine> log;
		std::vector<ObservedNode> nodePath;
		int totalMilliseconds = 0;
		std::map<std::string, int> stepMilliseconds;
		// What could not be read from the backend: "axes.state", "data.get", "process.trace", "log.tail". The expectations
		// that need it are skipped, not failed.
		std::set<std::string> unavailable;
	};

	// ---- Judging --------------------------------------------------------------------------------------------------------
	struct ExpectationResult
	{
		std::size_t index = 0;
		ExpectationKind kind = ExpectationKind::EndState;
		std::string label;
		CheckVerdict verdict = CheckVerdict::Skipped;
		std::string expected;   // as text, units and tolerance included
		std::string actual;
		std::string detail;     // why it failed or was skipped
	};

	struct CaseEvaluation
	{
		std::vector<ExpectationResult> results;
		int passed = 0;
		int failed = 0;
		int skipped = 0;
		// Pass only when every expectation passed; Fail when one failed; Skipped when none failed but one could not be checked.
		CheckVerdict overall = CheckVerdict::Pass;
		bool Passed() const { return (overall == CheckVerdict::Pass); }
	};

	// Judges one run. row: the data table row the run used (empty for a plain run), for "row.<column>" texts.
	CaseEvaluation EvaluateCase(const TestCaseSpec& test, const TestObservation& observation, const RowValues& row = {});
	ExpectationResult EvaluateExpectation(const TestExpectation& expectation, std::size_t index, const TestCaseSpec& test,
		const TestObservation& observation, const RowValues& row = {});

	// A readable one-liner of an expectation, for the editor's list: "Axis X at end = row.target ± 0.002".
	std::string DescribeExpectation(const TestExpectation& expectation);

	// ---- Small helpers the other parts of the engine share --------------------------------------------------------------
	// The cell a "row.<column>" text names; any other text unchanged (trimmed). A missing column leaves the text as it is.
	std::string ResolveRowText(const std::string& text, const RowValues& row);
	// A number with an optional unit after it ("350 mm", "12 °"); false for anything else.
	bool ParseNumberText(const std::string& text, double& value);
	std::string FormatNumber(double value);
	std::string TrimTestText(const std::string& text);

	// ---- Saved shape ------------------------------------------------------------------------------------------------------
	nlohmann::json ExpectationToJson(const TestExpectation& expectation);
	// False with the problem when the kind is missing or unknown.
	bool ExpectationFromJson(const nlohmann::json& json, TestExpectation& expectation, std::string& problem);

	// The keys a test case adds to a stored test (name and tags too): target, precondition, inputs, expectations, budgetMs.
	nlohmann::json TestCaseToJson(const TestCaseSpec& test);
	// Reads a stored test. With "expectations" it is the new shape. Without, it is a test saved before: its Assert steps
	// (in "nodes") become expectations, its Setup step the precondition, a Call that runs a process the target.
	// dataColumns: the suite's data table columns, so "target" in an old assert becomes "row.target". notes gets what was converted.
	TestCaseSpec TestCaseFromJson(const nlohmann::json& testJson, const std::vector<std::string>& dataColumns = {},
		std::vector<std::string>* notes = nullptr);
	// An old assert text such as "X.position == target ±0.002", "Move time ≤ row.maxMs" or "No alarm" as expectations.
	std::vector<TestExpectation> ExpectationsFromLegacyAssert(const std::string& text, const std::vector<std::string>& dataColumns);
}
