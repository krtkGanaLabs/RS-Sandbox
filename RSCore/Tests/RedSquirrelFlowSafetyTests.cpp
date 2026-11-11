#include <gtest/gtest.h>

#include <fstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelPromptParts.h"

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

	FlowNode* Add(FlowGraph& flow, const std::string& type, const std::map<std::string, std::string>& settings, const std::string& name = {})
	{
		FlowNode* node = flow.Add(type, name);
		EXPECT_NE(node, nullptr) << type;
		for (const auto& [key, value] : settings)
			if (NodeProperty* property = node->Property(key))
				property->value = value;
		return node;
	}

	void Link(FlowGraph& flow, NodeId from, PinId pin, NodeId to)
	{
		EXPECT_EQ(flow.Connect(from, pin, to, kPin1), "");
	}

	RunSnapshot RunToStop(const FlowGraph& flow, FlowContext context)
	{
		FlowRun run(flow, std::move(context));
		run.Start();
		run.WaitUntilStopped();
		return run.Snapshot();
	}

	std::filesystem::path Folder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("rs_flowsafety_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}
}

TEST(FlowSafety, AJoinABranchNeverReachedStopsTheRunWithAnError)
{
	FlowGraph flow(Nodes());
	FlowNode* split = Add(flow, "NodeParallel", {}, "Split");
	FlowNode* first = Add(flow, "NodeValue", { { "output", "a" }, { "text", "1" } });
	FlowNode* second = Add(flow, "NodeValue", { { "output", "b" }, { "text", "2" } });
	FlowNode* join = Add(flow, "NodeJoin", {});
	FlowNode* after = Add(flow, "NodeValue", { { "output", "after" }, { "text", "ran" } });
	Link(flow, kStartNodeId, kPin1, split->id);
	Link(flow, split->id, 1, first->id);
	Link(flow, split->id, 2, second->id);
	Link(flow, first->id, kPin1, join->id);
	Link(flow, second->id, kPin1, kEndNodeId);   // leaves without reaching the Join
	Link(flow, join->id, kPin1, after->id);
	Link(flow, after->id, kPin1, kEndNodeId);
	const RunSnapshot snapshot = RunToStop(flow, FlowContext{});
	EXPECT_EQ(snapshot.status, RunStatus::Paused) << "never Finished with the Join and what follows it unrun";
	EXPECT_EQ(snapshot.states.at(split->id), NodeState::Error);
	EXPECT_NE(snapshot.message.find("waits for 1 branch"), std::string::npos) << snapshot.message;
	EXPECT_EQ(snapshot.values.count("after"), 0u);
	FlowContext inline_;
	const NodeResult result = RunFlowInline(flow, inline_);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("waits for 1 branch"), std::string::npos);
}

TEST(FlowSafety, AnUnknownStepIsNeverCaught)
{
	FlowGraph flow(Nodes());
	FlowNode* each = Add(flow, "NodeForEach", { { "items", "a\nb" }, { "onError", "skip" } });
	FlowNode* unknown = Add(flow, "NodePlaceholder", { { "wanted", "jira.ticket" } });
	FlowNode* caught = Add(flow, "NodeValue", { { "output", "caught" }, { "text", "yes" } });
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, unknown->id);
	Link(flow, unknown->id, kPin1, each->id);
	EXPECT_EQ(flow.Connect(unknown->id, kErrorPin, caught->id, kPin1), "");
	Link(flow, caught->id, kPin1, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	const RunSnapshot snapshot = RunToStop(flow, FlowContext{});
	EXPECT_EQ(snapshot.status, RunStatus::Paused);
	EXPECT_EQ(snapshot.states.at(unknown->id), NodeState::Error);
	EXPECT_EQ(snapshot.values.count("caught"), 0u) << "neither the on-error link nor the ForEach's skip swallows it";
	FlowContext inline_;
	EXPECT_EQ(RunFlowInline(flow, inline_).state, NodeState::Error);
}

TEST(FlowSafety, TheChangedCodeIsNeverCutAndTheBudgetGoesByPriority)
{
	const std::vector<PromptPart>& parts = BuiltInPromptParts();
	PromptRequest request;
	request.cards = FindPromptPart(parts, PromptPartKind::Cards, "pr.small");
	std::string changes;
	for (int line = 0; line < 2000; ++line)
		changes += "+ changed line " + std::to_string(line) + "\n";
	const std::map<std::string, std::string> values = { { "packet.card.changes", changes }, { "packet.card.story", "Story" },
		{ "packet.card.checks", std::string(9000, 'c') } };
	request.budgetTokens = 3000;
	const AssembledPrompt prompt = AssemblePrompt(request, values);
	EXPECT_NE(prompt.text.find("+ changed line 1999"), std::string::npos) << "the changes come whole, even over the budget";
	EXPECT_TRUE(std::any_of(prompt.cut.begin(), prompt.cut.end(), [](const std::string& cut) { return cut.find("changes (kept whole") == 0; }));
	EXPECT_TRUE(std::any_of(prompt.cut.begin(), prompt.cut.end(), [](const std::string& cut) { return cut == "checks (left out: budget)"; }));

	request.budgetTokens = 10200;   // the changes first, then the closest cards; the least related are left out
	const AssembledPrompt tight = AssemblePrompt(request, values);
	EXPECT_LT(tight.text.find("## Story"), tight.text.find("## Changes")) << "written in reading order";
	EXPECT_TRUE(std::any_of(tight.cut.begin(), tight.cut.end(), [](const std::string& cut) { return cut == "guidelines (left out: budget)"; }));

	request.budgetTokens = 0;
	const AssembledPrompt roomy = AssemblePrompt(request, values);
	EXPECT_TRUE(std::none_of(roomy.cut.begin(), roomy.cut.end(), [](const std::string& cut) { return cut.rfind("changes", 0) == 0; })) << "no cap on the changes";
	EXPECT_TRUE(std::any_of(roomy.cut.begin(), roomy.cut.end(), [](const std::string& cut) { return cut.rfind("checks (cut to", 0) == 0; }));

	PromptPart odd = *request.cards;
	odd.cards = { "story:lots", "nosuch" };
	request.cards = &odd;
	const AssembledPrompt noted = AssemblePrompt(request, values);
	EXPECT_EQ(noted.notes.size(), 2u);
	EXPECT_NE(noted.text.find("## Story"), std::string::npos) << "a bad budget falls back to the card's own";
}

TEST(FlowSafety, FilesWithWrongTypesAreNotesNotErrors)
{
	const std::filesystem::path folder = Folder("types");
	std::ofstream(folder / "parts.json") << R"({ "parts": [ 5, { "id": 7, "kind": "header" }, { "id": "x", "kind": "cards", "cards": [ "story:abc", "nope", 3 ], "budget": "big" },
		{ "id": "h", "kind": "header", "text": 12, "title": [] } ] })";
	std::vector<PromptPart> parts;
	std::vector<std::string> notes;
	ASSERT_NO_THROW(ReadPromptPartsFile(folder / "parts.json", parts, &notes));
	const PromptPart* set = FindPromptPart(parts, PromptPartKind::Cards, "x");
	ASSERT_NE(set, nullptr);
	EXPECT_EQ(set->cards, (std::vector<std::string>{ "story" }));
	EXPECT_EQ(set->budgetTokens, 8000);
	EXPECT_GE(notes.size(), 4u);
	EXPECT_NE(FindPromptPart(parts, PromptPartKind::Header, "h"), nullptr);

	std::ofstream(folder / "feedback.json") << R"({ "presets": { "pr-review-strict-small": { "rating": "five", "note": 3 } } })";
	FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, folder / "feedback.json");
	std::optional<PresetFeedback> feedback;
	ASSERT_NO_THROW(feedback = library.Feedback("pr-review-strict-small"));
	ASSERT_TRUE(feedback.has_value());
	EXPECT_EQ(feedback->rating, 0);
	EXPECT_EQ(feedback->note, "");

	// An index may not name a file outside its folder.
	std::filesystem::create_directories(folder / "presets");
	std::ofstream(folder / "outside.xml") << "x";
	std::ofstream(folder / "presets" / "index.json") << R"({ "presets": [ { "id": "out", "file": "../outside.xml" }, { "id": 4, "file": 9 } ] })";
	EXPECT_TRUE(FlowPresetLibrary(Nodes(), { folder / "presets" }, folder / "f.json").List().empty());
	std::filesystem::remove_all(folder);
}

TEST(FlowSafety, LintFollowsSubflowsAndApprovalsArePerPath)
{
	FlowGraph inner(Nodes());
	inner.name = "Posts";
	FlowNode* post = Add(inner, "NodePostComment", { { "text", "hi" } });
	Link(inner, kStartNodeId, kPin1, post->id);
	Link(inner, post->id, kPin1, kEndNodeId);

	FlowGraph outer(Nodes());
	outer.name = "Calls it";
	FlowNode* call = Add(outer, "NodeSubflow", { { "flow", "Posts" } });
	Link(outer, kStartNodeId, kPin1, call->id);
	Link(outer, call->id, kPin1, kEndNodeId);
	LintOptions options;
	options.dryRun = false;
	EXPECT_FALSE(LintFlow(outer, {}, options).warnings.empty()) << "without a loader a sub-flow is named as unchecked";
	options.loadFlow = [&](const std::string& name) -> std::unique_ptr<FlowGraph>
	{
		return (name == "Posts" ? FlowFromXml(Nodes(), FlowToXml(inner)).flow : nullptr);
	};
	EXPECT_NE(LintFlow(outer, {}, options).Text().find("changes something with no Approval before it"), std::string::npos) << LintFlow(outer, {}, options).Text();
	call->Property("flow")->value = "Missing";
	EXPECT_NE(LintFlow(outer, {}, options).Text().find("which does not exist"), std::string::npos);

	// An Approval in branch 1 does not cover a post after the Join.
	const DslImport branches = FlowFromDsl(Nodes(), "git.diff>human.approve|human.show>ado.pr_comment");
	ASSERT_NE(branches.flow, nullptr);
	branches.flow->name = "Half approved";
	EXPECT_NE(LintFlow(*branches.flow, {}, options).Text().find("posts with no Approval before it"), std::string::npos);
}

TEST(FlowSafety, TheOneLineFormSaysWhatItCannotHold)
{
	DslImport imported = FlowFromDsl(Nodes(), "value:x>each.line(collect)>human.show");
	ASSERT_NE(imported.flow, nullptr);
	std::string error;
	std::vector<std::string> warnings;
	EXPECT_FALSE(FlowToDsl(*imported.flow, error, DefaultFlowCatalog(), &warnings).empty());
	EXPECT_TRUE(warnings.empty()) << "a flow made from a line goes back to it whole: " << warnings.front();
	FlowNode* each = nullptr;
	for (const auto& node : imported.flow->Nodes())
		if (node->Type() == "NodeForEach")
			each = node.get();
	ASSERT_NE(each, nullptr);
	each->Property("onError")->value = "break";
	EXPECT_FALSE(FlowToDsl(*imported.flow, error, DefaultFlowCatalog(), &warnings).empty());
	ASSERT_EQ(warnings.size(), 1u);
	EXPECT_NE(warnings.front().find("each.line"), std::string::npos);

	FlowNode* show = nullptr;
	for (const auto& node : imported.flow->Nodes())
		if (node->Type() == "NodeShow")
			show = node.get();
	ASSERT_NE(show, nullptr);
	EXPECT_EQ(imported.flow->Connect(each->id, kErrorPin, show->id, kPin1), "");
	EXPECT_TRUE(FlowToDsl(*imported.flow, error).empty());
	EXPECT_NE(error.find("on-error link"), std::string::npos);
}

TEST(FlowSafety, TheOutboxNamesOnlyKnownKinds)
{
	EXPECT_EQ(OutboxFile("/repo", "feature/x", "../../evil").filename(), "pr-feature-x-comment.md");
	EXPECT_EQ(OutboxFile("/repo", "b", "reply").filename(), "pr-b-reply.md");
	FlowGraph flow(Nodes());
	FlowNode* post = Add(flow, "NodePostComment", { { "kind", "../x" } });
	EXPECT_FALSE(post->Problems().empty());
	FlowContext context;
	context.values[kApprovedValue] = "yes";
	EXPECT_EQ(post->Execute(context).state, NodeState::Error);
}

TEST(FlowSafety, DamagedCheckpointsReadAsNothingAndRoundsResume)
{
	std::map<std::string, std::string> values = { { kDeferredValue, "abc,5,,99999999999" } };
	std::deque<NodeId> pending;
	ASSERT_NO_THROW(PullDeferred(values, pending));
	EXPECT_EQ(pending, (std::deque<NodeId>{ 5 }));
	EXPECT_FALSE(RunSnapshot::Decode("run\tx\trunning\t\nvisits\tnot-a-number\t1\n").has_value());

	RunSnapshot snapshot;
	snapshot.runId = "r";
	snapshot.roundStart[7] = { { "item", "a\tb" } };
	const std::optional<RunSnapshot> back = RunSnapshot::Decode(snapshot.Encode());
	ASSERT_TRUE(back.has_value());
	EXPECT_EQ(back->roundStart.at(7).at("item"), "a\tb") << "an open round's start is saved with the checkpoint";
}

TEST(FlowSafety, StepPausesAfterACaughtFailureAndRoundsCanBeReadOnFromACount)
{
	FlowGraph flow(Nodes());
	FlowNode* each = Add(flow, "NodeForEach", { { "items", "1\nx\n3" }, { "onError", "skip" } });
	FlowNode* add = Add(flow, "NodeCounter", { { "value", "sum" }, { "step", "{{item}}" } });
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, add->id);
	Link(flow, add->id, kPin1, each->id);
	Link(flow, add->id, kPin2, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	FlowContext context;
	context.values["sum"] = "0";
	FlowRun run(flow, context);
	run.SetBreakpoints({ add->id });
	run.Start();
	run.WaitUntilStopped();
	run.Continue();   // round 1 adds, round 2 pauses at the breakpoint again
	run.WaitUntilStopped();
	run.Step();       // the failing step of round 2, caught by skip: the run pauses after it
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_NE(run.Snapshot().message.find("failed (skip)"), std::string::npos) << run.Snapshot().message;
	std::size_t total = 0;
	EXPECT_EQ(run.RoundsFrom(1, &total).size(), 1u);
	EXPECT_EQ(total, 2u);
	run.SetBreakpoints({});
	run.Continue();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	EXPECT_EQ(run.Snapshot().values.at("sum"), "4");
}

TEST(FlowSafety, ASubflowDryRunSkipsItsRealSteps)
{
	// RunFlowInline honours a dry run as FlowRun does: a sub-flow in a dry run does not run its commands.
	FlowGraph flow(Nodes());
	FlowNode* command = Add(flow, "NodeCommand", { { "command", "git_status" }, { "arguments", "{}" } });
	Link(flow, kStartNodeId, kPin1, command->id);
	Link(flow, command->id, kPin1, kEndNodeId);
	Link(flow, command->id, kPin2, kEndNodeId);
	FlowContext context;
	EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Error) << "without commands it fails when it really runs";
	context.dryRun = true;
	EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Done);
}
