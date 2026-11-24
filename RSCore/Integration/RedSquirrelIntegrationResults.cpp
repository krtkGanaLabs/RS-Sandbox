#include "RedSquirrelIntegrationResults.h"

#include <algorithm>

namespace redsquirrel
{
	bool IsFailureState(RunState state)
	{
		return (state == RunState::Failed || state == RunState::LeftDirty || state == RunState::SetupFailed);
	}

	const TestRunResult* FindRunResult(const SetRunResult& run, std::size_t test, int row)
	{
		for (const TestRunResult& result : run.results)
			if (result.unit.test == test && result.unit.row == row)
				return &result;
		return nullptr;
	}

	std::vector<int> FailedRows(const SetRunResult& run)
	{
		std::vector<int> rows;
		for (const TestRunResult& result : run.results)
			if (result.unit.row >= 0 && IsFailureState(result.state) && std::find(rows.begin(), rows.end(), result.unit.row) == rows.end())
				rows.push_back(result.unit.row);
		std::sort(rows.begin(), rows.end());
		return rows;
	}

	ResultMatrix BuildResultMatrix(const TestSetSpec& set, const SetRunResult& run)
	{
		ResultMatrix matrix;
		const bool withRows = !set.table.rows.empty();
		if (withRows)
			for (std::size_t row = 0; row < set.table.rows.size(); ++row)
				matrix.rowLabels.push_back(set.table.RowLabel(row));
		else
			matrix.rowLabels.push_back({});
		const std::size_t columns = matrix.rowLabels.size();
		matrix.rowFailed.assign(columns, false);
		for (std::size_t test = 0; test < set.tests.size(); ++test)
		{
			matrix.testNames.push_back(set.tests[test].name);
			std::vector<MatrixCell> line(columns);
			for (std::size_t column = 0; column < columns; ++column)
			{
				// A test that is not data-driven has one run, shown in the first column.
				const bool perRow = (withRows && set.tests[test].perRow);
				const int row = perRow ? static_cast<int>(column) : -1;
				if (!perRow && column > 0)
					continue;
				for (std::size_t index = 0; index < run.results.size(); ++index)
				{
					const TestRunResult& result = run.results[index];
					if (result.unit.test != test || result.unit.row != row)
						continue;
					line[column] = { true, result.state, result.evaluation.passed, result.evaluation.failed, result.evaluation.skipped, index };
					if (IsFailureState(result.state))
						matrix.rowFailed[column] = true;
				}
			}
			matrix.cells.push_back(line);
		}
		return matrix;
	}
}
