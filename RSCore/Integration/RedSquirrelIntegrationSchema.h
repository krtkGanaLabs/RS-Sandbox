#pragma once

#include <string>
#include <vector>

#include "RedSquirrelIntegrationSet.h"

namespace redsquirrel
{
	// The test set file and its schema (docs/schema/test-set.schema.json, built in as SchemaText("test-set")). The validator
	// reads that schema itself, so the schema and what is accepted cannot drift apart.

	// A small validator for the part of JSON Schema the RedSquirrel schemas use: type (string, integer, number, boolean,
	// array, object), const, enum, required, properties, additionalProperties false, items, minimum, minLength, and $ref to
	// "#/$defs/<name>". Returns the problems, each as "<json pointer>: <what is wrong>"; empty when the document fits.
	std::vector<std::string> ValidateAgainstSchema(const nlohmann::json& schema, const nlohmann::json& document);

	// The built-in test-set schema, parsed once.
	const nlohmann::json& TestSetSchema();

	// A document against the test-set schema, then what the schema cannot say: a test name used twice, a data table row with
	// more cells than columns, a "row.<column>" text that names no column.
	std::vector<std::string> ValidateTestSetJson(const nlohmann::json& document);

	struct TestSetLoad
	{
		bool ok = false;                       // false: the file is refused, set is empty and problems say why
		TestSetSpec set;
		std::vector<std::string> problems;     // what refused it
		std::vector<std::string> notes;        // what was converted or left out on the way
		bool legacy = false;                   // an editor suite saved before this format: read, not validated
	};

	// Reads a test set the way every load does it: a document that names the test-set schema is validated and refused with
	// its problems when it does not fit; a document without "$schema" is an old editor suite and is read as one (legacy).
	TestSetLoad LoadTestSetFromJson(const nlohmann::json& document);
	// The same from file text; text that is not JSON is refused.
	TestSetLoad LoadTestSetFromText(const std::string& text);
	// The set as the file text (tab indented), after checking that it fits its own schema; problems is filled and the text
	// stays empty when it does not, so a bad file is never written.
	std::string SaveTestSetToText(const TestSetSpec& set, std::vector<std::string>* problems = nullptr);
}
