#include "RedSquirrelTestFlows.h"

#include "RedSquirrelFlowNode.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kTestPrefix = "test_";   // the output name of each test node: test_1, test_2, ...

		void Set(FlowNode& node, const std::string& key, const std::string& value)
		{
			if (NodeProperty* property = node.Property(key))
				property->value = value;
		}

		void Link(FlowGraph& flow, NodeId from, PinId pin, NodeId to)
		{
			flow.Connect(from, pin, to, kPin1);
		}
	}

	std::string TestFlowName(const std::string& suiteName)
	{
		return ("Test · " + suiteName);
	}

	std::unique_ptr<FlowGraph> SuiteToFlow(const FlowRegistry& registry, const Json& suite)
	{
		if (!suite.is_object() || suite.value("name", std::string()).empty() || !suite.contains("tests") || !suite.at("tests").is_array() ||
			suite.at("tests").empty())
			return nullptr;
		const std::string name = suite.value("name", std::string());
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = TestFlowName(name);
		flow->section = kTestFlowSection;
		flow->description = suite.value("description", std::string()) + (suite.value("description", std::string()).empty() ? "" : " ") +
			"Each test is a node: open it to read or edit its steps. Running asks you first, then runs the approved suite.";

		NodeId previous = kStartNodeId;
		std::string summary = "Run the suite " + name + " (" + std::to_string(suite.at("tests").size()) + " tests):\n";
		int index = 0;
		for (const Json& test : suite.at("tests"))
		{
			++index;
			FlowNode* node = flow->Add("NodeValue", test.value("name", "test " + std::to_string(index)));
			if (node == nullptr)
				return nullptr;
			Set(*node, "output", kTestPrefix + std::to_string(index));
			Set(*node, "text", test.dump(2));   // the test itself, steps and all: what the editor shows and edits
			Link(*flow, previous, kPin1, node->id);
			previous = node->id;
			summary += "- " + test.value("name", std::string()) + "\n";
		}
		FlowNode* summaryNode = flow->Add("NodeValue", "What will run");
		FlowNode* approval = flow->Add("NodeApproval", "Run these tests?");
		FlowNode* run = flow->Add("NodeTool", "Run the suite");
		FlowNode* show = flow->Add("NodeValue", "Show the report");
		if (summaryNode == nullptr || approval == nullptr || run == nullptr || show == nullptr)
			return nullptr;
		Set(*summaryNode, "output", "summary");
		Set(*summaryNode, "text", summary);
		Set(*approval, "value", "summary");
		Set(*approval, "noteTo", "feedback");
		Set(*run, "tool", "test_run");
		Set(*run, "arguments", Json{ { "suite", name } }.dump());
		Set(*run, "output", "report");
		Set(*show, "output", "answer");
		Set(*show, "text", "{{report}}");
		Link(*flow, previous, kPin1, summaryNode->id);
		Link(*flow, summaryNode->id, kPin1, approval->id);
		Link(*flow, approval->id, kPin1, run->id);
		Link(*flow, approval->id, kPin2, kEndNodeId);   // not approved: nothing runs
		Link(*flow, run->id, kPin1, show->id);
		Link(*flow, show->id, kPin1, kEndNodeId);
		return flow;
	}

	Json FlowToSuite(const FlowGraph& flow, const Json& original, std::string& problem)
	{
		// The test nodes in the order the flow runs them: follow the first output from Start.
		Json tests = Json::array();
		NodeId current = kStartNodeId;
		for (int guard = 0; guard < 1000; ++guard)
		{
			const FlowNode* from = flow.Find(current);
			NodeId next = 0;
			if (from != nullptr)
				for (const NodeLink& link : from->connections)
					if (link.outputPin == kPin1)
						next = link.target;
			if (next == 0 || next == kEndNodeId)
				break;
			const FlowNode* node = flow.Find(next);
			if (node == nullptr)
				break;
			const NodeProperty* output = node->Property("output");
			if (output != nullptr && output->value.rfind(kTestPrefix, 0) == 0)
			{
				Json test = Json::parse(node->Property("text") != nullptr ? node->Property("text")->value : std::string(), nullptr, false);
				if (!test.is_object() || !test.contains("steps"))
				{
					problem = "The node '" + node->name + "' is not a test (a JSON object with steps)";
					return Json();
				}
				if (!test.contains("name"))
					test["name"] = node->name;
				tests.push_back(std::move(test));
			}
			current = next;
		}
		if (tests.empty())
		{
			problem = "The playbook has no test nodes";
			return Json();
		}
		Json suite = original.is_object() ? original : Json{ { "format", "rs-testsuite/1" } };
		suite["tests"] = tests;
		return suite;
	}

	const std::vector<std::pair<std::string, std::string>>& SampleSuites()
	{
		// Shared sets use variables, so APACE (or any C++ repository) runs them with its own values:
		// rstest run cpp-index-checks --var symbol=AxisBase::StartCommand --var file=Axis/AxisBase.cpp
		static const std::vector<std::pair<std::string, std::string>> samples = {
			{ "cpp-index-checks", R"json({
  "format": "rs-testsuite/1",
  "name": "cpp-index-checks",
  "session": "Shared · any C++ repository",
  "description": "RedSquirrel's index on this repository answers: it indexes, finds a symbol, lists its callers and reads a file's overview. Set symbol and file for the repository (APACE: an axis method and its file).",
  "tags": ["shared", "index"],
  "variables": { "rs": "rs", "symbol": "main", "file": "" },
  "tests": [
    { "name": "the index builds", "tags": ["index"], "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "index"], "expect": "files", "timeout": 1800 } ] },
    { "name": "a symbol is found", "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "search_symbols", "${symbol}"], "expect": "(function|method|class|struct) ", "reject": "No symbols found" } ] },
    { "name": "its callers are listed", "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "callers", "${symbol}"], "exitCode": null } ] },
    { "name": "rs answers offline and refuses a model run", "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "chat", "Who calls ${symbol}?"], "exitCode": 2, "expect": "offline|no model" } ] }
  ]
})json" },
			{ "offline-check", R"json({
  "format": "rs-testsuite/1",
  "name": "offline-check",
  "session": "Shared · any C++ repository",
  "description": "Offline means nothing leaves this PC and everything still answers from the index: the mode is offline, no model runs, Azure DevOps is not read, and search, callers, the Atlas and reviews work.",
  "tags": ["shared", "offline"],
  "variables": { "rs": "rs", "symbol": "main" },
  "tests": [
    { "name": "the mode is offline", "tags": ["offline"], "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "settings"], "expect": "model_mode = offline" } ] },
    { "name": "no model runs", "tags": ["offline"], "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "chat", "Who calls ${symbol}?"], "exitCode": 2, "expect": "offline|no model" } ] },
    { "name": "Azure DevOps answers only from the stored copy", "tags": ["offline"], "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "ado_status"], "reject": "https?://" } ] },
    { "name": "questions answer from the index", "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "ask", "where is ${symbol}"], "expect": "[A-Za-z]" },
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "search_symbols", "${symbol}"], "reject": "No symbols found" },
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "explain_view", "module_map"], "expect": "[A-Za-z]" } ] },
    { "name": "a review is built without a model", "steps": [
      { "do": "run", "args": ["${rs}", "--repo", "${repo}", "--no-index", "change_set", "base=HEAD~1", "format=markdown"], "exitCode": null, "reject": "model" } ] }
  ]
})json" },
			{ "gtest-binary", R"json({
  "format": "rs-testsuite/1",
  "name": "gtest-binary",
  "session": "Shared · any C++ repository",
  "description": "Runs one googletest program and checks every test passed. Set tests to the program (APACE's test projects, RSCoreTests, UiTests).",
  "tags": ["shared", "unit"],
  "variables": { "tests": "build/Release/RSCoreTests.exe", "filter": "*" },
  "tests": [
    { "name": "every test passes", "tags": ["unit"], "steps": [
      { "do": "run", "args": ["${tests}", "--gtest_brief=1", "--gtest_filter=${filter}"], "expect": "PASSED", "reject": "FAILED", "timeout": 3600 } ] }
  ]
})json" },
			{ "redsquirrel-tests", R"json({
  "format": "rs-testsuite/1",
  "name": "redsquirrel-tests",
  "session": "RedSquirrel",
  "description": "RedSquirrel's own test programs after a build: RSCore, the UI and the beta pieces.",
  "tags": ["redsquirrel", "unit"],
  "variables": { "build": "${repo}/build" },
  "tests": [
    { "name": "RSCore tests pass", "steps": [ { "do": "run", "args": ["${build}/RSCore/Release/RSCoreTests.exe", "--gtest_brief=1"], "expect": "PASSED", "reject": "FAILED", "timeout": 1800 } ] },
    { "name": "UI tests pass", "steps": [ { "do": "run", "args": ["${build}/ui/Release/RedSquirrelTests.exe", "--gtest_brief=1"], "expect": "PASSED", "reject": "FAILED", "timeout": 900 } ] },
    { "name": "TestBench tests pass", "steps": [ { "do": "run", "args": ["${build}/beta-TestBench/Release/TestBenchTests.exe", "--gtest_brief=1"], "expect": "PASSED", "reject": "FAILED", "timeout": 900 } ] }
  ]
})json" },
		};
		return samples;
	}

	std::string TestSuiteFormatGuide()
	{
		return R"(A test suite is one JSON file, format rs-testsuite/1:
{ "format": "rs-testsuite/1", "name": "<unique-name>", "session": "<group, e.g. Nightly>", "description": "...",
  "tags": [...], "environments": ["simulation"], "variables": { "name": "value" },
  "setup": [steps], "tests": [ { "name": "...", "tags": [...], "retries": 0, "steps": [steps] } ], "teardown": [steps] }
A step is { "do": "<kind>", ... } with kind:
  run          "args": [program, arguments...] (no shell), "expect"/"reject": regex on the output, "exitCode": 0 (null: any), "timeout": seconds
  script       "path": a .ps1 in the repository (pinned by hash at approval)
  expect_file  "path", "expect": regex on its text, "newerThanRun": true
  wait         "seconds"        wait_for  "path" + "expect", "timeout"
  log_mark     "path", "mark"   expect_log  "mark", "expect" or "reject"
  screenshot   "title"          set  "name", "value"      note  "text"
  apace        "line": one remote-control line (checked by RS Guard); apace_expect "line" + "expect"; apace_wait "line" + "expect" + "timeout"
${repo} is the repository, ${name} any variable. Suites are saved as drafts: a person approves them before they run.)";
	}
}
