#include "RedSquirrelFlowRegistry.h"

#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelLogicNodes.h"

namespace redsquirrel
{
	FlowRegistry::FlowRegistry()
	{
		Register<NodeStart>("Flow/Start", false);
		Register<NodeEnd>("Flow/End", false);
		Register<NodeApproval>("Flow/Approval");
		Register<NodeBranch>("Flow/Branch");
		Register<NodeValue>("Flow/Value");
		RegisterLogicNodes(*this);
		RegisterControlNodes(*this);
		Register<NodePlaceholder>("Flow/Placeholder", false);   // made by an import for a step it does not know
	}

	std::unique_ptr<FlowNode> FlowRegistry::Create(const std::string& type) const
	{
		const auto factory = factories.find(type);
		return factory == factories.end() ? nullptr : factory->second();
	}

	void FlowRegistry::Describe(FlowNode& node, const std::string& type, std::string description)
	{
		node.type = type;
		node.description = std::move(description);
		if (node.name.empty())
			node.name = type.substr(4);
	}

	NodeApproval::NodeApproval()
	{
		AddProperty({ "value", "Shows", PropertyKind::Text, "plan", {}, "The value to approve, e.g. plan or diff" });
		AddProperty({ "noteTo", "Rejection note goes to", PropertyKind::Text, "feedback", {}, "Where the next step finds why it was rejected" });
	}

	NodeResult NodeApproval::Execute(FlowContext& context)
	{
		if (context.decision.empty())
			return { NodeState::Ready, kPin1, "Waiting for approval of " + Text("value") };
		const bool approved = context.decision == "approved";
		if (!approved)
			context.values[Text("noteTo")] = context.decisionNote;
		else
			context.values[kApprovedValue] = "yes";   // a step that changes something runs only after this
		context.decision.clear();
		context.decisionNote.clear();
		return approved ? NodeResult(NodeState::Done, kPin1) : NodeResult(NodeState::DoneAlt, kPin2);
	}

	NodeValue::NodeValue()
	{
		AddProperty({ "output", "Writes", PropertyKind::Text, "branch", {}, "The value it writes" });
		AddProperty({ "text", "Text", PropertyKind::MultilineText, "review/{{question}}", {}, "{{name}} is replaced by that value" });
	}

	NodeResult NodeValue::Execute(FlowContext& context)
	{
		if (Text("output").empty())
			return "Writes nothing: set Writes";
		context.values[Text("output")] = FillValues(Text("text"), context.values);
		return NodeState::Done;
	}

	std::string FillValues(const std::string& text, const std::map<std::string, std::string>& values)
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
			if (found != values.end())
				filled += found->second;
			position = close + 2;
		}
		filled.append(text, position, std::string::npos);
		return filled;
	}

	NodeBranch::NodeBranch()
	{
		AddProperty({ "value", "Value", PropertyKind::Text, "tests", {}, "The value to look at" });
		AddProperty({ "match", "Matches", PropertyKind::Text, "passed", {}, "The text that means Yes" });
		AddProperty({ "contains", "Contains instead of equals", PropertyKind::Toggle, "false", {}, "" });
	}

	NodeResult NodeBranch::Execute(FlowContext& context)
	{
		const std::string& value = context.values[Text("value")];
		const std::string match = Text("match");
		const bool yes = Toggle("contains") ? value.find(match) != std::string::npos : value == match;
		return yes ? NodeResult(NodeState::Done, kPin1) : NodeResult(NodeState::DoneAlt, kPin2);
	}
}
