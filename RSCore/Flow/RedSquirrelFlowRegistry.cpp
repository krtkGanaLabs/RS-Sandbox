#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	FlowRegistry::FlowRegistry()
	{
		Register<NodeStart>("Flow/Start", false);
		Register<NodeEnd>("Flow/End", false);
		Register<NodeApproval>("Flow/Approval");
		Register<NodeBranch>("Flow/Branch");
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
		context.decision.clear();
		context.decisionNote.clear();
		return approved ? NodeResult(NodeState::Done, kPin1) : NodeResult(NodeState::DoneAlt, kPin2);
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
