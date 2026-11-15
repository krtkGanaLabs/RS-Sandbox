#include <gtest/gtest.h>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelLogicNodes.h"

using namespace redsquirrel;

namespace
{
	FlowNode* Add(FlowGraph& flow, const std::string& type, const std::map<std::string, std::string>& settings)
	{
		FlowNode* node = flow.Add(type);
		EXPECT_NE(node, nullptr) << type;
		for (const auto& [key, value] : settings)
		{
			NodeProperty* property = node->Property(key);
			EXPECT_NE(property, nullptr) << type << "." << key;
			if (property != nullptr)
				property->value = value;
		}
		return node;
	}

	void Link(FlowGraph& flow, NodeId from, PinId pin, NodeId to)
	{
		EXPECT_EQ(flow.Connect(from, pin, to, kPin1), "");
	}

	// Start -> loop; the loop's first output -> body -> back to the loop; its second output -> End.
	void AroundLoop(FlowGraph& flow, FlowNode* loop, FlowNode* first, FlowNode* last)
	{
		Link(flow, kStartNodeId, kPin1, loop->id);
		Link(flow, loop->id, kPin1, first->id);
		Link(flow, last->id, kPin1, loop->id);
		Link(flow, loop->id, kPin2, kEndNodeId);
	}
}

TEST(RedSquirrelLogicNodes, ConditionsReadNumbersTextAndPatterns)
{
	const std::map<std::string, std::string> values = { { "position", "9.98" }, { "status", "homing done" }, { "target", "10" }, { "blank", " " } };
	std::string why;
	EXPECT_TRUE(EvaluateCondition("position == 10", values, 0.05, why));
	EXPECT_FALSE(EvaluateCondition("position == 10", values, 0.0, why));
	EXPECT_TRUE(EvaluateCondition("position < {{target}}", values, 0.0, why)) << "the text is filled from the values";
	EXPECT_TRUE(EvaluateCondition("status contains done", values, 0.0, why));
	EXPECT_TRUE(EvaluateCondition("status == \"homing done\"", values, 0.0, why)) << "quotes keep the spaces";
	EXPECT_TRUE(EvaluateCondition("status matches ^hom.*e$", values, 0.0, why));
	EXPECT_TRUE(EvaluateCondition("status startswith homing", values, 0.0, why));
	EXPECT_TRUE(EvaluateCondition("missing empty", values, 0.0, why));
	EXPECT_TRUE(EvaluateCondition("blank empty", values, 0.0, why));
	EXPECT_FALSE(EvaluateCondition("missing exists", values, 0.0, why));
	EXPECT_EQ(why, "");
	EXPECT_FALSE(EvaluateCondition("status > 3", values, 0.0, why));
	EXPECT_NE(why.find("needs two numbers"), std::string::npos);
	why.clear();
	EXPECT_FALSE(EvaluateCondition("status about done", values, 0.0, why));
	EXPECT_NE(why.find("unknown operator"), std::string::npos);
}

TEST(RedSquirrelLogicNodes, CompareAndOrNotAndSwitchChooseTheirOutputs)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowContext context;
	context.values = { { "position", "9.98" }, { "tests", "passed" }, { "kind", "move" } };

	FlowNode* compare = Add(flow, "NodeCompare", { { "value", "position" }, { "op", "==" }, { "expected", "10" }, { "tolerance", "0.05" }, { "writes", "inPlace" } });
	EXPECT_EQ(compare->Execute(context).outputPin, kPin1);
	EXPECT_EQ(context.values["inPlace"], "true");

	FlowNode* all = Add(flow, "NodeAnd", { { "conditions", "tests == passed\nposition < 9" } });
	EXPECT_EQ(all->Execute(context).outputPin, kPin2);
	FlowNode* any = Add(flow, "NodeOr", { { "conditions", "tests == failed\nposition < 10" } });
	EXPECT_EQ(any->Execute(context).outputPin, kPin1);
	FlowNode* notPassed = Add(flow, "NodeNot", { { "condition", "tests == passed" } });
	EXPECT_EQ(notPassed->Execute(context).state, NodeState::DoneAlt);

	FlowNode* choose = Add(flow, "NodeSwitch", { { "value", "kind" }, { "cases", "home\nmove\nstop" } });
	ASSERT_EQ(choose->OutputPins().size(), 4u) << "one per case, and Other";
	EXPECT_EQ(choose->OutputPins().back().label, "Other");
	EXPECT_EQ(choose->Execute(context).outputPin, 2);
	context.values["kind"] = "jog";
	EXPECT_EQ(choose->Execute(context).outputPin, 4);

	FlowNode* broken = Add(flow, "NodeAnd", { { "conditions", "tests is passed" } });
	EXPECT_EQ(broken->Execute(context).state, NodeState::Error) << "a line that cannot be read pauses the run";
	EXPECT_FALSE(broken->Problems().empty());
}

TEST(RedSquirrelLogicNodes, RepeatRunsItsBodyMoreOftenThanAPlainNodeMay)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* repeat = Add(flow, "NodeRepeat", { { "times", "10" } });
	FlowNode* counter = Add(flow, "NodeCounter", { { "value", "count" } });
	AroundLoop(flow, repeat, counter, counter);
	Link(flow, counter->id, kPin2, repeat->id);   // every output is linked, Reached too
	EXPECT_TRUE(flow.Problems().empty()) << flow.Problems().front();
	EXPECT_EQ(flow.VisitLimit(counter->id), 3 * 11) << "its maxVisits times (rounds + 1)";
	EXPECT_EQ(flow.VisitLimit(kEndNodeId), 3) << "outside the body nothing changes";

	FlowContext context;
	EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Done) << RunFlowInline(flow, context).message;
	EXPECT_EQ(context.values["count"], "10");
	EXPECT_EQ(context.values["round"], "10");
	EXPECT_EQ(context.values.count("_loop." + std::to_string(repeat->id)), 0u) << "a later pass starts again at 1";

	// The same flow on the runner's thread, with its checkpoints.
	FlowRun run(flow, {});
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished) << run.Snapshot().message;
	EXPECT_EQ(run.Snapshot().values.at("count"), "10");
}

TEST(RedSquirrelLogicNodes, ForEachWhileCounterAndNestedLoops)
{
	const FlowRegistry registry;
	{
		FlowGraph flow(registry);
		FlowNode* each = Add(flow, "NodeForEach", { { "from", "axes" } });
		FlowNode* collect = Add(flow, "NodeValue", { { "output", "seen" }, { "text", "{{seen}}{{index}}{{item}} " } });
		AroundLoop(flow, each, collect, collect);
		FlowContext context;
		context.values["axes"] = "X\nY\n\nZ\n";
		EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Done);
		EXPECT_EQ(context.values["seen"], "1X 2Y 3Z ") << "blank lines are not items";

		each->Property("most")->value = "2";
		FlowContext tooMany;
		tooMany.values["axes"] = "X\nY\nZ";
		EXPECT_NE(RunFlowInline(flow, tooMany).message.find("at most 2"), std::string::npos);
	}
	{
		FlowGraph flow(registry);
		FlowNode* whileBelow = Add(flow, "NodeWhile", { { "condition", "count < 5" } });
		FlowNode* counter = Add(flow, "NodeCounter", { { "value", "count" } });
		AroundLoop(flow, whileBelow, counter, counter);
		Link(flow, counter->id, kPin2, whileBelow->id);
		FlowContext context;
		EXPECT_NE(RunFlowInline(flow, context).message.find("needs two numbers"), std::string::npos) << "no count yet: < needs a number";
		context.values["count"] = "0";
		EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Done);
		EXPECT_EQ(context.values["count"], "5");

		whileBelow->Property("most")->value = "3";
		context.values["count"] = "0";
		const NodeResult capped = RunFlowInline(flow, context);
		EXPECT_NE(capped.message.find("still holds"), std::string::npos) << capped.message;
	}
	{
		// Repeat 3 { Repeat 4 { Counter } }: 12 counts; the inner body may run (3 + 1) * (4 + 1) * 3 times.
		FlowGraph flow(registry);
		FlowNode* outer = Add(flow, "NodeRepeat", { { "times", "3" }, { "roundTo", "outer" } });
		FlowNode* inner = Add(flow, "NodeRepeat", { { "times", "4" }, { "roundTo", "inner" } });
		FlowNode* counter = Add(flow, "NodeCounter", { { "value", "count" }, { "limit", "12" } });
		Link(flow, kStartNodeId, kPin1, outer->id);
		Link(flow, outer->id, kPin1, inner->id);
		Link(flow, inner->id, kPin1, counter->id);
		Link(flow, counter->id, kPin1, inner->id);
		Link(flow, counter->id, kPin2, inner->id);   // Reached goes on the same way
		Link(flow, inner->id, kPin2, outer->id);
		Link(flow, outer->id, kPin2, kEndNodeId);
		EXPECT_EQ(flow.VisitLimit(counter->id), 3 * 5 * 4);
		FlowContext context;
		EXPECT_EQ(RunFlowInline(flow, context).state, NodeState::Done) << RunFlowInline(flow, context).message;
		EXPECT_EQ(context.values["count"], "12");
	}
}

TEST(RedSquirrelLogicNodes, CounterWaitNoteAndProblems)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowContext context;
	FlowNode* counter = Add(flow, "NodeCounter", { { "value", "tries" }, { "step", "2" }, { "limit", "3" } });
	EXPECT_EQ(counter->Execute(context).outputPin, kPin1);
	EXPECT_EQ(counter->Execute(context).outputPin, kPin2) << "4 is past the limit 3";
	EXPECT_EQ(context.values["tries"], "4");
	counter->Property("action")->value = "reset";
	counter->Execute(context);
	EXPECT_EQ(context.values["tries"], "0");
	context.values["tries"] = "many";
	counter->Property("action")->value = "add";
	EXPECT_EQ(counter->Execute(context).state, NodeState::Error);

	FlowNode* wait = Add(flow, "NodeWait", { { "seconds", "30" } });
	std::atomic<bool> stop{ true };
	context.cancel = &stop;
	const auto started = std::chrono::steady_clock::now();
	wait->Execute(context);
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(2)) << "a stopped run does not wait";

	FlowNode* note = Add(flow, "NodeNote", { { "text", "Calibrate first" } });
	EXPECT_TRUE(note->InputPins().empty());
	EXPECT_TRUE(note->OutputPins().empty());
	Link(flow, kStartNodeId, kPin1, kEndNodeId);
	for (const std::string& problem : flow.Problems())
		EXPECT_EQ(problem.find("Note"), std::string::npos) << "a note is never linked and that is fine: " << problem;

	EXPECT_FALSE(Add(flow, "NodeForEach", {})->Problems().empty()) << "no items";
	EXPECT_FALSE(Add(flow, "NodeSwitch", {})->Problems().empty()) << "no cases";
	EXPECT_FALSE(Add(flow, "NodeCompare", { { "tolerance", "a bit" } })->Problems().empty());
}

TEST(RedSquirrelLogicNodes, LogicNodesRoundTripThroughXml)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	flow.name = "Loops";
	FlowNode* each = Add(flow, "NodeForEach", { { "items", "X\nY" } });
	FlowNode* choose = Add(flow, "NodeSwitch", { { "value", "item" }, { "cases", "X\nY" } });
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, choose->id);
	Link(flow, choose->id, 1, each->id);
	Link(flow, choose->id, 2, each->id);
	Link(flow, choose->id, 3, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	const LoadedFlow loaded = FlowFromXml(registry, FlowToXml(flow));
	ASSERT_NE(loaded.flow, nullptr);
	const FlowNode* back = loaded.flow->Find(choose->id);
	ASSERT_NE(back, nullptr);
	EXPECT_EQ(back->Type(), "NodeSwitch");
	EXPECT_EQ(back->OutputPins().size(), 3u);
	EXPECT_EQ(back->connections.size(), 3u) << "the case outputs keep their links";
	FlowContext context;
	EXPECT_EQ(RunFlowInline(*loaded.flow, context).state, NodeState::Done);
}

// Found by the mutation sweep (tools/mutation): a step the loop reaches but that never leads back is not in its body.
TEST(RedSquirrelLogicNodes, ABranchOutOfALoopThatNeverComesBackIsNotInItsBody)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* repeat = Add(flow, "NodeRepeat", { { "times", "10" } });
	FlowNode* counter = Add(flow, "NodeCounter", { { "value", "count" } });
	FlowNode* detour = Add(flow, "NodeCounter", { { "value", "side" } });
	AroundLoop(flow, repeat, counter, counter);
	Link(flow, counter->id, kPin2, detour->id);   // leaves the loop for good
	Link(flow, detour->id, kPin1, kEndNodeId);
	EXPECT_EQ(flow.VisitLimit(counter->id), 3 * 11);
	EXPECT_EQ(flow.VisitLimit(detour->id), 3) << "reached from the body, but nothing leads back to the loop";
}

TEST(RedSquirrelLogicNodes, EveryStepOfALongerLoopBodyGetsTheLoopsVisitLimit)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* repeat = Add(flow, "NodeRepeat", { { "times", "10" } });
	FlowNode* first = Add(flow, "NodeCounter", { { "value", "a" } });
	FlowNode* second = Add(flow, "NodeCounter", { { "value", "b" } });
	AroundLoop(flow, repeat, first, second);
	Link(flow, first->id, kPin1, second->id);
	EXPECT_EQ(flow.VisitLimit(first->id), 3 * 11);
	EXPECT_EQ(flow.VisitLimit(second->id), 3 * 11) << "the last step leads back to the loop, so it runs once per round too";
}
