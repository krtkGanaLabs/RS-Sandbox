#include "RedSquirrelFlowCommands.h"

#include <memory>
#include <set>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowIds.h"
#include "RedSquirrelFlowLibrary.h"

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

	void AddFlowCommands(CommandRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder)
	{
		auto nodes = std::make_shared<FlowRegistry>();
		RegisterAgentNodes(*nodes);
		auto library = std::make_shared<FlowLibrary>(*nodes, std::move(teamFolder), std::move(personalFolder));

		registry.Add({ "view", "list_flows", "List the flows: built in, the team's and yours, and whether each needs a model step.",
			{}, CommandTier::Navigate, [nodes, library](const Json&)
			{
				CommandResult result;
				result.data = Json::array();
				for (const FlowEntry& entry : library->List())
				{
					result.data.push_back({ { "name", entry.name }, { "description", entry.description }, { "needs_model", entry.needsModel } });
					result.text += "- " + entry.name + (entry.needsModel ? " (has a model step)" : " (runs without a model)") + ": " + entry.description + "\n";
				}
				return result;
			} });

		CommandRegistry* commands = &registry;
		registry.Add({ "view", "run_flow",
			"Run a flow with a question. Command steps run here; a model step is not run: its instructions come back with what was "
			"gathered, for the calling agent to do.",
			{ { "name", ParameterKind::Text, "The flow, as list_flows names it, e.g. Review page", true, {}, {}, {}, {} },
			  { "question", ParameterKind::Text, "What the flow starts with: a question, or a branch for the review flows", false, "", {}, {}, {} } },
			CommandTier::Navigate, [nodes, library, commands](const Json& arguments)
			{
				const std::string name = arguments["name"].get<std::string>();
				const std::unique_ptr<FlowGraph> flow = library->Load(name);
				if (!flow)
					return CommandResult::Failed("No flow named " + name + "; list_flows names them.");
				std::map<std::string, std::string> values = { { "question", arguments["question"].get<std::string>() } };
				std::string handedBack;   // the model steps' instructions, for the agent that called
				std::set<NodeId> visited;
				NodeId at = kStartNodeId;
				while (at != kEndNodeId && visited.insert(at).second)
				{
					const FlowNode* node = flow->Find(at);
					if (node == nullptr)
						break;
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
								return CommandResult::Failed("The step " + node->name + " has arguments that are not JSON.");
						}
						const CommandResult step = commands->Run(tool, toolArguments, { "flow", CommandTier::Navigate, {}, {} });
						if (!step.error.empty())
							return CommandResult::Failed("The step " + node->name + " (" + tool + ") failed: " + step.error);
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
					// Every other kind (Start, approvals) passes through: an approval stays with the person who runs it.
					at = node->connections.empty() ? kEndNodeId : node->connections.front().target;
				}
				CommandResult result;
				const auto answer = values.find("answer");
				result.text = handedBack.empty() ? (answer != values.end() ? answer->second : std::string("Done."))
					: "The flow " + name + " ran up to its model steps. Do them with what follows.\n" + handedBack;
				result.data = { { "flow", name }, { "values", values }, { "model_steps_left", !handedBack.empty() } };
				return result;
			} });
	}
}
