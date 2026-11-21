#include "RedSquirrelAgentNodes.h"

#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelPrNodes.h"

#include "RedSquirrelBenchNodes.h"
#include "RedSquirrelHumanNodes.h"

#include "RedSquirrelModelNodes.h"
#include "RedSquirrelAgentLoopNode.h"
#include "RedSquirrelAgentMergeFlow.h"

#include <algorithm>
#include <chrono>
#include <optional>

#include "RedSquirrelCodePrNodes.h"
#include "RedSquirrelGitFileDataNodes.h"
#include "RedSquirrelNightlyNode.h"
#include <deque>

namespace redsquirrel
{
	namespace
	{
		const char* kReadTools = "search_symbols\nread_symbol\nread_code\nfind_text\nsearch_docs\ncallers\ncallees\nclass_hierarchy\nfile_overview\nexplain_view";
	}

	const ChatProvider* AgentServices::Provider(const std::string& name) const
	{
		std::string wanted = name;
		std::string part = name;
		std::transform(part.begin(), part.end(), part.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		const bool isPart = part == "small" || part == "standard" || part == "strong";
		if (isPart)
		{
			const auto chosen = roles.find(part);
			wanted = chosen != roles.end() ? chosen->second : std::string();
		}
		for (const std::shared_ptr<const ChatProvider>& provider : providers)
			if (provider && (wanted.empty() || provider->Settings().name == wanted))
				return provider.get();
		if (isPart && !wanted.empty())
			return Provider({});   // the part's provider was removed from the settings: the default plays it
		return nullptr;
	}

	NodeAgent::NodeAgent()
	{
		AddProperty({ "provider", "Model", PropertyKind::Text, "", {}, "A part (Small, Standard, Strong) or a provider name from the settings; empty for the default" });
		AddProperty({ "instructions", "Instructions", PropertyKind::MultilineText,
			"You answer questions about this C++ code base. Check facts with the tools before you state them, "
			"name files and lines, and say when something is uncertain.", {}, "The system prompt" });
		AddProperty({ "inputs", "Reads", PropertyKind::List, "question\ncontext\nfeedback", {}, "Values put into the prompt, in this order; empty ones are left out" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "answer", {}, "The value that gets the answer" });
		AddProperty({ "tools", "Tools", PropertyKind::List, kReadTools, {}, "Tools the model may use" });
		AddProperty({ "maxTurns", "Model calls at most", PropertyKind::Number, "8", {}, "Each tool round is one call; tokens are the expensive part" });
		AddProperty({ "maxTokens", "Answer tokens at most", PropertyKind::Number, "2048", {}, "" });
	}

	std::string NodeAgent::Prompt(const FlowContext& context) const
	{
		std::string prompt;
		for (const std::string& key : List("inputs"))
		{
			const auto found = context.values.find(key);
			if (found == context.values.end() || found->second.empty())
				continue;
			prompt += (prompt.empty() ? "" : "\n\n") + std::string("## ") + key + "\n" + found->second;
		}
		return prompt;
	}

	NodeResult NodeAgent::Execute(FlowContext& context)
	{
		const AgentServices* services = context.services;
		if (services == nullptr)
			return "This playbook needs models and tools; start it from the chat";
		// The node's own model, else the one chosen in the chat for this run, else the default.
		std::string providerName = Text("provider");
		if (const auto chosen = context.values.find("provider"); providerName.empty() && chosen != context.values.end())
			providerName = chosen->second;
		const ChatProvider* provider = services->Provider(providerName);
		if (provider == nullptr)
			return (providerName.empty() ? std::string("No default model is set. Pick one in Settings \xE2\x80\xBA Models.")
				: "No model called '" + providerName + "' in the settings");

		const std::vector<std::string> allowed = List("tools");
		ChatRequest request;
		request.system = Text("instructions");
		request.maxTokens = Number("maxTokens", 2048);
		if (services->tools != nullptr && provider->Settings().UsesTools())
			request.tools = services->tools->Schemas(allowed);   // a text-only model answers from the context alone
		const std::string prompt = Prompt(context);
		if (prompt.empty())
			return "Nothing to work on: the values this agent reads are empty";
		request.messages.push_back({ ChatRole::User, prompt, {}, {}, false });

		const NodeId self = id;
		const TextHandler onText = services->onText ? TextHandler([services, self](std::string_view text) { services->onText(self, text); }) : TextHandler();
		const int maxTurns = (std::max)(1, Number("maxTurns", 8));
		for (int turn = 0; turn < maxTurns; ++turn)
		{
			if (context.Cancelled())
				return "Cancelled";
			if (context.steering != nullptr)
			{
				while (const std::optional<std::string> note = context.steering->Take())
				{
					request.messages.push_back({ ChatRole::User, "A note from the person while you work: " + *note, {}, {}, false });
					context.steering->Answer("The agent reads it before its next step");
				}
			}

			ModelTurn reply = provider->Complete(request, onText, context.cancel);
			if (services->onUsage)
				services->onUsage(self, reply.usage);
			if (!reply.error.empty())
				return reply.error;

			request.messages.push_back({ ChatRole::Assistant, reply.text, reply.toolCalls, {}, false });
			if (reply.toolCalls.empty())
			{
				context.values[Text("output")] = reply.text;
				return NodeState::Done;
			}
			for (const ToolCall& call : reply.toolCalls)
			{
				const bool permitted = std::find(allowed.begin(), allowed.end(), call.name) != allowed.end();
				const ToolResult result = !permitted || services->tools == nullptr
					? ToolResult{ "The tool " + call.name + " is not available to this agent", true }
					: services->tools->Run(call.name, call.arguments);
				if (services->onToolCall)
					services->onToolCall(self, call, result);
				request.messages.push_back({ ChatRole::Tool, result.content, {}, call.id, result.isError });
			}
		}
		return ("No answer after " + std::to_string(maxTurns) + " model calls; allow more or narrow the question");
	}

	std::vector<std::string> NodeAgent::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("output").empty())
			problems.push_back(name + ": the answer goes nowhere (set Writes)");
		if (List("inputs").empty())
			problems.push_back(name + ": reads no values");
		return problems;
	}

	NodeTool::NodeTool()
	{
		AddProperty({ "tool", "Tool", PropertyKind::Text, "search_symbols", {}, "A tool name" });
		AddProperty({ "arguments", "Arguments", PropertyKind::MultilineText, R"({ "query": "{{question}}" })", {},
			"JSON; {{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "toolResult", {}, "The value that gets the result" });
	}

	NodeResult NodeTool::Execute(FlowContext& context)
	{
		const AgentServices* services = context.services;
		if (services == nullptr || (services->tools == nullptr && services->actions == nullptr))
			return "This playbook needs tools; start it from the chat";
		const Json arguments = Json::parse(FillPlaceholders(Text("arguments"), context.values), nullptr, false);
		if (arguments.is_discarded())
			return "The arguments are not valid JSON";
		const bool isAction = services->actions != nullptr && services->actions->Find(Text("tool")) != nullptr;
		const ToolRegistry* registry = isAction ? services->actions : services->tools;
		if (registry == nullptr)
			return ("No tool called '" + Text("tool") + "'");
		const ToolDefinition* definition = registry->Find(Text("tool"));
		if (definition != nullptr && definition->changesFiles)
		{
			const auto approved = context.values.find(kApprovedValue);
			if (approved == context.values.end() || approved->second != "yes")
				return (Text("tool") + " changes the repository; it runs only after a person approved. Put an Approval before this step.");
		}
		const ToolResult result = registry->Run(Text("tool"), arguments);
		if (context.services->onToolCall)
			context.services->onToolCall(id, { "", Text("tool"), arguments }, result);
		if (result.isError)
			return result.content;
		context.values[Text("output")] = result.content;
		return NodeState::Done;
	}

	std::vector<std::string> NodeTool::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("tool").empty())
			problems.push_back(name + ": no tool chosen");
		if (Json::parse(FillPlaceholders(Text("arguments"), {}), nullptr, false).is_discarded())
			problems.push_back(name + ": the arguments are not valid JSON");
		return problems;
	}

	std::string FillPlaceholders(const std::string& text, const std::map<std::string, std::string>& values)
	{
		std::string filled;
		std::size_t position = 0;
		for (std::size_t open = text.find("{{"); open != std::string::npos; open = text.find("{{", position))
		{
			const std::size_t close = text.find("}}", open + 2);
			if (close == std::string::npos)
				break;
			filled.append(text, position, open - position);
			const auto found = values.find(text.substr(open + 2, close - open - 2));
			const std::string quoted = Json(found != values.end() ? found->second : std::string()).dump();
			filled += quoted.substr(1, quoted.size() - 2);   // escaped, without the quotes around it
			position = close + 2;
		}
		filled.append(text, position, std::string::npos);
		return filled;
	}

	NodeSubflow::NodeSubflow()
	{
		AddProperty({ "flow", "Playbook", PropertyKind::Text, "", {}, "The playbook to run, by its name" });
		AddProperty({ "inputs", "Reads", PropertyKind::List, "", {}, "Values handed in by name; list them (an old node with none hands in all)" });
		AddProperty({ "outputs", "Hands back", PropertyKind::List, "", {}, "Values handed back by name; a name the nested playbook did not write comes back empty" });
	}

	NodeResult NodeSubflow::Execute(FlowContext& context)
	{
		const std::string flowName = Text("flow");
		if (context.services == nullptr || !context.services->loadFlow)
			return "Run playbook needs the playbook library; run this playbook from the chat or the Playbooks page";
		if (context.depth >= 4)
			return ("Run playbook nests more than 4 deep at " + flowName + "; does a playbook run itself?");
		std::unique_ptr<FlowGraph> inner = context.services->loadFlow(flowName);
		if (!inner)
			return ("No playbook named " + flowName);
		FlowContext innerContext;
		innerContext.cancel = context.cancel;
		innerContext.steering = context.steering;
		innerContext.services = context.services;
		innerContext.depth = context.depth + 1;
		innerContext.stepCap = inner->stepCap;
		const std::vector<std::string> inputs = List("inputs");
		if (inputs.empty())
			innerContext.values = context.values;
		for (const std::string& input : inputs)
			if (const auto found = context.values.find(input); found != context.values.end())
				innerContext.values[input] = found->second;
		const auto tell = [&](AgentNestedEvent::Kind kind, const std::string& message)
		{
			if (!context.services->onNested)
				return;
			AgentNestedEvent event;
			event.kind = kind;
			event.flow = flowName;
			event.depth = innerContext.depth;
			event.message = message;
			event.stepsDone = innerContext.stepsDone;
			event.stepCap = innerContext.stepCap;
			context.services->onNested(event);
		};
		tell(AgentNestedEvent::Kind::Begin, std::string());
		const NodeResult result = RunFlowInline(*inner, innerContext);
		const std::vector<std::string> outputs = List("outputs");
		std::string note;
		if (result.state == NodeState::Done)
		{
			for (const std::string& output : outputs)
			{
				const auto found = innerContext.values.find(output);
				if (found == innerContext.values.end())
				{
					context.values[output] = std::string();
					note += (note.empty() ? "" : ", ") + output;
				}
				else
					context.values[output] = found->second;
			}
			if (outputs.empty())
				for (const auto& [key, value] : innerContext.values)
					context.values[key] = value;
			if (!note.empty())
				note = "not written by " + flowName + ": " + note;
		}
		tell(AgentNestedEvent::Kind::End, note);
		if (result.state != NodeState::Done)
			return (flowName + ": " + result.message);
		const auto reason = innerContext.values.find("end_reason");
		if (reason != innerContext.values.end() && !reason->second.empty())
		{
			context.values["end_reason"] = reason->second;
			return reason->second;   // the nested flow ended with a reason: this run stops with it
		}
		return NodeState::Done;
	}

	std::vector<std::string> NodeSubflow::Problems() const
	{
		return (Text("flow").empty() ? std::vector<std::string>{ name + ": no playbook chosen" } : std::vector<std::string>{});
	}

	NodeResult RunFlowInline(FlowGraph& flow, FlowContext& context)
	{
		std::deque<NodeId> pending = { kStartNodeId };
		std::map<NodeId, int> visits;
		while (!pending.empty() || PullDeferred(context.values, pending))
		{
			if (context.Cancelled())
				return "Stopped";
			FlowNode* node = flow.Find(pending.front());
			pending.pop_front();
			if (node == nullptr)
				continue;
			if (++visits[node->id] > flow.VisitLimit(node->id))
				return (node->name + " ran " + std::to_string(flow.VisitLimit(node->id)) + " times; the playbook allows no more");
			const bool counted = (context.depth > 0 && node->id != kStartNodeId && node->id != kEndNodeId);
			if (counted && context.stepCap > 0 && context.stepsDone >= context.stepCap)
				return ("The nested playbook " + flow.name + " ran more than its " + std::to_string(context.stepCap) + " steps");
			const auto began = std::chrono::steady_clock::now();
			NodeResult result = NodeState::Error;
			try
			{
				if (context.dryRun && !RunsInDryRun(node->Type()))
					result = NodeResult(NodeState::Done, kPin1, "Dry run: not executed");
				else
					result = node->Execute(context);
			}
			catch (const std::exception& error)
			{
				result = NodeResult(std::string("Failed: ") + error.what());
			}
			if (counted)
			{
				++context.stepsDone;
				if (context.services != nullptr && context.services->onNested)
				{
					AgentNestedEvent event;
					event.kind = AgentNestedEvent::Kind::Step;
					event.flow = flow.name;
					event.depth = context.depth;
					event.node = node;
					event.state = result.state;
					event.message = result.message;
					event.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
					event.stepsDone = context.stepsDone;
					event.stepCap = context.stepCap;
					context.services->onNested(event);
				}
			}
			if (result.state == NodeState::Ready)
				return (node->name + " waits for a person; put approvals in the outer playbook");
			if (result.state != NodeState::Done && result.state != NodeState::DoneAlt)
			{
				const std::string message = result.message.empty() ? std::string("failed") : result.message;
				const std::optional<ErrorRoute> route = RouteError(flow, *node, message, context.values);
				if (!route)
					return (node->name + ": " + message);
				std::erase_if(pending, [&](NodeId waiting) { return route->drop.count(waiting) != 0; });
				pending.insert(pending.end(), route->next.begin(), route->next.end());
				continue;
			}
			for (const NodeLink& connection : node->connections)
				if (connection.outputPin == result.outputPin && result.outputPin != kNoPin)
					pending.push_back(connection.target);
		}
		if (const std::optional<std::string> open = OpenBranches(flow, context.values))
			return NodeResult(*open);
		return NodeState::Done;
	}

	void RegisterAgentNodes(FlowRegistry& registry)
	{
		// The node families on the spec system (Git, Files, Data, Code, PR).
		RegisterGitFileDataNodes(registry);
		RegisterCodePrNodes(registry);
		RegisterNightlyNodes(registry);
		registry.Register<NodeAgent>("Agent/Agent");
		registry.Register<NodeTool>("Agent/Tool");
		registry.Register<NodeSubflow>("Flow/Subflow");
		RegisterMergeNodes(registry);
		RegisterModelNodes(registry);
		RegisterAgentLoopNode(registry);
		RegisterHumanNodes(registry);
		RegisterPrNodes(registry);
#ifdef REDSQUIRREL_WITH_TESTBENCH
		RegisterBenchNodes(registry);
#endif
	}
}
