#include <gtest/gtest.h>

#include "RedSquirrelFlowSpec.h"

using namespace redsquirrel;
#include <set>
#include <string>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowRegistry.h"

namespace
{
	// The registry the app makes: the flow nodes and everything RegisterAgentNodes adds.
	NodeSpec Bare(const char* type, const char* id, const char* title, const char* category)
	{
		NodeSpec spec;
		spec.type = type;
		spec.id = id;
		spec.title = title;
		spec.category = category;
		return spec;
	}

	FlowRegistry FullRegistry()
	{
		FlowRegistry registry;
		RegisterAgentNodes(registry);
		return registry;
	}
}

TEST(FlowSpec, EveryRegisteredTypeHasASpec)
{
	const FlowRegistry registry = FullRegistry();
	ASSERT_GE(registry.Types().size(), 30u);
	for (const NodeTypeEntry& entry : registry.Types())
	{
		const NodeSpec* spec = BuiltInNodeSpecs().Find(entry.type);
		ASSERT_NE(spec, nullptr) << entry.type;
		EXPECT_EQ(spec->summary, entry.summary) << entry.type;
		EXPECT_EQ(spec->forUser, entry.forUser) << entry.type;
	}
}

TEST(FlowSpec, EverySpecHasABuiltInNodeOrIsATestbenchOne)
{
	const FlowRegistry registry = FullRegistry();
	for (const NodeSpec* spec : BuiltInNodeSpecs().All())
	{
		if (registry.Create(spec->type) == nullptr)
		{
			EXPECT_TRUE(spec->category == "Tests" || spec->category == "APACE") << spec->type;   // only built with the test bench
		}
	}
}

TEST(FlowSpec, EverySettingKeyIsAPropertyOfTheNode)
{
	const FlowRegistry registry = FullRegistry();
	for (const NodeSpec* spec : BuiltInNodeSpecs().All())
	{
		const std::unique_ptr<FlowNode> node = registry.Create(spec->type);
		if (node == nullptr)
			continue;
		for (const DataPortSpec& port : spec->inputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << spec->type << " input " << port.name;
		for (const DataPortSpec& port : spec->outputs)
			EXPECT_NE(node->Property(port.settingKey), nullptr) << spec->type << " output " << port.name;
	}
}

TEST(FlowSpec, IdsAndTypesAreUniqueAndWellFormed)
{
	std::set<std::string> ids;
	std::set<std::string> types;
	for (const NodeSpec* spec : BuiltInNodeSpecs().All())
	{
		EXPECT_TRUE(ids.insert(spec->id).second) << spec->id;
		EXPECT_TRUE(types.insert(spec->type).second) << spec->type;
		EXPECT_EQ(spec->type.rfind("Node", 0), 0u) << spec->type;
		EXPECT_EQ(spec->id.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ /"), std::string::npos) << spec->id;
		EXPECT_NE(spec->id.find('.'), std::string::npos) << spec->id;
		EXPECT_FALSE(spec->summary.empty()) << spec->type;
		EXPECT_FALSE(spec->docs.empty()) << spec->type;
	}
	EXPECT_GE(ids.size(), 42u);
}

TEST(FlowSpec, PortNamesAreUniqueInsideANodeSide)
{
	for (const NodeSpec* spec : BuiltInNodeSpecs().All())
	{
		std::set<std::string> inputs;
		std::set<std::string> outputs;
		for (const DataPortSpec& port : spec->inputs)
			EXPECT_TRUE(inputs.insert(port.name).second) << spec->type << " " << port.name;
		for (const DataPortSpec& port : spec->outputs)
		{
			EXPECT_TRUE(outputs.insert(port.name).second) << spec->type << " " << port.name;
			EXPECT_FALSE(port.required) << spec->type << " output " << port.name;
		}
	}
}

TEST(FlowSpec, FindByIdAndType)
{
	const NodeSpec* byType = BuiltInNodeSpecs().Find("NodeApproval");
	ASSERT_NE(byType, nullptr);
	EXPECT_EQ(byType->id, "flow.approval");
	EXPECT_EQ(byType->category, "Flow");
	EXPECT_EQ(BuiltInNodeSpecs().Find("flow.approval"), byType);
	EXPECT_EQ(BuiltInNodeSpecs().Find("NodeNoSuchThing"), nullptr);
	EXPECT_EQ(BuiltInNodeSpecs().Find("flow.nothing"), nullptr);
	const NodeSpec* forEach = BuiltInNodeSpecs().Find("loop.for_each");
	ASSERT_NE(forEach, nullptr);
	EXPECT_EQ(forEach->title, "For Each");
	EXPECT_EQ(BuiltInNodeSpecs().Find("tests.run_suite")->type, "NodeRunSuite");
	EXPECT_EQ(BuiltInNodeSpecs().Find("NodePostComment")->category, "ADO");
}

TEST(FlowSpec, StartAndEndAreNotForUsers)
{
	EXPECT_FALSE(BuiltInNodeSpecs().Find("NodeStart")->forUser);
	EXPECT_FALSE(BuiltInNodeSpecs().Find("NodeEnd")->forUser);
	EXPECT_FALSE(BuiltInNodeSpecs().Find("NodePlaceholder")->forUser);
	EXPECT_TRUE(BuiltInNodeSpecs().Find("NodeBranch")->forUser);
}

TEST(FlowSpec, PortLookupAndSettings)
{
	const NodeSpec* approval = BuiltInNodeSpecs().Find("NodeApproval");
	ASSERT_NE(approval, nullptr);
	const DataPortSpec* value = approval->Input("value");
	ASSERT_NE(value, nullptr);
	EXPECT_EQ(value->settingKey, "value");
	EXPECT_TRUE(value->required);
	EXPECT_EQ(approval->Input("note"), nullptr);
	const DataPortSpec* note = approval->Output("note");
	ASSERT_NE(note, nullptr);
	EXPECT_EQ(note->settingKey, "noteTo");
	EXPECT_EQ(note->type, PortType::Text);
	const NodeSpec* forEach = BuiltInNodeSpecs().Find("NodeForEach");
	EXPECT_EQ(forEach->Input("items")->settingKey, "from");
	EXPECT_EQ(forEach->Output("index")->type, PortType::Number);
}

TEST(FlowSpec, CategoriesInPaletteOrder)
{
	const std::vector<std::string> expected = { "Flow", "Logic", "Loop", "Data", "AI", "Agent", "Tools", "Human", "Tests", "APACE", "PR", "ADO", "Code", "Files", "Git" };
	EXPECT_EQ(BuiltInNodeSpecs().Categories(), expected);
	const std::vector<const NodeSpec*> all = BuiltInNodeSpecs().All();
	ASSERT_FALSE(all.empty());
	EXPECT_EQ(all.front()->category, "Flow");
	EXPECT_EQ(all.back()->category, "Git");
}

TEST(FlowSpec, AllIsSortedByCategoryThenTitle)
{
	NodeSpecRegistry registry;
	registry.Register(Bare("NodeB", "loop.b", "Beta", "Loop"));
	registry.Register(Bare("NodeA", "loop.a", "Alpha", "Loop"));
	registry.Register(Bare("NodeZ", "flow.z", "Zed", "Flow"));
	registry.Register(Bare("NodeX", "zzz.x", "Ex", "Zzz"));
	const std::vector<const NodeSpec*> all = registry.All();
	ASSERT_EQ(all.size(), 4u);
	EXPECT_EQ(all[0]->type, "NodeZ");
	EXPECT_EQ(all[1]->type, "NodeA");
	EXPECT_EQ(all[2]->type, "NodeB");
	EXPECT_EQ(all[3]->type, "NodeX");   // an unknown category comes last
}

TEST(FlowSpec, RegisterReplacesTheSameType)
{
	NodeSpecRegistry registry;
	registry.Register(Bare("NodeA", "flow.old", "Old", "Flow"));
	registry.Register(Bare("NodeA", "flow.new", "New", "Flow"));
	EXPECT_EQ(registry.All().size(), 1u);
	EXPECT_EQ(registry.Find("flow.old"), nullptr);
	EXPECT_EQ(registry.Find("flow.new")->title, "New");
}

TEST(FlowSpec, PortTypeNamesRoundTrip)
{
	for (const PortType type : { PortType::Any, PortType::Text, PortType::Number, PortType::Bool, PortType::List, PortType::Files,
		PortType::Diff, PortType::Findings, PortType::Json })
		EXPECT_EQ(PortTypeFrom(PortTypeName(type)), type);
	EXPECT_STREQ(PortTypeName(PortType::Findings), "findings");
	EXPECT_EQ(PortTypeFrom("nonsense"), PortType::Any);
	EXPECT_EQ(PortTypeFrom(""), PortType::Any);
}

TEST(FlowSpec, PortsCompatibleAllowedCases)
{
	const std::vector<PortType> all = { PortType::Text, PortType::Number, PortType::Bool, PortType::List, PortType::Files, PortType::Diff,
		PortType::Findings, PortType::Json };
	for (const PortType type : all)
	{
		EXPECT_TRUE(PortsCompatible(type, type));
		EXPECT_TRUE(PortsCompatible(type, PortType::Any));
		EXPECT_TRUE(PortsCompatible(PortType::Any, type));
		EXPECT_TRUE(PortsCompatible(type, PortType::Text));   // written as text
	}
	EXPECT_TRUE(PortsCompatible(PortType::Files, PortType::List));
	EXPECT_TRUE(PortsCompatible(PortType::Any, PortType::Any));
}

TEST(FlowSpec, PortsCompatibleRefusalsGiveReasons)
{
	std::string why;
	EXPECT_FALSE(PortsCompatible(PortType::Diff, PortType::Number, &why));
	EXPECT_EQ(why, "a diff is not a number");
	EXPECT_FALSE(PortsCompatible(PortType::Text, PortType::Number, &why));
	EXPECT_EQ(why, "text is not a number");
	EXPECT_FALSE(PortsCompatible(PortType::Files, PortType::Diff, &why));
	EXPECT_EQ(why, "files are not a diff");
	EXPECT_FALSE(PortsCompatible(PortType::List, PortType::Files, &why));   // only the other way round
	EXPECT_EQ(why, "a list is not files");
	EXPECT_FALSE(PortsCompatible(PortType::Bool, PortType::Findings, nullptr));   // no reason asked for: no crash
	why = "untouched";
	EXPECT_TRUE(PortsCompatible(PortType::Number, PortType::Text, &why));
	EXPECT_EQ(why, "untouched");
}

TEST(FlowSpec, WireKey)
{
	DataWire wire;
	wire.fromNode = 7;
	wire.fromPort = "files";
	wire.toNode = 9;
	wire.toPort = "items";
	EXPECT_EQ(WireKey(wire), "w7.files");
	wire.toNode = 11;   // only the source decides the key
	EXPECT_EQ(WireKey(wire), "w7.files");
	EXPECT_TRUE(wire == wire);
}
