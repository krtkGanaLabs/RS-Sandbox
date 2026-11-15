#include <gtest/gtest.h>

#include <algorithm>

#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowRun.h"

using namespace redsquirrel;

namespace
{
	FlowNode* AddNode(FlowGraph& flow, const std::string& type, const std::map<std::string, std::string>& settings, const std::string& name)
	{
		FlowNode* node = flow.Add(type, name);
		EXPECT_NE(node, nullptr) << type;
		if (node == nullptr)
			return nullptr;
		for (const auto& [key, value] : settings)
		{
			NodeProperty* property = node->Property(key);
			EXPECT_NE(property, nullptr) << type << "." << key;
			if (property != nullptr)
				property->value = value;
		}
		return node;
	}

	bool AnyContains(const std::vector<std::string>& lines, const std::string& part)
	{
		return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; });
	}

	// Start -> Value(text) -> Compare(== expected) -> End on both outputs; the Compare reads the Value through a wire.
	struct WiredFlow
	{
		std::unique_ptr<FlowGraph> flow;
		FlowNode* value = nullptr;
		FlowNode* compare = nullptr;
	};

	WiredFlow MakeWiredFlow(const FlowRegistry& registry, const std::string& text, const std::string& expected)
	{
		WiredFlow made{ std::make_unique<FlowGraph>(registry) };
		made.value = AddNode(*made.flow, "NodeValue", { { "text", text } }, "greeting");
		made.compare = AddNode(*made.flow, "NodeCompare", { { "op", "==" }, { "expected", expected }, { "writes", "same" } }, "check");
		EXPECT_EQ(made.flow->Connect(kStartNodeId, kPin1, made.value->id, kPin1), "");
		EXPECT_EQ(made.flow->Connect(made.value->id, kPin1, made.compare->id, kPin1), "");
		EXPECT_EQ(made.flow->Connect(made.compare->id, kPin1, kEndNodeId, kPin1), "");
		EXPECT_EQ(made.flow->Connect(made.compare->id, kPin2, kEndNodeId, kPin1), "");
		EXPECT_EQ(made.flow->ConnectData(made.value->id, "value", made.compare->id, "value"), "");
		return made;
	}

	std::vector<NodeTrace> RunDry(const FlowGraph& flow)
	{
		FlowContext context;
		context.dryRun = true;
		FlowRun run(flow, std::move(context));
		run.Start();
		run.WaitUntilStopped();
		EXPECT_EQ(run.Status(), RunStatus::Finished);
		return run.Trace();
	}

	const NodeTrace* TraceOf(const std::vector<NodeTrace>& trace, NodeId node)
	{
		const auto found = std::find_if(trace.begin(), trace.end(), [&](const NodeTrace& entry) { return entry.node == node; });
		return (found == trace.end() ? nullptr : &*found);
	}
}

TEST(FlowWires, ConnectSetsTheKeyOnBothEnds)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	const std::string key = WireKey({ made.value->id, "value", made.compare->id, "value" });
	EXPECT_EQ(made.flow->Wires().size(), 1u);
	EXPECT_EQ(made.value->Text("output"), key);
	EXPECT_EQ(made.compare->Text("value"), key);
}

TEST(FlowWires, TypeMismatchIsRefusedWithTheReason)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* value = AddNode(flow, "NodeValue", {}, "text source");
	FlowNode* counter = AddNode(flow, "NodeCounter", {}, "counter");
	const std::string reason = flow.ConnectData(value->id, "value", counter->id, "count");
	EXPECT_FALSE(reason.empty());
	EXPECT_NE(reason.find("not"), std::string::npos) << reason;
	EXPECT_TRUE(flow.Wires().empty());
}

TEST(FlowWires, ASecondWireIntoOneInputIsRefused)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	FlowNode* other = AddNode(*made.flow, "NodeValue", { { "output", "other" } }, "other");
	const std::string reason = made.flow->ConnectData(other->id, "value", made.compare->id, "value");
	EXPECT_NE(reason.find("already has a wire"), std::string::npos) << reason;
	EXPECT_EQ(made.flow->Wires().size(), 1u);
	EXPECT_EQ(other->Text("output"), "other");   // a refused wire changes nothing
}

TEST(FlowWires, UnknownNodesAndPortsAreRefused)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	FlowNode* spare = AddNode(*made.flow, "NodeSwitch", {}, "spare");
	EXPECT_EQ(made.flow->ConnectData(99, "value", spare->id, "value"), "unknown node");
	EXPECT_EQ(made.flow->ConnectData(made.value->id, "nothing", spare->id, "value"), "unknown port");
	EXPECT_EQ(made.flow->ConnectData(made.value->id, "value", spare->id, "nothing"), "unknown port");
}

TEST(FlowWires, StartEndAndSameNodeHaveNoWires)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	EXPECT_NE(made.flow->ConnectData(kStartNodeId, "value", made.compare->id, "value").find("Start and End"), std::string::npos);
	EXPECT_NE(made.flow->ConnectData(made.value->id, "value", kEndNodeId, "value").find("Start and End"), std::string::npos);
	FlowNode* counter = AddNode(*made.flow, "NodeCounter", {}, "counter");
	EXPECT_FALSE(made.flow->ConnectData(counter->id, "count", counter->id, "count").empty());
}

TEST(FlowWires, DisconnectClearsTheInputSetting)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	const DataWire wire = made.flow->Wires().front();
	made.flow->DisconnectData(wire);
	EXPECT_TRUE(made.flow->Wires().empty());
	EXPECT_TRUE(made.compare->Text("value").empty());
}

TEST(FlowWires, RemovingANodeDropsItsWires)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	EXPECT_TRUE(made.flow->Remove(made.value->id));
	EXPECT_TRUE(made.flow->Wires().empty());
	EXPECT_TRUE(made.compare->Text("value").empty());   // its source is gone
}

TEST(FlowWires, RemovingTheTargetDropsTheWireToo)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	EXPECT_TRUE(made.flow->Remove(made.compare->id));
	EXPECT_TRUE(made.flow->Wires().empty());
}

TEST(FlowWires, TwoWiresFromOneOutputShareTheKey)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	FlowNode* choice = AddNode(*made.flow, "NodeSwitch", {}, "choice");
	EXPECT_EQ(made.flow->ConnectData(made.value->id, "value", choice->id, "value"), "");
	EXPECT_EQ(made.flow->Wires().size(), 2u);
	EXPECT_EQ(choice->Text("value"), made.compare->Text("value"));
	EXPECT_EQ(choice->Text("value"), made.value->Text("output"));
}

TEST(FlowWires, ARunHandsTheValueOnThroughTheWireAndTracesIt)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	const std::vector<NodeTrace> trace = RunDry(*made.flow);

	const NodeTrace* valueTrace = TraceOf(trace, made.value->id);
	const NodeTrace* compareTrace = TraceOf(trace, made.compare->id);
	ASSERT_NE(valueTrace, nullptr);
	ASSERT_NE(compareTrace, nullptr);
	EXPECT_EQ(valueTrace->visit, 1);
	EXPECT_EQ(valueTrace->outputs.at("value"), "hello");
	EXPECT_EQ(compareTrace->inputs.at("value"), "hello");
	EXPECT_EQ(compareTrace->outputs.at("result"), "true");   // the wired value really was compared
	EXPECT_EQ(compareTrace->state, NodeState::Done);
	EXPECT_GE(valueTrace->milliseconds, 0.0);
	EXPECT_GE(compareTrace->milliseconds, 0.0);
	// Start, Value, Compare, End in the order they ran.
	ASSERT_EQ(trace.size(), 4u);
	EXPECT_EQ(trace.front().node, kStartNodeId);
	EXPECT_EQ(trace.back().node, kEndNodeId);
}

TEST(FlowWires, AWiredValueThatDiffersTakesTheOtherOutput)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "goodbye");
	const std::vector<NodeTrace> trace = RunDry(*made.flow);
	const NodeTrace* compareTrace = TraceOf(trace, made.compare->id);
	ASSERT_NE(compareTrace, nullptr);
	EXPECT_EQ(compareTrace->inputs.at("value"), "hello");
	EXPECT_EQ(compareTrace->outputs.at("result"), "false");
}

TEST(FlowWires, TraceValuesOverFourThousandCharactersAreCut)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, std::string(5000, 'x'), "short");
	const std::vector<NodeTrace> trace = RunDry(*made.flow);
	const NodeTrace* valueTrace = TraceOf(trace, made.value->id);
	ASSERT_NE(valueTrace, nullptr);
	const std::string& shown = valueTrace->outputs.at("value");
	EXPECT_LT(shown.size(), 4010u);
	EXPECT_EQ(shown.substr(shown.size() - 3), "\xE2\x80\xA6");
}

TEST(FlowWires, ProblemsListARequiredInputWithoutAValue)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	EXPECT_FALSE(AnyContains(made.flow->Problems(), "has no value (wire it or set it)"));
	// Cut the wire and empty the setting: neither gives the Compare its value any more.
	made.flow->DisconnectData(made.flow->Wires().front());
	const std::vector<std::string> problems = made.flow->Problems();
	EXPECT_TRUE(AnyContains(problems, "check: Value has no value (wire it or set it)"));
}

TEST(FlowWires, ProblemsListAWireWhoseTypesNoLongerFit)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	FlowNode* counter = AddNode(*made.flow, "NodeCounter", {}, "counter");
	// The checks in ConnectData stop such a wire, so write one as an older file or a changed spec could leave it.
	const_cast<std::vector<DataWire>&>(made.flow->Wires()).push_back({ made.value->id, "value", counter->id, "count" });
	EXPECT_TRUE(AnyContains(made.flow->Problems(), "greeting -> counter: "));
	EXPECT_FALSE(AnyContains(made.flow->Problems(), "greeting -> check: "));
}

// Found by the mutation sweep (tools/mutation).
TEST(FlowWires, AnotherNodesWireOfTheSamePortNameKeepsItsOwnKey)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	const std::string firstKey = made.compare->Text("value");
	FlowNode* other = AddNode(*made.flow, "NodeValue", { { "text", "bye" } }, "farewell");
	FlowNode* choice = AddNode(*made.flow, "NodeSwitch", {}, "choice");
	EXPECT_EQ(made.flow->ConnectData(other->id, "value", choice->id, "value"), "");
	EXPECT_EQ(made.compare->Text("value"), firstKey) << "a wire from another node, with the same port name, must not rebind this one";
	EXPECT_EQ(choice->Text("value"), WireKey({ other->id, "value", choice->id, "value" }));
	EXPECT_NE(choice->Text("value"), firstKey);
}

TEST(FlowWires, ProblemsNameAWireWithAMissingPortOnEitherEnd)
{
	const FlowRegistry registry;
	WiredFlow made = MakeWiredFlow(registry, "hello", "hello");
	FlowNode* choice = AddNode(*made.flow, "NodeSwitch", {}, "choice");
	auto& wires = const_cast<std::vector<DataWire>&>(made.flow->Wires());
	wires.push_back({ made.value->id, "gone", choice->id, "value" });   // no such output
	EXPECT_TRUE(AnyContains(made.flow->Problems(), "greeting -> choice: a port of the wire no longer exists"));
	wires.back() = { made.value->id, "value", choice->id, "gone" };      // no such input
	EXPECT_TRUE(AnyContains(made.flow->Problems(), "greeting -> choice: a port of the wire no longer exists"));
}
