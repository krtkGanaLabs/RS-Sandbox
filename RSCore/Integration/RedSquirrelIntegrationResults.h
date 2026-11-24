#pragma once

#include <string>
#include <vector>

#include "RedSquirrelIntegrationRunner.h"

namespace redsquirrel
{
	// The results view: test x row, and under each cell the expectations (TestRunResult::evaluation). A failing row is
	// highlighted, and a click on a cell opens that run: FindRunResult.
	struct MatrixCell
	{
		bool ran = false;            // false: not run (yet), or the test is not data-driven and has no run for this row
		RunState state = RunState::Passed;
		int passed = 0;              // expectations
		int failed = 0;
		int skipped = 0;
		std::size_t resultIndex = 0; // into SetRunResult::results, when ran
	};

	struct ResultMatrix
	{
		std::vector<std::string> testNames;
		std::vector<std::string> rowLabels;                // one per column; a single "" column when the set has no rows
		std::vector<std::vector<MatrixCell>> cells;        // [test][column]
		std::vector<bool> rowFailed;                       // per column: some test failed, left APACE dirty or did not set up for this row
	};

	ResultMatrix BuildResultMatrix(const TestSetSpec& set, const SetRunResult& run);
	// The run of a test for a row (-1: no row); null when there is none.
	const TestRunResult* FindRunResult(const SetRunResult& run, std::size_t test, int row);
	// The rows (their index in the data table) in which something failed.
	std::vector<int> FailedRows(const SetRunResult& run);
	// A state that makes a cell red: failed, left dirty, setup failed.
	bool IsFailureState(RunState state);
}
