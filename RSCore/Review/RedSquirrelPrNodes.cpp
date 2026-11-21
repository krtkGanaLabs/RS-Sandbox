#include "RedSquirrelPrNodes.h"

#include <cctype>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPromptParts.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kHeaderValue = "prompt.header";
		constexpr const char* kFooterValue = "prompt.footer";
		constexpr const char* kExtraValue = "prompt.extra";
		constexpr const char* kCardPrefix = "card.";

		void Set(FlowNode& node, const std::string& key, const std::string& value)
		{
			if (NodeProperty* property = node.Property(key))
				property->value = value;
		}

		std::string CardTitle(const std::string& id)
		{
			return (std::string("Card: ") + id);
		}
	}

	void RegisterPrNodes(FlowRegistry& registry)
	{
		registry.Register<NodeGatherContext>("PR/GatherContext");
		registry.Register<NodePostComment>("ADO/PostComment");
		RegisterPromptPartNodes(registry);
	}

	NodeGatherContext::NodeGatherContext()
	{
		AddProperty({ "branch", "Branch", PropertyKind::Text, "{{question}}", {}, "The branch to gather for; empty is the checked-out one. {{name}} is replaced by that value" });
		AddProperty({ "pr", "Pull request", PropertyKind::Number, "0", {}, "A pull request number of the Azure DevOps copy; 0 uses the branch" });
		AddProperty({ "depth", "Depth", PropertyKind::Choice, "small", { "small", "full" }, "small: changed code, signatures, types. full: adds call sites, callee bodies, tests, class family, commits" });
		AddProperty({ "flow", "PR playbook", PropertyKind::Text, "Review", {}, "Whose prompts wrap the packet: Review, Self-review, Describe, Test plan, Risk check or a playbook of .redsquirrel/flows/pr" });
		AddProperty({ "guidelineTags", "Guideline tags", PropertyKind::Text, "", {}, "The tags whose guideline cards (rules.json) the Guidelines card takes, \"naming, threading\"; empty: the playbook's, else every card" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "packet", {}, "The packet text; <name>.id, .tokens and .card.<id> get the rest" });
	}

	NodeResult NodeGatherContext::Execute(FlowContext& context)
	{
		const AgentServices* services = context.services;
		if (services == nullptr || services->commands == nullptr)
			return "This step needs RedSquirrel's commands; start the playbook from the app or rs";
		if (services->commands->Find("pr_context") == nullptr)
			return "The pr_context command is not available in this build";
		Json arguments = { { "branch", FillValues(Text("branch"), context.values) }, { "pr", Number("pr", 0) }, { "flow", Text("flow") },
			{ "depth", Text("depth") }, { "with_cards", true } };
		const std::vector<std::string> tags = ParseTagList(Text("guidelineTags"));
		if (!tags.empty())
			arguments["guideline_tags"] = tags;
		const CommandResult result = services->commands->Run("pr_context", arguments, services->caller);
		const std::string output = Text("output");
		if (!result.error.empty())
		{
			context.values[output] = result.error;
			return { NodeState::DoneAlt, kPin2, result.error, true };
		}
		context.values[output] = result.text;
		context.values[output + ".id"] = result.data.value("id", std::string());
		context.values[output + ".tokens"] = std::to_string(result.data.value("gatherTokens", 0));
		context.values[output + ".footer"] = result.data.value("footer", std::string());
		context.values[output + ".extra"] = result.data.value("extra", std::string());
		for (const Json& card : result.data.value("cards", Json::array()))
			context.values[output + "." + kCardPrefix + card.value("id", std::string())] = card.value("text", std::string());
		return { NodeState::Done, kPin1 };
	}

	std::vector<std::string> NodeGatherContext::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("output").empty())
			problems.push_back("the packet goes nowhere (set Writes)");
		if (Text("flow").empty())
			problems.push_back("no PR playbook named");
		return problems;
	}

	std::filesystem::path OutboxFile(const std::filesystem::path& repoRoot, const std::string& branch, const std::string& kind)
	{
		std::string safe;
		for (const char letter : branch.empty() ? std::string("current") : branch)
			safe.push_back(std::isalnum(static_cast<unsigned char>(letter)) || letter == '-' || letter == '_' ? letter : '-');
		// Only the three kinds name a file, whatever a flow file says.
		const std::string known = kind == "reply" || kind == "description" ? kind : std::string("comment");
		return (repoRoot / ".redsquirrel" / "outbox" / ("pr-" + safe + "-" + known + ".md"));
	}

	NodePostComment::NodePostComment()
	{
		AddProperty({ "kind", "Posts", PropertyKind::Choice, "comment", { "comment", "reply", "description" }, "A new comment, replies to the threads, or the description" });
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "{{answer}}", {}, "Markdown; {{name}} is replaced by that value" });
		AddProperty({ "branch", "Branch", PropertyKind::Text, "{{question}}", {}, "Whose pull request; {{name}} is replaced by that value" });
		AddProperty({ "output", "Writes", PropertyKind::Text, "posted", {}, "Gets the outbox file" });
	}

	NodeResult NodePostComment::Execute(FlowContext& context)
	{
		const auto approved = context.values.find(kApprovedValue);
		if (approved == context.values.end() || approved->second != "yes")
			return "A pull request comment goes out only after a person approved it; put an Approval before this step";
		const std::string kind = Text("kind");
		if (kind != "comment" && kind != "reply" && kind != "description")
			return NodeResult("Posts \"" + kind + "\": only comment, reply or description");
		const std::string text = FillValues(Text("text"), context.values);
		if (text.find_first_not_of(" \t\r\n") == std::string::npos)
			return "Nothing to post: the text is empty";
		std::string where = "the run's values";
		if (context.services != nullptr && !context.services->root.empty())
		{
			const std::filesystem::path file = OutboxFile(context.services->root, FillValues(Text("branch"), context.values), Text("kind"));
			std::string error;
			if (!WriteFileAtomic(file, text, error, false))
				return ("The outbox file could not be written: " + error);
			where = ToUtf8(file);
		}
		if (context.services != nullptr && context.services->onShow)
			context.services->onShow(id, "To post: " + Text("kind"), text, {});
		context.values[Text("output")] = where;
		return { NodeState::Done, kPin1, "In the outbox: " + where };
	}

	std::vector<std::string> NodePostComment::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("text").find_first_not_of(" \t\r\n") == std::string::npos)
			problems.push_back("nothing to post");
		if (Text("kind") != "comment" && Text("kind") != "reply" && Text("kind") != "description")
			problems.push_back("posts \"" + Text("kind") + "\": only comment, reply or description");
		return problems;
	}

	const FlowRegistry& PrFlowRegistry()
	{
		static const FlowRegistry registry = []
		{
			FlowRegistry made;
			RegisterAgentNodes(made);   // includes the PR step
			return made;
		}();
		return registry;
	}

	std::unique_ptr<FlowGraph> PrFlowToGraph(const FlowRegistry& registry, const PrFlow& flow)
	{
		auto graph = std::make_unique<FlowGraph>(registry);
		graph->name = flow.name;
		graph->section = "Pull requests";
		graph->description = "The pull request packet for " + flow.name + ": gather the context, then the prompts and cards around it.";
		if (FlowNode* start = graph->Find(kStartNodeId))
			Set(*start, "asks", "branch");

		NodeId previous = kStartNodeId;
		float row = 0.0f;
		const auto append = [&](const char* type, const std::string& name) -> FlowNode*
		{
			FlowNode* node = graph->Add(type, name, { 40.0f + row * 230.0f, 60.0f });
			if (node == nullptr)
				return nullptr;
			row += 1.0f;
			graph->Connect(previous, kPin1, node->id, kPin1);
			previous = node->id;
			return node;
		};
		NodeId gatherId = 0;
		if (FlowNode* gather = append("NodeGatherContext", "Gather context"))
		{
			Set(*gather, "flow", flow.name);
			Set(*gather, "guidelineTags", JoinTagList(flow.guidelineTags));
			gatherId = gather->id;
		}
		if (FlowNode* header = append("NodeValue", "Header"))
		{
			Set(*header, "output", kHeaderValue);
			Set(*header, "text", flow.header);
		}
		for (const std::string& id : flow.cardsOn)
			if (FlowNode* card = append("NodeValue", CardTitle(id)))
			{
				Set(*card, "output", kCardPrefix + id);
				Set(*card, "text", "{{packet." + std::string(kCardPrefix) + id + "}}");
			}
		if (FlowNode* extra = append("NodeValue", "Extra prompt"))
		{
			Set(*extra, "output", kExtraValue);
			Set(*extra, "text", flow.extra);
		}
		if (FlowNode* footer = append("NodeValue", "Footer"))
		{
			Set(*footer, "output", kFooterValue);
			Set(*footer, "text", flow.footer);
		}
		graph->Connect(previous, kPin1, kEndNodeId, kPin1);
		if (gatherId != 0)
			graph->Connect(gatherId, kPin2, kEndNodeId, kPin1);   // a failed gather ends the flow, the reason in the packet value
		FlowNode* end = graph->Find(kEndNodeId);
		if (end != nullptr)
			end->position = { 40.0f + row * 230.0f, 60.0f };
		return graph;
	}

	std::optional<PrFlow> PrFlowFromGraph(const FlowGraph& graph)
	{
		if (graph.name.empty())
			return std::nullopt;
		PrFlow flow;
		flow.name = graph.name;
		bool gathers = false;
		NodeId current = kStartNodeId;
		for (int guard = 0; guard < 200; ++guard)
		{
			const FlowNode* node = graph.Find(current);
			if (node == nullptr || node->connections.empty())
				break;
			current = node->connections.front().target;
			const FlowNode* next = graph.Find(current);
			if (next == nullptr || next->Type() == "NodeEnd")
				break;
			if (next->Type() == "NodeGatherContext")
			{
				gathers = true;
				flow.guidelineTags = ParseTagList(next->Text("guidelineTags"));
			}
			else if (next->Type() == "NodePromptParts")
			{
				// A flow made of prompt parts: the studio shows the parts' texts and the packet cards of the set.
				const std::vector<PromptPart>& parts = BuiltInPromptParts();
				if (const PromptPart* header = FindPromptPart(parts, PromptPartKind::Header, next->Text("header")))
					flow.header = header->text;
				if (const PromptPart* footer = FindPromptPart(parts, PromptPartKind::Footer, next->Text("footer")))
					flow.footer = footer->text;
				flow.extra = next->Text("extra");
				flow.cardsOn = { "header" };
				if (const PromptPart* cards = FindPromptPart(parts, PromptPartKind::Cards, next->Text("cards")))
					for (const std::string& entry : cards->cards)
					{
						const std::string id = entry.substr(0, entry.find(':'));
						if (id == "story" || id == "pr" || id == "changes" || id == "context" || id == "checks" || id == "guidelines")
							flow.cardsOn.push_back(id);
					}
				flow.cardsOn.push_back("extra");
			}
			else if (next->Type() == "NodeValue")
			{
				const std::string output = next->Text("output");
				if (output == kHeaderValue)
					flow.header = next->Text("text");
				else if (output == kFooterValue)
					flow.footer = next->Text("text");
				else if (output == kExtraValue)
					flow.extra = next->Text("text");
				else if (output.rfind(kCardPrefix, 0) == 0)
					flow.cardsOn.push_back(output.substr(std::string(kCardPrefix).size()));
			}
		}
		if (!gathers)
			return std::nullopt;
		return flow;
	}
}
