#include <gtest/gtest.h>

#include <algorithm>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowEdit.h"
#include "RedSquirrelFlowLint.h"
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

	std::vector<std::string> Labels(const std::vector<PinInfo>& pins)
	{
		std::vector<std::string> labels;
		for (const PinInfo& pin : pins)
			labels.push_back(pin.label);
		return labels;
	}

	bool Linked(const FlowGraph& flow, const LinkRef& link)
	{
		const std::vector<LinkRef> links = Links(flow);
		return (std::find(links.begin(), links.end(), link) != links.end());
	}
}

TEST(FlowEdit, NodesComeAndGoWithTheirLinks)
{
	FlowGraph flow(Nodes());
	FlowNode* first = flow.Add("NodeValue", "First");
	FlowNode* second = flow.Add("NodeValue", "Second");
	ASSERT_NE(first, nullptr);
	ASSERT_NE(second, nullptr);
	const NodeId firstId = first->id;
	const NodeId secondId = second->id;
	EXPECT_EQ(AddLink(flow, { kStartNodeId, kPin1, firstId, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { firstId, kPin1, secondId, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { secondId, kPin1, kEndNodeId, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { firstId, kPin1, secondId, kPin1 }), "already linked");
	EXPECT_EQ(Links(flow).size(), 3u);
	EXPECT_TRUE(flow.Problems().empty());

	EXPECT_EQ(RemoveNodes(flow, { firstId, secondId, kStartNodeId, kEndNodeId }), 2u) << "Start and End stay";
	EXPECT_EQ(flow.Nodes().size(), 2u);
	EXPECT_TRUE(Links(flow).empty()) << "the links to and from the removed nodes went with them";

	FlowNode* third = flow.Add("NodeValue");
	ASSERT_NE(third, nullptr);
	EXPECT_EQ(AddLink(flow, { kStartNodeId, kPin1, third->id, kPin1 }), "");
	EXPECT_TRUE(RemoveLink(flow, { kStartNodeId, kPin1, third->id, kPin1 }));
	EXPECT_FALSE(RemoveLink(flow, { kStartNodeId, kPin1, third->id, kPin1 }));
	EXPECT_EQ(AddLink(flow, { kEndNodeId, kPin1, third->id, kPin1 }), "\"End\" has no outputs");
	EXPECT_EQ(AddLink(flow, { third->id, kPin1, kStartNodeId, kPin1 }), "\"Start\" takes no links in");
}

TEST(FlowEdit, ALinkMovesToAnotherPinOrStaysWhenRefused)
{
	FlowGraph flow(Nodes());
	const NodeId value = flow.Add("NodeValue", "Value")->id;
	const NodeId branch = flow.Add("NodeBranch", "Check")->id;
	const LinkRef link{ kStartNodeId, kPin1, value, kPin1 };
	ASSERT_EQ(AddLink(flow, link), "");

	// The end on the input moves: Start now leads to the Branch.
	const LinkRef moved{ kStartNodeId, kPin1, branch, kPin1 };
	EXPECT_EQ(MoveLink(flow, link, moved), "");
	EXPECT_FALSE(Linked(flow, link));
	EXPECT_TRUE(Linked(flow, moved));

	// The end on the output moves: the Branch's No instead of its Yes.
	ASSERT_EQ(AddLink(flow, { branch, kPin1, value, kPin1 }), "");
	EXPECT_EQ(MoveLink(flow, { branch, kPin1, value, kPin1 }, { branch, kPin2, value, kPin1 }), "");
	EXPECT_TRUE(Linked(flow, { branch, kPin2, value, kPin1 }));

	// A move to a pin that does not exist is refused and the link stays.
	EXPECT_EQ(MoveLink(flow, moved, { kStartNodeId, kPin1, branch, kPin2 }), "no such input on \"Check\"");
	EXPECT_TRUE(Linked(flow, moved));
	EXPECT_EQ(MoveLink(flow, { kStartNodeId, kPin1, kEndNodeId, kPin1 }, moved), "no such link");
}

TEST(FlowEdit, MultiPortNodesNameTheirPinsAndTakeOneLinkPerInput)
{
	FlowGraph flow(Nodes());
	FlowNode* parallel = flow.Add("NodeParallel", "Fan out");
	FlowNode* join = flow.Add("NodeJoin", "Join");
	FlowNode* merge = flow.Add("NodeMerge", "Merge");
	FlowNode* branch = flow.Add("NodeBranch", "If");
	ASSERT_NE(merge, nullptr) << "Merge is a registered type";
	parallel->Property("branches")->value = "3";
	join->Property("waysIn")->value = "3";
	EXPECT_EQ(Labels(parallel->OutputPins()), (std::vector<std::string>{ "Branch 1", "Branch 2", "Branch 3" }));
	EXPECT_EQ(Labels(join->InputPins()), (std::vector<std::string>{ "Branch 1", "Branch 2", "Branch 3" }));
	EXPECT_EQ(join->OutputPins().size(), 1u);
	EXPECT_EQ(Labels(merge->InputPins()), (std::vector<std::string>{ "In 1", "In 2" }));
	EXPECT_EQ(Labels(branch->InputPins()).size(), 1u);
	EXPECT_EQ(Labels(branch->OutputPins()), (std::vector<std::string>{ "Yes", "No" }));
	merge->Property("waysIn")->value = "9";
	EXPECT_EQ(merge->InputPins().size(), 8u);
	EXPECT_FALSE(merge->Problems().empty());
	merge->Property("waysIn")->value = "2";

	ASSERT_EQ(AddLink(flow, { kStartNodeId, kPin1, parallel->id, kPin1 }), "");
	for (PinId pin = 1; pin <= 3; ++pin)
		EXPECT_EQ(AddLink(flow, { parallel->id, pin, join->id, pin }), "") << int(pin);
	EXPECT_NE(AddLink(flow, { parallel->id, kPin1, branch->id, kPin1 }).find("already has a link; add a branch"), std::string::npos);
	EXPECT_NE(AddLink(flow, { branch->id, kPin1, join->id, kPin2 }).find("input \"Branch 2\" of \"Join\" already has a link"), std::string::npos);
	EXPECT_EQ(AddLink(flow, { branch->id, kErrorPin, join->id, kPin1 }), "an on-error link cannot be a branch of a Join");
	EXPECT_EQ(FreeInput(flow, join->id, kPin1), kNoPin) << "every input of the Join is taken";
	join->Property("waysIn")->value = "4";
	EXPECT_EQ(FreeInput(flow, join->id, kPin1), PinId(4));

	// A Branch's Yes and No come back together at a Merge.
	ASSERT_EQ(AddLink(flow, { join->id, kPin1, branch->id, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { branch->id, kPin1, merge->id, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { branch->id, kPin2, merge->id, kPin2 }), "");
	EXPECT_EQ(AddLink(flow, { merge->id, kPin1, kEndNodeId, kPin1 }), "");
	for (const std::string& problem : flow.Problems())
		EXPECT_TRUE(problem.find("not linked") == std::string::npos && problem.find("Dead end") == std::string::npos) << problem;
}

TEST(FlowEdit, ALoopNeedsAStepThatCanLeaveIt)
{
	FlowGraph flow(Nodes());
	const NodeId first = flow.Add("NodeValue", "First")->id;
	const NodeId second = flow.Add("NodeValue", "Second")->id;
	ASSERT_EQ(AddLink(flow, { kStartNodeId, kPin1, first, kPin1 }), "");
	ASSERT_EQ(AddLink(flow, { first, kPin1, second, kPin1 }), "");
	EXPECT_NE(AddLink(flow, { second, kPin1, first, kPin1 }).find("loop no step can leave"), std::string::npos);
	EXPECT_EQ(AddLink(flow, { second, kErrorPin, first, kPin1 }), "") << "going round on an error is a way out, not a loop";

	// Through a Branch the loop has a way out, and so has a loop step's body.
	const NodeId check = flow.Add("NodeBranch", "Again?")->id;
	ASSERT_EQ(MoveLink(flow, { first, kPin1, second, kPin1 }, { first, kPin1, check, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { check, kPin1, first, kPin1 }), "");
	const NodeId repeat = flow.Add("NodeRepeat", "Three times")->id;
	const NodeId body = flow.Add("NodeValue", "Body")->id;
	ASSERT_EQ(AddLink(flow, { repeat, kPin1, body, kPin1 }), "");
	EXPECT_EQ(AddLink(flow, { body, kPin1, repeat, kPin1 }), "");
}

TEST(FlowEdit, AnEditedFlowRoundTripsAndUndoes)
{
	FlowGraph flow(Nodes());
	flow.name = "Edited";
	FlowUndo undo(3);
	undo.Reset(flow);
	EXPECT_FALSE(undo.Commit(flow)) << "nothing changed";
	FlowNode* merge = flow.Add("NodeMerge", "Merge", { 100.0f, 20.0f });
	merge->Property("waysIn")->value = "3";
	EXPECT_EQ(AddLink(flow, { kStartNodeId, kPin1, merge->id, PinId(3) }), "");
	EXPECT_TRUE(undo.Commit(flow));
	const std::string withMerge = FlowToXml(flow);

	// Through the file format the library and the runner read, and back.
	const LoadedFlow loaded = FlowFromXml(Nodes(), withMerge);
	ASSERT_TRUE(loaded.flow);
	EXPECT_TRUE(loaded.warnings.empty()) << loaded.warnings.front();
	EXPECT_EQ(FlowToXml(*loaded.flow), withMerge);
	EXPECT_EQ(loaded.flow->Find(merge->id)->InputPins().size(), 3u);

	merge->name = "Renamed";
	EXPECT_TRUE(undo.Commit(flow));
	EXPECT_TRUE(undo.Undo(flow));
	EXPECT_EQ(FlowToXml(flow), withMerge);
	EXPECT_EQ(flow.Find(merge->id)->name, "Merge") << "the flow object stays, its nodes are restored";
	EXPECT_TRUE(undo.Undo(flow));
	EXPECT_EQ(flow.Nodes().size(), 2u);
	EXPECT_FALSE(undo.CanUndo());
	EXPECT_TRUE(undo.Redo(flow));
	EXPECT_TRUE(undo.Redo(flow));
	EXPECT_EQ(flow.Find(3)->name, "Renamed");
	EXPECT_FALSE(undo.CanRedo());

	// The stack keeps its depth: the oldest snapshot goes.
	for (int edit = 0; edit < 5; ++edit)
	{
		flow.Find(3)->position.x += 10.0f;
		undo.Commit(flow);
	}
	EXPECT_EQ(undo.UndoDepth(), 3u);
}

TEST(FlowEdit, TheLintChecksEveryWayIntoAPostingStep)
{
	// Rejected is not approved: a post after it still needs an approval.
	FlowGraph flow(Nodes());
	flow.name = "Post";
	const NodeId approve = flow.Add("NodeApproval", "Approve")->id;
	const NodeId post = flow.Add("NodePostComment", "Post")->id;
	ASSERT_EQ(AddLink(flow, { kStartNodeId, kPin1, approve, kPin1 }), "");
	ASSERT_EQ(AddLink(flow, { approve, kPin1, kEndNodeId, kPin1 }), "");
	ASSERT_EQ(AddLink(flow, { approve, kPin2, post, kPin1 }), "");
	ASSERT_EQ(AddLink(flow, { post, kPin1, kEndNodeId, kPin1 }), "");
	EXPECT_NE(LintFlow(flow).Text().find("posts with no Approval before it"), std::string::npos) << LintFlow(flow).Text();
	ASSERT_EQ(MoveLink(flow, { approve, kPin2, post, kPin1 }, { approve, kPin1, post, kPin1 }), "");
	ASSERT_EQ(MoveLink(flow, { approve, kPin1, kEndNodeId, kPin1 }, { approve, kPin2, kEndNodeId, kPin1 }), "");
	EXPECT_EQ(LintFlow(flow).Text().find("posts with no Approval"), std::string::npos) << LintFlow(flow).Text();

	// A Merge of an approved and an unapproved way: the post after it is not approved on every path.
	FlowGraph merged(Nodes());
	merged.name = "Merged";
	const NodeId check = merged.Add("NodeBranch", "If")->id;
	const NodeId ok = merged.Add("NodeApproval", "Approve")->id;
	const NodeId merge = merged.Add("NodeMerge", "Merge")->id;
	const NodeId send = merged.Add("NodePostComment", "Post")->id;
	ASSERT_EQ(AddLink(merged, { kStartNodeId, kPin1, check, kPin1 }), "");
	ASSERT_EQ(AddLink(merged, { check, kPin1, ok, kPin1 }), "");
	ASSERT_EQ(AddLink(merged, { ok, kPin1, merge, kPin1 }), "");
	ASSERT_EQ(AddLink(merged, { ok, kPin2, kEndNodeId, kPin1 }), "");
	ASSERT_EQ(AddLink(merged, { check, kPin2, merge, kPin2 }), "");
	ASSERT_EQ(AddLink(merged, { merge, kPin1, send, kPin1 }), "");
	ASSERT_EQ(AddLink(merged, { send, kPin1, kEndNodeId, kPin1 }), "");
	const LintReport report = LintFlow(merged);
	EXPECT_NE(report.Text().find("posts with no Approval before it"), std::string::npos) << report.Text();
	ASSERT_EQ(MoveLink(merged, { check, kPin2, merge, kPin2 }, { check, kPin2, kEndNodeId, kPin1 }), "");
	EXPECT_EQ(LintFlow(merged).Text().find("posts with no Approval"), std::string::npos) << LintFlow(merged).Text();
}

TEST(FlowEdit, TheOneLineFormGivesEachBranchItsOwnJoinInput)
{
	const DslImport imported = FlowFromDsl(Nodes(), "git.diff>ts.query:perf_rules|ts.query:naming>human.approve");
	ASSERT_TRUE(imported.flow);
	const FlowNode* join = nullptr;
	for (const auto& node : imported.flow->Nodes())
		if (node->Type() == "NodeJoin")
			join = node.get();
	ASSERT_NE(join, nullptr);
	EXPECT_EQ(join->InputPins().size(), 2u);
	EXPECT_EQ(LinksInto(*imported.flow, join->id, kPin1).size(), 1u);
	EXPECT_EQ(LinksInto(*imported.flow, join->id, kPin2).size(), 1u);
	std::string error;
	std::vector<std::string> warnings;
	EXPECT_EQ(FlowToDsl(*imported.flow, error, DefaultFlowCatalog(), &warnings), "git.diff>ts.query:perf_rules|ts.query:naming>human.approve");
	EXPECT_TRUE(warnings.empty()) << warnings.front();
	const LintReport report = LintFlow(*imported.flow);
	for (const std::string& warning : report.warnings)
		EXPECT_EQ(warning.find("Join"), std::string::npos) << warning;
}

TEST(FlowEdit, EveryPresetSurvivesTheEditor)
{
	ASSERT_FALSE(SourcePresetFolder().empty());
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, std::filesystem::temp_directory_path() / "rs_flowedit_feedback.json");
	const std::vector<PresetEntry> presets = library.List();
	EXPECT_GE(presets.size(), 78u);
	for (const PresetEntry& entry : presets)
	{
		const std::unique_ptr<FlowGraph> flow = library.Load(entry.id);
		if (!entry.unavailable.empty())
		{
			// A build without TestBench: a preset with its nodes is not opened (the editor would drop the nodes).
#ifdef REDSQUIRREL_WITH_TESTBENCH
			ADD_FAILURE() << entry.id << ": " << entry.unavailable;
#endif
			EXPECT_EQ(flow, nullptr) << entry.id;
			continue;
		}
		ASSERT_NE(flow, nullptr) << entry.id;
		const std::string xml = FlowToXml(*flow);
		// What the undo stack does: the flow through its file and back into the same graph.
		FlowGraph copy(Nodes());
		const LoadedFlow loaded = FlowFromXml(Nodes(), xml);
		ASSERT_TRUE(loaded.flow) << entry.id;
		ReplaceContent(copy, *loaded.flow);
		EXPECT_EQ(FlowToXml(copy), xml) << entry.id;
		// Every link the preset has would be made again by the editor (one per input aside: older Joins take every
		// branch on their first input).
		for (const LinkRef& link : Links(*flow))
		{
			const std::string refused = CheckLink(*flow, link, &link);
			if (refused.rfind("input ", 0) != 0)
				EXPECT_EQ(refused, "") << entry.id << ": " << link.source << " -> " << link.target;
		}
	}
}

TEST(FlowEdit, UndoBringsBackDataWiresAndFrames)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* value = flow.Add("NodeValue", "greeting");
	FlowNode* compare = flow.Add("NodeCompare", "check");
	ASSERT_NE(value, nullptr);
	ASSERT_NE(compare, nullptr);
	const NodeId valueId = value->id;
	const NodeId compareId = compare->id;
	ASSERT_EQ(flow.ConnectData(valueId, "value", compareId, "value"), "");
	flow.frames.push_back(FlowFrame{ "Checks", { valueId, compareId } });
	FlowUndo undo;
	undo.Reset(flow);
	flow.DisconnectData(flow.Wires().front());
	flow.frames.clear();
	ASSERT_TRUE(undo.Commit(flow));
	ASSERT_TRUE(undo.Undo(flow));
	ASSERT_EQ(flow.Wires().size(), 1u);
	EXPECT_EQ(flow.Wires().front().toNode, compareId);
	ASSERT_EQ(flow.frames.size(), 1u);
	EXPECT_EQ(flow.frames.front().title, "Checks");
}
