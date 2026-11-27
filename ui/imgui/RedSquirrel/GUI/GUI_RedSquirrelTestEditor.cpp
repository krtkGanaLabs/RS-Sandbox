#include "GUI_RedSquirrelTestEditor.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelGreyed.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelBenchNodes.h"   // kTestBenchNotInBuild
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelIntegrationPlaybook.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		// Instead of ImGui::SameLine() before the next control of a row: it stays on the line when a control `nextWidth`
		// wide still fits in the window, and starts a new line when it does not. A narrow panel or a large scale then
		// wraps the row instead of cutting its last buttons off.
		void SameLineIfRoom(float nextWidth)
		{
			const float nextLeft = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x;
			if (nextLeft + nextWidth <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x + 0.5f)
				ImGui::SameLine();
		}

		// What the run card under the canvas needed last frame, its spacing included (0 before it was drawn).
		float runBarNeeds = 0.0f;

		// As wide as ImGui draws a button with this label.
		float ButtonWidth(const char* label)
		{
			return (ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
		}

		using Json = nlohmann::json;

		// ---- Stub data, in one place: swap for the suite files' flows and the hook's verb catalogue when they exist. ----

		// A wrapped muted paragraph that starts with an icon (long help texts).
		void NoteWrapped(const RedSquirrelTheme& theme, const char* icon, const char* text)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", icon);
			ImGui::SameLine();
			TextDisabledWrapped("%s", text);
		}

		// One icon per kind of step.
		const char* KindIcon(const std::string& kind)
		{
			return (kind == "Setup" ? icons::Tool : kind == "Call" ? icons::Run : kind == "WaitEvent" ? icons::Running
				: kind == "And" ? icons::Checks : kind == "Assert" ? icons::Guard : kind == "Teardown" ? icons::Sync : icons::Note);
		}

		IntegrationNode Node(const std::string& kind, const std::string& text, const std::string& axis = std::string(),
			std::vector<std::pair<std::string, std::string>> properties = {})
		{
			IntegrationNode node;
			node.kind = kind;
			node.text = text;
			node.axis = axis;
			node.properties = std::move(properties);
			return node;
		}

		IntegrationNode Assert(const std::string& text)
		{
			IntegrationNode node = Node("Assert", text);
			node.underAnd = true;
			return node;
		}

		std::vector<IntegrationVerb> SampleVerbs()
		{
			return {
				{ "MoveAbs", "motion", "Axis::MoveAbs", "Axis.cpp" },
				{ "MoveRel", "motion", "Axis::MoveRel", "Axis.cpp" },
				{ "Home", "motion", "Axis::Home", "Homing.cpp" },
				{ "Stop", "stop", "Axis::Stop", "Axis.cpp" },
				{ "GetState", "read", "Axis::GetState", "Axis.cpp" },
				{ "ReadPosition", "read", "Axis::ActualPosition", "Axis.cpp" },
				{ "SetValve", "process", "ValveStep::Execute", "ValveStep.cpp" },
				{ "ClearErrors", "stop", "Axis::ClearErrors", "Axis.cpp" },
				{ "SetSimulation", "config", "Machine::SetSimulation", "Machine.cpp" },
				{ "Retrigger", "motion", "Axis::Retrigger", "MoveQueue.cpp" },
			};
		}

		std::vector<IntegrationSuite> SampleSuites()
		{
			std::vector<IntegrationSuite> suites;
			IntegrationSuite axes;
			axes.name = "Axes · basic";
			axes.source = "sample";
			axes.columns = { "target", "maxMs" };
			axes.rows = { { "0", "450" }, { "12.5", "450" }, { "150", "650" }, { "-40", "450" }, { "299.998", "800" } };
			{
				IntegrationTest test;
				test.name = "Home all axes";
				test.tags = { "motion" };
				test.nodes = { Node("Setup", "Sim · X, Y, Z, Rz enabled", "", { { "Mode", "Sim" }, { "Requires homed", "no" } }),
					Node("Call", "Home X, Y, Z, Rz", "X", { { "Verb", "Home" }, { "Axes", "X, Y, Z, Rz" } }),
					Node("WaitEvent", "All axes · Done · timeout 10 s", "", { { "Event", "Done" }, { "Timeout", "10 s" } }),
					Node("And", "4 asserts"), Assert("X.homed == true"), Assert("Y.homed == true"), Assert("Z.homed == true"), Assert("Rz.homed == true"),
					Node("Teardown", "Clear errors") };
				test.nodes[1].steps = { { "Call", "Home X" }, { "Call", "Home Y" }, { "Call", "Home Z" }, { "Call", "Home Rz" } };
				test.verbs = { "Home", "GetState" };
				test.handlers = { "Axis::Home", "Axis::GetState" };
				test.files = { "Homing.cpp", "Axis.cpp" };
				axes.tests.push_back(test);
			}
			{
				IntegrationTest test;
				test.name = "MoveAbs X within tolerance";
				test.tags = { "motion" };
				test.nodes = { Node("Setup", "Home X · Sim", "", { { "Mode", "Sim" }, { "Requires homed", "yes" } }),
					Node("Call", "MoveAbs X to row.target", "X", { { "Verb", "MoveAbs" }, { "Axis", "X" }, { "Target", "row.target mm" }, { "Velocity", "200 mm/s" } }),
					Node("WaitEvent", "X · Done · timeout 3 s", "X", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("And", "3 asserts"), Assert("X.position == target ±0.002"), Assert("X.state == Idle"), Assert("Move time ≤ row.maxMs"),
					Node("Teardown", "Disable X · clear errors") };
				test.nodes[1].steps = { { "Call", "MoveAbs" }, { "Wait", "Done" }, { "Log", "Timing mark" } };
				test.verbs = { "MoveAbs", "GetState", "ReadPosition" };
				test.handlers = { "Axis::MoveAbs", "Axis::GetState", "Axis::ActualPosition" };
				test.files = { "Axis.cpp" };
				axes.tests.push_back(test);
			}
			{
				IntegrationTest test;
				test.name = "MoveAbs Rz shortest path";
				test.tags = { "rotative", "motion" };
				test.nodes = { Node("Setup", "Home Rz · Sim", "", { { "Mode", "Sim" } }),
					Node("Call", "MoveAbs Rz to 350°", "Rz", { { "Verb", "MoveAbs" }, { "Axis", "Rz" }, { "Target", "350 °" } }),
					Node("WaitEvent", "Rz · Done", "Rz", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("Call", "MoveAbs Rz to 10°", "Rz", { { "Verb", "MoveAbs" }, { "Axis", "Rz" }, { "Target", "10 °" } }),
					Node("WaitEvent", "Rz · Done · timeout 3 s", "Rz", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("And", "3 asserts"), Assert("Rz.position == 10 ±0.01"), Assert("No alarm"), Assert("Travel == +20°"),
					Node("Teardown", "Clear errors") };
				test.verbs = { "MoveAbs", "ReadPosition" };
				test.handlers = { "Axis::MoveAbs", "Axis::ActualPosition" };
				test.files = { "Axis.cpp", "RotaryAxis.cpp" };
				axes.tests.push_back(test);
			}
			{
				IntegrationTest test;
				test.name = "Retrigger during active move";
				test.tags = { "overlap", "motion" };
				test.nodes = { Node("Setup", "Home X · Sim", "", { { "Mode", "Sim" } }),
					Node("Call", "MoveAbs X to 100", "X", { { "Verb", "MoveAbs" }, { "Axis", "X" }, { "Target", "100 mm" } }),
					Node("WaitEvent", "X · Busy", "X", { { "Event", "Busy" }, { "Timeout", "1 s" } }),
					Node("Call", "Retrigger X to 40", "X", { { "Verb", "Retrigger" }, { "Axis", "X" }, { "Target", "40 mm" } }),
					Node("WaitEvent", "X · Done · timeout 3 s", "X", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("And", "2 asserts"), Assert("X.position == 40 ±0.002"), Assert("No error"),
					Node("Teardown", "Clear errors") };
				test.verbs = { "MoveAbs", "Retrigger" };
				test.handlers = { "Axis::MoveAbs", "Axis::Retrigger" };
				test.files = { "Axis.cpp", "MoveQueue.cpp" };
				axes.tests.push_back(test);
			}
			{
				IntegrationTest test;
				test.name = "Abort and recover";
				test.tags = { "safety" };
				test.nodes = { Node("Setup", "Home Y · Sim", "", { { "Mode", "Sim" } }),
					Node("Call", "MoveAbs Y to 200", "Y", { { "Verb", "MoveAbs" }, { "Axis", "Y" }, { "Target", "200 mm" } }),
					Node("Call", "Stop Y", "Y", { { "Verb", "Stop" }, { "Axis", "Y" } }),
					Node("Call", "ClearErrors Y", "Y", { { "Verb", "ClearErrors" }, { "Axis", "Y" } }),
					Node("Call", "Home Y", "Y", { { "Verb", "Home" }, { "Axis", "Y" } }),
					Node("And", "2 asserts"), Assert("Y.homed == true"), Assert("No alarm"),
					Node("Teardown", "Safe position") };
				test.verbs = { "MoveAbs", "Stop", "ClearErrors", "Home" };
				test.handlers = { "Axis::MoveAbs", "Axis::Stop", "Axis::ClearErrors", "Axis::Home" };
				test.files = { "Axis.cpp", "Homing.cpp" };
				axes.tests.push_back(test);
			}
			{
				// Fails on purpose, so the Results view shows a failure: the expected position is wrong, the simulated machine is right.
				IntegrationTest test;
				test.name = "Fails on purpose (wrong expected position)";
				test.tags = { "expected-fail" };
				test.nodes = { Node("Setup", "Home X · Sim", "", { { "Mode", "Sim" } }),
					Node("Call", "MoveAbs X to 12.5", "X", { { "Verb", "MoveAbs" }, { "Axis", "X" }, { "Target", "12.5 mm" } }),
					Node("WaitEvent", "X · Done · timeout 3 s", "X", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("And", "1 assert"), Assert("X.position == 99 ±0.002"),
					Node("Teardown", "Disable X") };
				test.verbs = { "MoveAbs", "ReadPosition" };
				test.handlers = { "AxisBase::MoveAbs", "AxisBase::ActualPosition" };
				test.files = { "AxisBase.cpp" };
				test.failsInSample = true;   // marked: this one is meant to fail
				axes.tests.push_back(test);
			}
			suites.push_back(axes);

			IntegrationSuite process;
			process.name = "Process nodes";
			process.source = "sample";
			{
				IntegrationTest test;
				test.name = "Valve open and close";
				test.tags = { "valve" };
				test.nodes = { Node("Setup", "Valve V2 · Sim", "", { { "Mode", "Sim" } }),
					Node("Call", "SetValve V2 Open", "V2", { { "Verb", "SetValve" }, { "Valve", "V2" }, { "Command", "Open" } }),
					Node("WaitEvent", "V2 · Opened · timeout 1 s", "V2", { { "Event", "Opened" }, { "Timeout", "1 s" } }),
					Node("Call", "SetValve V2 Close", "V2", { { "Verb", "SetValve" }, { "Valve", "V2" }, { "Command", "Close" } }),
					Node("And", "1 assert"), Assert("V2.state == Closed"),
					Node("Teardown", "Close V2") };
				test.verbs = { "SetValve" };
				test.handlers = { "ValveStep::Execute" };
				test.files = { "ValveStep.cpp" };
				process.tests.push_back(test);
			}
			suites.push_back(process);

			// A set that checks with expectations (the integration engine) on RedSquirrel's own simulator: the last row is beyond the
			// axis limit, so its process ends in an error and its checks fail, with the actual values shown next to the expected ones.
			IntegrationSuite expectations;
			expectations.name = "Axes · expectations";
			expectations.source = "sample";
			expectations.columns = { "target", "expected", "tolerance", "maxMs" };
			DataColumn targetColumn;
			targetColumn.name = "target";
			targetColumn.role = ColumnRole::Input;
			targetColumn.unit = "mm";
			targetColumn.binds = "Motion/Target";
			DataColumn expectedColumn;
			expectedColumn.name = "expected";
			expectedColumn.role = ColumnRole::Expected;
			expectedColumn.unit = "mm";
			expectedColumn.binds = "X at end";
			DataColumn toleranceColumn;
			toleranceColumn.name = "tolerance";
			toleranceColumn.role = ColumnRole::Tolerance;
			toleranceColumn.binds = "X at end";
			DataColumn budgetColumn;
			budgetColumn.name = "maxMs";
			budgetColumn.role = ColumnRole::Note;
			budgetColumn.unit = "ms";
			expectations.columnDefs = { targetColumn, expectedColumn, toleranceColumn, budgetColumn };
			expectations.rows = { { "0", "0", "0.002", "450" }, { "12.5", "12.5", "0.002", "450" }, { "150", "150", "0.002", "650" },
				{ "-40", "-40", "0.002", "450" }, { "450", "450", "0.002", "450" } };
			expectations.rowLabels = { "", "", "", "", "above max" };
			{
				IntegrationTest test;
				test.name = "MoveX reaches its target";
				test.tags = { "motion", "expectations" };
				test.nodes = { Node("Setup", "Home X · Sim", "", { { "Mode", "Sim" }, { "Requires homed", "yes" } }),
					Node("Call", "Run MoveX to row.target", "X", { { "Verb", "MoveAbs" }, { "Axis", "X" }, { "Target", "row.target mm" } }),
					Node("WaitEvent", "X · Done · timeout 3 s", "X", { { "Event", "Done" }, { "Timeout", "3 s" } }),
					Node("Teardown", "Clear errors") };
				test.verbs = { "MoveAbs" };
				test.handlers = { "Axis::MoveAbs" };
				test.files = { "Axis.cpp" };
				test.ownsExpectations = true;
				test.spec.target = "MoveX";
				test.spec.precondition.homedAxes = { "X" };
				TestExpectation endState;
				endState.kind = ExpectationKind::EndState;
				endState.label = "Ends Done";
				TestExpectation position;
				position.kind = ExpectationKind::AxisPosition;
				position.label = "X at end";
				position.subject = "X";
				TestExpectation result;
				result.kind = ExpectationKind::DataValue;
				result.label = "Move result";
				result.subject = "Move.result";
				result.op = "==";
				result.expected = "ok";
				TestExpectation logClean;
				logClean.kind = ExpectationKind::LogClean;
				logClean.label = "No errors in the log";
				TestExpectation timing;
				timing.kind = ExpectationKind::Timing;
				timing.label = "Within the time";
				timing.maximum = "row.maxMs";
				test.spec.expectations = { endState, position, result, logClean, timing };
				expectations.tests.push_back(test);
			}
			suites.push_back(expectations);
			return suites;
		}

		// ---- End of the stub data. ----

		std::uint32_t Hash(const std::string& text)
		{
			std::uint32_t value = 2166136261u;
			for (const unsigned char letter : text)
				value = (value ^ letter) * 16777619u;
			return value;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Stem(const std::string& path)
		{
			return Lower(std::filesystem::path(path).stem().string());
		}

		bool InputString(const char* id, std::string& text, const char* hint, float width = -1.0f)
		{
			char buffer[512];
			const std::size_t length = (std::min)(text.size(), sizeof(buffer) - 1);
			std::copy_n(text.data(), length, buffer);
			buffer[length] = '\0';
			ImGui::SetNextItemWidth(width);
			if (!ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer)))
				return false;
			text = buffer;
			return true;
		}

		Token KindTone(const std::string& kind)
		{
			if (kind == "Setup")
				return Token::Info;
			if (kind == "Call")
				return Token::Accent;
			if (kind == "WaitEvent")
				return Token::Warning;
			if (kind == "Assert")
				return Token::Success;
			if (kind == "And")
				return Token::TextSecondary;
			return Token::TextMuted;
		}

		Token StatusTone(const std::string& status)
		{
			if (status == "pass")
				return Token::Success;
			if (status == "fail")
				return Token::Error;
			if (status == "running")
				return Token::Info;
			if (status == "approval")
				return Token::Warning;
			return Token::TextMuted;
		}

		// "End state", "Axis position ± tolerance", ...: what the Add menu and the list call a kind of expectation.
		const char* ExpectationKindTitle(ExpectationKind kind)
		{
			switch (kind)
			{
			case ExpectationKind::EndState: return "End state";
			case ExpectationKind::AxisPosition: return "Axis position \xC2\xB1 tolerance";
			case ExpectationKind::DataValue: return "Data value";
			case ExpectationKind::LogClean: return "Log clean";
			case ExpectationKind::NodePath: return "Node path";
			case ExpectationKind::Timing: break;
			}
			return "Timing";
		}

		// A new expectation of a kind, with values that make sense to start from.
		TestExpectation NewExpectation(ExpectationKind kind)
		{
			TestExpectation expectation;
			expectation.kind = kind;
			expectation.label = (kind == ExpectationKind::AxisPosition) ? "Axis position" : ExpectationKindTitle(kind);
			if (kind == ExpectationKind::AxisPosition)
			{
				expectation.subject = "X";
				expectation.expected = "0";
				expectation.tolerance = "0.002";
			}
			else if (kind == ExpectationKind::DataValue)
				expectation.subject = "Object.field";
			else if (kind == ExpectationKind::NodePath)
				expectation.subject = "Process/Step";
			return expectation;
		}

		std::string JoinList(const std::vector<std::string>& values)
		{
			std::string text;
			for (const std::string& value : values)
				text += (text.empty() ? "" : ", ") + value;
			return text;
		}

		std::vector<std::string> SplitList(const std::string& text)
		{
			std::vector<std::string> values;
			std::string item;
			const auto flush = [&values, &item]()
			{
				const std::size_t from = item.find_first_not_of(" \t");
				const std::size_t to = item.find_last_not_of(" \t");
				if (from != std::string::npos)
					values.push_back(item.substr(from, to - from + 1));
				item.clear();
			};
			for (const char letter : text)
			{
				if (letter == ',')
					flush();
				else
					item += letter;
			}
			flush();
			return values;
		}

		// A comma separated list in one field: while it is being typed in the text stays as typed (a trailing comma is not lost).
		bool InputList(const char* id, std::vector<std::string>& values, const char* hint, float width = -1.0f)
		{
			struct Typing
			{
				std::string text;
				bool active = false;
			};
			static std::map<ImGuiID, Typing> typed;
			Typing& typing = typed[ImGui::GetID(id)];
			if (!typing.active)
				typing.text = JoinList(values);
			const bool edited = InputString(id, typing.text, hint, width);
			typing.active = ImGui::IsItemActive();
			if (edited)
				values = SplitList(typing.text);
			return edited;
		}

		// The badge of a set in Test Sets: green (its last run passed), red, dirty (a test left APACE dirty), not run.
		Token BadgeTone(const std::string& state)
		{
			if (state == "green")
				return Token::Success;
			if (state == "red")
				return Token::Error;
			if (state == "dirty")
				return Token::Warning;
			return Token::TextMuted;
		}

		std::vector<std::string> Strings(const Json& list)
		{
			std::vector<std::string> values;
			if (list.is_array())
				for (const Json& item : list)
					if (item.is_string())
						values.push_back(item.get<std::string>());
			return values;
		}

		// A suite as JSON (rs-schema/test-suite.schema.json, $defs/suite): TestBench's rs-testsuite files and the
		// suites kept in UserData/test-suites.json. Tests have either "nodes" (a flow) or "steps".
		bool SuiteFromJson(const Json& json, const std::string& fallbackName, IntegrationSuite& suite)
		{
			if (!json.is_object())
				return false;
			suite.name = json.value("name", fallbackName);
			suite.source = json.value("source", suite.source);
			for (const Json& item : json.value("tests", Json::array()))
			{
				if (!item.is_object())
					continue;
				IntegrationTest test;
				test.name = item.value("name", std::string("test"));
				test.tags = Strings(item.value("tags", Json::array()));
				test.verbs = Strings(item.value("verbs", Json::array()));
				test.handlers = Strings(item.value("handlers", Json::array()));
				test.files = Strings(item.value("files", Json::array()));
				test.failsInSample = item.value("failsInSample", false);
				if (item.contains("baselineMs") && item["baselineMs"].is_number_integer())
					test.baselineMilliseconds = item["baselineMs"].get<int>();
				if (item.contains("expectations") && item["expectations"].is_array())
				{
					// The engine's own shape: the test's expectations, precondition, target and inputs are kept as the engine reads them.
					test.ownsExpectations = true;
					test.spec = TestCaseFromJson(item);
				}
				if (item.contains("nodes") && item["nodes"].is_array())
				{
					for (const Json& node : item["nodes"])
						if (node.is_object())
						{
							IntegrationNode added = Node(node.value("kind", std::string("Call")), node.value("text", std::string()), node.value("axis", std::string()));
							added.underAnd = node.value("underAnd", false);
							const Json properties = node.value("properties", Json::object());
							for (auto property = properties.begin(); properties.is_object() && property != properties.end(); ++property)
								if (property.value().is_string())
									added.properties.emplace_back(property.key(), property.value().get<std::string>());
							for (const Json& step : node.value("steps", Json::array()))
								if (step.is_object())
									added.steps.push_back({ step.value("action", std::string()), step.value("value", std::string()) });
							test.nodes.push_back(added);
						}
				}
				else
				{
					test.nodes.push_back(Node("Setup", "Sim"));
					for (const Json& step : item.value("steps", Json::array()))
						if (step.is_object())
						{
							const std::string what = step.value("verb", step.value("path", step.value("text", std::string())));
							test.nodes.push_back(Node("Call", step.value("do", std::string("step")) + (what.empty() ? "" : " " + what)));
						}
					test.nodes.push_back(Node("Teardown", "Clear errors"));
				}
				suite.tests.push_back(test);
			}
			suite.setup = PlanStepsFromJson(json.value("setup", Json()), DefaultSetupPlan());
			suite.teardown = PlanStepsFromJson(json.value("teardown", Json()), DefaultTeardownPlan());
			suite.shuffle = json.value("shuffle", false);
			if (json.contains("dataTable") && json["dataTable"].is_object())
			{
				// A column is a plain name (the stored shape), or an object with a name (a test set file of the engine).
				for (const Json& column : json["dataTable"].value("columns", Json::array()))
				{
					if (column.is_string())
						suite.columns.push_back(column.get<std::string>());
					else if (column.is_object() && column.contains("name") && column["name"].is_string())
						suite.columns.push_back(column["name"].get<std::string>());
				}
				suite.columnDefs = ColumnDefsFromJson(json["dataTable"].value("columnDefs", json["dataTable"].value("columns", Json::array())));
				suite.rowLabels = Strings(json["dataTable"].value("rowLabels", Json::array()));
				for (const Json& row : json["dataTable"].value("rows", Json::array()))
				{
					std::vector<std::string> cells;
					for (const Json& cell : row)
						cells.push_back(cell.is_string() ? cell.get<std::string>() : cell.dump());
					suite.rows.push_back(cells);
				}
			}
			return true;
		}

		// The suite's columns with their roles: the stored role of a name, an input for a column that has none.
		std::vector<DataColumn> ColumnDefsOf(const IntegrationSuite& suite)
		{
			std::vector<DataColumn> defs;
			for (const std::string& name : suite.columns)
			{
				const auto stored = std::find_if(suite.columnDefs.begin(), suite.columnDefs.end(), [&name](const DataColumn& column) { return (column.name == name); });
				if (stored != suite.columnDefs.end())
					defs.push_back(*stored);
				else
				{
					DataColumn plain;
					plain.name = name;
					defs.push_back(plain);
				}
			}
			return defs;
		}

		// The suite's data table as the engine's DataTable (roles and row names included), and back after a generator changed it.
		DataTable TableOf(const IntegrationSuite& suite)
		{
			DataTable table;
			table.columns = ColumnDefsOf(suite);
			table.rows = suite.rows;
			for (std::vector<std::string>& row : table.rows)
				row.resize(table.columns.size());
			table.rowLabels = suite.rowLabels;
			table.rowLabels.resize(table.rows.size());
			return table;
		}

		void ApplyTable(IntegrationSuite& suite, const DataTable& table)
		{
			suite.columns.clear();
			for (const DataColumn& column : table.columns)
				suite.columns.push_back(column.name);
			suite.columnDefs = table.columns;
			suite.rows = table.rows;
			suite.rowLabels = table.rowLabels;
			suite.rowLabels.resize(suite.rows.size());
		}

		Json SuiteToJson(const IntegrationSuite& suite)
		{
			Json tests = Json::array();
			for (const IntegrationTest& test : suite.tests)
			{
				Json nodes = Json::array();
				for (const IntegrationNode& node : test.nodes)
				{
					Json properties = Json::object();
					for (const auto& [key, value] : node.properties)
						properties[key] = value;
					Json steps = Json::array();
					for (const IntegrationStep& step : node.steps)
						steps.push_back({ { "action", step.action }, { "value", step.value } });
					nodes.push_back({ { "kind", node.kind }, { "text", node.text }, { "axis", node.axis }, { "underAnd", node.underAnd },
						{ "properties", properties }, { "steps", steps } });
				}
				Json testJson = { { "name", test.name }, { "tags", test.tags }, { "nodes", nodes }, { "verbs", test.verbs }, { "handlers", test.handlers },
					{ "files", test.files }, { "failsInSample", test.failsInSample } };
				if (test.ownsExpectations)
				{
					// The engine's keys of the test (target, precondition, inputs, expectations, budget) beside the nodes.
					TestCaseSpec spec = test.spec;
					spec.name = test.name;
					spec.tags = test.tags;
					spec.baselineMilliseconds = test.baselineMilliseconds;
					const Json caseJson = TestCaseToJson(spec);
					for (auto key = caseJson.begin(); key != caseJson.end(); ++key)
						if (key.key() != "name" && key.key() != "tags")
							testJson[key.key()] = key.value();
				}
				else if (test.baselineMilliseconds > 0)
					testJson["baselineMs"] = test.baselineMilliseconds;
				tests.push_back(testJson);
			}
			Json table = { { "columns", suite.columns }, { "rows", suite.rows }, { "columnDefs", ColumnDefsToJson(ColumnDefsOf(suite)) } };
			if (std::any_of(suite.rowLabels.begin(), suite.rowLabels.end(), [](const std::string& label) { return !label.empty(); }))
			{
				Json labels = Json::array();
				for (std::size_t row = 0; row < suite.rows.size(); ++row)
					labels.push_back(row < suite.rowLabels.size() ? suite.rowLabels[row] : std::string());
				table["rowLabels"] = labels;
			}
			Json suiteJson = { { "name", suite.name }, { "source", suite.source }, { "tests", tests }, { "dataTable", table },
				{ "setup", PlanStepsToJson(suite.setup) }, { "teardown", PlanStepsToJson(suite.teardown) } };
			if (suite.shuffle)
				suiteJson["shuffle"] = true;
			return suiteJson;
		}

		bool ReadSuite(const std::filesystem::path& file, IntegrationSuite& suite)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			suite.source = file.filename().string();
			return (SuiteFromJson(Json::parse(text.str(), nullptr, false), file.stem().string(), suite) && !suite.tests.empty());
		}

		// A test as the engine reads it when it has no expectations of its own: its Assert steps, its Setup, its first process Call.
		TestCaseSpec DerivedSpec(const IntegrationSuite& suite, const IntegrationTest& test)
		{
			IntegrationSuite single;
			single.name = suite.name;
			single.columns = suite.columns;
			single.tests = { test };
			single.tests.front().ownsExpectations = false;
			const TestSetSpec set = EngineSetFromSuiteJson(SuiteToJson(single), {});
			return (set.tests.empty() ? TestCaseSpec() : set.tests.front());
		}

		// A set read back from its playbook goes into the suite: the plans, the data table and every test's engine part. A test the playbook
		// does not have any more is gone from the suite; a new one gets the default Setup and Teardown steps.
		void MergePlaybookSet(IntegrationSuite& suite, const TestSetSpec& set)
		{
			suite.setup = set.setup;
			suite.teardown = set.teardown;
			suite.shuffle = set.shuffle;
			ApplyTable(suite, set.table);
			std::vector<IntegrationTest> merged;
			for (const TestCaseSpec& spec : set.tests)
			{
				const auto existing = std::find_if(suite.tests.begin(), suite.tests.end(), [&spec](const IntegrationTest& test) { return (test.name == spec.name); });
				IntegrationTest test;
				if (existing != suite.tests.end())
					test = *existing;
				else
				{
					test.name = spec.name;
					test.tags = spec.tags;
					test.nodes = { Node("Setup", "Sim"), Node("Teardown", "Clear errors") };
				}
				test.ownsExpectations = true;
				test.spec = spec;
				if (spec.baselineMilliseconds > 0)
					test.baselineMilliseconds = spec.baselineMilliseconds;
				merged.push_back(test);
			}
			suite.tests = std::move(merged);
		}

		void SetProperty(FlowNode& node, const std::string& key, const std::string& value)
		{
			if (NodeProperty* property = node.Property(key))
				property->value = value;
		}


		std::string TrimText(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			return (first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(" \t") - first + 1));
		}

		std::string PropertyOf(const IntegrationNode& node, const std::string& key)
		{
			for (const auto& [name, value] : node.properties)
				if (name == key)
					return value;
			return {};
		}

		// "row.target mm", "target" or "350 °" as the simulated machine reads it: a data table cell of the first row, units dropped.
		std::string Resolve(const IntegrationSuite& suite, std::string text)
		{
			text = TrimText(text);
			if (text.rfind("row.", 0) == 0)
				text.erase(0, 4);
			// A column name may carry its unit ("target mm"): the name is what stands before the first blank.
			const std::string columnName = text.substr(0, text.find(' '));
			for (std::size_t column = 0; column < suite.columns.size(); ++column)
				if ((suite.columns[column] == text || suite.columns[column] == columnName) && !suite.rows.empty() && column < suite.rows.front().size())
				{
					text = suite.rows.front()[column];
					break;
				}
			char* end = nullptr;
			std::strtod(text.c_str(), &end);
			if (end != text.c_str() && *end != '\0')
				text = TrimText(text.substr(0, static_cast<std::size_t>(end - text.c_str())));   // the unit goes
			return text;
		}

		struct ParsedAssert
		{
			std::string value;
			std::string op = "==";
			std::string expected;
			std::string tolerance = "0";
		};

		// "X.position == target ±0.002", "Move time ≤ row.maxMs", "No alarm" as the settings of an Assert step.
		ParsedAssert ParseAssert(const IntegrationSuite& suite, std::string text)
		{
			ParsedAssert parsed;
			if (text.rfind("No ", 0) == 0)
			{
				parsed.value = TrimText(text.substr(3));
				std::transform(parsed.value.begin(), parsed.value.end(), parsed.value.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				parsed.expected = "none";
				return parsed;
			}
			if (const std::size_t plusMinus = text.find("\xC2\xB1"); plusMinus != std::string::npos)
			{
				parsed.tolerance = TrimText(text.substr(plusMinus + 2));
				text = text.substr(0, plusMinus);
			}
			const std::vector<std::pair<std::string, std::string>> operators = { { " == ", "==" }, { " != ", "!=" }, { " \xE2\x89\xA4 ", "<=" },
				{ " \xE2\x89\xA5 ", ">=" }, { " < ", "<" }, { " > ", ">" } };
			for (const auto& [written, op] : operators)
				if (const std::size_t at = text.find(written); at != std::string::npos)
				{
					parsed.value = TrimText(text.substr(0, at));
					parsed.op = op;
					parsed.expected = Resolve(suite, text.substr(at + written.size()));
					return parsed;
				}
			parsed.value = TrimText(text);   // not a comparison: it checks that the value is there
			parsed.op = "exists";
			return parsed;
		}

		// The simulated machine: what the stub steps hand on, from the suite's data table and what each call does.
		class StubMachine
		{
		public:
			StubMachine() { values = { { "alarm", "none" }, { "error", "none" } }; }

			void Call(const IntegrationSuite& suite, const IntegrationNode& node)
			{
				const std::string verb = PropertyOf(node, "Verb");
				const std::string axis = PropertyOf(node, "Axis");
				if (verb == "Home")
				{
					std::string axes = PropertyOf(node, "Axes");
					for (std::size_t from = 0; from < axes.size();)
					{
						const std::size_t comma = axes.find(',', from);
						const std::string one = TrimText(axes.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
						if (!one.empty())
						{
							values[one + ".homed"] = "true";
							values[one + ".state"] = "Idle";
						}
						from = comma == std::string::npos ? axes.size() : comma + 1;
					}
					if (!axis.empty())
					{
						values[axis + ".homed"] = "true";
						values[axis + ".state"] = "Idle";
					}
				}
				else if (verb == "MoveAbs" || verb == "Retrigger")
				{
					const std::string target = Resolve(suite, PropertyOf(node, "Target"));
					const auto before = values.find(axis + ".position");
					if (before != values.end() && axis == "Rz")
					{
						// A rotative axis takes the shortest way round.
						double travel = std::atof(target.c_str()) - std::atof(before->second.c_str());
						while (travel > 180.0)
							travel -= 360.0;
						while (travel <= -180.0)
							travel += 360.0;
						char text[32];
						std::snprintf(text, sizeof(text), "%+g", travel);
						values["Travel"] = text;
					}
					values[axis + ".position"] = target;
					values[axis + ".state"] = "Idle";
					const std::string limit = Resolve(suite, "maxMs");
					values["Move time"] = std::to_string(static_cast<int>(std::atof(limit.c_str()) * 0.6));   // inside the limit
				}
				else if (verb == "Stop")
					values[axis + ".state"] = "Idle";
				else if (verb == "ClearErrors")
				{
					values["alarm"] = "none";
					values["error"] = "none";
				}
				else if (verb == "SetValve")
					values[PropertyOf(node, "Valve") + ".state"] = PropertyOf(node, "Command") == "Open" ? "Open" : "Closed";
			}

			// What a step hands on after it: every value, one key=value per line.
			std::string Snapshot() const
			{
				std::string lines;
				for (const auto& [key, value] : values)
					lines += (lines.empty() ? "" : "\n") + key + "=" + value;
				return lines;
			}

		private:
			std::map<std::string, std::string> values;
		};

		// A test as a flow: Start, one step per node, End. Setup starts the application, a call sends a hook line, a wait
		// reads the state back, an And is a value step that only groups, an assert asserts, teardown stops the application. Every other output
		// (failed) leads to End.
		std::unique_ptr<FlowGraph> TestToFlow(const FlowRegistry& registry, const IntegrationSuite& suite, const IntegrationTest& test, const std::string& name,
			std::vector<NodeId>* stepIds = nullptr)
		{
			auto flow = std::make_unique<FlowGraph>(registry);
			flow->name = name;
			flow->section = "Tests";
			flow->description = std::string(suite.source == "sample" ? "(sample) " : "") + "The test " + test.name + " of " + suite.name + " as a playbook. Runs in the editor are simulated.";
			NodeId previous = kStartNodeId;
			StubMachine machine;
			for (const IntegrationNode& node : test.nodes)
			{
				const char* type = node.kind == "Setup" ? "NodeAppStart" : node.kind == "Call" ? "NodeHookLine" : node.kind == "WaitEvent" ? "NodeReadback"
					: node.kind == "Assert" ? "NodeAssert" : node.kind == "Teardown" ? "NodeAppStop" : "NodeValue";
				FlowNode* added = flow->Add(type, node.text);
				if (added == nullptr)
					added = flow->Add("NodeValue", node.text);   // a build without the bench nodes
				if (stepIds != nullptr)
					stepIds->push_back(added != nullptr ? added->id : 0);
				if (added == nullptr)
					continue;
				// The simulated machine answers each step from the data table, so an assert checks a real value.
				if (node.kind == "Call")
					machine.Call(suite, node);
				if (node.kind == "Setup" || node.kind == "Call" || node.kind == "WaitEvent")
					SetProperty(*added, "sim", machine.Snapshot());
				if (node.kind == "Call")
				{
					std::string line = node.text;
					if (!node.steps.empty())
					{
						line.clear();
						for (const IntegrationStep& step : node.steps)
							line += (line.empty() ? "" : "; ") + step.action + " " + step.value;
					}
					SetProperty(*added, "line", line);
				}
				else if (node.kind == "WaitEvent")
					SetProperty(*added, "line", "get \"Axis " + (node.axis.empty() ? std::string("X") : node.axis) + "/State\"");
				else if (node.kind == "Assert")
				{
					const ParsedAssert parsed = ParseAssert(suite, node.text);
					SetProperty(*added, "value", parsed.value);
					SetProperty(*added, "op", parsed.op);
					SetProperty(*added, "expected", parsed.expected);
					SetProperty(*added, "tolerance", parsed.tolerance);
					SetProperty(*added, "message", node.text);
				}
				flow->Connect(previous, kPin1, added->id, kPin1);
				for (const PinInfo& pin : added->OutputPins())
					if (pin.id != kPin1)
						flow->Connect(added->id, pin.id, kEndNodeId, kPin1);
				previous = added->id;
			}
			flow->Connect(previous, kPin1, kEndNodeId, kPin1);
			return flow;
		}

		// What the simulated machine does with a test: the flow runs on the flow runner with the machine steps answering from
		// their simulated values, and each node's outcome comes back (in the order of the test's nodes).
		struct SimulatedNode
		{
			bool reached = false;
			bool failed = false;
			std::string detail;
		};

		std::vector<SimulatedNode> SimulateTest(const IntegrationSuite& suite, const IntegrationTest& test)
		{
			static const FlowRegistry registry = []
			{
				FlowRegistry made;
				RegisterAgentNodes(made);
				return made;
			}();
			std::vector<NodeId> ids;
			const std::unique_ptr<FlowGraph> flow = TestToFlow(registry, suite, test, test.name, &ids);
			std::vector<SimulatedNode> outcome(test.nodes.size());
			AgentServices services;
			FlowContext context;
			context.dryRun = true;
			context.simulate = true;
			context.services = &services;
			std::mutex mutex;
			std::map<NodeId, std::pair<NodeState, std::string>> seen;
			{
				FlowRun run(*flow, std::move(context), [&](const RunEvent& event)
				{
					const std::scoped_lock lock(mutex);
					if (event.node != 0 && (event.state == NodeState::Done || event.state == NodeState::DoneAlt || event.state == NodeState::Error))
						seen[event.node] = { event.state, event.message };
				});
				run.Start();
				run.WaitUntilStopped();
			}
			for (std::size_t index = 0; index < outcome.size() && index < ids.size(); ++index)
			{
				const auto found = seen.find(ids[index]);
				if (found == seen.end())
					continue;
				outcome[index].reached = true;
				outcome[index].failed = found->second.first != NodeState::Done;
				outcome[index].detail = found->second.second;
			}
			return outcome;
		}

		// The nodes of a test back from its (edited) flow, in the order the flow runs them; a node that is still there keeps
		// what the old one had (keyword steps, axis, properties).
		std::vector<IntegrationNode> FlowToNodes(const FlowGraph& flow, const std::vector<IntegrationNode>& before)
		{
			std::vector<IntegrationNode> nodes;
			NodeId current = kStartNodeId;
			bool underAnd = false;
			for (int guard = 0; guard < 500; ++guard)
			{
				const FlowNode* from = flow.Find(current);
				if (from == nullptr || from->connections.empty())
					break;
				const auto first = std::find_if(from->connections.begin(), from->connections.end(), [](const NodeLink& link) { return link.outputPin == kPin1; });
				if (first == from->connections.end())
					break;
				current = first->target;
				const FlowNode* node = flow.Find(current);
				if (node == nullptr || node->Type() == "NodeEnd")
					break;
				const std::string& type = node->Type();
				const std::string kind = type == "NodeAppStart" ? "Setup" : type == "NodeAppStop" ? "Teardown" : type == "NodeAssert" ? "Assert"
					: type == "NodeReadback" ? "WaitEvent" : type == "NodeValue" && node->name.rfind("And", 0) == 0 ? "And" : "Call";
				IntegrationNode made = Node(kind, node->name);
				for (const IntegrationNode& old : before)
					if (old.kind == kind && old.text == node->name)
					{
						made = old;
						break;
					}
				if (kind == "And")
					underAnd = true;
				else if (kind != "Assert")
					underAnd = false;
				made.underAnd = kind == "Assert" && underAnd;
				nodes.push_back(made);
			}
			return nodes;
		}
	}

	void GUI_RedSquirrelTestEditor::SetRepository(const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		root = folder;
		loaded = false;
	}

	void GUI_RedSquirrelTestEditor::SetBranch(const std::string& name, std::function<std::vector<std::string>()> files)
	{
		branch = name;
		changedFiles = std::move(files);
	}

#ifdef REDSQUIRREL_WITH_APACE_LINK
	namespace
	{
		// A property of any node of the test: "Process" on its Call, "Event" and "Timeout" on its WaitEvent.
		std::string LinkProperty(const IntegrationTest& test, const char* name)
		{
			for (const IntegrationNode& node : test.nodes)
				for (const auto& [key, value] : node.properties)
					if (key == name)
						return value;
			return {};
		}

		// A test that runs one APACE process through the link and judges it by how it ends.
		IntegrationTest LinkTest(const std::string& process, bool expectError, const std::string& errorText)
		{
			IntegrationTest test;
			test.name = process + (expectError ? " reports its error" : " reaches Done");
			test.tags = { "link" };
			std::vector<std::pair<std::string, std::string>> wait = { { "Event", expectError ? "Error" : "Done" }, { "Timeout", "60 s" } };
			if (expectError)
				wait.push_back({ "ErrorText", errorText });
			test.nodes = { Node("Setup", "APACE ready, simulation on", "", { { "Mode", "Link" } }),
				Node("Call", "process.run " + process, "", { { "Verb", "process.run" }, { "Process", process } }),
				Node("WaitEvent", process + " until " + (expectError ? "Error" : "Done") + ", timeout 60 s", "", wait),
				Node("And", "1 assert"), Assert(expectError ? "error text contains " + errorText : process + ".state == Done"),
				Node("Teardown", "Reset all") };
			test.verbs = { "process.run" };
			return test;
		}

		IntegrationSuite LinkSuite(const std::string& name, const std::vector<std::string>& processes)
		{
			IntegrationSuite suite;
			suite.name = name;
			suite.source = "link sample";
			for (const std::string& process : processes)
				suite.tests.push_back(LinkTest(process, false, ""));
			return suite;
		}

		// The two suites the simulator's processes make: one all green, one whose second process ends in an error.
		std::vector<IntegrationSuite> SimulatorLinkSuites()
		{
			return { LinkSuite("Link: all pass", { "SuitePassA", "SuitePassB", "SuitePassC" }), LinkSuite("Link: second fails", { "SuitePassA", "SuiteFailB", "SuitePassC" }) };
		}
	}

	// A suite one of the Link header's buttons adds: kept for a reload, and opened in the editor.
	void GUI_RedSquirrelTestEditor::KeepLinkSuite(const IntegrationSuite& suite, bool replace)
	{
		const auto sameName = [&suite](const IntegrationSuite& each) { return (each.name == suite.name); };
		const auto shown = std::find_if(suites.begin(), suites.end(), sameName);
		if (shown == suites.end())
			suites.push_back(suite);
		else if (replace)
			*shown = suite;
		const auto kept = std::find_if(linkAdded.begin(), linkAdded.end(), sameName);
		if (kept == linkAdded.end())
			linkAdded.push_back(suite);
		else if (replace)
			*kept = suite;
	}

	// The sample suites, added once. With a process list kept from APACE they name its first processes, as samples
	// to change; with the simulator's list, or none, they are the simulator's own two.
	void GUI_RedSquirrelTestEditor::AddLinkSamples()
	{
		const std::shared_ptr<const ApaceProcessCatalog> catalog = GUI_RedSquirrelApaceLink::Instance().Service().Catalog();
		std::vector<IntegrationSuite> samples = SimulatorLinkSuites();
		if (catalog && !catalog->simulator && !catalog->names.empty())
		{
			const std::size_t count = (std::min)(catalog->names.size(), static_cast<std::size_t>(3));
			samples = { LinkSuite("Sample: first APACE process", { catalog->names.front() }),
				LinkSuite("Sample: first APACE processes", std::vector<std::string>(catalog->names.begin(), catalog->names.begin() + static_cast<std::ptrdiff_t>(count))) };
		}
		std::size_t added = 0;
		std::string first;
		for (const IntegrationSuite& sample : samples)
		{
			const bool there = std::any_of(suites.begin(), suites.end(), [&sample](const IntegrationSuite& suite) { return (suite.name == sample.name); });
			KeepLinkSuite(sample, false);
			if (!there)
			{
				++added;
				if (first.empty())
					first = sample.name;
			}
		}
		noticeWarns = false;
		if (added == 0)
		{
			notice = "The APACE sample suites are already there.";
			return;
		}
		for (std::size_t index = 0; index < suites.size(); ++index)
			if (suites[index].name == first)
			{
				suiteIndex = static_cast<int>(index);
				testIndex = 0;
			}
		notice = "Added " + std::to_string(added) + " APACE sample suites. They are samples: change the processes to your own.";
	}

	// The suite to run before a demo: one short process through the whole checked chain (APACE answers, simulation
	// on, nothing on hardware, run, reset all).
	void GUI_RedSquirrelTestEditor::UseSmokeSuite()
	{
		const std::shared_ptr<const ApaceProcessCatalog> catalog = GUI_RedSquirrelApaceLink::Instance().Service().Catalog();
		if (!catalog || catalog->names.empty())
		{
			notice = "APACE smoke: connect once to fill the process list.";
			noticeWarns = true;
			return;
		}
		const std::string process = catalog->Has("__Homing") ? "__Homing" : catalog->Has("_Homing") ? "_Homing" : catalog->names.front();
		KeepLinkSuite(LinkSuite("APACE smoke", { process }), true);
		for (std::size_t index = 0; index < suites.size(); ++index)
			if (suites[index].name == "APACE smoke")
			{
				suiteIndex = static_cast<int>(index);
				testIndex = 0;
			}
		page = 0;
		notice = "APACE smoke: connect, simulation check, " + process + ", reset all. Run the suite to try it.";
		noticeWarns = false;
	}

	bool GUI_RedSquirrelTestEditor::DrawLinkReport(const RedSquirrelTheme& theme)
	{
		if (linkReport.number == 0)
			return false;
		SectionTitle(theme, ("APACE link run #" + std::to_string(linkReport.number) + " \xC2\xB7 " + linkReport.suite).c_str());
		TextDisabledWrapped("%s", ("Target: " + linkReport.target + (linkReport.finished ? "" : " \xC2\xB7 still running")).c_str());
		if (ImGui::BeginTable("##linkReportTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Process", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("Verdict", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(70.0f));
			ImGui::TableSetupColumn("Failing node", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("APACE error", ImGuiTableColumnFlags_WidthStretch, 4.0f);
			ImGui::TableSetupColumn("Duration", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(80.0f));
			ImGui::TableHeadersRow();
			for (const LinkVerdict& each : linkReport.tests)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(each.process.c_str());
				ImGui::TableNextColumn();
				if (each.verdict.empty())
					ImGui::TextDisabled("running");
				else
					ImGui::TextColored(ToVec4(theme.Get(StatusTone(each.verdict))), "%s", each.verdict.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(each.node.empty() ? "-" : each.node.c_str());
				ImGui::TableNextColumn();
				ImGui::TextWrapped("%s", each.error.empty() ? "-" : each.error.c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%.1f s", each.milliseconds / 1000.0);
			}
			ImGui::EndTable();
		}
		ImGui::BeginDisabled(!linkReport.finished);
		const bool exportClicked = ChipButton(theme, "Export (Markdown)##linkReportExport");
		ImGui::EndDisabled();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		return exportClicked;
	}

	std::string GUI_RedSquirrelTestEditor::LinkReportMarkdown() const
	{
		const auto cell = [](std::string text)
		{
			for (char& letter : text)
				if (letter == '|' || letter == '\n' || letter == '\r')
					letter = ' ';
			return (text.empty() ? std::string("-") : text);
		};
		std::string text = "# APACE link run #" + std::to_string(linkReport.number) + "\n\n- Suite: " + linkReport.suite + "\n- Target: " + linkReport.target
			+ "\n\n| Process | Verdict | Failing node | APACE error | Duration |\n|---|---|---|---|---|\n";
		for (const LinkVerdict& each : linkReport.tests)
		{
			char seconds[32];
			std::snprintf(seconds, sizeof(seconds), "%.1f s", each.milliseconds / 1000.0);
			text += "| " + cell(each.process) + " | " + cell(each.verdict) + " | " + cell(each.node) + " | " + cell(each.error) + " | " + seconds + " |\n";
		}
		return text;
	}

	std::string GUI_RedSquirrelTestEditor::UseLinkSuite(const std::string& suiteName)
	{
		linkSuiteWanted = suiteName;
		if (!loaded)
			Load();   // applies it at its end
		return (ApplyLinkSuite() ? std::string() : "There is no suite called " + suiteName);
	}

	bool GUI_RedSquirrelTestEditor::ApplyLinkSuite()
	{
		const std::vector<IntegrationSuite> samples = SimulatorLinkSuites();
		for (const IntegrationSuite& sample : samples)
			if (std::none_of(suites.begin(), suites.end(), [&sample](const IntegrationSuite& suite) { return suite.name == sample.name; }))
				suites.push_back(sample);
		for (std::size_t index = 0; index < suites.size(); ++index)
			if (suites[index].name == linkSuiteWanted)
			{
				suiteIndex = static_cast<int>(index);
				testIndex = 0;
				nodeIndex = 1;
				page = 0;        // the Editor, whose inspector shows the Call step's Process
				mode = 2;
				notice.clear();
				return true;
			}
		return false;
	}

	bool GUI_RedSquirrelTestEditor::TickLink()
	{
		GUI_RedSquirrelApaceLink& link = GUI_RedSquirrelApaceLink::Instance();
		ApaceLinkService& service = link.Service();
		service.Show();   // keeps the state polled while the run goes
		if (linkRun.at >= current.tests.size())
			return true;
		const double now = ImGui::GetTime();
		const int suiteAt = current.tests[linkRun.at].first;
		const int testAt = current.tests[linkRun.at].second;
		const IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
		const std::string process = linkRun.process;
		const auto record = [this, suiteAt, testAt, now, &test](const std::string& text, const char* result, double since, bool timed)
		{
			RunStep step;
			step.suite = suiteAt;
			step.test = testAt;
			// The step of the test the line belongs to, so a failed line leads to its node on the canvas.
			const std::string kind = text.rfind("Setup", 0) == 0 ? "Setup" : text.rfind("Call", 0) == 0 ? "Call" : text.rfind("Wait", 0) == 0 ? "WaitEvent" : "";
			for (std::size_t nodeAt = 0; nodeAt < test.nodes.size() && step.node < 0; ++nodeAt)
				if (test.nodes[nodeAt].kind == kind)
					step.node = static_cast<int>(nodeAt);
			step.text = text;
			step.result = result;
			step.milliseconds = static_cast<int>((now - since) * 1000.0);
			step.timed = timed;
			current.steps.push_back(step);
			// The report's row of this test: a failed line ends it, and so does the wait that passed.
			const bool waited = text.rfind("Wait", 0) == 0;
			if (!linkReport.tests.empty() && linkReport.tests.back().verdict.empty() && (std::string(result) == "fail" || (waited && std::string(result) == "pass")))
			{
				LinkVerdict& verdict = linkReport.tests.back();
				verdict.verdict = result;
				verdict.milliseconds = static_cast<int>((now - linkTestStarted) * 1000.0);
				if (std::string(result) == "fail")
					verdict.error = text;
			}
		};
		const auto nextTest = [this]
		{
			++linkRun.at;
			linkRun.phase = 0;
		};
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service.Snapshot();
		const ApaceProcessRow* row = nullptr;
		for (const ApaceProcessRow& listed : snapshot->processes)
			if (listed.name == process)
				row = &listed;

		if (linkRun.phase == 0)
		{
			linkRun.process = LinkProperty(test, "Process");
			linkRun.phaseStarted = now;
			linkTestStarted = now;
			linkReport.tests.push_back({});
			linkReport.tests.back().process = linkRun.process;
			if (linkRun.process.empty())
			{
				record("No step of this test names an APACE process (property Process)", "fail", now, false);
				nextTest();
				return (linkRun.at >= current.tests.size());
			}
			linkRun.reportBefore = service.RunReport();
			link.Ask([wanted = linkRun.process](ApaceLinkService& linkService) { linkService.RequestRun(wanted); });
			linkRun.phase = 1;
		}
		else if (linkRun.phase == 1)
		{
			// The checked chain: APACE answers, the process exists, login, licence, simulation, nothing on hardware, start.
			const std::shared_ptr<const ApaceRunReport> report = service.RunReport();
			const bool answered = report != linkRun.reportBefore && (report->started || !report->failure.empty());
			if (!answered)
			{
				if (now - linkRun.phaseStarted < 90.0)
					return false;
				record("Setup: the APACE link did not answer", "fail", linkRun.phaseStarted, false);
				notice = "The suite stopped: the APACE link did not answer.";
				noticeWarns = true;
				return true;
			}
			if (!report->started)
			{
				std::size_t failedAt = 0;
				while (failedAt < report->steps.size() && report->steps[failedAt].state != ApaceRunStep::State::Failed)
					++failedAt;
				record("Setup: " + report->failure, "fail", linkRun.phaseStarted, false);
				if (failedAt != 1 && failedAt != 4)
				{
					// A precondition (APACE not running, no login, licence, simulation, hardware): no test can run, so none is tried.
					notice = "The suite stopped: " + report->failure;
					noticeWarns = true;
					return true;
				}
				nextTest();   // this test's own process is missing or was refused: the next one still runs
				return (linkRun.at >= current.tests.size());
			}
			record("Setup: APACE ready, simulation on, nothing on hardware", "pass", linkRun.phaseStarted, false);
			record("Call: process.run " + process + ", confirmed by the state", "pass", now, false);
			service.Watch(process);
			linkRun.phase = 2;
			linkRun.phaseStarted = now;
		}
		else if (linkRun.phase == 2)
		{
			const int timeoutSeconds = (std::max)(1, std::atoi(LinkProperty(test, "Timeout").c_str()) > 0 ? std::atoi(LinkProperty(test, "Timeout").c_str()) : 60);
			const bool over = row != nullptr && ApaceStateIsOver(row->state);
			const bool detailShown = snapshot->watched.name == process && snapshot->watched.state == (row != nullptr ? row->state : std::string());
			if (!over || !detailShown)
			{
				if (now - linkRun.phaseStarted < timeoutSeconds)
					return false;
				record("Wait: " + process + " was not over after " + std::to_string(timeoutSeconds) + " s", "fail", linkRun.phaseStarted, true);
				service.RequestCommand("process.pause " + process);
			}
			else
			{
				std::string failing;
				std::string failingNode;
				std::string failingError;
				for (const ApaceNodeRow& node : snapshot->watched.nodes)
					if (node.state == "State_Error")
					{
						failingNode = node.name + " (" + node.type + ")";
						failingError = node.error;
					}
				for (const ApaceNodeRow& node : snapshot->watched.nodes)
					if (node.state == "State_Error")
						failing = "node " + node.name + " (" + node.type + ") is in Error: " + (node.error.empty() ? std::string("no text") : node.error);
				const bool ended = row->state == "State_Error";
				const bool expectError = LinkProperty(test, "Event") == "Error";
				const std::string wantedText = LinkProperty(test, "ErrorText");
				if (!expectError)
					record(ended ? "Wait: " + process + ", " + failing : "Wait: " + process + " reached Done", ended ? "fail" : "pass", linkRun.phaseStarted, true);
				else if (!ended)
					record("Wait: " + process + " reached Done, an error was expected", "fail", linkRun.phaseStarted, true);
				else
					record("Wait: " + process + ", " + failing, (wantedText.empty() || failing.find(wantedText) != std::string::npos) ? "pass" : "fail", linkRun.phaseStarted, true);
				if (!failingNode.empty() && !linkReport.tests.empty())
				{
					linkReport.tests.back().node = failingNode;
					linkReport.tests.back().error = failingError.empty() ? std::string("no text") : failingError;
				}
			}
			service.RequestCommand("process.resetall");
			linkRun.phase = 3;
			linkRun.phaseStarted = now;
		}
		else
		{
			// Teardown: everything idle again before the next test, or three seconds at most.
			const bool idle = row != nullptr && row->state == "State_Idle" && now - linkRun.phaseStarted > 0.3;
			if (!idle && now - linkRun.phaseStarted < 3.0)
				return false;
			record(idle ? "Teardown: reset all, idle again" : "Teardown: reset all asked, " + process + " is not idle yet", "info", linkRun.phaseStarted, false);
			nextTest();
		}
		return (linkRun.at >= current.tests.size());
	}
#endif

	void GUI_RedSquirrelTestEditor::Load()
	{
		loaded = true;
		keptOnce = false;
		suites.clear();
		verbs = SampleVerbs();
		std::error_code error;
		const std::filesystem::path folder = root / ".redsquirrel" / "tests";
		std::vector<std::filesystem::path> files;
		for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
			if (it->path().extension() == ".json")
				files.push_back(it->path());
		std::sort(files.begin(), files.end());
		for (const std::filesystem::path& file : files)
		{
			IntegrationSuite suite;
			if (ReadSuite(file, suite))
				suites.push_back(suite);
		}
		sample = suites.empty();
		if (sample)
			suites = SampleSuites();
		// Edits made here survive a restart: the suites as last edited (UserData/test-suites.json) replace the ones of the
		// same source, the sample suites included.
		const Json saved = UserDataStore::Instance().At("test-suites", { "repositories", ToUtf8(root), "suites" });
		edited = false;
		if (saved.is_array())
			for (const Json& item : saved)
			{
				IntegrationSuite kept;
				kept.source = "sample";
				if (!SuiteFromJson(item, "suite", kept))
					continue;
				const auto same = std::find_if(suites.begin(), suites.end(), [&](const IntegrationSuite& suite) { return suite.source == kept.source && suite.name == kept.name; });
				if (same != suites.end())
					*same = std::move(kept);
				else if (kept.source == "sample" && sample)
					suites.push_back(std::move(kept));
				edited = true;
			}
		const Json savedVerified = UserDataStore::Instance().At("test-suites", { "verified" });
		if (savedVerified.is_object())
			verified = VerifiedPlaybooks::FromJson(savedVerified);
		// The badge of each set: how its last run ended and when (UserData/test-suites.json, lastRuns).
		const Json lastRuns = UserDataStore::Instance().At("test-suites", { "repositories", ToUtf8(root), "lastRuns" });
		if (lastRuns.is_object())
			for (IntegrationSuite& suite : suites)
				if (lastRuns.contains(suite.name) && lastRuns[suite.name].is_object())
				{
					suite.lastRunState = lastRuns[suite.name].value("state", std::string("not run"));
					suite.lastRunAt = lastRuns[suite.name].value("at", std::string());
				}
		keptAt = -10.0;
		shownFlowKey.clear();
		suiteIndex = 0;
		testIndex = 0;
		nodeIndex = 0;
		hasRun = false;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (!linkSuiteWanted.empty())
			ApplyLinkSuite();   // a reload keeps the link suite that was opened
		for (const IntegrationSuite& added : linkAdded)
			if (std::none_of(suites.begin(), suites.end(), [&added](const IntegrationSuite& suite) { return (suite.name == added.name); }))
				suites.push_back(added);
#endif
	}

	IntegrationTest* GUI_RedSquirrelTestEditor::Selected()
	{
		if (suites.empty())
			return nullptr;
		suiteIndex = std::clamp(suiteIndex, 0, static_cast<int>(suites.size()) - 1);
		IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteIndex)];
		if (suite.tests.empty())
			return nullptr;
		testIndex = std::clamp(testIndex, 0, static_cast<int>(suite.tests.size()) - 1);
		return &suite.tests[static_cast<std::size_t>(testIndex)];
	}

	std::vector<std::pair<int, int>> GUI_RedSquirrelTestEditor::Affected() const
	{
		std::vector<std::pair<int, int>> affected;
		if (!changedFiles)
			return affected;
		std::set<std::string> stems;
		for (const std::string& path : changedFiles())
			stems.insert(Stem(path));
		for (std::size_t suite = 0; suite < suites.size(); ++suite)
			for (std::size_t test = 0; test < suites[suite].tests.size(); ++test)
				for (const std::string& file : suites[suite].tests[test].files)
					if (stems.count(Stem(file)) != 0)
					{
						affected.push_back({ static_cast<int>(suite), static_cast<int>(test) });
						break;
					}
		return affected;
	}

	GUI_RedSquirrelTestEditor::RunRecord GUI_RedSquirrelTestEditor::Plan(const std::vector<std::pair<int, int>>& tests, const std::string& label, bool real) const
	{
		RunRecord run;
		run.label = label;
		run.real = real;
		run.tests = tests;
		const auto isMotion = [this](const IntegrationNode& node)
		{
			for (const IntegrationVerb& verb : verbs)
				if (verb.kind == "motion" && node.text.find(verb.name) != std::string::npos)
					return true;
			return false;
		};
		for (const auto& [suiteAt, testAt] : tests)
		{
			const IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
			run.steps.push_back({ suiteAt, testAt, -1, test.name, "info", 0, "", false });
			const std::vector<SimulatedNode> simulated = real ? std::vector<SimulatedNode>() : SimulateTest(suites[static_cast<std::size_t>(suiteAt)], test);
			bool failed = false;
			for (std::size_t index = 0; index < test.nodes.size(); ++index)
			{
				const IntegrationNode& node = test.nodes[index];
				const bool motion = node.kind == "Call" && isMotion(node);
				if (real && motion)
					run.steps.push_back({ suiteAt, testAt, -1, "motion on " + (node.axis.empty() ? std::string("the axis") : node.axis) + " in Real",
						"approval", 0, node.axis, false });
				// Made-up but steady durations: the same test gives the same timings run after run.
				const std::uint32_t spread = Hash(test.name + node.text) % 1000u;
				int milliseconds = 1;
				if (node.kind == "Setup")
					milliseconds = 40 + static_cast<int>(spread % 80u);
				else if (node.kind == "Call")
					milliseconds = motion ? 250 + static_cast<int>(spread % 450u) : 10 + static_cast<int>(spread % 30u);
				else if (node.kind == "WaitEvent")
					milliseconds = 100 + static_cast<int>(spread % 350u);
				else if (node.kind == "Teardown")
					milliseconds = 30 + static_cast<int>(spread % 60u);
				else if (node.kind == "And")
					milliseconds = 0;
				const bool reached = real || (index < simulated.size() && simulated[index].reached);
				const bool fails = !real && index < simulated.size() && simulated[index].failed;
				failed = failed || fails;
				std::string text = node.kind + " · " + node.text;
				if (fails)
					text += " · " + simulated[index].detail;
				run.steps.push_back({ suiteAt, testAt, static_cast<int>(index), text, real ? "planned" : fails ? "fail" : reached ? "pass" : "skip", milliseconds, node.axis,
					node.kind == "Call" || node.kind == "WaitEvent" || node.kind == "Setup" });
			}
			if (!real)
				run.steps.push_back({ suiteAt, testAt, -1, std::string(failed ? "FAIL " : "PASS ") + test.name, failed ? "fail" : "pass", 0, "", false });
		}
		return run;
	}

	const std::vector<std::string>& GUI_RedSquirrelTestEditor::PageNames()
	{
		static const std::vector<std::string> names = { "editor", "run", "coverage", "processes" };
		return names;
	}

	// The run bar's Run suite, for the ui action. Real runs are refused here too: only Sim runs from outside a click.
	std::string GUI_RedSquirrelTestEditor::RunSuite()
	{
		if (!loaded)
			Load();
#ifndef REDSQUIRREL_WITH_APACE_LINK
		if (mode == 1)
			return "Real runs need a person at the machine: switch to Sim";
#endif
		if (suites.empty() || suiteIndex >= static_cast<int>(suites.size()))
			return "There is no suite to run";
		if (hasRun && !current.finished)
			return "A run is going";
		std::vector<std::pair<int, int>> whole;
		for (std::size_t testAt = 0; testAt < suites[static_cast<std::size_t>(suiteIndex)].tests.size(); ++testAt)
			whole.push_back({ suiteIndex, static_cast<int>(testAt) });
		StartRun(whole, "suite " + suites[static_cast<std::size_t>(suiteIndex)].name);
		page = 1;
		return {};
	}

	void GUI_RedSquirrelTestEditor::StartRun(const std::vector<std::pair<int, int>>& tests, const std::string& label)
	{
#ifndef REDSQUIRREL_WITH_APACE_LINK
		if (mode == 1)
		{
			notice = "Real runs need the APACE hook (0.10). Nothing ran; Run shows the plan with an Approval before each motion.";
			noticeWarns = true;
			return;
		}
#endif
		if (tests.empty() || (hasRun && !current.finished))
			return;
		engineBound = false;
		engineSuite = -1;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (mode == 1)
		{
			// APACE (simulation): the engine runs the whole set against APACE, on a task; messages APACE does not have yet are skipped with a note.
			current = RunRecord();
			current.engineOnly = true;
			current.label = label;
			current.tests = tests;
			current.number = ++runs;
			current.startedAt = ImGui::GetTime();
			hasRun = true;
			runQueue.clear();
			runQueueAt = 0;
			queueStarted = false;
			if (!StartEngine(tests, label, EngineTarget::Apace, false))
			{
				hasRun = false;
				return;
			}
			engineBound = true;
			for (const auto& [suiteAt, testAt] : tests)
				if (suiteAt == engineSuite)
					suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status = "running";
			notice = "APACE (simulation) run #" + std::to_string(current.number) + " · " + label + ": the expectations are checked against APACE, in simulation only.";
			noticeWarns = false;
			return;
		}
		if (mode == 2)
		{
			current = RunRecord();
			current.link = true;
			current.label = label;
			current.tests = tests;
			current.number = ++runs;
			current.startedAt = ImGui::GetTime();
			hasRun = true;
			runQueue.clear();
			runQueueAt = 0;
			queueStarted = false;
			for (const auto& [suiteAt, testAt] : tests)
				suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status = "running";
			linkRun = LinkRun();
			linkRun.active = true;
			linkReport = LinkReport();
			linkReport.number = current.number;
			linkReport.suite = label;
			linkReport.target = GUI_RedSquirrelApaceLink::Instance().TargetText();
			notice = "Link run #" + std::to_string(current.number) + " · " + label + ": through the APACE link, in simulation only.";
			noticeWarns = false;
			return;
		}
#endif
		current = Plan(tests, label, false);
		runQueue = (testFlow && session != nullptr && session->IsOpen()) ? tests : std::vector<std::pair<int, int>>();
		runQueueAt = 0;
		queueStarted = false;
		current.number = ++runs;
		current.startedAt = ImGui::GetTime();
		hasRun = true;
		for (const auto& [suiteAt, testAt] : tests)
			suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status = "running";
		notice = "Sim run #" + std::to_string(current.number) + " · " + label + ": run through the playbook runner with the machine steps stubbed; no machine is touched.";
		noticeWarns = false;
		// A test with expectations of its own is also run by the engine on RedSquirrel's simulator: its verdict replaces the stub's.
		engineBound = StartEngine(tests, label, EngineTarget::Simulator, true);
	}

	bool GUI_RedSquirrelTestEditor::StartEngine(const std::vector<std::pair<int, int>>& tests, const std::string& label, EngineTarget target, bool onlyOwned)
	{
		if (tests.empty() || engine.Running())
			return false;
		const int suiteAt = tests.front().first;
		const IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteAt)];
		std::set<std::string> names;
		for (const auto& [testSuite, testAt] : tests)
			if (testSuite == suiteAt && (!onlyOwned || suite.tests[static_cast<std::size_t>(testAt)].ownsExpectations))
				names.insert(suite.tests[static_cast<std::size_t>(testAt)].name);
		if (names.empty())
			return false;
		int port = 0;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		port = GUI_RedSquirrelApaceLink::Instance().Port();
#endif
		std::string problem;
		if (!engine.Start(SuiteToJson(suite), names, target, port, label, names.size() == suite.tests.size(), PlaybooksForRun(), problem))
		{
			notice = problem;
			noticeWarns = true;
			return false;
		}
		engineSuite = suiteAt;
		return true;
	}

	// The engine has nothing left to do for this run: it is over, and no test is waiting for a person to decide on "left APACE dirty".
	bool GUI_RedSquirrelTestEditor::EngineSettled() const
	{
		if (engine.Running())
			return false;
		const std::shared_ptr<const EngineRunView> view = engine.View();
		return (!view || !view->run.blocked || view->finished);
	}

	namespace
	{
		// The badge of a set after an engine run.
		std::string BadgeOfRun(const EngineRunView& view)
		{
			bool dirty = false;
			bool failed = false;
			bool allPassed = !view.run.results.empty();
			for (const TestRunResult& result : view.run.results)
			{
				dirty = dirty || (result.state == RunState::LeftDirty);
				failed = failed || IsFailureState(result.state);
				allPassed = allPassed && (result.state == RunState::Passed);
			}
			return (dirty ? "dirty" : failed ? "red" : allPassed ? "green" : "not run");
		}
	}

	// The tests that have an engine verdict take it over from the stub run; a run against APACE has no other verdict.
	void GUI_RedSquirrelTestEditor::ApplyEngineVerdicts()
	{
		const std::shared_ptr<const EngineRunView> view = engine.View();
		if (!engineBound || !view || engineSuite < 0 || engineSuite >= static_cast<int>(suites.size()))
			return;
		for (const auto& [suiteAt, testAt] : current.tests)
		{
			if (suiteAt != engineSuite)
				continue;
			IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
			if (!current.engineOnly && !test.ownsExpectations)
				continue;
			bool seen = false;
			bool failed = false;
			bool clean = true;
			for (const TestRunResult& result : view->run.results)
				if (result.testName == test.name)
				{
					seen = true;
					failed = failed || IsFailureState(result.state);
					clean = clean && (result.state == RunState::Passed);
				}
			test.status = !seen ? "not run" : failed ? "fail" : clean ? "pass" : "not run";
		}
	}

	// The badge and the time of the last run of every set the run touched, kept for the next start.
	void GUI_RedSquirrelTestEditor::RememberRunBadges()
	{
		const std::shared_ptr<const EngineRunView> view = engine.View();
		std::set<int> touched;
		for (const auto& [suiteAt, testAt] : current.tests)
			touched.insert(suiteAt);
		for (const int suiteAt : touched)
		{
			IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteAt)];
			if (engineBound && view && suiteAt == engineSuite && view->wholeSet)
				suite.lastRunState = BadgeOfRun(*view);
			else
			{
				bool failed = false;
				bool passed = false;
				for (const auto& [testSuite, testAt] : current.tests)
					if (testSuite == suiteAt)
					{
						const std::string& status = suite.tests[static_cast<std::size_t>(testAt)].status;
						failed = failed || (status == "fail");
						passed = passed || (status == "pass");
					}
				suite.lastRunState = failed ? "red" : passed ? "green" : "not run";
				if (engineBound && view && suiteAt == engineSuite && BadgeOfRun(*view) == "dirty")
					suite.lastRunState = "dirty";
			}
			suite.lastRunAt = LocalTimeText();
			if (engineBound && view && view->finished && view->wholeSet && suiteAt == engineSuite)
				RecordPlaybookRun(suite, *view);
			UserDataStore::Instance().SetAt("test-suites", { "repositories", ToUtf8(root), "lastRuns", suite.name },
				Json{ { "state", suite.lastRunState }, { "at", suite.lastRunAt } });
		}
	}

	void GUI_RedSquirrelTestEditor::Tick()
	{
		if (!hasRun || current.finished)
			return;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		const bool wasLinkRun = linkRun.active;
		if (linkRun.active)
		{
			if (!TickLink())
				return;
			linkRun.active = false;
			linkReport.finished = true;
		}
		else
#endif
		if (!runQueue.empty())
		{
			PumpRunQueue();
			if (runQueueAt < runQueue.size())
				return;
		}
		else if (!current.engineOnly && ImGui::GetTime() - current.startedAt < 1.6)   // no canvas: the stub run ticks through its steps over a moment
			return;
		if (engineBound && !EngineSettled())
			return;   // the engine is still checking the expectations, or a person has to decide on "left APACE dirty"
		current.finished = true;
		int total = 0;
		for (const RunStep& step : current.steps)
			total += step.milliseconds;
		current.seconds = total / 1000.0;
		for (const auto& [suiteAt, testAt] : current.tests)
		{
			bool failed = false;
			for (const RunStep& step : current.steps)
				failed = failed || (step.suite == suiteAt && step.test == testAt && step.result == "fail");
			suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status = failed ? "fail" : "pass";
		}
		ApplyEngineVerdicts();
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// A link run that stopped at a precondition leaves the tests after it untouched: they did not run.
		for (const auto& [suiteAt, testAt] : current.tests)
		{
			const bool ran = std::any_of(current.steps.begin(), current.steps.end(), [suiteAt, testAt](const RunStep& step) { return step.suite == suiteAt && step.test == testAt; });
			if (wasLinkRun && !ran)
				suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status = "not run";
		}
#endif
		RememberRunBadges();
	}

	void GUI_RedSquirrelTestEditor::DraftFromTemplate(const IntegrationVerb& verb)
	{
		if (suites.empty())
			return;
		IntegrationTest test;
		test.name = verb.name + " · from template";
		test.tags = { "draft", verb.kind };
		const bool motion = verb.kind == "motion";
		test.nodes = { Node("Setup", "Home X · Sim", "", { { "Mode", "Sim" } }),
			Node("Call", verb.name + " X", "X", { { "Verb", verb.name }, { "Axis", "X" } }),
			Node("WaitEvent", motion ? "X · Done · timeout 3 s" : "X · reply · timeout 1 s", "X", { { "Event", motion ? "Done" : "Reply" } }),
			Node("And", "2 asserts"), Assert("No alarm"), Assert("X.state == Idle"),
			Node("Teardown", "Clear errors") };
		test.verbs = { verb.name };
		test.handlers = { verb.handler };
		test.files = { verb.file };
		IntegrationSuite& target = suites.front();
		target.tests.push_back(test);
		suiteIndex = 0;
		testIndex = static_cast<int>(target.tests.size()) - 1;
		nodeIndex = 1;
		notice = "Added \"" + test.name + "\" to " + target.name + ". Check it in the Editor before running.";
		noticeWarns = false;
	}

	void GUI_RedSquirrelTestEditor::Keep(bool now)
	{
		// Once a second, the suites as they are now; only a real change marks UserData dirty. The run state is not kept.
		const double time = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : keptAt + 2.0;
		if (root.empty() || !loaded || (!now && time - keptAt < 1.0))
			return;
		keptAt = time;
		Json all = Json::array();
		for (const IntegrationSuite& suite : suites)
			all.push_back(SuiteToJson(suite));
		if (!keptOnce)
		{
			keptOnce = true;
			keptSuites = all;   // as loaded: nothing to keep until something changes
			return;
		}
		if (all == keptSuites)
			return;
		keptSuites = all;
		edited = true;
		UserDataStore::Instance().SetAt("test-suites", { "repositories", ToUtf8(root) }, Json{ { "suites", all } });
	}

	void GUI_RedSquirrelTestEditor::Draw(const RedSquirrelTheme& theme)
	{
		if (!loaded)
			Load();
		if (engine.Version() != engineShownVersion)
		{
			engineShownVersion = engine.Version();
			engineView = engine.View();
		}
		Tick();
		Keep();
		PollPlaybookReadBack(ImGui::GetTime());
		static const char* const pages[] = { "Editor", "Run", "Coverage", "Processes" };
		int pickedPage = page;
		const float rowWidth = ImGui::GetContentRegionAvail().x;
		if (SegmentedControl(theme, "##integrationPage", pages, 4, &pickedPage, theme.metrics.Scaled(440.0f)) && pickedPage != page)
			ChooseVia(uiCall, "tests.integration.page", { { "page", PageNames()[static_cast<std::size_t>(pickedPage)] } }, [&] { page = pickedPage; });
		// The banner stays beside the tabs when its sentence fits there; otherwise it takes its own line under them
		// (at a large scale or in a narrow window it used to wrap into a ragged block next to the tabs).
		const float bannerGap = theme.metrics.Scaled(16.0f);
		const std::string bannerText = sample
			? std::string(ICON_FA_FLASK "  Sample suites: stub data until .redsquirrel/tests holds suites. Runs are simulated.")
			: std::to_string(suites.size()) + " suites from .redsquirrel/tests · runs are simulated";
		const bool linkBanner = (mode == 2);   // the Link banner carries chips: it gets its own line unless the window is wide
		const float bannerNeeds = linkBanner ? theme.metrics.Scaled(900.0f) : ImGui::CalcTextSize(bannerText.c_str()).x;
		if (rowWidth - ImGui::GetItemRectSize().x - bannerGap >= bannerNeeds)
			ImGui::SameLine(0.0f, bannerGap);
		ImGui::AlignTextToFramePadding();
		// Wrapped at the window's edge: in a narrow window or at a large scale the sentence takes a second line
		// instead of being cut.
		ImGui::PushTextWrapPos(0.0f);
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (mode == 2)   // Link: nothing is stubbed, so the sample banner would not be true
			GUI_RedSquirrelApaceLink::Instance().DrawStatusChip(theme);
		if (mode == 2)
			ImGui::SameLine();
		if (mode == 2)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), ICON_FA_FLASK "  Link: each test runs its APACE process through the link, in simulation only.");
			ImGui::SameLine();
			if (ChipButton(theme, "Add APACE sample suites##apaceAddSamples"))
				AddLinkSamples();
			ImGui::SameLine();
			if (ChipButton(theme, "APACE smoke##apaceSmoke"))
				UseSmokeSuite();
		}
		else
#endif
		if (sample)
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_FLASK "  Sample suites: stub data until .redsquirrel/tests holds suites. Runs are simulated.");
		else
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", bannerText.c_str());
		ImGui::PopTextWrapPos();
		if (edited)
		{
			ImGui::SameLine(0.0f, theme.metrics.Scaled(12.0f));
			if (ChipButton(theme, ICON_FA_ROTATE_LEFT "  Undo all edits"))
			{
				// Back to the suites as shipped (the files, or the sample): the kept edits are dropped.
				UserDataStore::Instance().SetAt("test-suites", { "repositories", ToUtf8(root) }, Json{ { "suites", Json::array() } });
				DropDrafts();
				Load();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("The suites keep your edits in UserData/test-suites.json; this drops them");
		}
		// What the open page is for, in one sentence.
		static const char* const purposes[] = {
			"Build a test as a flow of steps, check it against its data table and run it in the simulator.",
			"Run the open suite and read each test's log and result.",
			"See which verbs, handlers and files the tests reach and which have no test yet.",
			"" };
		const char* const purpose = purposes[static_cast<std::size_t>((std::clamp)(page, 0, 3))];
		if (purpose[0] != '\0')
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", purpose);
			ImGui::PopTextWrapPos();
		}
		ImGui::Spacing();
		if (page == 0)
			DrawEditor(theme);
		else if (page == 1)
			DrawRun(theme);
		else if (page == 2)
			DrawCoverage(theme);
		else
			processes.Draw(theme);
	}

	void GUI_RedSquirrelTestEditor::DrawEditor(const RedSquirrelTheme& theme)
	{
		const float gap = theme.metrics.Scaled(12.0f);
		const float total = ImGui::GetContentRegionAvail().x;
		const float sideWidth = theme.metrics.Scaled(290.0f);
		const float inspectorWidth = theme.metrics.Scaled(340.0f);
		const float centreWidth = (std::max)(theme.metrics.Scaled(320.0f), total - sideWidth - inspectorWidth - gap * 2.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(10.0f), theme.metrics.Scaled(8.0f)));
		if (ImGui::BeginChild("##testSets", ImVec2(sideWidth, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding))
			DrawSets(theme);
		ImGui::EndChild();
		ImGui::SameLine(0.0f, gap);
		IntegrationTest* test = Selected();
		if (ImGui::BeginChild("##testCentre", ImVec2(centreWidth, 0.0f), ImGuiChildFlags_None))
		{
			if (test != nullptr)
			{
				IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteIndex)];
				// Suite and test name: the suite part takes at most 45 % of the column, the test name what is left, each cut with an
				// ellipsis (the whole text as a tooltip), so a long name never runs out of the column.
				const std::string suiteCrumb = suite.name + (suite.source == "sample" ? " (sample)" : "") + "  ›";
				const float crumbRoom = ImGui::GetContentRegionAvail().x;
				const float suiteCrumbWidth = (std::min)(ImGui::CalcTextSize(suiteCrumb.c_str()).x, crumbRoom * 0.45f);
				const ImVec4 mutedColour = ToVec4(theme.Get(Token::TextMuted));
				FittedText(suiteCrumb, suiteCrumbWidth, &mutedColour);
				ImGui::SameLine();
				FittedText(test->name, crumbRoom - suiteCrumbWidth - ImGui::GetStyle().ItemSpacing.x);
				const std::string dataLabel = "Data Table · " + std::to_string(suite.rows.size()) + (suite.rows.size() == 1 ? " row" : " rows");
				// What the engine runs for this test: its own expectations, or the ones read from its Assert steps.
				const TestCaseSpec caseSpec = test->ownsExpectations ? test->spec : DerivedSpec(suite, *test);
				const std::string expectationsLabel = "Expectations · " + std::to_string(caseSpec.expectations.size());
				const char* tabs[] = { "Canvas", dataLabel.c_str(), expectationsLabel.c_str(), "Setup and Teardown" };
				SegmentedControl(theme, "##centreTab", tabs, 4, &centreTab, (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(700.0f)));
				DrawPlaybookBar(theme, suite);
				// Room for the run card: its usual height, or what it really took last frame when its chips wrap to more
				// rows (a narrow column, a large scale), so its last line is never cut.
				const float runBar = (std::max)(theme.metrics.Scaled(132.0f), runBarNeeds);
				// The canvas tab: at least what its tool rows and a readable canvas need. In a narrow column the rows wrap
				// to several lines; the panel then grows and the column scrolls, instead of the canvas being squeezed
				// to nothing and drawn over what is under it.
				const float canvasNeeds = centreTab == 0 && testFlow
					? testFlow->EmbeddedMinHeight() + ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y : 0.0f;
				const float height = (std::max)((std::max)(theme.metrics.Scaled(160.0f), ImGui::GetContentRegionAvail().y - runBar), canvasNeeds);
				if (ImGui::BeginChild("##centreBody", ImVec2(0.0f, height), ImGuiChildFlags_Borders,
					centreTab == 0 ? (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) : ImGuiWindowFlags_HorizontalScrollbar))
				{
					if (centreTab == 0)
						DrawFlowCanvas(theme, *test);
					else if (centreTab == 1)
						DrawDataTable(theme, suite);
					else if (centreTab == 2)
						DrawExpectations(theme, suite, *test, caseSpec);
					else
						DrawPlans(theme, suite);
				}
				ImGui::EndChild();
				DrawRunBar(theme);
			}
			else
				EmptyState(theme, icons::Test, suites.empty() ? "No suites yet: put suite files in .redsquirrel/tests, then pick a test here." : "No test in this suite yet: add one with + Test.");
		}
		ImGui::EndChild();
		ImGui::SameLine(0.0f, gap);
		if (ImGui::BeginChild("##testInspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			if (test != nullptr)
				DrawInspector(theme, *test);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
	}

	void GUI_RedSquirrelTestEditor::DrawSets(const RedSquirrelTheme& theme)
	{
		SectionTitle(theme, "Test Sets");
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// Link build: "APACE (simulation)" replaces Real (the engine's tests run in APACE's simulation); Link is the process run through the link.
		static const char* const modes[] = { "Sim", "APACE (simulation)", "Link" };
		const int modeCount = 3;
#else
		static const char* const modes[] = { "Sim", "Real" };
		const int modeCount = 2;
#endif
		SectionLabel(theme, "Run against");
		if (SegmentedControl(theme, "##simReal", modes, modeCount, &mode, ImGui::GetContentRegionAvail().x))
			notice.clear();
		ImGui::Spacing();
		InputString("##tagFilter", tagFilter, "Filter · tag or name");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Type part of a test name, or a tag such as #motion");
		std::string wanted = Lower(tagFilter);
		if (wanted.rfind("tag:", 0) == 0)
			wanted = wanted.substr(4);
		if (!wanted.empty() && wanted[0] == '#')
			wanted = wanted.substr(1);
		// What the suites hold, to say it before the list: how many tests, how many failed and how many were never run.
		std::size_t totalTests = 0;
		std::size_t failedTests = 0;
		std::size_t notRunTests = 0;
		for (const IntegrationSuite& suite : suites)
			for (const IntegrationTest& test : suite.tests)
			{
				++totalTests;
				failedTests += (test.status == "fail") ? 1 : 0;
				notRunTests += (test.status == "not run") ? 1 : 0;
			}
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%zu tests \xC2\xB7 %zu %s", totalTests, suites.size(), suites.size() == 1 ? "suite" : "suites");
		const auto statusChip = [&](const std::string& text, const char* value, const char* id)
		{
			const bool active = (statusFilter == value);
			ImGui::SameLine();
			if (ChipButton(theme, ((active ? std::string(ICON_FA_CHECK "  ") : std::string()) + text + "##" + id).c_str()))
				statusFilter = active ? std::string() : std::string(value);
		};
		statusChip("Failed " + std::to_string(failedTests), "fail", "statusFail");
		statusChip("Not run " + std::to_string(notRunTests), "not run", "statusNotRun");
		ImGui::Spacing();

		const float dot = theme.metrics.Scaled(14.0f);
		const bool filtering = (!wanted.empty() || !statusFilter.empty());   // a search or a filter opens the groups that have a match
		constexpr std::size_t kGroupAbove = 12;                                // a suite with more tests than this is grouped by its first tag
		int shownTests = 0;
		if (suites.empty())
			ImGui::TextWrapped("No suites yet. Put suite files in .redsquirrel/tests and they show up here.");
		for (std::size_t suiteAt = 0; suiteAt < suites.size(); ++suiteAt)
		{
			IntegrationSuite& suite = suites[suiteAt];
			// The tests this search and filter let through.
			std::vector<std::size_t> matching;
			for (std::size_t testAt = 0; testAt < suite.tests.size(); ++testAt)
			{
				const IntegrationTest& test = suite.tests[testAt];
				bool match = wanted.empty() || Lower(test.name).find(wanted) != std::string::npos;
				for (const std::string& tag : test.tags)
					match = match || Lower(tag).find(wanted) != std::string::npos;
				if (match && (statusFilter.empty() || test.status == statusFilter))
					matching.push_back(testAt);
			}
			if (filtering && matching.empty())
				continue;
			shownTests += static_cast<int>(matching.size());
			std::size_t suiteFailed = 0;
			for (const IntegrationTest& test : suite.tests)
				suiteFailed += (test.status == "fail") ? 1 : 0;
			// Closed until opened, except the suite of the chosen test (once) and while a search or a filter is on.
			if (filtering)
				ImGui::SetNextItemOpen(true, ImGuiCond_Always);
			else
				ImGui::SetNextItemOpen(static_cast<int>(suiteAt) == suiteIndex, ImGuiCond_Once);
			const std::string title = suite.name + (suite.source == "sample" ? "  (sample)" : "") + "##suite" + std::to_string(suiteAt);
			const bool open = ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
			ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize("99").x);
			ImGui::TextDisabled("%zu", suite.tests.size());
			// The badge of the set: how its last run ended and when.
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dot);
			ImGui::TextColored(ToVec4(theme.Get(BadgeTone(suite.lastRunState))), ICON_FA_CIRCLE "  %s", suite.lastRunState.c_str());
			if (!suite.lastRunAt.empty())
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "· %s", suite.lastRunAt.c_str());
			}
			if (suiteFailed > 0)
			{
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "· %zu failed", suiteFailed);
			}
			if (!open)
				continue;
			// The fixed Setup block at the top of the set: it runs before every test.
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dot);
			if (MotionSelectable(("Setup · " + std::to_string(suite.setup.size()) + " steps##setupBlock" + std::to_string(suiteAt)).c_str(), centreTab == 3 && static_cast<int>(suiteAt) == suiteIndex))
			{
				suiteIndex = static_cast<int>(suiteAt);
				testIndex = (std::min)(testIndex, (std::max)(0, static_cast<int>(suite.tests.size()) - 1));
				centreTab = 3;
			}
			// One line per test: its status dot and name, its tags at the right when they fit.
			const auto drawTest = [&](std::size_t testAt)
			{
				IntegrationTest& test = suite.tests[testAt];
				const ImVec2 at = ImGui::GetCursorScreenPos();
				const float rowHeight = ImGui::GetTextLineHeight();
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dot);
				const bool selected = static_cast<int>(suiteAt) == suiteIndex && static_cast<int>(testAt) == testIndex;
				if (MotionSelectable((test.name + "##test" + std::to_string(suiteAt) + "_" + std::to_string(testAt)).c_str(), selected))
				{
					suiteIndex = static_cast<int>(suiteAt);
					testIndex = static_cast<int>(testAt);
					nodeIndex = 0;
				}
				const ImVec2 rowMin = ImGui::GetItemRectMin();
				const ImVec2 rowMax = ImGui::GetItemRectMax();
				std::string tags;
				for (const std::string& tag : test.tags)
					tags += (tags.empty() ? "#" : "  #") + tag;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s · last run: %s%s%s", test.name.c_str(), test.status.c_str(), tags.empty() ? "" : "\n", tags.c_str());
				ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + dot * 0.45f, at.y + rowHeight * 0.55f), dot * 0.25f, ToU32(theme.Get(StatusTone(test.status))));
				const float nameWidth = ImGui::CalcTextSize(test.name.c_str()).x + dot + ImGui::GetStyle().FramePadding.x * 2.0f;
				const float tagsWidth = ImGui::CalcTextSize(tags.c_str()).x;
				if (!tags.empty() && nameWidth + tagsWidth + dot <= rowMax.x - rowMin.x)
					DrawLoggedText(ImGui::GetWindowDrawList(), ImVec2(rowMax.x - tagsWidth - ImGui::GetStyle().FramePadding.x, at.y), ToU32(theme.Get(Token::TextMuted)), tags.c_str());
			};
			if (matching.size() > kGroupAbove)
			{
				// Many tests: under their first tag, each group closed until opened (or while a search or a filter is on).
				std::vector<std::pair<std::string, std::vector<std::size_t>>> byTag;
				for (const std::size_t testAt : matching)
				{
					const std::string key = suite.tests[testAt].tags.empty() ? std::string("untagged") : suite.tests[testAt].tags.front();
					const auto found = std::find_if(byTag.begin(), byTag.end(), [&](const auto& entry) { return (entry.first == key); });
					if (found == byTag.end())
						byTag.push_back({ key, { testAt } });
					else
						found->second.push_back(testAt);
				}
				for (const auto& [key, members] : byTag)
				{
					const bool holdsChosen = static_cast<int>(suiteAt) == suiteIndex && std::find(members.begin(), members.end(), static_cast<std::size_t>(testIndex)) != members.end();
					if (filtering)
						ImGui::SetNextItemOpen(true, ImGuiCond_Always);
					else
						ImGui::SetNextItemOpen(holdsChosen, ImGuiCond_Once);
					ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dot);
					const bool groupOpen = ImGui::TreeNodeEx(("#" + key + "  " + std::to_string(members.size()) + "##tag" + std::to_string(suiteAt) + "_" + key).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
					if (groupOpen)
					{
						for (const std::size_t testAt : members)
							drawTest(testAt);
						ImGui::TreePop();
					}
				}
			}
			else
				for (const std::size_t testAt : matching)
					drawTest(testAt);
			// The fixed Teardown block at the bottom: it runs after every test and gives the clean state back.
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dot);
			if (MotionSelectable(("Teardown · " + std::to_string(suite.teardown.size()) + " steps##teardownBlock" + std::to_string(suiteAt)).c_str(), centreTab == 3 && static_cast<int>(suiteAt) == suiteIndex))
			{
				suiteIndex = static_cast<int>(suiteAt);
				testIndex = (std::min)(testIndex, (std::max)(0, static_cast<int>(suite.tests.size()) - 1));
				centreTab = 3;
			}
			ImGui::TreePop();
		}
		if (!suites.empty() && shownTests == 0 && filtering)
			ImGui::TextWrapped("No test matches%s. Clear the filter to see every test.", wanted.empty() ? "" : (" \"" + tagFilter + "\"").c_str());
		ImGui::Spacing();
		if (ChipButton(theme, ICON_FA_PLUS "  Test") && !suites.empty())
		{
			// A Move & Verify test from the template, to fill in.
			IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteIndex)];
			IntegrationTest test;
			test.name = "New test " + std::to_string(suite.tests.size() + 1);
			test.tags = { "draft" };
			test.nodes = { Node("Setup", "Sim", "", { { "Mode", "Sim" } }), Node("Call", "MoveAbs X to row.target", "X", { { "Verb", "MoveAbs" }, { "Axis", "X" } }),
				Node("WaitEvent", "X · Done · timeout 3 s", "X"), Node("And", "1 assert"), Assert("X.position == target ±0.002"), Node("Teardown", "Clear errors") };
			test.verbs = { "MoveAbs" };
			test.handlers = { "Axis::MoveAbs" };
			test.files = { "Axis.cpp" };
			suite.tests.push_back(test);
			testIndex = static_cast<int>(suite.tests.size()) - 1;
			nodeIndex = 0;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("A Move & Verify test from the template, in this suite (kept in memory)");
	}

	void GUI_RedSquirrelTestEditor::SetSession(RedSquirrelCoreSession* sessionToUse)
	{
		if (session == sessionToUse)
			return;
		session = sessionToUse;
		testFlow.reset();
		shownFlowKey.clear();
		if (session != nullptr)
		{
			testFlow = std::make_unique<GUI_RedSquirrelFlowEditor>(*session);
			testFlow->SetTestMode(true);
		}
	}

	std::string GUI_RedSquirrelTestEditor::DraftName(const IntegrationSuite& suite, const IntegrationTest& test) const
	{
		return ("Test · " + suite.name + " · " + test.name);
	}

	// Puts the open test on the canvas: its draft flow when one was saved, else the test converted to a flow.
	void GUI_RedSquirrelTestEditor::ShowTestFlow(IntegrationTest& test)
	{
		if (session == nullptr || !session->IsOpen() || !testFlow || suites.empty())
			return;
		const IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteIndex)];
		const std::string key = DraftName(suite, test);
		if (key == shownFlowKey && testFlow->HasFlow())
			return;
		if (testFlow->Dirty())
			SaveDraft();
		std::unique_ptr<FlowGraph> graph = session->FlowFiles().Load(key);
		if (!graph)
			graph = TestToFlow(session->FlowFiles().Registry(), suite, test, key);
		testFlow->LoadGraph(std::move(graph), key);
		shownFlowKey = key;
		shownFlowTest = { suiteIndex, testIndex };
		draftEditedAt = -1.0;
	}

	// The edited flow as a draft flow of yours (Flows > Tests); the test's own nodes follow it.
	void GUI_RedSquirrelTestEditor::SaveDraft()
	{
		FlowGraph* graph = testFlow ? testFlow->Graph() : nullptr;
		if (graph == nullptr || session == nullptr || shownFlowKey.empty())
			return;
		graph->name = shownFlowKey;
		graph->section = "Tests";
		// The file text and the test's new nodes are made here (no IO); the file is written on the background queue, and the
		// notice and the nodes follow when it is on disk.
		FlowLibrary::SavePlan plan = session->FlowFiles().PlanSave(*graph, FlowOrigin::Personal);
		testFlow->ClearDirty();
		draftEditedAt = -1.0;
		const int suiteAt = shownFlowTest.first;
		const int testAt = shownFlowTest.second;
		std::vector<IntegrationNode> nodes;
		if (plan.problem.empty() && suiteAt >= 0 && suiteAt < static_cast<int>(suites.size()) && testAt >= 0 && testAt < static_cast<int>(suites[static_cast<std::size_t>(suiteAt)].tests.size()))
			nodes = FlowToNodes(*graph, suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].nodes);
		const std::string key = shownFlowKey;
		UiBackground::Instance().Post([this, plan = std::move(plan), nodes = std::move(nodes), key, suiteAt, testAt]() mutable
		{
			const std::string problem = FlowLibrary::WriteSave(plan);
			UiBackground::Instance().ToUi([this, problem, nodes = std::move(nodes), key, suiteAt, testAt]() mutable
			{
				notice = problem.empty() ? "Saved the draft playbook \"" + key + "\" (Playbooks > Tests)." : problem;
				noticeWarns = !problem.empty();
				if (problem.empty() && !nodes.empty() && suiteAt >= 0 && suiteAt < static_cast<int>(suites.size()) && testAt >= 0 && testAt < static_cast<int>(suites[static_cast<std::size_t>(suiteAt)].tests.size()))
					suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].nodes = std::move(nodes);
			});
		});
	}

	// Undo all edits also drops the draft flows of these tests.
	void GUI_RedSquirrelTestEditor::DropDrafts()
	{
		if (session == nullptr || !session->IsOpen())
			return;
		std::set<std::string> names;
		for (const IntegrationSuite& suite : suites)
			for (const IntegrationTest& test : suite.tests)
				names.insert(DraftName(suite, test));
		for (const FlowEntry& entry : session->Flows())
		{
			std::error_code error;
			if (entry.origin == FlowOrigin::Personal && !entry.file.empty() && names.count(entry.name) != 0)
				std::filesystem::remove(entry.file, error);
		}
		shownFlowKey.clear();
	}

	void GUI_RedSquirrelTestEditor::DrawFlowCanvas(const RedSquirrelTheme& theme, IntegrationTest& test)
	{
		ShowTestFlow(test);
		if (!testFlow || !testFlow->HasFlow())
		{
			EmptyState(theme, icons::Folder, "Open a repository to see the test as a playbook.");
			return;
		}
#ifdef REDSQUIRREL_WITH_APACE_LINK
		if (!revealStep.empty())
		{
			// Held for a moment, so the view the canvas takes when a flow opens does not undo it.
			for (const std::unique_ptr<FlowNode>& node : testFlow->Graph()->Nodes())
				if (node->name == revealStep)
				{
					testFlow->SelectNode(node->id);
					testFlow->RevealNode(*node);
					GUI_RedSquirrelApaceLink::Instance().NoteRevealedStep(revealStep);
				}
			if (ImGui::GetTime() > revealUntil)
				revealStep.clear();
		}
#endif
		testFlow->DrawEmbedded(theme, ImGui::GetContentRegionAvail());
		std::string last = "last run: " + test.status;
		ImGui::TextColored(ToVec4(theme.Get(StatusTone(test.status))), "%s", last.c_str());
		// An edit is kept as a draft flow a moment after the last change.
		if (testFlow->Dirty())
		{
			if (draftEditedAt < 0.0)
				draftEditedAt = ImGui::GetTime();
			else if (ImGui::GetTime() - draftEditedAt > 0.8)
				SaveDraft();
		}
	}

	// The tests of a Sim run go through the flow runner one after another, the canvas following; true when all are done.
	void GUI_RedSquirrelTestEditor::PumpRunQueue()
	{
		if (runQueueAt >= runQueue.size())
			return;
		if (!queueStarted)
		{
			const auto [suiteAt, testAt] = runQueue[runQueueAt];
			suiteIndex = suiteAt;
			testIndex = testAt;
			IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
			ShowTestFlow(test);
			const std::string problem = testFlow ? testFlow->RunNow(true) : std::string("no canvas");
			queueStarted = true;
			if (!problem.empty())
			{
				notice = "A test did not run on the canvas: " + problem;
				noticeWarns = true;
				queueStarted = false;
				++runQueueAt;
			}
			return;
		}
		if (testFlow && testFlow->RunFinished())
		{
			++runQueueAt;
			queueStarted = false;
		}
	}

	void GUI_RedSquirrelTestEditor::DrawDataTable(const RedSquirrelTheme& theme, IntegrationSuite& suite)
	{
		NoteWrapped(theme, icons::Tip, "One run per row: a test reads a cell as row.<column>, e.g. row.target. Input columns are written to APACE before the run, "
			"expected and tolerance columns are checked after it.");
		if (suite.columns.empty())
		{
			EmptyState(theme, icons::Checks, "This suite has no data table.");
			if (ChipButton(theme, ICON_FA_PLUS "  Add a column"))
				suite.columns.push_back("value");
			return;
		}
		// The rows that failed in the newest run of this set are highlighted; a click on one opens that row's run.
		std::vector<int> failedRows;
		const bool hasRun = engineView && engineView->set.name == suite.name;
		if (hasRun)
			failedRows = FailedRows(engineView->run);
		suite.columnDefs = ColumnDefsOf(suite);
		suite.rowLabels.resize(suite.rows.size());
		const int columns = static_cast<int>(suite.columns.size());
		if (ImGui::BeginTable("##dataTable", columns + 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame))
		{
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(52.0f));
			for (const DataColumn& column : suite.columnDefs)
				ImGui::TableSetupColumn((column.name + (column.unit.empty() ? std::string() : " (" + column.unit + ")")).c_str());
			ImGui::TableSetupColumn("Row name");
			ImGui::TableHeadersRow();
			// The role of every column: input (written to APACE), expected, tolerance (checked after the run) or a note for people.
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("role");
			static const char* const roles[] = { "input", "expected", "tolerance", "note" };
			for (std::size_t column = 0; column < suite.columnDefs.size(); ++column)
			{
				ImGui::TableNextColumn();
				ImGui::PushID(static_cast<int>(column));
				DataColumn& definition = suite.columnDefs[column];
				int roleIndex = static_cast<int>(definition.role);
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::Combo("##role", &roleIndex, roles, static_cast<int>(IM_ARRAYSIZE(roles))))
					definition.role = static_cast<ColumnRole>(roleIndex);
				InputString("##binds", definition.binds, definition.role == ColumnRole::Input ? "Module/Name" : definition.role == ColumnRole::Note ? "" : "expectation label");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("An input column is written to this APACE parameter before the run and put back after it. An expected or tolerance "
						"column fills the expectation with this label.");
				ImGui::PopID();
			}
			ImGui::TableNextColumn();
			// More than 200 rows: only the rows in view are drawn (ClippedRows). Up to 200, every row as before.
			const auto drawSuiteRow = [&](std::size_t index)
			{
				const std::size_t row = index;
				suite.rows[row].resize(suite.columns.size());
				const bool failed = std::find(failedRows.begin(), failedRows.end(), static_cast<int>(row)) != failedRows.end();
				ImGui::TableNextRow();
				if (failed)
				{
					ImVec4 tint = ToVec4(theme.Get(Token::Error));
					tint.w = 0.22f;
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(tint));
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(tint));
				}
				ImGui::TableNextColumn();
				ImGui::PushID(static_cast<int>(row * 64 + 63));
				const std::string rowText = std::to_string(row + 1) + (failed ? "  " ICON_FA_XMARK : "");
				if (ImGui::Selectable((rowText + "##openRow").c_str(), false) && hasRun)
				{
					// The run of this row: the Run page shows it (its expectations with expected and actual values, its step log).
					resultRow = static_cast<int>(row);
					resultIndexShown = static_cast<std::size_t>(-1);
					page = 1;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(hasRun ? "Open the run of this row" : "Run the set to see this row's result");
				ImGui::PopID();
				for (std::size_t column = 0; column < suite.columns.size(); ++column)
				{
					ImGui::TableNextColumn();
					ImGui::PushID(static_cast<int>(row * 64 + column));
					InputString("##cell", suite.rows[row][column], "");
					ImGui::PopID();
				}
				ImGui::TableNextColumn();
				ImGui::PushID(static_cast<int>(row * 64 + 62));
				InputString("##rowName", suite.rowLabels[row], "");
				ImGui::PopID();
			};
			ClippedRows(suite.rows.size(), drawSuiteRow);
			ImGui::EndTable();
		}
		if (ChipButton(theme, ICON_FA_PLUS "  Row"))
		{
			suite.rows.push_back(std::vector<std::string>(suite.columns.size()));
			suite.rowLabels.resize(suite.rows.size());
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(suite.rows.empty());
		if (ChipButton(theme, ICON_FA_XMARK "  Last row"))
		{
			suite.rows.pop_back();
			suite.rowLabels.resize(suite.rows.size());
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_PLUS "  Column##addColumnMenuButton"))
			ImGui::OpenPopup("##addColumnMenu");
		if (ImGui::BeginPopup("##addColumnMenu"))
		{
			InputString("##newColumn", newColumnName, "Column name");
			ImGui::BeginDisabled(newColumnName.empty() || std::find(suite.columns.begin(), suite.columns.end(), newColumnName) != suite.columns.end());
			if (ChipButton(theme, "Add the column##addColumnConfirm"))
			{
				suite.columns.push_back(newColumnName);
				for (std::vector<std::string>& row : suite.rows)
					row.resize(suite.columns.size());
				newColumnName.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::EndPopup();
		}
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_WAND_MAGIC_SPARKLES "  Generate##generateRows"))
			ImGui::OpenPopup("##generateMenu");
		if (ImGui::BeginPopup("##generateMenu"))
		{
			SectionLabel(theme, "Fill rows for a column");
			InputString("##generateColumn", generateColumn, "Column (a new name makes an input column)", theme.metrics.Scaled(260.0f));
			SectionLabel(theme, "Range: start, stop, step (both ends included)");
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateStart", &generateStart, 0.0, 0.0, "%.6g");
			ImGui::SameLine();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateStop", &generateStop, 0.0, 0.0, "%.6g");
			ImGui::SameLine();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateStep", &generateStep, 0.0, 0.0, "%.6g");
			if (ChipButton(theme, "Add the range##generateRange"))
			{
				DataTable table = TableOf(suite);
				AddRowsFromRange(table, generateColumn, generateStart, generateStop, generateStep, generateProblem);
				if (generateProblem.empty())
					ApplyTable(suite, table);
			}
			SectionLabel(theme, "Edge values: min, max, zero and just outside");
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateMinimum", &generateMinimum, 0.0, 0.0, "%.6g");
			ImGui::SameLine();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateMaximum", &generateMaximum, 0.0, 0.0, "%.6g");
			ImGui::SameLine();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(80.0f));
			ImGui::InputDouble("##generateOutside", &generateOutside, 0.0, 0.0, "%.6g");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("How far outside the limits the negative rows go; 0 is a thousandth of the span");
			if (ChipButton(theme, "Add the edge values##generateEdges"))
			{
				DataTable table = TableOf(suite);
				const double outside = (generateOutside > 0.0) ? generateOutside : DefaultOutsideStep(generateMinimum, generateMaximum);
				AddRowsFromEdges(table, generateColumn, generateMinimum, generateMaximum, outside, generateProblem);
				if (generateProblem.empty())
					ApplyTable(suite, table);
			}
			TextDisabledWrapped("Edge rows fill the column expectedEnd (Done inside the limits, Error outside): an End state expectation of row.expectedEnd turns the outside rows into negative tests.");
			if (!generateProblem.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", generateProblem.c_str());
			ImGui::EndPopup();
		}
	}

	const TestRunResult* GUI_RedSquirrelTestEditor::ResultFor(const IntegrationSuite& suite, const std::string& testName) const
	{
		if (!engineView || engineView->set.name != suite.name)
			return nullptr;
		const TestRunResult* first = nullptr;
		const TestRunResult* failing = nullptr;
		for (const TestRunResult& result : engineView->run.results)
		{
			if (result.testName != testName)
				continue;
			if (resultRow >= 0)
			{
				if (result.unit.row == resultRow)
					return &result;
				continue;
			}
			first = (first == nullptr) ? &result : first;
			if (failing == nullptr && IsFailureState(result.state))
				failing = &result;
		}
		return ((failing != nullptr) ? failing : first);
	}

	namespace
	{
		// "Needs simulation on, X and Y homed": the precondition as one line.
		std::string PreconditionText(const TestPrecondition& precondition)
		{
			std::string text = precondition.simulationOn ? "Needs simulation on" : "Needs nothing about simulation";
			if (!precondition.homedAxes.empty())
				text += ", " + JoinList(precondition.homedAxes) + " homed";
			if (!precondition.config.empty())
				text += ", config " + precondition.config;
			return (text + ". A test whose precondition does not hold shows as not run, not as failed.");
		}

		// The fields of one expectation, for its kind; true when one changed.
		bool DrawExpectationFields(const RedSquirrelTheme& theme, TestExpectation& expectation)
		{
			bool changed = false;
			const float width = (std::max)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(8.0f));
			changed = InputString("##label", expectation.label, "Label (shown in the results)", width) || changed;
			switch (expectation.kind)
			{
			case ExpectationKind::EndState:
				changed = InputString("##endState", expectation.expected, "Ends in (empty: Done; Error for a negative test)", width) || changed;
				break;
			case ExpectationKind::AxisPosition:
				changed = InputString("##axis", expectation.subject, "Axis", width) || changed;
				changed = InputString("##position", expectation.expected, "Position (a number, or row.<column>)", width) || changed;
				changed = InputString("##tolerance", expectation.tolerance, "Tolerance (\xC2\xB1)", width) || changed;
				changed = InputString("##atStep", expectation.atStep, "At step (empty: at the end of the run)", width) || changed;
				break;
			case ExpectationKind::DataValue:
			{
				static const char* const operators[] = { "==", "!=", "<", "<=", ">", ">=", "range", "exists", "contains" };
				int operatorIndex = 0;
				for (int index = 0; index < static_cast<int>(IM_ARRAYSIZE(operators)); ++index)
					if (expectation.op == operators[index])
						operatorIndex = index;
				changed = InputString("##dataField", expectation.subject, "Object.field", width) || changed;
				ImGui::SetNextItemWidth(theme.metrics.Scaled(110.0f));
				if (ImGui::Combo("##operator", &operatorIndex, operators, static_cast<int>(IM_ARRAYSIZE(operators))))
				{
					expectation.op = operators[operatorIndex];
					changed = true;
				}
				if (expectation.op == "range")
				{
					changed = InputString("##minimum", expectation.minimum, "Minimum (empty: open)", width) || changed;
					changed = InputString("##maximum", expectation.maximum, "Maximum (empty: open)", width) || changed;
				}
				else if (expectation.op != "exists")
				{
					changed = InputString("##value", expectation.expected, "Value (or row.<column>)", width) || changed;
					changed = InputString("##valueTolerance", expectation.tolerance, "Tolerance (numbers only)", width) || changed;
				}
				break;
			}
			case ExpectationKind::LogClean:
				changed = ImGui::Checkbox("WARN lines fail too##noWarnings", &expectation.noWarnings) || changed;
				changed = InputList("##allow", expectation.allow, "Known lines to ignore, separated by commas", width) || changed;
				break;
			case ExpectationKind::NodePath:
				changed = InputString("##nodePath", expectation.subject, "Node path", width) || changed;
				changed = ImGui::Checkbox("Must be reached (off: must not be reached)##reached", &expectation.reached) || changed;
				break;
			case ExpectationKind::Timing:
				changed = InputString("##timingStep", expectation.subject, "Step (empty: the whole run)", width) || changed;
				changed = InputString("##timingMax", expectation.maximum, "Limit in ms (empty: the test's budget)", width) || changed;
				break;
			}
			return changed;
		}
	}

	void GUI_RedSquirrelTestEditor::DrawExpectations(const RedSquirrelTheme& theme, IntegrationSuite& suite, IntegrationTest& test, const TestCaseSpec& shown)
	{
		TestCaseSpec working = shown;
		bool changed = false;
		const TestRunResult* result = ResultFor(suite, test.name);
		if (!test.ownsExpectations)
			NoteWrapped(theme, icons::Note, "Read from the Assert steps of this test. Change anything here and the list becomes the test's own.");
		if (result != nullptr)
		{
			const Token tone = IsFailureState(result->state) ? Token::Error : (result->state == RunState::Passed ? Token::Success : Token::Warning);
			ImGui::TextColored(ToVec4(theme.Get(tone)), "Last run: %s%s%s", RunStateName(result->state), result->rowLabel.empty() ? "" : " \xC2\xB7 ", result->rowLabel.c_str());
			if (!result->detail.empty())
				TextDisabledWrapped("%s", ResultDetailText(result->detail).c_str());
		}
		// ---- Precondition
		SectionLabel(theme, "Precondition");
		changed = ImGui::Checkbox("Simulation on##preSimulation", &working.precondition.simulationOn) || changed;
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Axes homed first");
		ImGui::SameLine();
		changed = InputList("##preAxes", working.precondition.homedAxes, "X, Y") || changed;
		TextDisabledWrapped("%s", PreconditionText(working.precondition).c_str());
		// ---- What it runs
		SectionLabel(theme, "Runs");
		if (ImGui::RadioButton("APACE process##targetProcess", working.targetKind == TestTargetKind::Process))
		{
			working.targetKind = TestTargetKind::Process;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Run playbook##targetPlaybook", working.targetKind == TestTargetKind::Playbook))
		{
			working.targetKind = TestTargetKind::Playbook;
			changed = true;
			if (!playbookVersionsAsked)
				RefreshPlaybookVersions();
		}
		if (working.targetKind == TestTargetKind::Playbook)
		{
			// Only a Verified playbook can be a step: 3 green runs in simulation in a row and a person's approval, of this version.
			int notVerified = 0;
			if (ImGui::BeginCombo("##playbookTarget", working.target.empty() ? "Pick a Verified playbook" : working.target.c_str()))
			{
				for (const auto& [name, version] : playbookVersions)
				{
					if (!verified.IsVerified(name, version))
					{
						++notVerified;
						continue;
					}
					if (ImGui::Selectable(name.c_str(), name == working.target))
					{
						working.target = name;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			else
				for (const auto& [name, version] : playbookVersions)
					notVerified += verified.IsVerified(name, version) ? 0 : 1;
			if (notVerified > 0)
				TextDisabledWrapped("%d more playbooks are not Verified yet: they need 3 green runs in a row in simulation and a person's approval.", notVerified);
			if (!working.target.empty())
			{
				const auto version = playbookVersions.find(working.target);
				const VerifiedStatus status = verified.Status(working.target, version == playbookVersions.end() ? std::string() : version->second);
				if (!status.verified)
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s is not Verified (%s): this test will not run it.", working.target.c_str(), status.reason.c_str());
			}
		}
		else
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted("Process");
			ImGui::SameLine();
#ifdef REDSQUIRREL_WITH_APACE_LINK
			const std::string before = working.target;
			GUI_RedSquirrelApaceLink::Instance().DrawProcessProperty(theme, working.target);
			changed = changed || (before != working.target);
#else
			changed = InputString("##target", working.target, "Process name") || changed;
#endif
		}
		changed = ImGui::Checkbox("Once for every row of the data table##perRow", &working.perRow) || changed;
		ImGui::SetNextItemWidth(theme.metrics.Scaled(110.0f));
		changed = ImGui::InputInt("Budget in ms (0: baseline + 20 %)##budget", &working.budgetMilliseconds, 0, 0) || changed;
		working.budgetMilliseconds = (std::max)(0, working.budgetMilliseconds);
		if (test.baselineMilliseconds > 0)
			TextDisabledWrapped("Baseline %d ms, so the budget is %d ms.", test.baselineMilliseconds, EffectiveBudgetMilliseconds([&] { TestCaseSpec budgeted = working; budgeted.baselineMilliseconds = test.baselineMilliseconds; return budgeted; }()));
		// ---- Inputs
		SectionLabel(theme, "Inputs (written before the run, put back after it)");
		int removeInput = -1;
		const float inputWidth = (std::max)(theme.metrics.Scaled(50.0f), (ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(60.0f)) / 3.0f);
		for (std::size_t index = 0; index < working.inputs.size(); ++index)
		{
			ImGui::PushID(static_cast<int>(index));
			changed = InputString("##module", working.inputs[index].module, "Module", inputWidth) || changed;
			ImGui::SameLine();
			changed = InputString("##name", working.inputs[index].name, "Parameter", inputWidth) || changed;
			ImGui::SameLine();
			changed = InputString("##value", working.inputs[index].value, "Value or row.<column>", inputWidth) || changed;
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_XMARK "##removeInput"))
				removeInput = static_cast<int>(index);
			ImGui::PopID();
		}
		if (removeInput >= 0)
		{
			working.inputs.erase(working.inputs.begin() + removeInput);
			changed = true;
		}
		if (ChipButton(theme, ICON_FA_PLUS "  Input##addInput"))
		{
			working.inputs.push_back({ "Motion", "Target", "row.target" });
			changed = true;
		}
		// ---- Expectations
		SectionLabel(theme, "Expectations");
		if (working.expectations.empty())
			NoteWrapped(theme, icons::Tip, "No expectation yet: the test would pass whatever happens. Add one below.");
		int removeExpectation = -1;
		for (std::size_t index = 0; index < working.expectations.size(); ++index)
		{
			TestExpectation& expectation = working.expectations[index];
			ImGui::PushID(static_cast<int>(index));
			const ExpectationResult* verdict = nullptr;
			if (result != nullptr)
				for (const ExpectationResult& each : result->evaluation.results)
					if (each.index == index)
						verdict = &each;
			ImGui::AlignTextToFramePadding();
			if (verdict != nullptr)
			{
				const bool passed = (verdict->verdict == CheckVerdict::Pass);
				const bool failed = (verdict->verdict == CheckVerdict::Fail);
				ImGui::TextColored(ToVec4(theme.Get(passed ? Token::Success : failed ? Token::Error : Token::TextMuted)), "%s", passed ? icons::Ok : failed ? icons::Failed : ICON_FA_CIRCLE);
				ImGui::SameLine();
			}
			ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", ExpectationKindTitle(expectation.kind));
			ImGui::SameLine();
			ImGui::TextWrapped("%s", DescribeExpectation(expectation).c_str());
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_XMARK "##removeExpectation"))
				removeExpectation = static_cast<int>(index);
			ImGui::Indent(theme.metrics.Scaled(14.0f));
			changed = DrawExpectationFields(theme, expectation) || changed;
			if (verdict != nullptr)
			{
				if (verdict->verdict == CheckVerdict::Skipped)
					TextDisabledWrapped("Skipped: %s", ResultDetailText(verdict->detail).c_str());
				else
				{
					ImGui::TextColored(ToVec4(theme.Get(verdict->verdict == CheckVerdict::Pass ? Token::Success : Token::Error)), "expected %s \xC2\xB7 actual %s",
						verdict->expected.c_str(), verdict->actual.c_str());
					if (verdict->verdict == CheckVerdict::Fail && !verdict->detail.empty())
						TextDisabledWrapped("%s", verdict->detail.c_str());
				}
			}
			ImGui::Unindent(theme.metrics.Scaled(14.0f));
			ImGui::Spacing();
			ImGui::PopID();
		}
		if (removeExpectation >= 0)
		{
			working.expectations.erase(working.expectations.begin() + removeExpectation);
			changed = true;
		}
		if (ChipButton(theme, ICON_FA_PLUS "  Expectation##addExpectation"))
			ImGui::OpenPopup("##addExpectationMenu");
		if (ImGui::BeginPopup("##addExpectationMenu"))
		{
			for (const ExpectationKind kind : AllExpectationKinds())
				if (ImGui::MenuItem(ExpectationKindTitle(kind)))
				{
					working.expectations.push_back(NewExpectation(kind));
					changed = true;
				}
			ImGui::EndPopup();
		}
		if (changed)
		{
			test.spec = working;
			test.ownsExpectations = true;
		}
	}

	void GUI_RedSquirrelTestEditor::DrawPlans(const RedSquirrelTheme& theme, IntegrationSuite& suite)
	{
		NoteWrapped(theme, icons::Tip, "Setup runs before every test and Teardown after it, so no test depends on another. If Teardown cannot give back a clean state, "
			"the test is marked left APACE dirty and the next one waits until you decide.");
		ImGui::Checkbox("Run in a random order (shows tests that depend on each other)##shuffle", &suite.shuffle);
		const auto drawPlan = [&](const char* title, const char* planId, std::vector<PlanStep>& plan, const std::vector<PlanStep>& defaults)
		{
			ImGui::PushID(planId);
			ImGui::Spacing();
			SectionTitle(theme, title);
			int remove = -1;
			int moveUp = -1;
			int moveDown = -1;
			for (std::size_t index = 0; index < plan.size(); ++index)
			{
				PlanStep& step = plan[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("%zu", index + 1);
				ImGui::SameLine();
				ImGui::TextUnformatted(PlanStepTitle(step.kind).c_str());
				if (step.kind == PlanStepKind::HomeAxes)
				{
					ImGui::SameLine();
					InputList("##homeAxes", step.axes, "axes (empty: the test's)", theme.metrics.Scaled(150.0f));
				}
				ImGui::SameLine();
				ImGui::BeginDisabled(index == 0);
				if (ChipButton(theme, ICON_FA_ARROW_UP "##up"))
					moveUp = static_cast<int>(index);
				ImGui::EndDisabled();
				ImGui::SameLine(0.0f, 2.0f);
				ImGui::BeginDisabled(index + 1 == plan.size());
				if (ChipButton(theme, ICON_FA_ARROW_DOWN "##down"))
					moveDown = static_cast<int>(index);
				ImGui::EndDisabled();
				ImGui::SameLine(0.0f, 2.0f);
				if (ChipButton(theme, ICON_FA_XMARK "##remove"))
					remove = static_cast<int>(index);
				ImGui::PopID();
			}
			if (moveUp > 0)
				std::swap(plan[static_cast<std::size_t>(moveUp)], plan[static_cast<std::size_t>(moveUp - 1)]);
			if (moveDown >= 0)
				std::swap(plan[static_cast<std::size_t>(moveDown)], plan[static_cast<std::size_t>(moveDown + 1)]);
			if (remove >= 0)
				plan.erase(plan.begin() + remove);
			if (ChipButton(theme, ICON_FA_PLUS "  Step##addStep"))
				ImGui::OpenPopup("##addStepMenu");
			if (ImGui::BeginPopup("##addStepMenu"))
			{
				for (const PlanStepKind kind : AllPlanStepKinds())
					if (ImGui::MenuItem(PlanStepTitle(kind).c_str()))
					{
						PlanStep added;
						added.kind = kind;
						plan.push_back(added);
					}
				ImGui::EndPopup();
			}
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_ROTATE_LEFT "  Default steps##resetPlan"))
				plan = defaults;
			ImGui::PopID();
		};
		drawPlan("Setup · before every test", "setupPlan", suite.setup, DefaultSetupPlan());
		drawPlan("Teardown · after every test", "teardownPlan", suite.teardown, DefaultTeardownPlan());
	}

	void GUI_RedSquirrelTestEditor::DrawInspector(const RedSquirrelTheme& theme, IntegrationTest& test)
	{
		SectionTitle(theme, "Inspector");
		ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", test.name.c_str());
		std::string tags;
		for (const std::string& tag : test.tags)
			tags += "#" + tag + "  ";
		if (!tags.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", tags.c_str());
		ImGui::Spacing();
		// The node picked on the canvas. Above "More" only what a person needs: what the step does, its inputs, the expected
		// result and the last result with its time. The flow editor's own settings and the keyword steps sit under "More".
		std::string pickedName;
		FlowNode* pickedFlowNode = nullptr;
		const bool hasTestFlow = testFlow && testFlow->HasFlow();
		if (hasTestFlow)
		{
			pickedFlowNode = testFlow->Graph()->Find(testFlow->SelectedNode());
			if (pickedFlowNode != nullptr)
				pickedName = pickedFlowNode->name;
		}
		const auto match = std::find_if(test.nodes.begin(), test.nodes.end(), [&](const IntegrationNode& each) { return !pickedName.empty() && each.text == pickedName; });
		if (match == test.nodes.end())
		{
			NoteWrapped(theme, icons::Tip, "Pick a step on the canvas to see what it does, its inputs, the expected result and how it ended last time.");
#ifdef REDSQUIRREL_WITH_APACE_LINK
			// With no step picked, a test that runs an APACE process still shows which one, ready to change.
			for (IntegrationNode& node : test.nodes)
				for (auto& property : node.properties)
					if (property.first == "Process")
						GUI_RedSquirrelApaceLink::Instance().DrawProcessProperty(theme, property.second);
#endif
		}
		else
		{
			const IntegrationNode& shownNode = *match;
			const int shownIndex = static_cast<int>(match - test.nodes.begin());
			SectionLabel(theme, "What it does");
			ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", KindIcon(shownNode.kind));
			ImGui::SameLine();
			ImGui::TextWrapped("%s · %s", shownNode.kind.c_str(), shownNode.text.c_str());
			SectionLabel(theme, "Inputs");
			if (shownNode.properties.empty())
				TextDisabledWrapped("None.");
#ifdef REDSQUIRREL_WITH_APACE_LINK
			// The process a Call step runs through the link: picked from APACE's list, or typed.
			for (auto& property : test.nodes[static_cast<std::size_t>(shownIndex)].properties)
				if (property.first == "Process")
					GUI_RedSquirrelApaceLink::Instance().DrawProcessProperty(theme, property.second);
#endif
			for (const auto& [key, value] : shownNode.properties)
			{
#ifdef REDSQUIRREL_WITH_APACE_LINK
				if (key == "Process")
					continue;   // drawn above, as a dropdown
#endif
				ImGui::BulletText("%s: %s", key.c_str(), value.c_str());
			}
			SectionLabel(theme, "Expected result");
			if (shownNode.kind == "Assert")
				ImGui::TextWrapped("%s", shownNode.text.c_str());
			else if (shownNode.kind == "WaitEvent")
				ImGui::TextWrapped("%s within %s", PropertyOf(shownNode, "Event").empty() ? "The event arrives" : (PropertyOf(shownNode, "Event") + " arrives").c_str(),
					PropertyOf(shownNode, "Timeout").empty() ? "the timeout" : PropertyOf(shownNode, "Timeout").c_str());
			else if (shownNode.kind == "Setup")
				ImGui::TextWrapped("The machine is ready for the test.");
			else if (shownNode.kind == "Teardown")
				ImGui::TextWrapped("The machine is left clean.");
			else
				ImGui::TextWrapped("The step completes without an error.");
			SectionLabel(theme, "Last result");
			const RunStep* last = nullptr;
			if (hasRun)
				for (const RunStep& each : current.steps)
					if (each.suite == suiteIndex && each.test == testIndex && each.node == shownIndex)
						last = &each;
			if (last == nullptr)
				TextDisabledWrapped("Not run yet.");
			else
			{
				if (last->result == "pass" || last->result == "fail")
				{
					ImGui::TextColored(ToVec4(theme.Get(StatusTone(last->result))), "%s", last->result == "pass" ? icons::Ok : icons::Failed);
					ImGui::SameLine();
				}
				ImGui::TextWrapped("%s · %d ms · %s", last->result.c_str(), last->milliseconds, current.label.c_str());
			}
		}
		ImGui::Spacing();
		if (!ImGui::CollapsingHeader("More"))
			return;
		if (hasTestFlow)
			testFlow->DrawNodeSettings(theme);
		if (match == test.nodes.end())
		{
			ImGui::Spacing();
			NoteWrapped(theme, icons::Note, "Changes are kept as a draft playbook of yours (Playbooks > Tests). Undo all edits drops them.");
			return;
		}
		nodeIndex = static_cast<int>(match - test.nodes.begin());
		IntegrationNode& node = *match;
		if (node.kind == "Call")
		{
			ImGui::Spacing();
			SectionTitle(theme, "Keyword steps");
			if (node.steps.empty())
				NoteWrapped(theme, icons::Tip, "One verb. Add steps to make it a keyword that runs them in order.");
			int remove = -1;
			int moveUp = -1;
			int moveDown = -1;
			const float buttons = theme.metrics.Scaled(118.0f);
			for (std::size_t index = 0; index < node.steps.size(); ++index)
			{
				IntegrationStep& step = node.steps[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("%zu", index + 1);
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", step.action.c_str());
				ImGui::SameLine(theme.metrics.Scaled(72.0f));
				InputString("##stepValue", step.value, "", (std::max)(theme.metrics.Scaled(60.0f), ImGui::GetContentRegionAvail().x - buttons));
				ImGui::SameLine();
				ImGui::BeginDisabled(index == 0);
				if (ChipButton(theme, ICON_FA_ARROW_UP "##up"))
					moveUp = static_cast<int>(index);
				ImGui::EndDisabled();
				ImGui::SameLine(0.0f, 2.0f);
				ImGui::BeginDisabled(index + 1 == node.steps.size());
				if (ChipButton(theme, ICON_FA_ARROW_DOWN "##down"))
					moveDown = static_cast<int>(index);
				ImGui::EndDisabled();
				ImGui::SameLine(0.0f, 2.0f);
				if (ChipButton(theme, ICON_FA_XMARK "##remove"))
					remove = static_cast<int>(index);
				ImGui::PopID();
			}
			if (moveUp > 0)
				std::swap(node.steps[static_cast<std::size_t>(moveUp)], node.steps[static_cast<std::size_t>(moveUp - 1)]);
			if (moveDown >= 0)
				std::swap(node.steps[static_cast<std::size_t>(moveDown)], node.steps[static_cast<std::size_t>(moveDown + 1)]);
			if (remove >= 0)
				node.steps.erase(node.steps.begin() + remove);
			if (ChipButton(theme, ICON_FA_PLUS "  Step"))
				node.steps.push_back({ node.steps.empty() ? "Call" : "Log", node.steps.empty() ? node.text : "mark" });
			ImGui::Spacing();
			SectionTitle(theme, "Covers");
			bool any = false;
			for (const IntegrationVerb& verb : verbs)
				if (node.text.find(verb.name) != std::string::npos)
				{
					ImGui::BulletText("%s · %s", verb.handler.c_str(), verb.file.c_str());
					any = true;
				}
			if (!any)
				NoteWrapped(theme, icons::Note, "No verb of the catalogue in this call.");
		}
		if (pickedFlowNode != nullptr && node.kind == "Call" && !node.steps.empty())
		{
			// The call's hook line follows its keyword steps.
			std::string line;
			for (const IntegrationStep& step : node.steps)
				line += (line.empty() ? "" : "; ") + step.action + " " + step.value;
			SetProperty(*pickedFlowNode, "line", line);
		}
		ImGui::Spacing();
		NoteWrapped(theme, icons::Note, "Changes are kept as a draft playbook of yours (Playbooks > Tests). Undo all edits drops them.");
	}

	void GUI_RedSquirrelTestEditor::DrawRunBar(const RedSquirrelTheme& theme)
	{
		const float runBarTop = ImGui::GetCursorPosY();
		ImGui::Spacing();
		if (!BeginFlatCard(theme, "##runBar"))
		{
			EndFlatCard();
			runBarNeeds = ImGui::GetCursorPosY() - runBarTop;
			return;
		}
		IntegrationTest* test = Selected();
		const IntegrationSuite& suite = suites[static_cast<std::size_t>(suiteIndex)];
		std::string tag = Lower(tagFilter);
		if (tag.rfind("tag:", 0) == 0)
			tag = tag.substr(4);
		if (!tag.empty() && tag[0] == '#')
			tag = tag.substr(1);
		if (tag.empty() && test != nullptr && !test->tags.empty())
			tag = test->tags.front();
		std::vector<std::pair<int, int>> tagged;
		std::vector<std::pair<int, int>> whole;
		for (std::size_t suiteAt = 0; suiteAt < suites.size(); ++suiteAt)
			for (std::size_t testAt = 0; testAt < suites[suiteAt].tests.size(); ++testAt)
			{
				for (const std::string& each : suites[suiteAt].tests[testAt].tags)
					if (!tag.empty() && Lower(each) == tag)
					{
						tagged.push_back({ static_cast<int>(suiteAt), static_cast<int>(testAt) });
						break;
					}
				if (static_cast<int>(suiteAt) == suiteIndex)
					whole.push_back({ static_cast<int>(suiteAt), static_cast<int>(testAt) });
			}
		const std::vector<std::pair<int, int>> affected = Affected();
		const bool busy = hasRun && !current.finished;
		ImGui::BeginDisabled(busy);
		if (ChipButton(theme, ICON_FA_PLAY "  Run selected") && test != nullptr)
			StartRun({ { suiteIndex, testIndex } }, "selected · " + test->name);
		// The chips of this row wrap when the card is narrow (a chip is its words and three spaces on each side).
		const auto chipWidth = [&](const std::string& label) { return (ImGui::CalcTextSize(label.c_str(), nullptr, true).x + theme.metrics.Space(3) * 2.0f); };
		SameLineIfRoom(chipWidth("Run tag #" + tag + " · " + std::to_string(tagged.size())));
		ImGui::BeginDisabled(tagged.empty());
		if (ChipButton(theme, ("Run tag #" + tag + " · " + std::to_string(tagged.size()) + "##runTag").c_str()))
			StartRun(tagged, "tag #" + tag);
		ImGui::EndDisabled();
		SameLineIfRoom(chipWidth("Run suite · " + std::to_string(whole.size())));
		if (ChipButton(theme, ("Run suite · " + std::to_string(whole.size()) + "##runSuite").c_str()))
			StartRun(whole, "suite " + suite.name);
		SameLineIfRoom(chipWidth("Run affected by change · " + std::to_string(affected.size())));
		ImGui::BeginDisabled(affected.empty());
		if (ChipButton(theme, ("Run affected by change · " + std::to_string(affected.size()) + "##runAffected").c_str()))
			StartRun(affected, "affected by " + branch);
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Tests whose handlers are in the files %s changes (from its review under PR)", branch.empty() ? "the branch" : branch.c_str());
		ImGui::EndDisabled();
		SameLineIfRoom(chipWidth(ICON_FA_FOLDER_OPEN "  Open the suites"));
#ifdef REDSQUIRREL_WITH_TESTBENCH
		const FeatureState benchState{ true, "" };
#else
		const FeatureState benchState{ false, kTestBenchNotInBuild };   // greyed with the reason: the Tests window is not built
#endif
		BeginGreyed(benchState);
		if (ChipButton(theme, ICON_FA_FOLDER_OPEN "  Open the suites") && openTestBench && benchState.allowed)
			openTestBench();
		if (benchState.allowed && ImGui::IsItemHovered())
			ImGui::SetTooltip("TestBench: the suites, runs and statistics as they are today");
		EndGreyed(benchState);
		if (busy)
		{
			const float fraction = runQueue.empty() ? static_cast<float>((std::min)(1.0, (ImGui::GetTime() - current.startedAt) / 1.6))
				: static_cast<float>(runQueueAt) / static_cast<float>(runQueue.size());
			ThinProgress(theme, fraction, "");
		}
		DrawDirtyBanner(theme);
		if (!notice.empty())
			TextColoredWrapped(ToVec4(theme.Get(noticeWarns ? Token::Warning : Token::TextMuted)), "%s", notice.c_str());
#ifdef REDSQUIRREL_WITH_APACE_LINK
		else if (mode == 1)
			NoteWrapped(theme, icons::Note, "APACE (simulation): the expectations are checked against APACE in simulation. Messages this APACE does not have yet are skipped.");
#else
		else if (mode == 1)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_HAND "  Real: runs need the APACE hook (0.10); every motion step would wait for an Approval.");
#endif
#ifdef REDSQUIRREL_WITH_APACE_LINK
		else if (mode == 2)
			NoteWrapped(theme, icons::Note, "Link: each test runs its APACE process through the link, in simulation only. A refused precondition stops the suite.");
#endif
		else
			NoteWrapped(theme, icons::Note, "Sim: the run is simulated on stub data and never touches a machine.");
		EndFlatCard();
		runBarNeeds = ImGui::GetCursorPosY() - runBarTop;
	}

	struct GUI_RedSquirrelTestEditor::PlanCache
	{
		std::string key;
		RunRecord plan;
	};

	void GUI_RedSquirrelTestEditor::DrawRun(const RedSquirrelTheme& theme)
	{
		RunRecord plan;
		const RunRecord* run = nullptr;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		const bool realPlan = false;   // no Real in the link build: mode 1 runs the engine against APACE
#else
		const bool realPlan = (mode == 1);
#endif
		if (realPlan)
		{
			// Real: the plan of the selected suite with its Approvals; nothing runs until the hook is there.
			std::vector<std::pair<int, int>> whole;
			if (!suites.empty())
				for (std::size_t testAt = 0; testAt < suites[static_cast<std::size_t>(suiteIndex)].tests.size(); ++testAt)
					whole.push_back({ suiteIndex, static_cast<int>(testAt) });
			std::string key = std::to_string(suiteIndex);
			if (!suites.empty())
				for (const IntegrationTest& test : suites[static_cast<std::size_t>(suiteIndex)].tests)
					key += "|" + test.name + ":" + std::to_string(test.nodes.size()) + ":" + std::to_string(test.verbs.size()) + ":" + test.status;
			if (!realPlanCache)
				realPlanCache = std::make_shared<PlanCache>();
			if (realPlanCache->key != key)
			{
				realPlanCache->plan = Plan(whole, "suite " + (suites.empty() ? std::string() : suites[static_cast<std::size_t>(suiteIndex)].name), true);
				realPlanCache->key = key;
			}
			plan = realPlanCache->plan;
			run = &plan;
			TitleText(theme, "Plan for Real");
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_HAND "  Real runs need the APACE hook (0.10). Nothing ran: this is the plan of %s, "
				"with an Approval before every motion step. Sim never asks.", plan.label.c_str());
		}
		else if (!hasRun)
		{
			TitleText(theme, "Run");
			NoteWrapped(theme, icons::Note, "No run yet. Run a test, a tag or the suite from the Editor; in Sim the run is simulated on stub data.");
			if (ChipButton(theme, ICON_FA_PLAY "  Run the suite (Sim)") && !suites.empty())
			{
				std::vector<std::pair<int, int>> whole;
				for (std::size_t testAt = 0; testAt < suites[static_cast<std::size_t>(suiteIndex)].tests.size(); ++testAt)
					whole.push_back({ suiteIndex, static_cast<int>(testAt) });
				StartRun(whole, "suite " + suites[static_cast<std::size_t>(suiteIndex)].name);
			}
			return;
		}
		else
		{
			run = &current;
			int passed = 0;
			int failed = 0;
			for (const auto& [suiteAt, testAt] : current.tests)
			{
				const std::string& status = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)].status;
				passed += status == "pass";
				failed += status == "fail";
			}
			const int pending = static_cast<int>(current.tests.size()) - passed - failed;
			TitleText(theme, ("Run #" + std::to_string(current.number) + (current.link ? " · Link" : " · Sim")).c_str());
			std::string line = current.label + " · " + std::to_string(current.tests.size()) + (current.tests.size() == 1 ? " test · " : " tests · ") + std::to_string(passed) + " pass · " + std::to_string(failed) +
				" fail · " + std::to_string(pending) + " pending";
			if (current.finished)
			{
				char seconds[32];
				std::snprintf(seconds, sizeof(seconds), " · %.1f s", current.seconds);
				line += seconds;
			}
			TextDisabledWrapped("%s", line.c_str());
			ImGui::Checkbox("Compare to baseline", &compareBaseline);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("The timing next to a baseline run (stub numbers until runs are stored)");
			ImGui::SameLine();
			ImGui::BeginDisabled(!current.finished);
			if (ChipButton(theme, ICON_FA_FLAG "  Make this run the baseline##makeBaseline"))
				MakeRunTheBaseline();
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Keep this run's time of every test as its baseline: a test without a budget of its own may then take that time plus 20 %%");
			DrawDirtyBanner(theme);
		}
		const float total = ImGui::GetContentRegionAvail().x;
		const float logWidth = (std::max)(theme.metrics.Scaled(360.0f), total * 0.52f);
		std::size_t visible = run->steps.size();
		if (!run->real && !run->finished)
			visible = static_cast<std::size_t>(static_cast<double>(run->steps.size()) * (std::min)(1.0, (ImGui::GetTime() - run->startedAt) / 1.6));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(10.0f), theme.metrics.Scaled(8.0f)));
		if (ImGui::BeginChild("##runLog", ImVec2(logWidth, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			SectionTitle(theme, run->real ? "Planned steps" : "Step log");
			int elapsed = 0;
			for (std::size_t index = 0; index < visible; ++index)
			{
				const RunStep& step = run->steps[index];
				elapsed += step.milliseconds;
				ImGui::PushID(static_cast<int>(index));
				if (step.result == "approval")
				{
					ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_HAND "  Approval needed · %s", step.text.c_str());
					ImGui::Indent(theme.metrics.Scaled(22.0f));
					ImGui::BeginDisabled();
					ChipButton(theme, "Approve this step");
					ImGui::SameLine();
					ChipButton(theme, "Skip test");
					ImGui::EndDisabled();
					ImGui::Unindent(theme.metrics.Scaled(22.0f));
				}
				else if (step.node < 0 && step.result == "info")
				{
					ImGui::Spacing();
					ImGui::TextUnformatted((ICON_FA_FLASK "  " + step.text).c_str());
				}
				else
				{
					ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%02d:%06.3f", elapsed / 60000, (elapsed % 60000) / 1000.0);
					ImGui::SameLine();
					const char* icon = step.result == "pass" ? icons::Ok : step.result == "fail" ? icons::Failed : ICON_FA_CIRCLE;
					ImGui::TextColored(ToVec4(theme.Get(StatusTone(step.result))), "%s", icon);
					ImGui::SameLine();
					// The kind of step the line comes from.
					if (step.suite >= 0 && step.test >= 0 && step.node >= 0)
					{
						const IntegrationTest& source = suites[static_cast<std::size_t>(step.suite)].tests[static_cast<std::size_t>(step.test)];
						if (static_cast<std::size_t>(step.node) < source.nodes.size())
						{
							ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", KindIcon(source.nodes[static_cast<std::size_t>(step.node)].kind));
							ImGui::SameLine();
						}
					}
#ifdef REDSQUIRREL_WITH_APACE_LINK
					// A failed step of a Link run leads to its node: the test opens in the editor with the node picked and in view.
					if (run->link && step.result == "fail" && step.node >= 0 && step.suite >= 0 && step.test >= 0
						&& static_cast<std::size_t>(step.node) < suites[static_cast<std::size_t>(step.suite)].tests[static_cast<std::size_t>(step.test)].nodes.size())
					{
						if (MotionSelectable((step.text + "##linkFailStep").c_str()))
						{
							suiteIndex = step.suite;
							testIndex = step.test;
							page = 0;
							centreTab = 0;
							revealStep = suites[static_cast<std::size_t>(step.suite)].tests[static_cast<std::size_t>(step.test)].nodes[static_cast<std::size_t>(step.node)].text;
							revealUntil = ImGui::GetTime() + 0.6;
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("Show this step on the canvas");
					}
					else
#endif
					if (step.milliseconds > 1)
						ImGui::Text("%s · %d ms", step.text.c_str(), step.milliseconds);
					else
						ImGui::TextUnformatted(step.text.c_str());
				}
				ImGui::PopID();
			}
			if (visible < run->steps.size())
				TextDisabledWrapped(ICON_FA_SPINNER "  running...");
			const bool engineShown = engineView && engineSuite >= 0 && engineSuite < static_cast<int>(suites.size())
				&& engineView->set.name == suites[static_cast<std::size_t>(engineSuite)].name;
			if (engineShown)
			{
				// The run picked in the results matrix (or the first failing one): its expectations with expected and actual values, and its engine log.
				const TestRunResult* picked = nullptr;
				if (resultIndexShown < engineView->run.results.size())
					picked = &engineView->run.results[resultIndexShown];
				for (const TestRunResult& each : engineView->run.results)
					if (picked == nullptr && ((resultRow >= 0 && each.unit.row == resultRow && IsFailureState(each.state)) || (resultRow < 0 && IsFailureState(each.state))))
						picked = &each;
				if (picked == nullptr && resultRow >= 0)
					for (const TestRunResult& each : engineView->run.results)
						if (picked == nullptr && each.unit.row == resultRow)
							picked = &each;
				if (picked != nullptr)
					DrawEngineRunDetail(theme, *picked);
			}
		}
		ImGui::EndChild();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(12.0f));
		if (ImGui::BeginChild("##runSide", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			// The grid: a row per test, a column per axis it moves; pass, fail, still running or not applicable.
			SectionTitle(theme, "Results · test × axis");
			std::vector<std::string> axes;
			for (const RunStep& step : run->steps)
				if (!step.axis.empty() && std::find(axes.begin(), axes.end(), step.axis) == axes.end())
					axes.push_back(step.axis);
			if (axes.empty())
				EmptyState(theme, icons::Parts, "No axis in these tests.");
			else if (ImGui::BeginTable("##resultsGrid", static_cast<int>(axes.size()) + 1, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthStretch);
				for (const std::string& axis : axes)
					ImGui::TableSetupColumn(axis.c_str(), ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(40.0f));
				ImGui::TableHeadersRow();
				for (const auto& [suiteAt, testAt] : run->tests)
				{
					const IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(test.name.c_str());
					for (const std::string& axis : axes)
					{
						ImGui::TableNextColumn();
						bool uses = false;
						for (const IntegrationNode& node : test.nodes)
							uses = uses || node.axis == axis;
						if (!uses)
							ImGui::TextDisabled("—");
						else if (run->real)
							ImGui::TextDisabled(ICON_FA_CIRCLE);
						else if (test.status == "pass")
							ImGui::TextColored(ToVec4(theme.Get(Token::Success)), "%s", icons::Ok);
						else if (test.status == "fail")
							ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "%s", icons::Failed);
						else
							ImGui::TextColored(ToVec4(theme.Get(Token::Info)), "...");
					}
				}
				ImGui::EndTable();
			}
			DrawEngineResults(theme);
			ImGui::Spacing();
			SectionTitle(theme, compareBaseline && !run->real ? "Timing · per step, against the baseline" : "Timing · per step");
			DrawTiming(theme, *run);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
	}

	EnginePlaybooks GUI_RedSquirrelTestEditor::PlaybooksForRun() const
	{
		EnginePlaybooks playbooks;
		playbooks.verified = verified;
		playbooks.versions = playbookVersions;
		return playbooks;
	}

	void GUI_RedSquirrelTestEditor::SaveVerified()
	{
		UserDataStore::Instance().SetAt("test-suites", { "verified" }, verified.ToJson());
	}

	// The current version of every playbook of yours and the team's, read off the UI thread: what "Run playbook" may offer is decided by it.
	void GUI_RedSquirrelTestEditor::RefreshPlaybookVersions()
	{
		if (session == nullptr || !session->IsOpen())
			return;
		playbookVersionsAsked = true;
		std::vector<std::pair<std::string, std::filesystem::path>> entries;
		for (const FlowEntry& entry : session->Flows())
			if (entry.origin != FlowOrigin::BuiltIn && !entry.file.empty())
				entries.push_back({ entry.name, entry.file });
		const FlowRegistry* registry = &session->FlowFiles().Registry();
		UiBackground::Instance().Post([this, entries = std::move(entries), registry]()
		{
			std::map<std::string, std::string> versions;
			for (const auto& [name, file] : entries)
			{
				std::ifstream stream(file, std::ios::binary);
				std::ostringstream text;
				text << stream.rdbuf();
				const LoadedFlow loaded = FlowFromXml(*registry, text.str());
				if (loaded.flow)
					versions[name] = PlaybookVersionOf(FlowToXml(*loaded.flow));
			}
			UiBackground::Instance().ToUi([this, versions = std::move(versions)]()
			{
				for (const auto& [name, version] : versions)
					playbookVersions[name] = version;
			});
		});
	}

	// "Show as playbook": the set as playbooks of yours (the set, its Setup and its Teardown), written off the UI thread, then opened in Playbooks.
	void GUI_RedSquirrelTestEditor::ShowAsPlaybook(IntegrationSuite& suite)
	{
		if (session == nullptr || !session->IsOpen())
		{
			notice = "Open a repository first: the playbook is kept with your playbooks.";
			noticeWarns = true;
			return;
		}
		const TestSetSpec set = EngineSetFromSuiteJson(SuiteToJson(suite), {});
		TestSetPlaybook built = BuildPlaybook(session->FlowFiles().Registry(), set);
		if (!built.main)
		{
			notice = built.notes.empty() ? std::string("The test set could not be shown as a playbook.") : built.notes.front();
			noticeWarns = true;
			return;
		}
		ShownPlaybook shown;
		shown.main = built.main->name;
		std::vector<FlowLibrary::SavePlan> plans;
		const auto plan = [&](FlowGraph* graph, std::string& name, std::filesystem::path& file, std::string& text)
		{
			if (graph == nullptr)
				return true;
			graph->section = "Tests";
			FlowLibrary::SavePlan made = session->FlowFiles().PlanSave(*graph, FlowOrigin::Personal);
			if (!made.problem.empty())
			{
				notice = made.problem;
				noticeWarns = true;
				return false;
			}
			name = graph->name;
			file = made.file;
			text = made.xml;
			plans.push_back(std::move(made));
			return true;
		};
		if (!plan(built.main.get(), shown.main, shown.mainFile, shown.mainText) || !plan(built.setup.get(), shown.setup, shown.setupFile, shown.setupText)
			|| !plan(built.teardown.get(), shown.teardown, shown.teardownFile, shown.teardownText))
			return;
		playbookVersions[shown.main] = PlaybookVersionOf(FlowToXml(*built.main));
		shownPlaybooks[suite.name] = shown;
		const std::string mainName = shown.main;
		UiBackground::Instance().Post([this, plans = std::move(plans), mainName]()
		{
			std::string problem;
			for (const FlowLibrary::SavePlan& each : plans)
			{
				const std::string written = FlowLibrary::WriteSave(each);
				if (problem.empty())
					problem = written;
			}
			UiBackground::Instance().ToUi([this, problem, mainName]()
			{
				notice = problem.empty() ? "The playbook \"" + mainName + "\" is open in Playbooks. Save it there and the test set follows." : problem;
				noticeWarns = !problem.empty();
				if (problem.empty() && openPlaybook)
					openPlaybook(mainName);
			});
		});
	}

	// The playbooks of the sets shown in Playbooks are looked at once in a while (off the UI thread); a file that changed is read back into its set.
	void GUI_RedSquirrelTestEditor::PollPlaybookReadBack(double now)
	{
		if (shownPlaybooks.empty() || playbookPollBusy || now - playbookPolledAt < 1.5)
			return;
		playbookPolledAt = now;
		playbookPollBusy = true;
		std::vector<std::pair<std::string, ShownPlaybook>> items(shownPlaybooks.begin(), shownPlaybooks.end());
		UiBackground::Instance().Post([this, items = std::move(items)]()
		{
			const auto read = [](const std::filesystem::path& file)
			{
				if (file.empty())
					return std::string();
				std::ifstream stream(file, std::ios::binary);
				std::ostringstream text;
				text << stream.rdbuf();
				return text.str();
			};
			struct Read
			{
				std::string suite;
				std::string mainText;
				std::string setupText;
				std::string teardownText;
			};
			std::vector<Read> reads;
			for (const auto& [suiteName, shown] : items)
				reads.push_back({ suiteName, read(shown.mainFile), read(shown.setupFile), read(shown.teardownFile) });
			UiBackground::Instance().ToUi([this, reads = std::move(reads)]()
			{
				playbookPollBusy = false;
				for (const Read& each : reads)
					ReadPlaybookBack(each.suite, each.mainText, each.setupText, each.teardownText);
			});
		});
	}

	void GUI_RedSquirrelTestEditor::ReadPlaybookBack(const std::string& suiteName, const std::string& mainText, const std::string& setupText, const std::string& teardownText)
	{
		const auto shownAt = shownPlaybooks.find(suiteName);
		if (shownAt == shownPlaybooks.end() || mainText.empty() || session == nullptr || !session->IsOpen())
			return;
		ShownPlaybook& shown = shownAt->second;
		if (mainText == shown.mainText && setupText == shown.setupText && teardownText == shown.teardownText)
			return;
		shown.mainText = mainText;
		shown.setupText = setupText;
		shown.teardownText = teardownText;
		const auto suiteAt = std::find_if(suites.begin(), suites.end(), [&suiteName](const IntegrationSuite& suite) { return (suite.name == suiteName); });
		if (suiteAt == suites.end())
			return;
		const FlowRegistry& registry = session->FlowFiles().Registry();
		LoadedFlow main = FlowFromXml(registry, mainText);
		if (!main.flow)
		{
			notice = "The playbook could not be read back; the test set is as it was.";
			noticeWarns = true;
			return;
		}
		LoadedFlow setup;
		LoadedFlow teardown;
		if (!setupText.empty())
			setup = FlowFromXml(registry, setupText);
		if (!teardownText.empty())
			teardown = FlowFromXml(registry, teardownText);
		std::vector<std::string> notes;
		const TestSetSpec set = ReadPlaybook(*main.flow, setup.flow.get(), teardown.flow.get(), &notes);
		if (set.tests.empty())
		{
			notice = notes.empty() ? std::string("The playbook has no test set in it; the test set is as it was.") : notes.front();
			noticeWarns = true;
			return;
		}
		MergePlaybookSet(*suiteAt, set);
		playbookVersions[shown.main] = PlaybookVersionOf(FlowToXml(*main.flow));
		notice = "Read the playbook back into the test set: " + std::to_string(set.tests.size()) + (set.tests.size() == 1 ? " test" : " tests") + ".";
		noticeWarns = false;
	}

	// Every whole-set run in simulation that ended green or not counts toward the Verified rule of the set's playbook.
	void GUI_RedSquirrelTestEditor::RecordPlaybookRun(const IntegrationSuite& suite, const EngineRunView& view)
	{
		if (session == nullptr || !session->IsOpen() || view.stopped || view.run.results.empty())
			return;
		const TestSetPlaybook built = BuildPlaybook(session->FlowFiles().Registry(), view.set);
		if (!built.main)
			return;
		const std::string name = PlaybookName(view.set);
		const std::string version = PlaybookVersionOf(FlowToXml(*built.main));
		bool green = true;
		for (const TestRunResult& result : view.run.results)
			green = green && (result.state == RunState::Passed);
		PlaybookRun run;
		run.version = version;
		run.green = green;
		run.simulation = true;
		run.at = LocalTimeText();
		verified.RecordRun(name, run);
		playbookVersions[name] = version;
		SaveVerified();
		(void)suite;
	}

	// Show as playbook, the Verified badge of the set's playbook and Approve.
	void GUI_RedSquirrelTestEditor::DrawPlaybookBar(const RedSquirrelTheme& theme, IntegrationSuite& suite)
	{
		if (ChipButton(theme, ICON_FA_DIAGRAM_PROJECT "  Show as playbook##showAsPlaybook"))
			ShowAsPlaybook(suite);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("The test set as a playbook of your own (Setup, one loop over the rows, Teardown). Save it in Playbooks and the set follows.");
		const auto shownAt = shownPlaybooks.find(suite.name);
		if (shownAt == shownPlaybooks.end())
			return;
		ImGui::SameLine();
		const std::string& name = shownAt->second.main;
		const auto version = playbookVersions.find(name);
		const VerifiedStatus status = verified.Status(name, version == playbookVersions.end() ? std::string() : version->second);
		if (status.verified)
			StatusChip(theme, "Verified##playbookVerified", Token::Success);
		else
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Not verified \xC2\xB7 %s", status.reason.c_str());
			ImGui::SameLine();
			ImGui::BeginDisabled(status.greenInARow < VerifiedPlaybooks::kGreenRunsNeeded || status.approved);
			if (ChipButton(theme, "Approve this version##approvePlaybook"))
			{
#ifdef _MSC_VER
#pragma warning(suppress : 4996)   // getenv: read only
#endif
				const char* person = std::getenv("USERNAME");
				if (person == nullptr)
					person = "me";
				std::string problem;
				verified.Approve(name, version == playbookVersions.end() ? std::string() : version->second, person, LocalTimeText(), problem);
				SaveVerified();
				if (!problem.empty())
				{
					notice = problem;
					noticeWarns = true;
				}
			}
			ImGui::EndDisabled();
		}
		ImGui::SameLine();
		if (ChipButton(theme, "Read it back##readPlaybookBack"))
		{
			shownAt->second.mainText.clear();   // the next look reads it again
			playbookPolledAt = -10.0;
		}
	}

	void GUI_RedSquirrelTestEditor::DrawDirtyBanner(const RedSquirrelTheme& theme)
	{
		if (!engineView || !engineView->run.blocked || engineView->finished || engine.Running())
			return;
		InfoBanner(theme, ChipState::Warn, "Left APACE dirty: the next test waits until you decide");
		TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", engineView->run.blockedBecause.c_str());
		for (auto result = engineView->run.results.rbegin(); result != engineView->run.results.rend(); ++result)
			if (result->state == RunState::LeftDirty)
			{
				for (const std::string& item : result->dirtyItems)
					ImGui::BulletText("%s", item.c_str());
				break;
			}
		if (ChipButton(theme, "Continue##dirtyContinue"))
			engine.Continue();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Go on with the next test. Clean APACE up first if you can: the next test starts from what is there.");
		ImGui::SameLine();
		if (ChipButton(theme, "Stop##dirtyStop"))
			engine.Stop();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("End the run here; the tests after this one do not run");
	}

	// The results matrix of the newest engine run: a row per test, a column per data table row; a failing row is marked, a click on a cell opens that run.
	void GUI_RedSquirrelTestEditor::DrawEngineResults(const RedSquirrelTheme& theme)
	{
		if (!engineView || engineView->run.results.empty())
			return;
		ImGui::Spacing();
		SectionTitle(theme, "Results · test × row × expectation");
		TextDisabledWrapped("%s · %s%s", engineView->backendName.empty() ? "engine" : engineView->backendName.c_str(), engineView->finished ? "finished" : "running",
			engineView->finishedAt.empty() ? "" : (" at " + engineView->finishedAt).c_str());
		if (engineView->run.shuffled)
			TextDisabledWrapped("Random order, seed %u (the same seed gives the same order).", engineView->run.seed);
		if (!engineView->messagesMissing.empty())
		{
			std::string missing;
			for (const std::string& message : engineView->messagesMissing)
				missing += (missing.empty() ? "" : ", ") + message;
			TextDisabledWrapped("Needs a newer APACE remote control for: %s. The steps and expectations that use them are skipped.", missing.c_str());
		}
		const ResultMatrix matrix = BuildResultMatrix(engineView->set, engineView->run);
		const int columnCount = static_cast<int>(matrix.rowLabels.size());
		if (ImGui::BeginTable("##resultMatrix", columnCount + 1, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingStretchSame))
		{
			ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthStretch);
			for (std::size_t column = 0; column < matrix.rowLabels.size(); ++column)
			{
				const std::string label = (matrix.rowFailed[column] ? std::string(ICON_FA_XMARK "  ") : std::string())
					+ (matrix.rowLabels[column].empty() ? std::string("run") : matrix.rowLabels[column]);
				ImGui::TableSetupColumn((label + "##matrixColumn" + std::to_string(column)).c_str(), ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
			}
			ImGui::TableHeadersRow();
			for (std::size_t test = 0; test < matrix.testNames.size(); ++test)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(matrix.testNames[test].c_str());
				for (std::size_t column = 0; column < matrix.rowLabels.size(); ++column)
				{
					ImGui::TableNextColumn();
					const MatrixCell& cell = matrix.cells[test][column];
					if (!cell.ran)
					{
						ImGui::TextDisabled("\xE2\x80\x94");
						continue;
					}
					const bool failure = IsFailureState(cell.state);
					const Token tone = failure ? Token::Error : (cell.state == RunState::Passed ? Token::Success : Token::Warning);
					if (failure)
					{
						ImVec4 tint = ToVec4(theme.Get(Token::Error));
						tint.w = 0.22f;
						ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(tint));
					}
					const int total = cell.passed + cell.failed + cell.skipped;
					std::string text = (cell.state == RunState::Passed) ? std::string(icons::Ok) : failure ? std::string(icons::Failed) : std::string(ICON_FA_CIRCLE);
					text += "  " + std::to_string(cell.passed) + "/" + std::to_string(total);
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
					if (ImGui::Selectable((text + "##cell" + std::to_string(test) + "_" + std::to_string(column)).c_str(), resultIndexShown == cell.resultIndex))
					{
						resultIndexShown = cell.resultIndex;
						resultRow = engineView->run.results[cell.resultIndex].unit.row;
					}
					ImGui::PopStyleColor();
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s: %d passed, %d failed, %d skipped. Click to open this run.", RunStateName(cell.state), cell.passed, cell.failed, cell.skipped);
				}
			}
			ImGui::EndTable();
		}
	}

	// One run of one test: how it ended, every expectation with expected and actual, the Setup and Teardown steps and what APACE still held.
	void GUI_RedSquirrelTestEditor::DrawEngineRunDetail(const RedSquirrelTheme& theme, const TestRunResult& result)
	{
		ImGui::Spacing();
		SectionTitle(theme, ("Run · " + result.testName + (result.rowLabel.empty() ? std::string() : " \xC2\xB7 " + result.rowLabel)).c_str());
		const Token tone = IsFailureState(result.state) ? Token::Error : (result.state == RunState::Passed ? Token::Success : Token::Warning);
		ImGui::TextColored(ToVec4(theme.Get(tone)), "%s", RunStateName(result.state));
		if (!result.detail.empty())
			TextDisabledWrapped("%s", ResultDetailText(result.detail).c_str());
		for (const ExpectationResult& each : result.evaluation.results)
		{
			ImGui::PushID(static_cast<int>(each.index));
			const bool passed = (each.verdict == CheckVerdict::Pass);
			const bool failed = (each.verdict == CheckVerdict::Fail);
			ImGui::TextColored(ToVec4(theme.Get(passed ? Token::Success : failed ? Token::Error : Token::TextMuted)), "%s", passed ? icons::Ok : failed ? icons::Failed : ICON_FA_CIRCLE);
			ImGui::SameLine();
			ImGui::TextWrapped("%s", each.label.empty() ? ExpectationKindName(each.kind) : each.label.c_str());
			if (each.verdict == CheckVerdict::Skipped)
				TextDisabledWrapped("skipped: %s", ResultDetailText(each.detail).c_str());
			else
			{
				ImGui::Indent(theme.metrics.Scaled(22.0f));
				ImGui::TextColored(ToVec4(theme.Get(passed ? Token::TextMuted : Token::Error)), "expected %s \xC2\xB7 actual %s", each.expected.c_str(), each.actual.c_str());
				if (failed && !each.detail.empty())
					TextDisabledWrapped("%s", each.detail.c_str());
				ImGui::Unindent(theme.metrics.Scaled(22.0f));
			}
			ImGui::PopID();
		}
		for (const StepLogEntry& entry : result.log)
		{
			const Token stepTone = (entry.outcome == StepOutcome::Failed) ? Token::Error : (entry.outcome == StepOutcome::Skipped ? Token::TextMuted : Token::TextSecondary);
			ImGui::TextColored(ToVec4(theme.Get(stepTone)), "%s \xC2\xB7 %s \xC2\xB7 %s%s%s", entry.phase.c_str(), entry.step.c_str(), StepOutcomeName(entry.outcome),
				entry.detail.empty() ? "" : " \xC2\xB7 ", ResultDetailText(entry.detail).c_str());
		}
		if (result.dirtyUnverified)
			TextDisabledWrapped("A clean state could not be proved: app.dirty needs a newer APACE remote control.");
		for (const std::string& item : result.dirtyItems)
			ImGui::BulletText("still changed in APACE: %s", item.c_str());
	}

	// "Make this run the baseline": the run time of every test of the newest run is kept as its baseline (its budget is that plus 20 % when it has none).
	void GUI_RedSquirrelTestEditor::MakeRunTheBaseline()
	{
		int changedTests = 0;
		for (const auto& [suiteAt, testAt] : current.tests)
		{
			IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
			int milliseconds = 0;
			if (engineBound && engineView && suiteAt == engineSuite)
			{
				for (const TestRunResult& result : engineView->run.results)
					if (result.testName == test.name && result.state == RunState::Passed)
						milliseconds = (std::max)(milliseconds, result.observation.totalMilliseconds);
			}
			else
				for (const RunStep& step : current.steps)
					if (step.suite == suiteAt && step.test == testAt)
						milliseconds += step.milliseconds;
			if (milliseconds > 0)
			{
				test.baselineMilliseconds = milliseconds;
				++changedTests;
			}
		}
		notice = changedTests > 0 ? "The baseline of " + std::to_string(changedTests) + (changedTests == 1 ? " test is" : " tests are") + " now this run's time."
			: "This run has no time to keep as a baseline (a test must have passed).";
		noticeWarns = (changedTests == 0);
	}

	void GUI_RedSquirrelTestEditor::DrawTiming(const RedSquirrelTheme& theme, const RunRecord& run)
	{
		std::vector<const RunStep*> rows;
		for (const RunStep& step : run.steps)
			if (step.timed && (run.real || run.finished))
				rows.push_back(&step);
		if (rows.empty())
		{
			TextDisabledWrapped(run.finished || run.real ? "No timed step." : "The chart shows when the run ends.");
			return;
		}
		int most = 1;
		for (const RunStep* step : rows)
			most = (std::max)(most, step->milliseconds);
		const auto baseline = [](const RunStep& step)
		{
			return (static_cast<int>(step.milliseconds * (0.82 + static_cast<double>(Hash(step.text) % 26u) / 100.0)));
		};
		const bool against = compareBaseline && !run.real;   // a plan has no timing of its own to compare
		if (against)
			for (const RunStep* step : rows)
				most = (std::max)(most, baseline(*step));
		ImDrawList* list = ImGui::GetWindowDrawList();
		const float labelWidth = theme.metrics.Scaled(170.0f);
		const float rowHeight = ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f);
		const float width = ImGui::GetContentRegionAvail().x;
		const float barSpace = (std::max)(theme.metrics.Scaled(60.0f), width - labelWidth - theme.metrics.Scaled(90.0f));
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::Dummy(ImVec2(width, rowHeight * static_cast<float>(rows.size()) + theme.metrics.Scaled(4.0f)));
		int slower = 0;
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const RunStep& step = *rows[index];
			const float y = origin.y + rowHeight * static_cast<float>(index);
			const ImVec4 clip(origin.x, y, origin.x + labelWidth - theme.metrics.Scaled(8.0f), y + rowHeight);
			DrawLoggedText(list, ImGui::GetFont(), RoleSize(theme, TextRole::Caption), ImVec2(origin.x, y + 2.0f), ToU32(theme.Get(Token::TextSecondary)), step.text.c_str(), nullptr, 0.0f, &clip);
			const float x = origin.x + labelWidth;
			const float length = barSpace * static_cast<float>(step.milliseconds) / static_cast<float>(most);
			const Token tone = step.text.rfind("Call", 0) == 0 ? Token::Accent : step.text.rfind("WaitEvent", 0) == 0 ? Token::Warning : Token::Info;
			list->AddRectFilled(ImVec2(x, y + rowHeight * 0.2f), ImVec2(x + (std::max)(2.0f, length), y + rowHeight * (against ? 0.55f : 0.8f)), ToU32(theme.Get(tone)), 3.0f);
			std::string number = std::to_string(step.milliseconds) + " ms";
			if (against)
			{
				const int before = baseline(step);
				const float baseLength = barSpace * static_cast<float>(before) / static_cast<float>(most);
				list->AddRectFilled(ImVec2(x, y + rowHeight * 0.62f), ImVec2(x + (std::max)(2.0f, baseLength), y + rowHeight * 0.85f), ToU32(theme.Get(Token::TextMuted)), 2.0f);
				const int delta = step.milliseconds - before;
				number += (delta >= 0 ? " +" : " ") + std::to_string(delta);
				slower += delta > before / 10 ? 1 : 0;
			}
			DrawLoggedText(list, ImVec2(x + (std::max)(length, against ? barSpace * static_cast<float>(baseline(step)) / static_cast<float>(most) : 0.0f) + 6.0f, y + 1.0f), ToU32(theme.Get(Token::TextMuted)), number.c_str());
		}
		if (against)
			TextDisabledWrapped("Bars: this run, the baseline under it (grey). %d %s over 10%% slower than the baseline.", slower, (slower == 1 ? "step" : "steps"));
	}

	void GUI_RedSquirrelTestEditor::DrawCoverage(const RedSquirrelTheme& theme)
	{
		std::map<std::string, int> testsPerVerb;
		std::set<std::string> handlersReached;
		for (const IntegrationSuite& suite : suites)
			for (const IntegrationTest& test : suite.tests)
			{
				for (const std::string& verb : test.verbs)
					++testsPerVerb[verb];
				handlersReached.insert(test.handlers.begin(), test.handlers.end());
			}
		std::vector<const IntegrationVerb*> untested;
		int verbsReached = 0;
		std::set<std::string> handlers;
		for (const IntegrationVerb& verb : verbs)
		{
			handlers.insert(verb.handler);
			if (testsPerVerb.count(verb.name) != 0)
				++verbsReached;
			else
				untested.push_back(&verb);
		}
		int reachedOfCatalogue = 0;
		for (const std::string& handler : handlers)
			reachedOfCatalogue += handlersReached.count(handler) != 0 ? 1 : 0;
		const std::vector<std::string> changed = changedFiles ? changedFiles() : std::vector<std::string>();
		const std::vector<std::pair<int, int>> affected = Affected();

		PageHeader(theme, ICON_FA_CHART_LINE, "Coverage and impact", (std::string("From the tests' verbs and the handlers they reach")
			+ (sample ? " (sample data and a stub verb table)" : "") + "; no instrumentation.").c_str());
		struct Tile { std::string value; const char* label; Token tone; };
		const Tile tiles[] = {
			{ std::to_string(verbsReached) + " / " + std::to_string(verbs.size()), "verbs with a test", Token::Accent },
			{ std::to_string(reachedOfCatalogue) + " / " + std::to_string(handlers.size()), "handlers reached", Token::Success },
			{ std::to_string(affected.size()), "tests affected by the branch", Token::Info },
			{ std::to_string(untested.size()), "untested handlers", untested.empty() ? Token::TextMuted : Token::Warning },
		};
		const float gap = theme.metrics.Scaled(10.0f);
		const float tileWidth = theme.metrics.Scaled(190.0f);
		const float tileHeight = theme.metrics.Scaled(58.0f);
		for (int index = 0; index < 4; ++index)
		{
			if (index > 0)
				ImGui::SameLine(0.0f, gap);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::Dummy(ImVec2(tileWidth, tileHeight));
			ImDrawList* list = ImGui::GetWindowDrawList();
			list->AddRectFilled(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(Token::Surface1)), theme.metrics.Scaled(10.0f));
			list->AddRect(at, ImVec2(at.x + tileWidth, at.y + tileHeight), ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(10.0f));
			DrawLoggedText(list, ImGui::GetFont(), RoleSize(theme, TextRole::Display), ImVec2(at.x + gap, at.y + theme.metrics.Scaled(6.0f)), ToU32(theme.Get(tiles[index].tone)), tiles[index].value.c_str());
			DrawLoggedText(list, ImVec2(at.x + gap, at.y + tileHeight - ImGui::GetTextLineHeight() - theme.metrics.Scaled(7.0f)), ToU32(theme.Get(Token::TextMuted)), tiles[index].label);
		}
		ImGui::Spacing();
		const float total = ImGui::GetContentRegionAvail().x;
		const float leftWidth = (std::max)(theme.metrics.Scaled(420.0f), total * 0.52f);
		if (ImGui::BeginChild("##coverageVerbs", ImVec2(leftWidth, 0.0f), ImGuiChildFlags_None))
		{
			SectionTitle(theme, "Verbs and handlers");
			if (ImGui::BeginTable("##verbTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("Verb", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthStretch, 0.7f);
				ImGui::TableSetupColumn("Handler", ImGuiTableColumnFlags_WidthStretch, 2.0f);
				ImGui::TableSetupColumn("Tests", ImGuiTableColumnFlags_WidthStretch, 0.5f);
				ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableHeadersRow();
				for (const IntegrationVerb& verb : verbs)
				{
					const int count = testsPerVerb.count(verb.name) != 0 ? testsPerVerb[verb.name] : 0;
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(verb.name.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(ToVec4(theme.Get(verb.kind == "motion" ? Token::Warning : Token::TextMuted)), "%s", verb.kind.c_str());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(verb.handler.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%d", count);
					ImGui::TableNextColumn();
					if (count > 0)
						IconLabel(theme, icons::Ok, Token::Success, "reached");
					else
						IconLabel(theme, icons::Warning, Token::Warning, "not reached");
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(14.0f));
		if (ImGui::BeginChild("##coverageSide", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			if (BeginSectionCard(theme, "##affected", "Tests affected by the branch", { HeaderChip{ std::to_string(affected.size()), affected.empty() ? ChipState::Neutral : ChipState::Info } },
				icons::Branch))
			{
				ImGui::PushTextWrapPos(0.0f);   // the card's sentences use its whole width
				if (changed.empty())
					TextDisabledWrapped("No changed files known for %s yet. Build its review under PR, then come back.", branch.empty() ? "this branch" : branch.c_str());
				else if (affected.empty())
					TextDisabledWrapped("None of the tests reaches the %zu changed files of %s.", changed.size(), branch.c_str());
				else
				{
					TextDisabledWrapped("%zu changed files of %s reach these tests:", changed.size(), branch.c_str());
					for (const auto& [suiteAt, testAt] : affected)
					{
						const IntegrationTest& test = suites[static_cast<std::size_t>(suiteAt)].tests[static_cast<std::size_t>(testAt)];
						ImGui::TextColored(ToVec4(theme.Get(StatusTone(test.status))), ICON_FA_CIRCLE);
						ImGui::SameLine();
						ImGui::Text("%s · %s", test.name.c_str(), test.status.c_str());
					}
					if (SecondaryButton(theme, ICON_FA_PLAY "  Run these · Sim"))
					{
						const int before = mode;
						mode = 0;
						StartRun(affected, "affected by " + branch);
						mode = before;
						page = 1;
					}
				}
				ImGui::PopTextWrapPos();
			}
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			if (BeginSectionCard(theme, "##untested", "Untested handlers", { HeaderChip{ std::to_string(untested.size()), untested.empty() ? ChipState::Ok : ChipState::Warn } },
				icons::Search))
			{
				ImGui::PushTextWrapPos(0.0f);
				if (untested.empty())
					EmptyState(theme, icons::Ok, "Every verb of the table has a test.");
				for (const IntegrationVerb* verb : untested)
				{
					ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_CIRCLE);
					ImGui::SameLine();
					ImGui::Text("%s · %s", verb->handler.c_str(), verb->name.c_str());
				}
				if (!untested.empty())
				{
					ImGui::Spacing();
					const IntegrationVerb& next = *untested.front();
					TextDisabledWrapped("Template for %s: Setup Sim → Call %s X → WaitEvent → And[no alarm, state Idle] → Teardown.", next.handler.c_str(), next.name.c_str());
					if (SecondaryButton(theme, ICON_FA_FILE_CIRCLE_PLUS "  Draft a test from template"))
						DraftFromTemplate(next);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Adds the drafted test to %s, in memory", suites.empty() ? "the first suite" : suites.front().name.c_str());
				}
				if (!notice.empty() && notice.rfind("Added", 0) == 0)
					TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "%s", notice.c_str());
				ImGui::PopTextWrapPos();
			}
			EndSectionCard();
		}
		ImGui::EndChild();
	}
}
