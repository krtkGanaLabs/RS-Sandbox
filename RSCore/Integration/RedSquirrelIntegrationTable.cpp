#include "RedSquirrelIntegrationTable.h"

#include <cmath>

namespace redsquirrel
{
	const char* ColumnRoleName(ColumnRole role)
	{
		switch (role)
		{
		case ColumnRole::Input: return "input";
		case ColumnRole::Expected: return "expected";
		case ColumnRole::Tolerance: return "tolerance";
		case ColumnRole::Note: break;
		}
		return "note";
	}

	bool ParseColumnRole(const std::string& name, ColumnRole& role)
	{
		for (const ColumnRole each : { ColumnRole::Input, ColumnRole::Expected, ColumnRole::Tolerance, ColumnRole::Note })
			if (name == ColumnRoleName(each))
			{
				role = each;
				return true;
			}
		return false;
	}

	int DataTable::ColumnIndex(const std::string& name) const
	{
		for (std::size_t index = 0; index < columns.size(); ++index)
			if (columns[index].name == name)
				return static_cast<int>(index);
		return -1;
	}

	RowValues DataTable::Row(std::size_t index) const
	{
		RowValues values;
		if (index >= rows.size())
			return values;
		for (std::size_t column = 0; column < columns.size(); ++column)
			values[columns[column].name] = (column < rows[index].size()) ? rows[index][column] : std::string();
		return values;
	}

	std::string DataTable::RowLabel(std::size_t index) const
	{
		if (index < rowLabels.size() && !rowLabels[index].empty())
			return rowLabels[index];
		return ("Row " + std::to_string(index + 1));
	}

	std::size_t DataTable::EnsureColumn(const std::string& name, ColumnRole role, const std::string& binds)
	{
		const int found = ColumnIndex(name);
		if (found >= 0)
			return static_cast<std::size_t>(found);
		DataColumn column;
		column.name = name;
		column.role = role;
		column.binds = binds;
		columns.push_back(column);
		for (std::vector<std::string>& row : rows)
			row.resize(columns.size());
		return (columns.size() - 1);
	}

	std::size_t DataTable::AddRow(const std::string& label)
	{
		rows.push_back(std::vector<std::string>(columns.size()));
		rowLabels.resize(rows.size());
		rowLabels.back() = label;
		return (rows.size() - 1);
	}

	void DataTable::SetCell(std::size_t row, const std::string& column, const std::string& value)
	{
		if (row >= rows.size())
			return;
		const std::size_t index = EnsureColumn(column);
		rows[row].resize(columns.size());
		rows[row][index] = value;
	}

	TestCaseSpec ApplyRowToTest(const TestCaseSpec& test, const DataTable& table)
	{
		TestCaseSpec result = test;
		for (const DataColumn& column : table.columns)
		{
			if (column.binds.empty())
				continue;
			const std::string reference = "row." + column.name;
			if (column.role == ColumnRole::Input)
			{
				const std::size_t slash = column.binds.find('/');
				if (slash == std::string::npos)
					continue;
				TestInput input{ column.binds.substr(0, slash), column.binds.substr(slash + 1), reference };
				bool written = false;
				for (const TestInput& existing : result.inputs)
					written = written || (existing.module == input.module && existing.name == input.name);
				if (!written)
					result.inputs.push_back(input);
			}
			else if (column.role == ColumnRole::Expected || column.role == ColumnRole::Tolerance)
			{
				for (TestExpectation& expectation : result.expectations)
				{
					if (expectation.label != column.binds)
						continue;
					if (column.role == ColumnRole::Tolerance)
						expectation.tolerance = reference;
					else if (expectation.kind == ExpectationKind::Timing)
						expectation.maximum = reference;
					else
						expectation.expected = reference;
				}
			}
		}
		return result;
	}

	std::vector<std::string> GenerateRangeValues(double start, double stop, double step, std::string& problem, std::size_t maxValues)
	{
		problem.clear();
		if (!std::isfinite(start) || !std::isfinite(stop) || !std::isfinite(step))
		{
			problem = "start, stop and step must be numbers";
			return {};
		}
		if (step == 0.0)
		{
			problem = "the step is zero";
			return {};
		}
		if ((stop - start) * step < 0.0)
		{
			problem = "the step goes away from the stop";
			return {};
		}
		const double count = std::floor((stop - start) / step + 1e-9) + 1.0;
		if (count > static_cast<double>(maxValues))
		{
			problem = "that is " + FormatNumber(count) + " values; the most is " + std::to_string(maxValues);
			return {};
		}
		std::vector<std::string> values;
		for (std::size_t index = 0; index < static_cast<std::size_t>(count); ++index)
			values.push_back(FormatNumber(start + static_cast<double>(index) * step));
		return values;
	}

	double DefaultOutsideStep(double minimum, double maximum)
	{
		const double span = std::fabs(maximum - minimum);
		return ((span > 0.0) ? span / 1000.0 : 1.0);
	}

	std::vector<EdgeValue> GenerateEdgeValues(double minimum, double maximum, double outside, std::string& problem)
	{
		problem.clear();
		if (!std::isfinite(minimum) || !std::isfinite(maximum) || !std::isfinite(outside))
		{
			problem = "the limits and the step outside must be numbers";
			return {};
		}
		if (minimum > maximum)
		{
			problem = "the minimum is above the maximum";
			return {};
		}
		if (outside <= 0.0)
		{
			problem = "the step outside the limits must be above zero";
			return {};
		}
		std::vector<EdgeValue> values;
		values.push_back({ "min", FormatNumber(minimum), true });
		if (maximum != minimum)
			values.push_back({ "max", FormatNumber(maximum), true });
		if (minimum != 0.0 && maximum != 0.0)
			values.push_back({ "zero", "0", (minimum <= 0.0 && maximum >= 0.0) });
		values.push_back({ "below min", FormatNumber(minimum - outside), false });
		values.push_back({ "above max", FormatNumber(maximum + outside), false });
		return values;
	}

	std::size_t AddRowsFromRange(DataTable& table, const std::string& column, double start, double stop, double step, std::string& problem)
	{
		const std::vector<std::string> values = GenerateRangeValues(start, stop, step, problem);
		if (values.empty())
			return 0;
		table.EnsureColumn(column);
		for (const std::string& value : values)
			table.SetCell(table.AddRow(column + " = " + value), column, value);
		return values.size();
	}

	std::size_t AddRowsFromEdges(DataTable& table, const std::string& column, double minimum, double maximum, double outside, std::string& problem)
	{
		const std::vector<EdgeValue> values = GenerateEdgeValues(minimum, maximum, outside, problem);
		if (values.empty())
			return 0;
		table.EnsureColumn(column);
		table.EnsureColumn("case", ColumnRole::Note);
		table.EnsureColumn("expectedEnd", ColumnRole::Expected);
		for (const EdgeValue& edge : values)
		{
			const std::size_t row = table.AddRow(column + ": " + edge.label);
			table.SetCell(row, column, edge.value);
			table.SetCell(row, "case", edge.label);
			table.SetCell(row, "expectedEnd", edge.insideLimit ? "Done" : "Error");
		}
		return values.size();
	}
}
