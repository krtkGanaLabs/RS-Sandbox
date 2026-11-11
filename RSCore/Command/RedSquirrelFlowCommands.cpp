#include "RedSquirrelFlowCommands.h"

#include <algorithm>
#include <memory>
#include <set>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowIds.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelLogicNodes.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		// "{{question}}" and "{{brief}}" in a step's text become the values gathered so far.
		std::string Fill(std::string text, const std::map<std::string, std::string>& values)
		{
			for (const auto& [name, value] : values)
			{
				const std::string mark = "{{" + name + "}}";
				for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + value.size()))
					text.replace(at, mark.size(), value);
			}
			return text;
		}

		// A value placed inside JSON text: quotes, backslashes and line ends escaped, without the outer quotes.
		std::string JsonInner(const std::string& value)
		{
			const std::string dumped = Json(value).dump();
			return dumped.substr(1, dumped.size() - 2);
		}
	}

	namespace
	{
		// One walk of a flow for run_flow: command steps run here, Value and Branch steps work on the values, sub-flows are
		// walked in turn, a model step is handed back, and an approval stops the walk (it belongs to a person).
		std::string Walk(const FlowLibrary& library, const CommandRegistry& commands, const FlowGraph& flow,
			std::map<std::string, std::string>& values, std::string& handedBack, int depth)
		{
			std::set<NodeId> visited;
			NodeId at = kStartNodeId;
			while (at != kEndNodeId && visited.insert(at).second)
			{
				const FlowNode* node = flow.Find(at);
				if (node == nullptr)
					break;
				PinId pin = kPin1;
				if (node->Type() == "NodeTool")
				{
					const std::string tool = node->Text("tool");
					Json toolArguments = Json::object();
					if (const std::string text = node->Text("arguments"); !text.empty())
					{
						std::map<std::string, std::string> escaped;
						for (const auto& [key, value] : values)
							escaped[key] = JsonInner(value);
						toolArguments = Json::parse(Fill(text, escaped), nullptr, false);
						if (toolArguments.is_discarded())
							return ("The step " + node->name + " has arguments that are not JSON.");
					}
					const CommandResult step = commands.Run(tool, toolArguments, { "flow", CommandTier::Navigate, {}, {} });
					if (!step.error.empty())
						return ("The step " + node->name + " (" + tool + ") failed: " + step.error);
					const std::string output = node->Text("output");
					values[output.empty() ? "answer" : output] = step.text;
				}
				else if (node->Type() == "NodeAgent")
				{
					// Not run here: what it is told to do, and what it reads, for the agent that called.
					handedBack += "\n## Step for you: " + node->name + "\n\n" + Fill(node->Text("instructions"), values) + "\n";
					for (const std::string& input : node->List("inputs"))
						if (const auto found = values.find(input); found != values.end() && input != "question")
							handedBack += "\n### " + input + "\n\n" + found->second + "\n";
					const std::string output = node->Text("output");
					values[output.empty() ? "answer" : output] = "(written by you in the step above)";
				}
				else if (node->Type() == "NodeApproval")
				{
					const auto shown = values.find(node->Text("value"));
					handedBack += "\n## Waits for a person: " + node->name + "\n\n" + (shown != values.end() ? shown->second : node->Text("value")) +
						"\n\nThe flow stops here; a person approves it in RedSquirrel.\n";
					return {};
				}
				else if (node->Type() == "NodeSubflow")
				{
					const std::unique_ptr<FlowGraph> inner = library.Load(node->Text("flow"));
					if (!inner)
						return ("No flow named " + node->Text("flow"));
					if (depth >= 4)
						return ("Sub-flows nest more than 4 deep at " + node->Text("flow"));
					if (const std::string problem = Walk(library, commands, *inner, values, handedBack, depth + 1); !problem.empty())
						return (node->Text("flow") + ": " + problem);
				}
				else if (node->Type() == "NodeValue" || node->Type() == "NodeBranch")
				{
					FlowContext context;
					context.values = values;
					const NodeResult result = const_cast<FlowNode*>(node)->Execute(context);
					values = context.values;
					pin = result.outputPin;
				}
				const auto next = std::find_if(node->connections.begin(), node->connections.end(), [&](const NodeLink& link) { return link.outputPin == pin; });
				at = next == node->connections.end() ? kEndNodeId : next->target;
			}
			return {};
		}

		std::string Join(const std::vector<std::string>& parts, const std::string& separator)
		{
			std::string joined;
			for (const std::string& part : parts)
				joined += (joined.empty() ? "" : separator) + part;
			return joined;
		}

		std::string KindName(PropertyKind kind)
		{
			switch (kind)
			{
			case PropertyKind::MultilineText: return "multiline text";
			case PropertyKind::Number:        return "number";
			case PropertyKind::Toggle:        return "true or false";
			case PropertyKind::Choice:        return "choice";
			case PropertyKind::List:          return "list, one per line";
			default:                          return "text";
			}
		}
	}


	namespace
	{
		// Every registered step for someone who writes flows: path, what it does, pins and settings. `forUser` steps only.
		std::string PaletteText(const FlowRegistry& nodes, Json& palette)
		{
			std::string text;
			palette = Json::array();
			for (const NodeTypeEntry& entry : nodes.Types())
			{
				const std::unique_ptr<FlowNode> node = nodes.Create(entry.type);
				if (!node || !entry.forUser)
					continue;
				Json properties = Json::array();
				Json inputs = Json::array();
				Json outputs = Json::array();
				text += "\n## " + entry.path + "  (type " + entry.type + ")\n" + node->Description() + "\n";
				std::string pins = "  pins: in ";
				for (const PinInfo& pin : node->InputPins())
				{
					inputs.push_back({ { "pin", pin.id }, { "label", pin.label } });
					pins += std::to_string(pin.id) + " ";
				}
				pins += "/ out ";
				for (const PinInfo& pin : node->OutputPins())
				{
					outputs.push_back({ { "pin", pin.id }, { "label", pin.label } });
					pins += std::to_string(pin.id) + "=" + (pin.label.empty() ? "next" : pin.label) + " ";
				}
				text += pins + "\n";
				for (const NodeProperty& property : node->properties)
				{
					properties.push_back({ { "key", property.key }, { "default", property.value }, { "help", property.tooltip } });
					text += "  - " + property.key + " (default `" + property.value + "`): " + property.tooltip + "\n";
				}
				palette.push_back({ { "type", entry.type }, { "path", entry.path }, { "description", node->Description() }, { "inputs", inputs },
					{ "outputs", outputs }, { "properties", properties } });
			}
			return text;
		}

		// The first <APACE ...>...</APACE> block of a reply (models wrap it in fences or a sentence).
		std::string ExtractFlowXml(const std::string& reply)
		{
			const std::size_t open = reply.find("<APACE");
			const std::size_t close = reply.rfind("</APACE>");
			if (open == std::string::npos || close == std::string::npos || close < open)
				return {};
			return reply.substr(open, close + 8 - open);
		}
	}

	void AddFlowCommands(CommandRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder, FlowDraftModel askModel)
	{
		auto nodes = std::make_shared<FlowRegistry>();
		RegisterAgentNodes(*nodes);
		auto library = std::make_shared<FlowLibrary>(*nodes, std::move(teamFolder), std::move(personalFolder));
		CommandRegistry* commands = &registry;
		const auto changes = [commands](const std::string& tool)
		{
			const Command* command = commands->Find(tool);
			return (command != nullptr && command->tier != CommandTier::Navigate);
		};

		registry.Add({ "view", "list_flows", "List the flows by section: built in, the team's and yours, and whether each needs a model step.",
			{}, CommandTier::Navigate, [library](const Json&)
			{
				CommandResult result;
				result.data = Json::array();
				std::string section;
				for (const FlowEntry& entry : library->List())
				{
					result.data.push_back({ { "name", entry.name }, { "section", entry.section }, { "description", entry.description },
						{ "needs_model", entry.needsModel } });
					if (entry.section != section)
						result.text += (result.text.empty() ? "" : "\n") + std::string("## ") + (section = entry.section) + "\n";
					result.text += "- " + entry.name + (entry.needsModel ? " (has a model step)" : " (runs without a model)") + ": " + entry.description + "\n";
				}
				return result;
			} });

		registry.Add({ "view", "run_flow",
			"Run a flow with a question. Command steps run here; a model step is not run: its instructions come back with what was "
			"gathered, for the calling agent to do. The run stops at an approval, which belongs to a person.",
			{ { "name", ParameterKind::Text, "The flow, as list_flows names it, e.g. Review page", true, {}, {}, {}, {} },
			  { "question", ParameterKind::Text, "What the flow starts with: a question, or a branch for the review flows", false, "", {}, {}, {} } },
			CommandTier::Navigate, [library, commands](const Json& arguments)
			{
				const std::string name = arguments["name"].get<std::string>();
				const std::unique_ptr<FlowGraph> flow = library->Load(name);
				if (!flow)
					return CommandResult::Failed("No flow named " + name + "; list_flows names them.");
				std::map<std::string, std::string> values = { { "question", arguments["question"].get<std::string>() } };
				std::string handedBack;   // the model steps' instructions, for the agent that called
				if (const std::string problem = Walk(*library, *commands, *flow, values, handedBack, 0); !problem.empty())
					return CommandResult::Failed(problem);
				CommandResult result;
				const auto answer = values.find("answer");
				result.text = handedBack.empty() ? (answer != values.end() ? answer->second : std::string("Done."))
					: "The flow " + name + " ran up to the steps that are not for this command. Do them with what follows.\n" + handedBack;
				result.data = { { "flow", name }, { "values", values }, { "model_steps_left", !handedBack.empty() } };
				return result;
			} });

		registry.Add({ "view", "flow_schema",
			"How to write a flow: every kind of step with its settings and outputs, the file format, and which tools change the "
			"repository (those need an Approval step before them). Write a flow, test it with flow_check, then flow_save.",
			{}, CommandTier::Navigate, [nodes, library, commands](const Json&)
			{
				CommandResult result;
				Json types = Json::array();
				result.text = "# Flow steps\n\nA flow runs from Start (id 1) to End (id 2). Values are named texts: the question, and what steps "
					"write; {{name}} in a setting is replaced by that value. Approvals belong in the outer flow; a Subflow runs another flow as one step.\n";
				for (const NodeTypeEntry& entry : nodes->Types())
				{
					const std::unique_ptr<FlowNode> node = nodes->Create(entry.type);
					if (!node)
						continue;
					Json properties = Json::array();
					result.text += "\n## " + entry.type + " (" + entry.path + ")\n\n" + node->Description() + "\n";
					for (const NodeProperty& property : node->properties)
					{
						properties.push_back({ { "key", property.key }, { "label", property.label }, { "kind", KindName(property.kind) },
							{ "default", property.value }, { "choices", property.choices }, { "help", property.tooltip } });
						result.text += "- `" + property.key + "` (" + KindName(property.kind) + (property.choices.empty() ? "" : ": " + Join(property.choices, ", ")) +
							"), default `" + property.value + "`: " + property.tooltip + "\n";
					}
					Json outputs = Json::array();
					for (const PinInfo& pin : node->OutputPins())
						outputs.push_back({ { "pin", pin.id }, { "label", pin.label } });
					types.push_back({ { "type", entry.type }, { "path", entry.path }, { "summary", entry.summary }, { "properties", properties }, { "outputs", outputs } });
				}
				Json tools = Json::array();
				result.text += "\n# Tools for Tool steps\n\n";
				for (const Command* command : commands->List())
				{
					if (command->area == "remote" || command->area == "ui")
						continue;
					const bool changing = command->tier != CommandTier::Navigate;
					tools.push_back({ { "name", command->name }, { "changes", changing } });
					result.text += "- " + command->name + (changing ? " (changes the repository: put an Approval before it)" : "") + "\n";
				}
				const std::unique_ptr<FlowGraph> example = library->Load("Search everything");
				const std::string xml = example ? FlowToXml(*example) : std::string();
				result.text += "\n# File format (an example)\n\n```xml\n" + xml + "\n```\n";
				result.data = { { "node_types", types }, { "tools", tools }, { "example", xml } };
				return result;
			} });

		registry.Add({ "view", "flow_check",
			"Check a flow before saving or running it: steps that exist, links that lead somewhere, sub-flows, and an approval before "
			"every step that changes the repository. Give the flow's XML, or a name; with neither, every flow is checked.",
			{ { "xml", ParameterKind::Text, "The flow file's text", false, "", {}, {}, {} },
			  { "name", ParameterKind::Text, "A flow by its name", false, "", {}, {}, {} } },
			CommandTier::Navigate, [nodes, library, changes](const Json& arguments)
			{
				const std::string xml = arguments["xml"].get<std::string>();
				const std::string name = arguments["name"].get<std::string>();
				CommandResult result;
				Json checked = Json::array();
				const auto report = [&](const std::string& flowName, std::vector<std::string> problems)
				{
					checked.push_back({ { "flow", flowName }, { "problems", problems } });
					result.text += (problems.empty() ? "OK  " : "NO  ") + flowName + "\n";
					for (const std::string& problem : problems)
						result.text += "    - " + problem + "\n";
				};
				if (!xml.empty())
				{
					LoadedFlow loaded = FlowFromXml(*nodes, xml);
					if (!loaded.flow)
						return CommandResult::Failed("Not a flow file: " + (loaded.warnings.empty() ? std::string("unreadable") : loaded.warnings.front()));
					std::vector<std::string> problems = loaded.warnings;
					for (std::string& problem : CheckFlow(*loaded.flow, *library, changes))
						problems.push_back(std::move(problem));
					report(loaded.flow->name.empty() ? "(unnamed)" : loaded.flow->name, problems);
				}
				else
					for (const FlowEntry& entry : library->List())
					{
						if (!name.empty() && entry.name != name)
							continue;
						std::vector<std::string> warnings;
						const std::unique_ptr<FlowGraph> flow = library->Load(entry.name, &warnings);
						if (!flow)
							continue;
						for (std::string& problem : CheckFlow(*flow, *library, changes))
							warnings.push_back(std::move(problem));
						report(entry.name, warnings);
					}
				if (checked.empty())
					return CommandResult::Failed(name.empty() ? "No flows to check" : "No flow named " + name);
				result.data = { { "checked", checked } };
				return result;
			} });

		registry.Add({ "view", "flow_save",
			"Save a flow you wrote as your own draft (the person's flows); it must pass flow_check first. Only a person shares a flow "
			"with the team. A draft with the name of a built-in flow is used instead of it, for this person.",
			{ { "xml", ParameterKind::Text, "The flow file's text, as flow_schema shows it", true, {}, {}, {}, {} } },
			CommandTier::Change, [nodes, library, changes](const Json& arguments)
			{
				LoadedFlow loaded = FlowFromXml(*nodes, arguments["xml"].get<std::string>());
				if (!loaded.flow)
					return CommandResult::Failed("Not a flow file");
				if (loaded.flow->name.empty())
					return CommandResult::Failed("The flow has no name");
				std::vector<std::string> problems = loaded.warnings;
				for (std::string& problem : CheckFlow(*loaded.flow, *library, changes))
					problems.push_back(std::move(problem));
				if (!problems.empty())
					return CommandResult::Failed("Not saved; flow_check finds:\n- " + Join(problems, "\n- "));
				std::filesystem::path savedTo;
				if (const std::string problem = library->Save(*loaded.flow, FlowOrigin::Personal, &savedTo); !problem.empty())
					return CommandResult::Failed(problem);
				CommandResult result;
				result.text = "Saved " + loaded.flow->name + " as a draft of yours; it shows under Flows.";
				result.data = { { "flow", loaded.flow->name }, { "file", ToUtf8(savedTo) } };
				return result;
			} });

		registry.Add({ "view", "flow_draft",
			"Turn words into a flow draft. With a model connected it writes the flow; without one it returns the palette of steps and the "
			"rules, and you write the flow XML and call flow_draft again with xml=. The flow is always saved as the person's own draft "
			"(never shared, never approved) and the problems found come back with it.",
			{ { "words", ParameterKind::Text, "What the flow should do, in plain words", false, "", {}, {}, {} },
			  { "nodes", ParameterKind::List, "Optional: ids of the steps of `flow` the words are about (revise these)", false, Json::array(), {}, {}, {} },
			  { "flow", ParameterKind::Text, "Optional: the flow the selected nodes belong to", false, "", {}, {}, {} },
			  { "xml", ParameterKind::Text, "The flow file's text when you wrote it yourself", false, "", {}, {}, {} } },
			CommandTier::Change, [nodes, library, changes, askModel](const Json& arguments)
			{
				std::string xml = arguments["xml"].get<std::string>();
				const std::string words = arguments["words"].get<std::string>();
				std::string mode = "xml";
				if (xml.empty())
				{
					if (words.empty())
						return CommandResult::Failed("Say what the flow should do (words), or give the flow's xml");
					Json palette;
					const std::string steps = PaletteText(*nodes, palette);
					const std::unique_ptr<FlowGraph> example = library->Load("Search everything");
					const std::string exampleXml = example ? FlowToXml(*example) : std::string();
					std::string rules =
						"A flow runs from Start (id 1) to End (id 2) through steps linked by pins. Every step needs a name, an id of its own, "
						"and its settings as in the palette; every output pin should lead somewhere. Values are named texts: the question, and "
						"what steps write; {{name}} in a setting is replaced by that value.\n"
						"A step that changes the repository or moves the machine (Tool steps that change files, Command steps above Navigate, "
						"APACE/Process, APACE/AppStart, APACE/HookLine with a moving line) needs an Approval step before it on every path. "
						"Human/Ask and the APACE and Test steps are for a person's run only. Test/RunSuite runs a suite a person approved.\n"
						"Conditions: " + ConditionSyntaxHelp() + "\n";
					std::string context;
					if (const std::string base = arguments["flow"].get<std::string>(); !base.empty())
					{
						if (const std::unique_ptr<FlowGraph> flow = library->Load(base))
						{
							context = "\nThe flow to revise (" + base + "):\n" + FlowToXml(*flow) + "\n";
							std::string ids;
							for (const Json& id : arguments["nodes"])
								ids += (ids.empty() ? "" : ", ") + id.get<std::string>();
							if (!ids.empty())
								context += "The person selected the steps with ids: " + ids + ". Change those; keep the rest as it is.\n";
						}
					}
					const std::string system = "You write RedSquirrel flows as XML, from the palette below. Answer with the flow file only: "
						"one <APACE FileType=\"RedSquirrelFlow\" Version=\"1.0\"> element, no commentary.\n\n# Rules\n" + rules +
						"\n# Palette\n" + steps + "\n# File format (an example)\n" + exampleXml + "\n";
					if (!askModel)
					{
						CommandResult result;
						result.text = "No model is connected here, so write the flow yourself: the person wants \"" + words + "\".\n" + context +
							"\nWrite the flow file from the palette and the rules below, then call flow_draft again with xml=.\n\n# Rules\n" + rules +
							"\n# Palette\n" + steps + "\n# File format (an example)\n```xml\n" + exampleXml + "\n```\n";
						result.data = { { "mode", "palette" }, { "words", words }, { "palette", palette }, { "rules", rules }, { "example", exampleXml },
							{ "condition_syntax", ConditionSyntaxHelp() }, { "saved", false } };
						return result;
					}
					std::string modelError;
					const std::string reply = askModel(system, words + context, modelError);
					if (!modelError.empty())
						return CommandResult::Failed("The model could not draft the flow: " + modelError);
					xml = ExtractFlowXml(reply);
					if (xml.empty())
						return CommandResult::Failed("The model did not answer with a flow file; try again or give xml=");
					mode = "model";
				}

				LoadedFlow loaded = FlowFromXml(*nodes, xml);
				if (!loaded.flow)
					return CommandResult::Failed("Not a flow file: " + (loaded.warnings.empty() ? std::string("unreadable") : loaded.warnings.front()));
				std::vector<std::string> problems = loaded.warnings;
				for (std::string& problem : CheckFlow(*loaded.flow, *library, changes))
					problems.push_back(std::move(problem));
				// A draft never takes the place of a flow that exists, whoever wrote it.
				std::set<std::string> taken;
				for (const FlowEntry& entry : library->List())
					taken.insert(entry.name);
				std::string name = loaded.flow->name.empty() ? "Draft: " + (words.empty() ? std::string("flow") : words.substr(0, 40)) : loaded.flow->name;
				std::string unique = name;
				for (int number = 1; taken.count(unique) != 0; ++number)
					unique = name + (number == 1 ? " (draft)" : " (draft " + std::to_string(number) + ")");
				loaded.flow->name = unique;
				if (loaded.flow->description.empty())
					loaded.flow->description = words;
				std::filesystem::path savedTo;
				if (const std::string problem = library->Save(*loaded.flow, FlowOrigin::Personal, &savedTo); !problem.empty())
					return CommandResult::Failed(problem);
				CommandResult result;
				result.text = "Saved " + unique + " as a draft of yours (not shared, not approved); it shows under Flows." +
					(problems.empty() ? std::string(" It passes the checks.") : "\nIt has problems to fix before it runs:\n- " + Join(problems, "\n- "));
				result.data = { { "flow", unique }, { "file", ToUtf8(savedTo) }, { "mode", mode }, { "saved", true }, { "draft", true },
					{ "valid", problems.empty() }, { "problems", problems } };
				return result;
			} });
	}
}
