#include "RedSquirrelIntegrationPlaybook.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "RedSquirrelIntegrationJson.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		constexpr const char* kModelNodeName = "Test set model";
		constexpr const char* kModelValueName = "testSetModel";

		struct Tail
		{
			NodeId node = 0;
			PinId pin = kPin1;
		};

		std::string ToNodeText(const std::string& text)
		{
			if (text.rfind("row.", 0) != 0)
				return text;
			const std::string rest = text.substr(4);
			const std::size_t space = rest.find(' ');
			return ("{{item." + rest.substr(0, space) + "}}" + (space == std::string::npos ? std::string() : rest.substr(space)));
		}

		std::string FromNodeText(const std::string& text)
		{
			if (text.rfind("{{item.", 0) != 0)
				return text;
			const std::size_t close = text.find("}}");
			if (close == std::string::npos)
				return text;
			return ("row." + text.substr(7, close - 7) + text.substr(close + 2));
		}

		void Put(FlowNode* node, const std::string& key, const std::string& value)
		{
			if (node != nullptr)
				if (NodeProperty* property = node->Property(key))
					property->value = value;
		}

		std::string JoinedLines(const std::vector<std::string>& lines)
		{
			std::string text;
			for (const std::string& line : lines)
				text += (text.empty() ? "" : "\n") + line;
			return text;
		}

		std::vector<Tail> AllPins(const FlowNode& node)
		{
			std::vector<Tail> tails;
			for (const PinInfo& pin : node.OutputPins())
				tails.push_back({ node.id, pin.id });
			return tails;
		}

		void LinkTails(FlowGraph& graph, const std::vector<Tail>& tails, NodeId target)
		{
			for (const Tail& tail : tails)
				graph.Connect(tail.node, tail.pin, target, kPin1);
		}

		// Adds the node after the tails. failToEnd: its second output (a failure) ends the playbook; otherwise every output goes on.
		FlowNode* Chain(FlowGraph& graph, std::vector<Tail>& tails, const std::string& type, const std::string& name, bool failToEnd = false)
		{
			FlowNode* node = graph.Add(type, name);
			if (node == nullptr)
				return nullptr;
			LinkTails(graph, tails, node->id);
			if (failToEnd && node->OutputPins().size() > 1)
			{
				graph.Connect(node->id, kPin2, kEndNodeId, kPin1);
				tails = { { node->id, kPin1 } };
			}
			else
				tails = AllPins(*node);
			return node;
		}

		std::string StepName(PlanStepKind kind, std::size_t index)
		{
			return (std::string(PlanStepKindName(kind)) + " #" + std::to_string(index + 1));
		}

		std::string ExtraName(PlanStepKind kind, std::size_t index, std::size_t extra)
		{
			return (StepName(kind, index) + "." + std::to_string(extra));
		}

		// The distinct parameters the tests write, the inputs of the tests and the bound columns of the table.
		std::vector<std::pair<std::string, std::string>> ParametersOf(const TestSetSpec& set)
		{
			std::vector<std::pair<std::string, std::string>> parameters;
			const auto add = [&parameters](const std::string& module, const std::string& name)
			{
				const std::pair<std::string, std::string> parameter{ module, name };
				if (std::find(parameters.begin(), parameters.end(), parameter) == parameters.end())
					parameters.push_back(parameter);
			};
			for (const TestCaseSpec& test : set.tests)
				for (const TestInput& input : test.inputs)
					add(input.module, input.name);
			for (const DataColumn& column : set.table.columns)
				if (column.role == ColumnRole::Input)
					if (const std::size_t slash = column.binds.find('/'); slash != std::string::npos)
						add(column.binds.substr(0, slash), column.binds.substr(slash + 1));
			return parameters;
		}

		std::vector<std::string> HomedAxesOf(const TestSetSpec& set, const PlanStep& step)
		{
			if (!step.axes.empty())
				return step.axes;
			std::vector<std::string> axes;
			for (const TestCaseSpec& test : set.tests)
				for (const std::string& axis : test.precondition.homedAxes)
					if (std::find(axes.begin(), axes.end(), axis) == axes.end())
						axes.push_back(axis);
			return axes;
		}

		std::string MemoryName(const std::string& module, const std::string& name)
		{
			return ("mem." + module + "." + name);
		}

		void BuildPlan(FlowGraph& graph, const TestSetSpec& set, const std::vector<PlanStep>& plan, bool isSetup)
		{
			std::vector<Tail> tails = { { kStartNodeId, kPin1 } };
			const auto parameters = ParametersOf(set);
			for (std::size_t index = 0; index < plan.size(); ++index)
			{
				const PlanStep& step = plan[index];
				const std::string first = StepName(step.kind, index);
				std::size_t extra = 0;
				const auto hook = [&](const std::string& line, const std::string& output, bool firstOfStep)
				{
					FlowNode* node = Chain(graph, tails, "NodeHookLine", firstOfStep ? first : ExtraName(step.kind, index, ++extra), isSetup);
					Put(node, "line", line);
					Put(node, "output", output);
					return node;
				};
				switch (step.kind)
				{
				case PlanStepKind::RememberState:
					hook("sim.state", "mem.sim", true);
					for (const auto& [module, name] : parameters)
						hook("param.get " + module + " " + name, MemoryName(module, name), false);
					break;
				case PlanStepKind::SimOn:
					hook("sim.on", "simOn", true);
					break;
				case PlanStepKind::ResetAll:
					hook("process.resetall", "resetAll", true);
					break;
				case PlanStepKind::HomeAxes:
				{
					const std::vector<std::string> axes = HomedAxesOf(set, step);
					if (axes.empty())
					{
						FlowNode* none = Chain(graph, tails, "NodeValue", first);
						Put(none, "output", "homed");
						Put(none, "text", "no axis to home");
					}
					for (std::size_t axis = 0; axis < axes.size(); ++axis)
					{
						FlowNode* home = Chain(graph, tails, "NodeProcess", axis == 0 ? first : ExtraName(step.kind, index, ++extra), isSetup);
						Put(home, "process", "Home" + axes[axis]);
						Put(home, "output", "home" + axes[axis]);
					}
					break;
				}
				case PlanStepKind::RestoreParams:
					if (parameters.empty())
					{
						FlowNode* none = Chain(graph, tails, "NodeValue", first);
						Put(none, "output", "restored");
						Put(none, "text", "no parameter was changed");
					}
					for (std::size_t parameter = 0; parameter < parameters.size(); ++parameter)
						hook("param.set " + parameters[parameter].first + " " + parameters[parameter].second + " {{" + MemoryName(parameters[parameter].first, parameters[parameter].second) + "}}",
							"restore" + std::to_string(parameter + 1), parameter == 0);
					break;
				case PlanStepKind::RestoreSimAndSelection:
				{
					// No node form: the simulation switch and the selection are put back by the engine's runner.
					FlowNode* note = Chain(graph, tails, "NodeValue", first);
					Put(note, "output", "restoredState");
					Put(note, "text", "put back the simulation state ({{mem.sim}}) and the selection");
					break;
				}
				case PlanStepKind::DirtyCheck:
				{
					hook("app.dirty", "dirty", true);
					FlowNode* check = Chain(graph, tails, "NodeAssert", ExtraName(step.kind, index, ++extra), isSetup);
					Put(check, "value", "dirty");
					Put(check, "op", "empty");
					Put(check, "message", "APACE has no unsaved changes");
					break;
				}
				}
			}
			LinkTails(graph, tails, kEndNodeId);
		}

		int SecondsOf(const TestCaseSpec& test)
		{
			const int budget = EffectiveBudgetMilliseconds(test);
			return ((budget > 0) ? std::max(1, static_cast<int>(std::ceil(budget / 1000.0))) : 600);
		}

		std::string RowLine(const TestSetSpec& set, const TestCaseSpec& test, std::size_t row)
		{
			(void)test;
			Json item = Json::object();
			const RowValues values = set.table.Row(row);
			for (const DataColumn& column : set.table.columns)
				item[column.name] = values.at(column.name);
			return item.dump();
		}

		std::vector<std::string> RowLines(const TestSetSpec& set, const TestCaseSpec& test)
		{
			std::vector<std::string> lines;
			if (set.table.rows.empty() || !test.perRow)
				return { "{}" };
			for (std::size_t row = 0; row < set.table.rows.size(); ++row)
				lines.push_back(RowLine(set, test, row));
			return lines;
		}

		// What a text from a node means for the set: the original when the node still says what the original would have made it say.
		std::string Follow(const std::string& original, const std::string& nodeText)
		{
			return ((ToNodeText(original) == nodeText) ? original : FromNodeText(nodeText));
		}

		// A tolerance is written as "0" when it is empty.
		std::string FollowTolerance(const std::string& original, const std::string& nodeText)
		{
			return (((original.empty() ? std::string("0") : ToNodeText(original)) == nodeText) ? original : FromNodeText(nodeText));
		}

		std::string ProcessEndText(const std::string& endState)
		{
			if (endState.empty() || endState == "Done")
				return "passed";
			if (endState == "Error" || endState == "Failed")
				return "failed";
			return ToNodeText(endState);
		}

		std::string EndStateOf(const std::string& nodeText)
		{
			if (nodeText == "passed")
				return {};
			if (nodeText == "failed")
				return "Error";
			return FromNodeText(nodeText);
		}

		std::string DataLine(const std::string& subject)
		{
			const std::size_t dot = subject.find('.');
			return ("data.get " + subject.substr(0, dot) + (dot == std::string::npos ? std::string() : " " + subject.substr(dot + 1)));
		}

		// Adds the nodes of one expectation (a readback when it reads, and the check or checks); false when it has no node form.
		void AddExpectationNodes(FlowGraph& graph, std::vector<Tail>& tails, const TestCaseSpec& test, std::size_t testNumber, std::size_t index,
			const std::string& processOutput, bool processIsNode)
		{
			const TestExpectation& expectation = test.expectations[index];
			const std::string prefix = "T" + std::to_string(testNumber);
			const std::string number = std::to_string(index + 1);
			const std::string value = "t" + std::to_string(testNumber) + "e" + number;
			const auto readback = [&](const std::string& line)
			{
				FlowNode* node = Chain(graph, tails, "NodeReadback", prefix + " read " + number);
				Put(node, "line", line);
				Put(node, "output", value);
			};
			const auto check = [&](const std::string& suffix, const std::string& what, const std::string& op, const std::string& expected, const std::string& tolerance)
			{
				FlowNode* node = Chain(graph, tails, "NodeAssert", prefix + " check " + number + suffix);
				Put(node, "value", what);
				Put(node, "op", op);
				Put(node, "expected", expected);
				Put(node, "tolerance", tolerance.empty() ? std::string("0") : tolerance);
				Put(node, "message", DescribeExpectation(expectation));
			};
			switch (expectation.kind)
			{
			case ExpectationKind::EndState:
				if (processIsNode)
					check("", processOutput, "==", ProcessEndText(expectation.expected), {});
				break;
			case ExpectationKind::AxisPosition:
				readback("get \"Axis " + expectation.subject + "/Position\"");
				check("", value, "==", ToNodeText(expectation.expected), ToNodeText(expectation.tolerance));
				break;
			case ExpectationKind::DataValue:
				readback(DataLine(expectation.subject));
				if (expectation.op == "range")
				{
					if (!expectation.minimum.empty())
						check(" min", value, ">=", ToNodeText(expectation.minimum), {});
					if (!expectation.maximum.empty())
						check(" max", value, "<=", ToNodeText(expectation.maximum), {});
				}
				else
					check("", value, expectation.op.empty() ? std::string("==") : expectation.op, ToNodeText(expectation.expected), ToNodeText(expectation.tolerance));
				break;
			case ExpectationKind::LogClean:
				readback("log.tail");
				check("", value, "!contains", "ERROR", {});
				if (expectation.noWarnings)
					check(" warn", value, "!contains", "WARN", {});
				break;
			case ExpectationKind::NodePath:
				readback("process.trace");
				check("", value, expectation.reached ? "contains" : "!contains", expectation.subject, {});
				break;
			case ExpectationKind::Timing:
				break;   // the Process node's seconds are the budget
			}
		}

		const FlowNode* FindNamed(const FlowGraph& graph, const std::string& name)
		{
			for (const std::unique_ptr<FlowNode>& node : graph.Nodes())
				if (node->name == name)
					return node.get();
			return nullptr;
		}

		// The first number of a step name "kind #3" or "kind #3.2"; the step starts at a name without the dot.
		bool ParseStepName(const std::string& name, PlanStepKind& kind, std::size_t& number)
		{
			const std::size_t hash = name.find(" #");
			if (hash == std::string::npos || name.find('.', hash) != std::string::npos)
				return false;
			if (!ParsePlanStepKind(name.substr(0, hash), kind))
				return false;
			const std::string digits = name.substr(hash + 2);
			if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos || digits.size() > 6)
				return false;
			number = static_cast<std::size_t>(std::stoul(digits));
			return true;
		}

		std::vector<PlanStep> ReadPlan(const FlowGraph& graph, const std::vector<PlanStep>& base)
		{
			std::vector<std::pair<std::size_t, PlanStepKind>> found;
			for (const std::unique_ptr<FlowNode>& node : graph.Nodes())
			{
				PlanStepKind kind = PlanStepKind::RememberState;
				std::size_t number = 0;
				if (ParseStepName(node->name, kind, number))
					found.push_back({ number, kind });
			}
			if (found.empty())
				return base;
			std::sort(found.begin(), found.end(), [](const auto& left, const auto& right) { return (left.first < right.first); });
			std::vector<PlanStep> plan;
			for (const auto& [number, kind] : found)
			{
				PlanStep step{ kind, {} };
				if (number >= 1 && number <= base.size() && base[number - 1].kind == kind)
					step.axes = base[number - 1].axes;
				plan.push_back(step);
			}
			return plan;
		}

		std::vector<std::string> TrimmedLines(const FlowNode& node, const std::string& key)
		{
			std::vector<std::string> lines;
			for (const std::string& line : node.List(key))
				if (!line.empty())
					lines.push_back(line);
			return lines;
		}
	}

	std::string PlaybookName(const TestSetSpec& set)
	{
		return (set.name.empty() ? std::string("Test set") : set.name);
	}

	std::string SetupPlaybookName(const TestSetSpec& set)
	{
		return (PlaybookName(set) + " - Setup");
	}

	std::string TeardownPlaybookName(const TestSetSpec& set)
	{
		return (PlaybookName(set) + " - Teardown");
	}

	std::vector<std::string> MissingPlaybookNodeTypes(const FlowRegistry& registry)
	{
		std::vector<std::string> missing;
		for (const char* type : { "NodeValue", "NodeForEach", "NodeSubflow", "NodeAppStart", "NodeAppStop", "NodeProcess", "NodeReadback", "NodeAssert", "NodeHookLine" })
			if (!registry.Create(type))
				missing.push_back(type);
		return missing;
	}

	TestSetPlaybook BuildPlaybook(const FlowRegistry& registry, const TestSetSpec& set)
	{
		TestSetPlaybook playbook;
		const std::vector<std::string> missing = MissingPlaybookNodeTypes(registry);
		if (!missing.empty())
		{
			std::string names;
			for (const std::string& type : missing)
				names += (names.empty() ? "" : ", ") + type;
			playbook.notes.push_back("This build has no node type " + names + ", so the test set cannot be shown as a playbook (the test nodes need TestBench)");
			return playbook;
		}
		playbook.setup = std::make_unique<FlowGraph>(registry);
		playbook.setup->name = SetupPlaybookName(set);
		playbook.setup->description = "The Setup of the test set " + PlaybookName(set);
		BuildPlan(*playbook.setup, set, set.setup, true);
		playbook.teardown = std::make_unique<FlowGraph>(registry);
		playbook.teardown->name = TeardownPlaybookName(set);
		playbook.teardown->description = "The Teardown of the test set " + PlaybookName(set);
		BuildPlan(*playbook.teardown, set, set.teardown, false);

		playbook.main = std::make_unique<FlowGraph>(registry);
		FlowGraph& graph = *playbook.main;
		graph.name = PlaybookName(set);
		graph.description = "Made from the test set " + PlaybookName(set) + ". Edit it here or in Tests > Integration: it is one test set.";
		graph.tags = { "test-set" };
		std::vector<Tail> tails = { { kStartNodeId, kPin1 } };
		FlowNode* model = Chain(graph, tails, "NodeValue", kModelNodeName);
		Put(model, "output", kModelValueName);
		Put(model, "text", TestSetToJson(set).dump());
		FlowNode* appStart = Chain(graph, tails, "NodeAppStart", "Start APACE", true);
		Put(appStart, "program", "apace");
		FlowNode* setup = Chain(graph, tails, "NodeSubflow", "Setup");
		Put(setup, "flow", SetupPlaybookName(set));
		for (std::size_t testIndex = 0; testIndex < set.tests.size(); ++testIndex)
		{
			const TestCaseSpec& test = set.tests[testIndex];
			const std::size_t testNumber = testIndex + 1;
			const std::string prefix = "T" + std::to_string(testNumber);
			const std::vector<std::string> rows = RowLines(set, test);
			FlowNode* loop = Chain(graph, tails, "NodeForEach", prefix + " rows");
			Put(loop, "items", JoinedLines(rows));
			Put(loop, "split", "json");
			Put(loop, "itemTo", "item");
			Put(loop, "most", std::to_string(rows.size()));
			Put(loop, "onError", "skip");
			tails = { { loop->id, kPin1 } };
			for (std::size_t inputIndex = 0; inputIndex < test.inputs.size(); ++inputIndex)
			{
				const TestInput& input = test.inputs[inputIndex];
				FlowNode* write = Chain(graph, tails, "NodeHookLine", prefix + " input " + std::to_string(inputIndex + 1));
				Put(write, "line", "param.set " + input.module + " " + input.name + " " + ToNodeText(input.value));
				Put(write, "output", "t" + std::to_string(testNumber) + "in" + std::to_string(inputIndex + 1));
			}
			const std::string processOutput = "t" + std::to_string(testNumber) + "run";
			const bool playbookTarget = (test.targetKind == TestTargetKind::Playbook);
			FlowNode* run = Chain(graph, tails, playbookTarget ? "NodeSubflow" : "NodeProcess", prefix + " run");
			if (playbookTarget)
				Put(run, "flow", test.target);
			else
			{
				Put(run, "process", test.target);
				Put(run, "seconds", std::to_string(SecondsOf(test)));
				Put(run, "output", processOutput);
			}
			for (std::size_t index = 0; index < test.expectations.size(); ++index)
				AddExpectationNodes(graph, tails, test, testNumber, index, processOutput, !playbookTarget);
			LinkTails(graph, tails, loop->id);   // back to the loop for the next row
			tails = { { loop->id, kPin2 } };
		}
		FlowNode* teardown = Chain(graph, tails, "NodeSubflow", "Teardown");
		Put(teardown, "flow", TeardownPlaybookName(set));
		FlowNode* appStop = Chain(graph, tails, "NodeAppStop", "Stop APACE");
		Put(appStop, "program", "apace");
		LinkTails(graph, tails, kEndNodeId);
		const auto height = [](const FlowNode&) { return 110.0f; };
		graph.Arrange(220.0f, height);
		playbook.setup->Arrange(220.0f, height);
		playbook.teardown->Arrange(220.0f, height);
		playbook.notes.push_back("Setup and Teardown run once around all the tests here; the test runner runs them around every test and row.");
		return playbook;
	}

	TestSetSpec ReadPlaybook(const FlowGraph& main, const FlowGraph* setup, const FlowGraph* teardown, std::vector<std::string>* notes)
	{
		const auto note = [notes](const std::string& text)
		{
			if (notes != nullptr)
				notes->push_back(text);
		};
		const FlowNode* model = FindNamed(main, kModelNodeName);
		if (model == nullptr)
		{
			note("This playbook was not made from a test set: it has no \"" + std::string(kModelNodeName) + "\" step");
			return TestSetSpec();
		}
		TestSetSpec set = TestSetFromJson(Json::parse(model->Text("text"), nullptr, false), notes);
		if (setup != nullptr)
			set.setup = ReadPlan(*setup, set.setup);
		if (teardown != nullptr)
			set.teardown = ReadPlan(*teardown, set.teardown);

		std::vector<TestCaseSpec> tests;
		bool tableTaken = false;
		for (std::size_t testIndex = 0; testIndex < set.tests.size(); ++testIndex)
		{
			TestCaseSpec test = set.tests[testIndex];
			const std::string prefix = "T" + std::to_string(testIndex + 1);
			const FlowNode* loop = FindNamed(main, prefix + " rows");
			const FlowNode* run = FindNamed(main, prefix + " run");
			if (loop == nullptr || run == nullptr)
			{
				note(test.name + ": its steps are gone from the playbook, so the test is removed from the set");
				continue;
			}
			// The rows: the first data-driven test's loop speaks for the set's table.
			if (!tableTaken && test.perRow && !set.table.rows.empty())
			{
				tableTaken = true;
				const std::vector<std::string> lines = TrimmedLines(*loop, "items");
				if (lines != RowLines(set, test))
				{
					DataTable table = set.table;
					table.rows.clear();
					table.rowLabels.clear();
					for (const std::string& line : lines)
					{
						const Json item = Json::parse(line, nullptr, false);
						if (!item.is_object())
						{
							note(test.name + ": a row is not a JSON object and was left out: " + line);
							continue;
						}
						const std::size_t row = table.AddRow();
						for (const auto& [column, cell] : item.items())
							table.SetCell(row, column, cell.is_string() ? cell.get<std::string>() : cell.dump());
					}
					set.table = table;
				}
			}
			// The process, or the playbook, and the budget.
			if (test.targetKind == TestTargetKind::Process)
			{
				const std::string process = run->Text("process");
				if (process != test.target)
					test.target = process;
				const int seconds = run->Number("seconds", SecondsOf(test));
				if (seconds != SecondsOf(test))
					test.budgetMilliseconds = seconds * 1000;
			}
			else if (run->Text("flow") != test.target)
				test.target = run->Text("flow");
			// The inputs: a deleted node removes its input, an edited line changes it.
			std::vector<TestInput> inputs;
			for (std::size_t inputIndex = 0; inputIndex < test.inputs.size(); ++inputIndex)
			{
				const FlowNode* write = FindNamed(main, prefix + " input " + std::to_string(inputIndex + 1));
				if (write == nullptr)
				{
					note(test.name + ": input " + test.inputs[inputIndex].module + "/" + test.inputs[inputIndex].name + " was removed in the playbook");
					continue;
				}
				TestInput input = test.inputs[inputIndex];
				const std::string line = write->Text("line");
				const std::string head = "param.set " + input.module + " " + input.name + " ";
				if (line.rfind(head, 0) == 0)
					input.value = Follow(input.value, line.substr(head.size()));
				else
					note(test.name + ": the line of input " + std::to_string(inputIndex + 1) + " is no longer a param.set of " + input.module + "/" + input.name + "; the input was kept as in the test set");
				inputs.push_back(input);
			}
			test.inputs = inputs;
			// The expectations: the checks with a node follow their nodes.
			std::vector<TestExpectation> expectations;
			for (std::size_t index = 0; index < test.expectations.size(); ++index)
			{
				TestExpectation expectation = test.expectations[index];
				const std::string checkName = prefix + " check " + std::to_string(index + 1);
				const FlowNode* check = FindNamed(main, checkName);
				const FlowNode* minimum = FindNamed(main, checkName + " min");
				const FlowNode* maximum = FindNamed(main, checkName + " max");
				const bool hasNode = (expectation.kind != ExpectationKind::Timing)
					&& !(expectation.kind == ExpectationKind::EndState && test.targetKind == TestTargetKind::Playbook);
				if (hasNode)
				{
					const bool present = (expectation.kind == ExpectationKind::DataValue && expectation.op == "range")
						? (minimum != nullptr || maximum != nullptr) : (check != nullptr);
					if (!present)
					{
						note(test.name + ": \"" + DescribeExpectation(expectation) + "\" was removed in the playbook");
						continue;
					}
					switch (expectation.kind)
					{
					case ExpectationKind::EndState:
						if (check->Text("expected") != ProcessEndText(expectation.expected))
							expectation.expected = EndStateOf(check->Text("expected"));
						break;
					case ExpectationKind::AxisPosition:
						expectation.expected = Follow(expectation.expected, check->Text("expected"));
						expectation.tolerance = FollowTolerance(expectation.tolerance, check->Text("tolerance"));
						break;
					case ExpectationKind::DataValue:
						if (expectation.op == "range")
						{
							expectation.minimum = (minimum != nullptr) ? Follow(expectation.minimum, minimum->Text("expected")) : std::string();
							expectation.maximum = (maximum != nullptr) ? Follow(expectation.maximum, maximum->Text("expected")) : std::string();
						}
						else
						{
							if (check->Text("op") != (expectation.op.empty() ? std::string("==") : expectation.op))
								expectation.op = check->Text("op");
							expectation.expected = Follow(expectation.expected, check->Text("expected"));
							expectation.tolerance = FollowTolerance(expectation.tolerance, check->Text("tolerance"));
						}
						break;
					case ExpectationKind::NodePath:
						expectation.reached = (check->Text("op") == "contains");
						expectation.subject = Follow(expectation.subject, check->Text("expected"));
						break;
					case ExpectationKind::LogClean:
					case ExpectationKind::Timing:
						break;
					}
				}
				expectations.push_back(expectation);
			}
			test.expectations = expectations;
			tests.push_back(test);
		}
		set.tests = tests;
		return set;
	}

	std::vector<std::string> PlaybookTargetProblems(const TestSetSpec& set, const VerifiedPlaybooks& verified, const std::function<std::string(const std::string&)>& versionOf)
	{
		std::vector<std::string> problems;
		for (const TestCaseSpec& test : set.tests)
		{
			if (test.targetKind != TestTargetKind::Playbook)
				continue;
			const std::string version = versionOf ? versionOf(test.target) : std::string();
			if (version.empty())
			{
				problems.push_back(test.name + ": the playbook " + test.target + " does not exist");
				continue;
			}
			const VerifiedStatus status = verified.Status(test.target, version);
			if (!status.verified)
				problems.push_back(test.name + ": the playbook " + test.target + " is not Verified (" + status.reason + ")");
		}
		return problems;
	}
}
