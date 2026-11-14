#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPresetLibrary.h"

using namespace redsquirrel;

namespace
{
	const FlowRegistry& Nodes()
	{
		static const FlowRegistry registry = []
		{
			FlowRegistry made;
			RegisterAgentNodes(made);
			return made;
		}();
		return registry;
	}

	// Start -> Summarize (3) -> Approval (4) -> End, the summary wired into the approval.
	std::unique_ptr<FlowGraph> WiredFlow()
	{
		auto flow = std::make_unique<FlowGraph>(Nodes());
		flow->name = "Wired";
		flow->description = "Summary into approval";
		flow->section = "Process";
		flow->stage = "beta";
		flow->tags = { "b-tag", "a-tag" };
		FlowNode* summarize = flow->Add("NodeSummarize", "Shorten", { 120.5f, 40.0f });
		FlowNode* approval = flow->Add("NodeApproval", "Approve", { 120.5f, 200.0f });
		EXPECT_NE(summarize, nullptr);
		EXPECT_NE(approval, nullptr);
		EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, summarize->id, kPin1), "");
		EXPECT_EQ(flow->Connect(summarize->id, kPin1, approval->id, kPin1), "");
		EXPECT_EQ(flow->Connect(approval->id, kPin1, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow->ConnectData(summarize->id, "summary", approval->id, "value"), "");
		return flow;
	}

	std::string LogicPart(const std::string& xml)
	{
		return xml.substr(0, xml.find("<layout>"));
	}
}

TEST(FlowXmlV2, SavesSchemaTwoUnderItsOwnRoot)
{
	const std::string xml = FlowToXml(*WiredFlow());
	EXPECT_NE(xml.find("<RedSquirrelFlow schema=\"2\">"), std::string::npos);
	EXPECT_EQ(xml.find("<APACE"), std::string::npos);
	EXPECT_NE(xml.find("<wires>"), std::string::npos);
	EXPECT_NE(xml.find("<layout>"), std::string::npos);
	EXPECT_NE(xml.find("version=\""), std::string::npos);
}

TEST(FlowXmlV2, RoundTripIsByteIdentical)
{
	const std::string first = FlowToXml(*WiredFlow());
	const LoadedFlow loaded = FlowFromXml(Nodes(), first);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_TRUE(loaded.warnings.empty());
	EXPECT_EQ(loaded.schema, 2);
	EXPECT_EQ(FlowToXml(*loaded.flow), first);
}

TEST(FlowXmlV2, TwoSavesOfTheSameGraphAreIdentical)
{
	const std::unique_ptr<FlowGraph> flow = WiredFlow();
	EXPECT_EQ(FlowToXml(*flow), FlowToXml(*flow));
}

TEST(FlowXmlV2, AWireIsSavedAndReloaded)
{
	const std::string xml = FlowToXml(*WiredFlow());
	EXPECT_NE(xml.find("<wire from=\"3\" fromPort=\"summary\" to=\"4\" toPort=\"value\"/>"), std::string::npos);
	const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
	ASSERT_NE(loaded.flow, nullptr);
	ASSERT_EQ(loaded.flow->Wires().size(), 1u);
	EXPECT_EQ(loaded.flow->Wires().front(), (DataWire{ 3, "summary", 4, "value" }));
	EXPECT_EQ(loaded.flow->Find(4)->Text("value"), "w3.summary");
}

TEST(FlowXmlV2, PositionsLiveInTheLayoutBlockOnly)
{
	const std::string xml = FlowToXml(*WiredFlow());
	const std::size_t layout = xml.find("<layout>");
	ASSERT_NE(layout, std::string::npos);
	EXPECT_NE(xml.find("<node id=\"3\" x=\"120.5\" y=\"40.0\"/>", layout), std::string::npos);
	EXPECT_EQ(LogicPart(xml).find("x=\""), std::string::npos);
	const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_FLOAT_EQ(loaded.flow->Find(3)->position.x, 120.5f);
	EXPECT_FLOAT_EQ(loaded.flow->Find(4)->position.y, 200.0f);
}

TEST(FlowXmlV2, MovingANodeChangesOnlyTheLayout)
{
	const std::unique_ptr<FlowGraph> flow = WiredFlow();
	const std::string before = FlowToXml(*flow);
	flow->Find(3)->position = { 999.0f, 5.0f };
	const std::string after = FlowToXml(*flow);
	EXPECT_NE(before, after);
	EXPECT_EQ(LogicPart(before), LogicPart(after));
}

TEST(FlowXmlV2, NodesAreSortedByIdAndSettingsByKey)
{
	const std::string shuffled =
		"<RedSquirrelFlow schema=\"2\"><name>S</name><description/><nodes>"
		"<node id=\"4\" type=\"NodeApproval\" version=\"1\"><name>B</name><maxVisits>3</maxVisits><settings/><links/></node>"
		"<node id=\"3\" type=\"NodeSummarize\" version=\"1\"><name>A</name><maxVisits>3</maxVisits><settings/><links/></node>"
		"</nodes><wires/><layout/></RedSquirrelFlow>";
	const LoadedFlow loaded = FlowFromXml(Nodes(), shuffled);
	ASSERT_NE(loaded.flow, nullptr);
	const std::string xml = FlowToXml(*loaded.flow);
	EXPECT_LT(xml.find("id=\"3\" type"), xml.find("id=\"4\" type"));
	// Keys of the first node with settings come out in order.
	std::vector<std::string> keys;
	const std::size_t end = xml.find("</settings>", xml.find("id=\"3\" type"));
	for (std::size_t at = xml.find("<setting key=\"", xml.find("id=\"3\" type")); at != std::string::npos && at < end; at = xml.find("<setting key=\"", at + 1))
		keys.push_back(xml.substr(at + 14, xml.find('"', at + 14) - at - 14));
	ASSERT_GE(keys.size(), 2u);
	EXPECT_TRUE(std::is_sorted(keys.begin(), keys.end()));
}

TEST(FlowXmlV2, ABrokenWireIsAWarningNotACrash)
{
	std::string xml = FlowToXml(*WiredFlow());
	const std::size_t at = xml.find("toPort=\"value\"");
	ASSERT_NE(at, std::string::npos);
	xml.replace(at, 14, "toPort=\"nowhere\"");
	const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_TRUE(loaded.flow->Wires().empty());
	ASSERT_FALSE(loaded.warnings.empty());
	EXPECT_NE(loaded.warnings.front().find("Wire"), std::string::npos);
}

TEST(FlowXmlV2, AWireToAnUnknownNodeIsAWarning)
{
	std::string xml = FlowToXml(*WiredFlow());
	const std::size_t at = xml.find("to=\"4\" toPort");
	ASSERT_NE(at, std::string::npos);
	xml.replace(at, 6, "to=\"77\"");
	const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_TRUE(loaded.flow->Wires().empty());
	EXPECT_FALSE(loaded.warnings.empty());
}

TEST(FlowXmlV2, AVersionOneFileWithAnUnknownTypeKeepsTheWarning)
{
	const std::string v1 =
		"<APACE FileType=\"RedSquirrelFlow\" Version=\"1.0\"><flow><name>Old</name><description/><nodes>"
		"<item><nodeType>NodeFromTheFuture</nodeType><id>3</id><name>X</name><maxVisits>3</maxVisits>"
		"<connections/><nodePosition>X=1.0|Y=2.0</nodePosition><properties/></item></nodes></flow></APACE>";
	const LoadedFlow loaded = FlowFromXml(Nodes(), v1);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_EQ(loaded.schema, 1);
	ASSERT_EQ(loaded.warnings.size(), 1u);
	EXPECT_NE(loaded.warnings.front().find("Unknown node type NodeFromTheFuture"), std::string::npos);
}

TEST(FlowXmlV2, AVersionOneWireKeyBecomesAWire)
{
	const std::string v1 =
		"<APACE FileType=\"RedSquirrelFlow\" Version=\"1.0\"><flow><name>Old</name><description/><nodes>"
		"<item><nodeType>NodeSummarize</nodeType><id>3</id><name>A</name><maxVisits>3</maxVisits><connections/>"
		"<nodePosition>X=1.0|Y=2.0</nodePosition><properties><output>w3.summary</output></properties></item>"
		"<item><nodeType>NodeApproval</nodeType><id>4</id><name>B</name><maxVisits>3</maxVisits><connections/>"
		"<nodePosition>X=1.0|Y=9.0</nodePosition><properties><value>w3.summary</value></properties></item>"
		"</nodes></flow></APACE>";
	const LoadedFlow loaded = FlowFromXml(Nodes(), v1);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_EQ(loaded.schema, 1);
	ASSERT_EQ(loaded.flow->Wires().size(), 1u);
	EXPECT_EQ(loaded.flow->Wires().front(), (DataWire{ 3, "summary", 4, "value" }));
	EXPECT_EQ(loaded.flow->Find(4)->Text("value"), "w3.summary");
}

TEST(FlowXmlV2, AVersionOneOtherKeyIsKeptWithANote)
{
	const std::string v1 =
		"<APACE FileType=\"RedSquirrelFlow\" Version=\"1.0\"><flow><name>Old</name><description/><nodes>"
		"<item><nodeType>NodeSummarize</nodeType><id>3</id><name>A</name><maxVisits>3</maxVisits><connections/>"
		"<nodePosition>X=1.0|Y=2.0</nodePosition><properties><output>plan</output></properties></item>"
		"<item><nodeType>NodeApproval</nodeType><id>4</id><name>B</name><maxVisits>3</maxVisits><connections/>"
		"<nodePosition>X=1.0|Y=9.0</nodePosition><properties><value>plan</value></properties></item>"
		"</nodes></flow></APACE>";
	const LoadedFlow loaded = FlowFromXml(Nodes(), v1);
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_TRUE(loaded.warnings.empty());
	EXPECT_TRUE(loaded.flow->Wires().empty());
	EXPECT_EQ(loaded.flow->Find(3)->Text("output"), "plan");
	EXPECT_EQ(loaded.flow->Find(4)->Text("value"), "plan");
	ASSERT_EQ(loaded.notes.size(), 1u);
	EXPECT_EQ(loaded.notes.front(), "kept v1 key 'plan' between 3 and 4");
}

TEST(FlowXmlV2, EveryPresetMigratesToSchemaTwoAndSavesStably)
{
	ASSERT_FALSE(SourcePresetFolder().empty());
	int checked = 0;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(SourcePresetFolder()))
	{
		if (!entry.is_regular_file() || entry.path().extension() != ".xml")
			continue;
		const LoadedFlow loaded = LoadFlow(Nodes(), entry.path());
		if (!loaded.flow)
			continue;   // not a flow file (a pack or test description)
		EXPECT_EQ(loaded.schema, 1) << entry.path();
		const std::string saved = FlowToXml(*loaded.flow);
		const LoadedFlow again = FlowFromXml(Nodes(), saved);
		ASSERT_NE(again.flow, nullptr) << entry.path();
		EXPECT_EQ(again.schema, 2) << entry.path();
		EXPECT_EQ(FlowToXml(*again.flow), saved) << entry.path();
		++checked;
	}
	EXPECT_GE(checked, 50);
}
