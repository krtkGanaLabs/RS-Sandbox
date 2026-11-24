#pragma once

#include <string>
#include <vector>

#include "RedSquirrelIntegrationSet.h"

namespace redsquirrel
{
	// A test set as one JSON document: the one file format of the editor, the playbook view and a model (the schema is
	// docs/schema/test-set.schema.json, rs-schema/test-set.schema.json). The editor's stored suites (UserData/test-suites.json,
	// the "suite" shape with tests made of nodes and a data table of plain column names) load through the same reader: a test
	// without "expectations" is read as an old one, a column that is a plain string is an input column.
	inline constexpr const char* kTestSetFormat = "rs-testset/1";
	inline constexpr const char* kTestSetSchemaId = "rs-schema/test-set.schema.json";

	nlohmann::json TestSetToJson(const TestSetSpec& set);
	// Reads a set. Never throws and never fails on a wrong shape: what is not understood is left out and told in notes
	// (the schema validator, ValidateTestSetJson, is what refuses a file). dataColumns of an old suite are read first, so an
	// old assert can name a column.
	TestSetSpec TestSetFromJson(const nlohmann::json& json, std::vector<std::string>* notes = nullptr);
}
