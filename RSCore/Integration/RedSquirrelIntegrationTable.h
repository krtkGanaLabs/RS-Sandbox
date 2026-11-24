#pragma once

#include <string>
#include <vector>

#include "RedSquirrelIntegrationModel.h"

namespace redsquirrel
{
	// The Data Table of a test set: one row is one case. A cell is text; "row.<column>" in a test's input, expected value
	// or tolerance stands for the cell of the running row. A column also has a role:
	//   Input      written to APACE before the run when it is bound to a parameter ("Motion/Target")
	//   Expected   the value an expectation is checked against after the run, when bound to an expectation (by its label)
	//   Tolerance  the tolerance of that expectation
	//   Note       only for people (a label, a comment)
	// A column that is bound to nothing is still there for "row.<column>" references: that is how the editor's tables work today.
	enum class ColumnRole { Input, Expected, Tolerance, Note };
	const char* ColumnRoleName(ColumnRole role);   // "input", "expected", "tolerance", "note"
	bool ParseColumnRole(const std::string& name, ColumnRole& role);

	struct DataColumn
	{
		std::string name;
		ColumnRole role = ColumnRole::Input;
		std::string unit;
		std::string binds;   // Input: "Module/Name"; Expected and Tolerance: the label of an expectation of the test
	};

	struct DataTable
	{
		std::vector<DataColumn> columns;
		std::vector<std::vector<std::string>> rows;   // cells in the order of the columns; a short row has empty cells
		std::vector<std::string> rowLabels;           // optional name of a row ("edge: max"), in the order of the rows

		int ColumnIndex(const std::string& name) const;   // -1 when there is none
		RowValues Row(std::size_t index) const;
		std::string RowLabel(std::size_t index) const;    // the label, else "Row N" (1-based)
		// Adds the column when it does not exist; returns its index.
		std::size_t EnsureColumn(const std::string& name, ColumnRole role = ColumnRole::Input, const std::string& binds = {});
		// A new empty row; returns its index.
		std::size_t AddRow(const std::string& label = {});
		void SetCell(std::size_t row, const std::string& column, const std::string& value);
	};

	// The test as it runs for one row: Input columns bound to a parameter become inputs (unless the test already writes that
	// parameter), and Expected / Tolerance columns bound to a label fill that expectation's expected and tolerance.
	TestCaseSpec ApplyRowToTest(const TestCaseSpec& test, const DataTable& table);

	// ---- Row generators -------------------------------------------------------------------------------------------------
	// The values from start to stop in steps, both ends included (start + n * step, so decimals do not drift). A step of the
	// wrong sign, zero, or more than maxValues values gives nothing and a problem.
	std::vector<std::string> GenerateRangeValues(double start, double stop, double step, std::string& problem, std::size_t maxValues = 10000);

	struct EdgeValue
	{
		std::string label;       // "min", "max", "zero", "below min", "above max"
		std::string value;
		bool insideLimit = true;
	};
	// min, max and zero, and a value just outside each end (by `outside`, > 0), for negative tests. Zero is listed once even
	// when it is a limit, and flagged outside when the limits do not hold it.
	std::vector<EdgeValue> GenerateEdgeValues(double minimum, double maximum, double outside, std::string& problem);
	// A step outside the limits that suits their size: a thousandth of the span, or 1 for a span of zero.
	double DefaultOutsideStep(double minimum, double maximum);

	// One row per value of the range, in a column (made an Input column when it is new). Returns how many rows were added.
	std::size_t AddRowsFromRange(DataTable& table, const std::string& column, double start, double stop, double step, std::string& problem);
	// One row per edge value, with the label of the case in the column "case" and what the run must end in ("Done" inside
	// the limits, "Error" outside) in the column "expectedEnd": an end-state expectation of "row.expectedEnd" then makes the
	// rows outside the limit negative tests. Returns how many rows were added.
	std::size_t AddRowsFromEdges(DataTable& table, const std::string& column, double minimum, double maximum, double outside, std::string& problem);
}
