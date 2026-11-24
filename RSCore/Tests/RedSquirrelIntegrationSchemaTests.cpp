#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

#include "RedSquirrelIntegrationJson.h"
#include "RedSquirrelIntegrationModel.h"
#include "RedSquirrelIntegrationSchema.h"
#include "RedSquirrelIntegrationTable.h"
#include "RedSquirrelSchemas.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	TestSetSpec ItSchemaSet()
	{
		TestSetSpec set;
		set.name = "Schema set";
		set.shuffle = true;
		set.shuffleSeed = 7;
		set.setup[3].axes = { "X", "Y" };
		TestCaseSpec test;
		test.name = "Move";
		test.tags = { "smoke" };
		test.target = "MoveX";
		test.precondition.homedAxes = { "X" };
		test.precondition.config = "Lab";
		test.inputs = { { "Motion", "Target", "row.target" } };
		TestExpectation position;
		position.kind = ExpectationKind::AxisPosition;
		position.subject = "X";
		position.expected = "row.target";
		position.tolerance = "0.01";
		TestExpectation data;
		data.kind = ExpectationKind::DataValue;
		data.subject = "Move.result";
		data.op = "range";
		data.minimum = "1";
		data.maximum = "9";
		TestExpectation log;
		log.kind = ExpectationKind::LogClean;
		log.noWarnings = true;
		log.allow = { "known" };
		TestExpectation path;
		path.kind = ExpectationKind::NodePath;
		path.subject = "A/B";
		path.reached = false;
		test.expectations = { TestExpectation(), position, data, log, path };
		test.budgetMilliseconds = 3000;
		set.tests = { test };
		set.table.EnsureColumn("target", ColumnRole::Input, "Motion/Target");
		const std::size_t row = set.table.AddRow("first");
		set.table.SetCell(row, "target", "12");
		return set;
	}

	std::string ItSchemaReadFile(const std::string& path)
	{
		std::ifstream file(path, std::ios::binary);
		std::ostringstream text;
		text << file.rdbuf();
		return text.str();
	}

	bool ItSchemaMentions(const std::vector<std::string>& problems, const std::string& text)
	{
		return std::any_of(problems.begin(), problems.end(), [&text](const std::string& problem) { return problem.find(text) != std::string::npos; });
	}

	std::set<std::string> ItSchemaEnum(const Json& schema)
	{
		std::set<std::string> values;
		for (const Json& value : schema["enum"])
			values.insert(value.get<std::string>());
		return values;
	}
}

TEST(IntegrationSchema, TheBuiltInSchemaIsAKindAndTheEnumsAreTheCodesNames)
{
	ASSERT_NE(FindSchemaKind("test-set"), nullptr);
	EXPECT_EQ(SchemaId("test-set"), kTestSetSchemaId);
	const Json& schema = TestSetSchema();
	ASSERT_TRUE(schema.is_object());
	EXPECT_EQ(schema["$id"], kTestSetSchemaId);
	EXPECT_EQ(schema["properties"]["format"]["const"], kTestSetFormat);
	EXPECT_EQ(schema["properties"]["$schema"]["const"], kTestSetSchemaId);
	const Json& defs = schema["$defs"];
	std::set<std::string> kinds;
	for (const ExpectationKind kind : AllExpectationKinds())
		kinds.insert(ExpectationKindName(kind));
	EXPECT_EQ(ItSchemaEnum(defs["expectation"]["properties"]["kind"]), kinds);
	std::set<std::string> steps;
	for (const PlanStepKind kind : AllPlanStepKinds())
		steps.insert(PlanStepKindName(kind));
	EXPECT_EQ(ItSchemaEnum(defs["planStep"]["properties"]["step"]), steps);
	std::set<std::string> roles;
	for (const ColumnRole role : { ColumnRole::Input, ColumnRole::Expected, ColumnRole::Tolerance, ColumnRole::Note })
		roles.insert(ColumnRoleName(role));
	EXPECT_EQ(ItSchemaEnum(defs["column"]["properties"]["role"]), roles);
	EXPECT_EQ(ItSchemaEnum(defs["test"]["properties"]["targetKind"]), (std::set<std::string>{ "process", "playbook" }));
	EXPECT_EQ(ItSchemaEnum(defs["expectation"]["properties"]["op"]),
		(std::set<std::string>{ "==", "!=", "<", "<=", ">", ">=", "contains", "range", "exists" }));
	// The file next to the other schemas is the built-in text, byte for byte.
#ifdef REDSQUIRREL_DOCS_SCHEMA
	EXPECT_EQ(ItSchemaReadFile(std::string(REDSQUIRREL_DOCS_SCHEMA) + "/test-set.schema.json"), *SchemaText("test-set"));
#endif
}

TEST(IntegrationSchema, ASetTheModelWritesAlwaysFitsTheSchemaAndComesBackTheSame)
{
	const TestSetSpec set = ItSchemaSet();
	const Json document = TestSetToJson(set);
	EXPECT_TRUE(ValidateTestSetJson(document).empty()) << (ValidateTestSetJson(document).empty() ? "" : ValidateTestSetJson(document).front());
	std::vector<std::string> problems;
	const std::string text = SaveTestSetToText(set, &problems);
	EXPECT_TRUE(problems.empty());
	ASSERT_FALSE(text.empty());
	const TestSetLoad loaded = LoadTestSetFromText(text);
	ASSERT_TRUE(loaded.ok);
	EXPECT_FALSE(loaded.legacy);
	EXPECT_EQ(TestSetToJson(loaded.set), document);
	EXPECT_EQ(SaveTestSetToText(loaded.set), text);
	// An empty set fits too.
	TestSetSpec empty;
	empty.name = "Empty";
	EXPECT_TRUE(ValidateTestSetJson(TestSetToJson(empty)).empty());
}

TEST(IntegrationSchema, ABadFileIsRefusedWithPointersToWhatIsWrong)
{
	const Json good = TestSetToJson(ItSchemaSet());
	{
		Json bad = good;
		bad["tests"][0]["expectations"][1]["kind"] = "axis-postion";
		const std::vector<std::string> problems = ValidateTestSetJson(bad);
		ASSERT_EQ(problems.size(), 1u);
		EXPECT_NE(problems[0].find("/tests/0/expectations/1/kind"), std::string::npos);
		EXPECT_NE(problems[0].find("is not one of"), std::string::npos);
	}
	{
		Json bad = good;
		bad["tests"][0]["expectations"][0]["op"] = "~=";
		bad["tests"][0]["budgetMs"] = 0;
		bad["tests"][0]["perRow"] = "yes";
		bad["tests"][0]["colour"] = "red";
		const std::vector<std::string> problems = ValidateTestSetJson(bad);
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0/expectations/0/op"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0/budgetMs: 0 is below the minimum 1"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0/perRow: must be a boolean, is a string"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0/colour: is not a key of this object"));
	}
	{
		Json bad = good;
		bad.erase("name");
		bad["tests"][0].erase("target");
		bad["setup"][1] = { { "step", "launch-rocket" } };
		bad["dataTable"]["columns"][0]["role"] = "output";
		const std::vector<std::string> problems = ValidateTestSetJson(bad);
		EXPECT_TRUE(ItSchemaMentions(problems, "/: lacks \"name\""));
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0: lacks \"target\""));
		EXPECT_TRUE(ItSchemaMentions(problems, "/setup/1/step"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/dataTable/columns/0/role"));
	}
	{
		Json bad = good;
		bad["shuffleSeed"] = -3;
		bad["tests"][0]["inputs"][0]["value"] = 5;   // numbers are text in this format
		const std::vector<std::string> problems = ValidateTestSetJson(bad);
		EXPECT_TRUE(ItSchemaMentions(problems, "/shuffleSeed: -3 is below the minimum 0"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/tests/0/inputs/0/value: must be a string, is an integer"));
	}
	// What the schema cannot say.
	{
		Json bad = good;
		bad["tests"].push_back(bad["tests"][0]);
		bad["tests"][0]["inputs"][0]["value"] = "row.targt";
		bad["dataTable"]["rows"][0].push_back("extra");
		const std::vector<std::string> problems = ValidateTestSetJson(bad);
		EXPECT_TRUE(ItSchemaMentions(problems, "the test name Move is used twice"));
		EXPECT_TRUE(ItSchemaMentions(problems, "row.targt names no column"));
		EXPECT_TRUE(ItSchemaMentions(problems, "/dataTable/rows/0: has more cells than the table has columns"));
	}
}

TEST(IntegrationSchema, ALoadRefusesWhatDoesNotFitAndNeverReturnsHalfASet)
{
	const std::string good = SaveTestSetToText(ItSchemaSet());
	EXPECT_TRUE(LoadTestSetFromText(good).ok);
	const TestSetLoad notJson = LoadTestSetFromText("{ not json");
	EXPECT_FALSE(notJson.ok);
	EXPECT_TRUE(notJson.set.tests.empty());
	EXPECT_FALSE(LoadTestSetFromText("[1,2]").ok);
	Json other = TestSetToJson(ItSchemaSet());
	other["$schema"] = "rs-schema/something-else.schema.json";
	const TestSetLoad wrongSchema = LoadTestSetFromJson(other);
	EXPECT_FALSE(wrongSchema.ok);
	EXPECT_NE(wrongSchema.problems[0].find("/$schema"), std::string::npos);
	Json broken = TestSetToJson(ItSchemaSet());
	broken["tests"][0]["expectations"][2]["kind"] = "nonsense";
	const TestSetLoad refused = LoadTestSetFromJson(broken);
	EXPECT_FALSE(refused.ok);
	EXPECT_TRUE(refused.set.tests.empty());
	EXPECT_FALSE(refused.problems.empty());
	// A set that does not fit is not written either.
	TestSetSpec bad = ItSchemaSet();
	bad.tests.push_back(bad.tests[0]);   // the same test name twice
	std::vector<std::string> problems;
	EXPECT_TRUE(SaveTestSetToText(bad, &problems).empty());
	EXPECT_TRUE(ItSchemaMentions(problems, "used twice"));
}

TEST(IntegrationSchema, AnEditorSuiteSavedBeforeLoadsAsItWasAndIsWrittenInTheNewFormat)
{
	// The shape of UserData/test-suites.json: tests made of nodes, a data table of plain column names.
	const Json suite = Json::parse(R"({
		"name": "Axes",
		"source": "sample",
		"tests": [
			{ "name": "MoveAbs", "tags": ["smoke"],
			  "nodes": [
				{ "kind": "Setup", "text": "Simulation on, X homed" },
				{ "kind": "Call", "text": "Run MoveAbs", "properties": { "Process": "MoveAbs" } },
				{ "kind": "Assert", "text": "X.position == target ±0.002" }
			  ] }
		],
		"dataTable": { "columns": ["target"], "rows": [ ["10"], ["20"] ] }
	})");
	const TestSetLoad loaded = LoadTestSetFromJson(suite);
	ASSERT_TRUE(loaded.ok);
	EXPECT_TRUE(loaded.legacy);
	EXPECT_FALSE(loaded.notes.empty());
	EXPECT_EQ(loaded.set.name, "Axes");
	ASSERT_EQ(loaded.set.tests.size(), 1u);
	EXPECT_EQ(loaded.set.tests[0].name, "MoveAbs");
	EXPECT_EQ(loaded.set.tests[0].target, "MoveAbs");
	ASSERT_EQ(loaded.set.tests[0].expectations.size(), 1u);
	EXPECT_EQ(loaded.set.tests[0].expectations[0].kind, ExpectationKind::AxisPosition);
	EXPECT_EQ(loaded.set.tests[0].expectations[0].subject, "X");
	EXPECT_EQ(loaded.set.tests[0].expectations[0].expected, "row.target");
	EXPECT_EQ(loaded.set.tests[0].expectations[0].tolerance, "0.002");
	ASSERT_EQ(loaded.set.table.rows.size(), 2u);
	EXPECT_EQ(loaded.set.table.columns[0].name, "target");
	EXPECT_EQ(loaded.set.table.columns[0].role, ColumnRole::Input);
	EXPECT_EQ(loaded.set.table.Row(1).at("target"), "20");
	EXPECT_EQ(loaded.set.setup.size(), DefaultSetupPlan().size());   // no plan saved: the default one
	// Saved again it is the new format and fits.
	std::vector<std::string> problems;
	const std::string text = SaveTestSetToText(loaded.set, &problems);
	EXPECT_TRUE(problems.empty()) << (problems.empty() ? "" : problems.front());
	const TestSetLoad again = LoadTestSetFromText(text);
	ASSERT_TRUE(again.ok);
	EXPECT_FALSE(again.legacy);
	EXPECT_EQ(TestSetToJson(again.set), TestSetToJson(loaded.set));
	// A suite with no tests loads as an empty set, and a weird value never throws.
	EXPECT_TRUE(LoadTestSetFromJson(Json::parse(R"({"name":"Nothing"})")).ok);
	EXPECT_NO_THROW(LoadTestSetFromJson(Json::parse(R"({"name":3,"tests":[1,"x",{"nodes":7}],"dataTable":{"columns":[1,{"name":4}],"rows":[7]}})")));
}

TEST(IntegrationSchema, TheValidatorSkipsWhatItDoesNotKnowAndStopsAtBrokenReferences)
{
	const Json schema = Json::parse(R"({"type":"object","properties":{"a":{"$ref":"#/$defs/missing"},"b":{"type":"number","minimum":2},"c":{"type":"weird"}}})");
	const std::vector<std::string> problems = ValidateAgainstSchema(schema, Json::parse(R"({"a":1,"b":1.5,"c":1})"));
	EXPECT_TRUE(ItSchemaMentions(problems, "/a: the schema refers to #/$defs/missing"));
	EXPECT_TRUE(ItSchemaMentions(problems, "/b: 1.5 is below the minimum 2"));
	EXPECT_FALSE(ItSchemaMentions(problems, "/c"));
	EXPECT_TRUE(ValidateAgainstSchema(Json::object(), Json(3)).empty());
}
