#include "RedSquirrelAgentSchemas.h"

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelSchemas.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Ordered = nlohmann::ordered_json;

		const char* KindName(PropertyKind kind)
		{
			switch (kind)
			{
			case PropertyKind::Text: return "text";
			case PropertyKind::MultilineText: return "multiline text";
			case PropertyKind::Number: return "number";
			case PropertyKind::Toggle: return "toggle (true or false)";
			case PropertyKind::Choice: return "choice";
			case PropertyKind::List: return "list (one item per line)";
			}
			return "text";
		}

		Ordered Header(const char* kind, const char* title, const char* description)
		{
			return Ordered{ { "$schema", "https://json-schema.org/draft/2020-12/schema" }, { "$id", SchemaId(kind) }, { "x-rs-version", kSchemaSetVersion },
				{ "title", title }, { "description", description } };
		}
	}

	std::string FlowNodesSchema()
	{
		FlowRegistry registry;
		RegisterAgentNodes(registry);
		Ordered variants = Ordered::array();
		for (const NodeTypeEntry& entry : registry.Types())
		{
			const std::unique_ptr<FlowNode> node = registry.Create(entry.type);
			Ordered properties = Ordered{ { "nodeType", Ordered{ { "const", entry.type } } } };
			Ordered inputs = Ordered::array();
			Ordered outputs = Ordered::array();
			if (node)
			{
				for (const NodeProperty& property : node->properties)
				{
					Ordered item = { { "description", property.label + (property.tooltip.empty() ? "" : ": " + property.tooltip) }, { "x-kind", KindName(property.kind) },
						{ "default", property.value } };
					if (!property.choices.empty())
						item["enum"] = property.choices;
					properties[property.key] = item;
				}
				for (const PinInfo& pin : node->InputPins())
					inputs.push_back(pin.label.empty() ? "in" : pin.label);
				for (const PinInfo& pin : node->OutputPins())
					outputs.push_back(pin.label.empty() ? "out" : pin.label);
			}
			variants.push_back(Ordered{ { "title", entry.type }, { "description", node ? node->Description() : entry.summary }, { "x-path", entry.path },
				{ "x-summary", entry.summary }, { "x-forUser", entry.forUser }, { "x-inputs", inputs }, { "x-outputs", outputs }, { "properties", properties } });
		}
		Ordered schema = Header("flow-nodes", "RedSquirrel flow node types",
			"The node types a flow can use, grouped by their menu path (Flow, Logic, Loop, AI, Tools, Agent). <nodeType> in a flow file is the type; "
			"its settings are the properties below. Tools/Command runs a RedSquirrel command by its tier; Agent/Tool is a tool for an agent. They are "
			"different nodes: do not swap them. x-inputs and x-outputs name a node's pins at their defaults; Parallel, Join, Merge and Switch "
			"have as many as their settings say (connections: out=<output>|in=<input>|node=<id>, pins counted from 1). app_start, app_stop and apace_process are test suite steps, never commands or tools.");
		schema["type"] = "object";
		schema["required"] = Ordered::array({ "nodeType" });
		schema["oneOf"] = variants;
		return schema.dump(1, '\t');
	}

	std::string FlowConditionsSchema()
	{
		Ordered schema = Header("flow-conditions", "RedSquirrel flow conditions",
			"One condition is one line: <value> <operator> <text>. The value is a name from the run's values, the text may hold {{name}}. "
			"Compare and Not take one line; And, Or take one per line; While takes one. Lines that cannot be read stop the run with a reason.");
		schema["type"] = "string";
		schema["pattern"] = "^\\S+ (==|!=|<|<=|>|>=|contains|!contains|startswith|endswith|matches|exists|empty)( .*)?$";
		schema["x-operators"] = Ordered::array({
			Ordered{ { "operator", "==" }, { "needsText", true }, { "meaning", "equal: as numbers (within a tolerance) when both sides are numbers, else as text" } },
			Ordered{ { "operator", "!=" }, { "needsText", true }, { "meaning", "not equal, compared the same way" } },
			Ordered{ { "operator", "<" }, { "needsText", true }, { "meaning", "less than, as numbers" } },
			Ordered{ { "operator", "<=" }, { "needsText", true }, { "meaning", "less than or equal, as numbers" } },
			Ordered{ { "operator", ">" }, { "needsText", true }, { "meaning", "greater than, as numbers" } },
			Ordered{ { "operator", ">=" }, { "needsText", true }, { "meaning", "greater than or equal, as numbers" } },
			Ordered{ { "operator", "contains" }, { "needsText", true }, { "meaning", "the value holds the text" } },
			Ordered{ { "operator", "!contains" }, { "needsText", true }, { "meaning", "the value does not hold the text" } },
			Ordered{ { "operator", "startswith" }, { "needsText", true }, { "meaning", "the value starts with the text" } },
			Ordered{ { "operator", "endswith" }, { "needsText", true }, { "meaning", "the value ends with the text" } },
			Ordered{ { "operator", "matches" }, { "needsText", true }, { "meaning", "the value matches the regular expression" } },
			Ordered{ { "operator", "exists" }, { "needsText", false }, { "meaning", "the value is set" } },
			Ordered{ { "operator", "empty" }, { "needsText", false }, { "meaning", "the value is missing or blank" } } });
		schema["examples"] = Ordered::array({ "tests == passed", "attempts < 3", "branch startswith story/", "answer exists", "{{reply}} contains error" });
		return schema.dump(1, '\t');
	}

	std::string TestStepsSchema()
	{
		struct Step { const char* kind; const char* fields; const char* meaning; bool suiteOnly; };
		static const Step steps[] = {
			{ "run", "args[], expect, reject, exitCode, saveAs, timeout, maxSeconds, cwd, soft", "Runs a program (no shell); regexes apply to its output", false },
			{ "script", "path", "Runs a .ps1 inside the repository, pinned by hash at approval", false },
			{ "expect_file", "path, expect, newerThanRun", "A file exists and its text matches", false },
			{ "wait_for", "path, expect, timeout", "Waits until a file appears", false },
			{ "wait", "seconds", "Pauses", false },
			{ "log_mark", "path, mark", "Marks a log's end, so only what comes after is checked", false },
			{ "expect_log", "mark, expect, reject", "Checks the log text after a mark", false },
			{ "screenshot", "title", "Takes a desktop picture (Windows, logged-on session)", false },
			{ "set", "name, value", "Sets a variable", false },
			{ "note", "text", "Adds a note to the report", false },
			{ "apace", "line", "Sends one remote-control line, checked by RS Guard", false },
			{ "apace_expect", "line, expect", "Sends a line and checks the reply", false },
			{ "apace_wait", "line, expect, timeout", "Polls a line until the reply matches", false },
			{ "app", "args[], path", "Runs RedSquirrelApp --script <path.rsui>; the report decides", false },
			{ "app_start", "program", "Starts a program that bench.json names and waits until it is ready", true },
			{ "app_stop", "program", "Stops that program; the run also closes whatever it started", true },
			{ "apace_process", "process, timeout", "Runs an existing APACE process of the catalog and follows its log", true },
		};
		Ordered kinds = Ordered::array();
		Ordered names = Ordered::array();
		for (const Step& step : steps)
		{
			names.push_back(step.kind);
			kinds.push_back(Ordered{ { "do", step.kind }, { "fields", step.fields }, { "meaning", step.meaning }, { "suiteStepOnly", step.suiteOnly } });
		}
		Ordered schema = Header("test-steps", "RedSquirrel test suite step kinds",
			"A step of a TestBench suite is { \"do\": \"<kind>\", ... }. Suites are saved as drafts (test_import, test_draft_processes) and run only after a person "
			"approves them. app_start, app_stop and apace_process run only inside an approved suite; they are never commands, tools or flow nodes. "
			"test_processes lists the APACE processes that exist, test_draft_processes drafts one test per process.");
		schema["type"] = "object";
		schema["required"] = Ordered::array({ "do" });
		schema["properties"] = Ordered{ { "do", Ordered{ { "enum", names } } } };
		schema["x-steps"] = kinds;
		return schema.dump(1, '\t');
	}
}
