#include "RedSquirrelIntegrationJson.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::string StringIn(const Json& object, const char* key, const std::string& fallback = {})
		{
			if (object.is_object())
			{
				const auto found = object.find(key);
				if (found != object.end() && found->is_string())
					return found->get<std::string>();
			}
			return fallback;
		}

		Json PlanToJson(const std::vector<PlanStep>& plan)
		{
			Json steps = Json::array();
			for (const PlanStep& step : plan)
			{
				Json json = { { "step", PlanStepKindName(step.kind) } };
				if (!step.axes.empty())
					json["axes"] = step.axes;
				steps.push_back(json);
			}
			return steps;
		}

		std::vector<PlanStep> PlanFromJson(const Json& json, const std::vector<PlanStep>& fallback, const std::string& which, std::vector<std::string>* notes)
		{
			if (!json.is_array())
				return fallback;
			std::vector<PlanStep> plan;
			for (const Json& item : json)
			{
				PlanStep step;
				const std::string name = StringIn(item, "step");
				if (!ParsePlanStepKind(name, step.kind))
				{
					if (notes != nullptr)
						notes->push_back(which + ": unknown step " + (name.empty() ? std::string("(none)") : name) + " left out");
					continue;
				}
				if (item.contains("axes") && item["axes"].is_array())
					for (const Json& axis : item["axes"])
						if (axis.is_string())
							step.axes.push_back(axis.get<std::string>());
				plan.push_back(step);
			}
			return plan;
		}

		std::string CellText(const Json& cell)
		{
			return (cell.is_string() ? cell.get<std::string>() : (cell.is_null() ? std::string() : cell.dump()));
		}
	}

	Json TestSetToJson(const TestSetSpec& set)
	{
		Json columns = Json::array();
		for (const DataColumn& column : set.table.columns)
		{
			Json json = { { "name", column.name }, { "role", ColumnRoleName(column.role) } };
			if (!column.unit.empty())
				json["unit"] = column.unit;
			if (!column.binds.empty())
				json["binds"] = column.binds;
			columns.push_back(json);
		}
		Json rows = Json::array();
		for (const std::vector<std::string>& row : set.table.rows)
		{
			Json cells = Json::array();
			for (std::size_t column = 0; column < set.table.columns.size(); ++column)
				cells.push_back(column < row.size() ? row[column] : std::string());
			rows.push_back(cells);
		}
		Json tests = Json::array();
		for (const TestCaseSpec& test : set.tests)
			tests.push_back(TestCaseToJson(test));
		Json json = { { "$schema", kTestSetSchemaId }, { "format", kTestSetFormat }, { "name", set.name },
			{ "setup", PlanToJson(set.setup) }, { "teardown", PlanToJson(set.teardown) }, { "tests", tests } };
		if (set.shuffle)
			json["shuffle"] = true;
		if (set.shuffleSeed != 0)
			json["shuffleSeed"] = set.shuffleSeed;
		if (!set.table.columns.empty() || !set.table.rows.empty())
		{
			Json table = { { "columns", columns }, { "rows", rows } };
			bool anyLabel = false;
			for (const std::string& label : set.table.rowLabels)
				anyLabel = anyLabel || !label.empty();
			if (anyLabel)
			{
				Json labels = Json::array();
				for (std::size_t row = 0; row < set.table.rows.size(); ++row)
					labels.push_back(row < set.table.rowLabels.size() ? set.table.rowLabels[row] : std::string());
				table["rowLabels"] = labels;
			}
			json["dataTable"] = table;
		}
		return json;
	}

	TestSetSpec TestSetFromJson(const Json& json, std::vector<std::string>* notes)
	{
		TestSetSpec set;
		if (!json.is_object())
		{
			if (notes != nullptr)
				notes->push_back("a test set is not an object");
			return set;
		}
		set.name = StringIn(json, "name", "Test set");
		set.shuffle = json.value("shuffle", false);
		if (json.contains("shuffleSeed") && json["shuffleSeed"].is_number_unsigned())
			set.shuffleSeed = json["shuffleSeed"].get<unsigned>();
		set.setup = PlanFromJson(json.value("setup", Json()), DefaultSetupPlan(), "setup", notes);
		set.teardown = PlanFromJson(json.value("teardown", Json()), DefaultTeardownPlan(), "teardown", notes);
		// The data table first: an old assert names its columns.
		std::vector<std::string> columnNames;
		const Json table = json.value("dataTable", Json::object());
		if (table.is_object())
		{
			if (table.contains("columns") && table["columns"].is_array())
				for (const Json& column : table["columns"])
				{
					DataColumn read;
					if (column.is_string())
						read.name = column.get<std::string>();   // an old table: plain names
					else if (column.is_object())
					{
						read.name = StringIn(column, "name");
						if (!ParseColumnRole(StringIn(column, "role", "input"), read.role) && notes != nullptr)
							notes->push_back("column " + read.name + ": unknown role, read as input");
						read.unit = StringIn(column, "unit");
						read.binds = StringIn(column, "binds");
					}
					if (read.name.empty())
						continue;
					columnNames.push_back(read.name);
					set.table.columns.push_back(read);
				}
			if (table.contains("rows") && table["rows"].is_array())
				for (const Json& row : table["rows"])
				{
					std::vector<std::string> cells;
					if (row.is_array())
						for (const Json& cell : row)
							cells.push_back(CellText(cell));
					cells.resize(set.table.columns.size());
					set.table.rows.push_back(cells);
				}
			set.table.rowLabels.assign(set.table.rows.size(), std::string());
			if (table.contains("rowLabels") && table["rowLabels"].is_array())
				for (std::size_t row = 0; row < table["rowLabels"].size() && row < set.table.rowLabels.size(); ++row)
					set.table.rowLabels[row] = CellText(table["rowLabels"][row]);
		}
		if (json.contains("tests") && json["tests"].is_array())
			for (const Json& test : json["tests"])
				set.tests.push_back(TestCaseFromJson(test, columnNames, notes));
		return set;
	}
}
