#include "RedSquirrelIntegrationSchema.h"

#include <set>

#include "RedSquirrelIntegrationJson.h"
#include "RedSquirrelIntegrationModel.h"
#include "RedSquirrelSchemas.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		constexpr int kMaximumSchemaDepth = 32;

		std::string PointerText(const std::string& at)
		{
			return (at.empty() ? std::string("/") : at);
		}

		bool TypeFits(const std::string& type, const Json& document)
		{
			if (type == "string")
				return document.is_string();
			if (type == "integer")
				return document.is_number_integer();
			if (type == "number")
				return document.is_number();
			if (type == "boolean")
				return document.is_boolean();
			if (type == "array")
				return document.is_array();
			if (type == "object")
				return document.is_object();
			return true;   // a type this validator does not know is not refused
		}

		const char* TypeNameOf(const Json& document)
		{
			if (document.is_string())
				return "a string";
			if (document.is_number_integer())
				return "an integer";
			if (document.is_number())
				return "a number";
			if (document.is_boolean())
				return "a boolean";
			if (document.is_array())
				return "an array";
			if (document.is_object())
				return "an object";
			return "null";
		}

		void Validate(const Json& root, const Json& schema, const Json& document, const std::string& at, std::vector<std::string>& problems, int depth)
		{
			if (depth > kMaximumSchemaDepth || !schema.is_object())
				return;
			if (schema.contains("$ref") && schema["$ref"].is_string())
			{
				const std::string reference = schema["$ref"].get<std::string>();
				const std::string prefix = "#/$defs/";
				if (reference.compare(0, prefix.size(), prefix) == 0 && root.contains("$defs") && root["$defs"].contains(reference.substr(prefix.size())))
					Validate(root, root["$defs"][reference.substr(prefix.size())], document, at, problems, depth + 1);
				else
					problems.push_back(PointerText(at) + ": the schema refers to " + reference + ", which it does not define");
				return;
			}
			if (schema.contains("const") && document != schema["const"])
			{
				problems.push_back(PointerText(at) + ": must be " + schema["const"].dump());
				return;
			}
			if (schema.contains("enum") && schema["enum"].is_array())
			{
				bool found = false;
				std::string options;
				for (const Json& option : schema["enum"])
				{
					found = found || (option == document);
					options += (options.empty() ? "" : ", ") + option.dump();
				}
				if (!found)
				{
					problems.push_back(PointerText(at) + ": " + document.dump() + " is not one of " + options);
					return;
				}
			}
			if (schema.contains("type") && schema["type"].is_string() && !TypeFits(schema["type"].get<std::string>(), document))
			{
				problems.push_back(PointerText(at) + ": must be " + (schema["type"] == "integer" ? "an integer" : "a " + schema["type"].get<std::string>()) + ", is " + TypeNameOf(document));
				return;
			}
			if (document.is_string() && schema.contains("minLength") && schema["minLength"].is_number_integer()
				&& document.get<std::string>().size() < schema["minLength"].get<std::size_t>())
				problems.push_back(PointerText(at) + ": must not be empty");
			if (document.is_number() && schema.contains("minimum") && schema["minimum"].is_number() && document.get<double>() < schema["minimum"].get<double>())
				problems.push_back(PointerText(at) + ": " + document.dump() + " is below the minimum " + schema["minimum"].dump());
			if (document.is_array() && schema.contains("items"))
				for (std::size_t index = 0; index < document.size(); ++index)
					Validate(root, schema["items"], document[index], at + "/" + std::to_string(index), problems, depth + 1);
			if (!document.is_object())
				return;
			if (schema.contains("required") && schema["required"].is_array())
				for (const Json& key : schema["required"])
					if (key.is_string() && !document.contains(key.get<std::string>()))
						problems.push_back(PointerText(at) + ": lacks \"" + key.get<std::string>() + "\"");
			const Json properties = schema.value("properties", Json::object());
			for (auto item = document.begin(); item != document.end(); ++item)
			{
				const auto known = properties.find(item.key());
				if (known != properties.end())
					Validate(root, *known, item.value(), at + "/" + item.key(), problems, depth + 1);
				else if (schema.contains("additionalProperties") && schema["additionalProperties"] == false)
					problems.push_back(PointerText(at + "/" + item.key()) + ": is not a key of this object");
			}
		}

		// "row.target" as the column it names; empty for any other text.
		std::string RowColumnOf(const Json& text)
		{
			if (!text.is_string())
				return {};
			const std::string trimmed = TrimTestText(text.get<std::string>());
			return (trimmed.compare(0, 4, "row.") == 0 ? trimmed.substr(4) : std::string());
		}

		void CheckRowReference(const Json& object, const char* key, const std::string& at, const std::set<std::string>& columns, std::vector<std::string>& problems)
		{
			const auto found = object.find(key);
			if (found == object.end())
				return;
			const std::string column = RowColumnOf(*found);
			if (!column.empty() && columns.count(column) == 0)
				problems.push_back(at + "/" + key + ": row." + column + " names no column of the data table");
		}

		void ValidateMeaning(const Json& document, std::vector<std::string>& problems)
		{
			std::set<std::string> columns;
			const Json table = document.value("dataTable", Json::object());
			const std::size_t columnCount = table.value("columns", Json::array()).size();
			for (const Json& column : table.value("columns", Json::array()))
				if (column.is_object() && column.value("name", Json()).is_string() && !columns.insert(column["name"].get<std::string>()).second)
					problems.push_back("/dataTable/columns: the column " + column["name"].get<std::string>() + " is there twice");
			const Json rows = table.value("rows", Json::array());
			for (std::size_t row = 0; row < rows.size(); ++row)
				if (rows[row].is_array() && rows[row].size() > columnCount)
					problems.push_back("/dataTable/rows/" + std::to_string(row) + ": has more cells than the table has columns");
			if (table.contains("rowLabels") && table["rowLabels"].is_array() && table["rowLabels"].size() > rows.size())
				problems.push_back("/dataTable/rowLabels: more labels than rows");
			std::set<std::string> names;
			const Json tests = document.value("tests", Json::array());
			for (std::size_t index = 0; index < tests.size(); ++index)
			{
				const Json& test = tests[index];
				if (!test.is_object())
					continue;
				const std::string at = "/tests/" + std::to_string(index);
				if (test.value("name", Json()).is_string() && !names.insert(test["name"].get<std::string>()).second)
					problems.push_back(at + "/name: the test name " + test["name"].get<std::string>() + " is used twice");
				const Json inputs = test.value("inputs", Json::array());
				for (std::size_t input = 0; input < inputs.size(); ++input)
					if (inputs[input].is_object())
						CheckRowReference(inputs[input], "value", at + "/inputs/" + std::to_string(input), columns, problems);
				const Json expectations = test.value("expectations", Json::array());
				for (std::size_t expectation = 0; expectation < expectations.size(); ++expectation)
					if (expectations[expectation].is_object())
						for (const char* key : { "subject", "expected", "tolerance", "minimum", "maximum" })
							CheckRowReference(expectations[expectation], key, at + "/expectations/" + std::to_string(expectation), columns, problems);
			}
		}
	}

	std::vector<std::string> ValidateAgainstSchema(const Json& schema, const Json& document)
	{
		std::vector<std::string> problems;
		Validate(schema, schema, document, std::string(), problems, 0);
		return problems;
	}

	const Json& TestSetSchema()
	{
		static const Json schema = Json::parse(SchemaText("test-set").value_or("{}"), nullptr, false);
		return schema;
	}

	std::vector<std::string> ValidateTestSetJson(const Json& document)
	{
		std::vector<std::string> problems = ValidateAgainstSchema(TestSetSchema(), document);
		if (problems.empty())
			ValidateMeaning(document, problems);
		return problems;
	}

	TestSetLoad LoadTestSetFromJson(const Json& document)
	{
		TestSetLoad load;
		if (!document.is_object())
		{
			load.problems.push_back("/: a test set is a JSON object");
			return load;
		}
		if (document.contains("$schema") || document.contains("format"))
		{
			if (document.value("$schema", Json()) != kTestSetSchemaId)
			{
				load.problems.push_back("/$schema: must be \"" + std::string(kTestSetSchemaId) + "\"");
				return load;
			}
			load.problems = ValidateTestSetJson(document);
			if (!load.problems.empty())
				return load;
		}
		else
		{
			load.legacy = true;
			load.notes.push_back("an editor suite saved before the test set format: read as it is, saved in the new format");
		}
		load.set = TestSetFromJson(document, &load.notes);
		load.ok = true;
		return load;
	}

	TestSetLoad LoadTestSetFromText(const std::string& text)
	{
		const Json document = Json::parse(text, nullptr, false);
		if (document.is_discarded())
		{
			TestSetLoad load;
			load.problems.push_back("/: not JSON");
			return load;
		}
		return LoadTestSetFromJson(document);
	}

	std::string SaveTestSetToText(const TestSetSpec& set, std::vector<std::string>* problems)
	{
		const Json document = TestSetToJson(set);
		const std::vector<std::string> found = ValidateTestSetJson(document);
		if (problems != nullptr)
			*problems = found;
		return (found.empty() ? document.dump(1, '\t') : std::string());
	}
}
