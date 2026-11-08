#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "RedSquirrelFunctionFlow.h"

using namespace redsquirrel;

namespace
{
	const FlowStep* StepWith(const FunctionFlow& flow, const std::string& text)
	{
		const auto found = std::find_if(flow.steps.begin(), flow.steps.end(), [&](const FlowStep& step) { return step.text == text; });
		return found == flow.steps.end() ? nullptr : &*found;
	}

	bool Linked(const FunctionFlow& flow, const FlowStep* from, const FlowStep* to, const std::string& label, bool back = false)
	{
		return from != nullptr && to != nullptr && std::any_of(flow.links.begin(), flow.links.end(), [&](const FlowLink& link)
			{ return link.from == from->id && link.to == to->id && link.label == label && link.back == back; });
	}
}

TEST(RedSquirrelFunctionFlow, BranchesLoopsAndJumpsGetTheirOwnBoxes)
{
	const FunctionFlow flow = BuildFunctionFlow(
		"int Pick(int count)\n"
		"{\n"
		"    int total = 0;\n"
		"    int seen = 0;\n"
		"    if (count < 0)\n"
		"        return -1;\n"
		"    for (int i = 0; i < count; ++i) {\n"
		"        if (i == 3)\n"
		"            continue;\n"
		"        total += i;\n"
		"    }\n"
		"    switch (total) { case 1: total = 2; break; default: break; }\n"
		"    return total;\n"
		"}\n", 10);
	const FlowStep* start = StepWith(flow, "int Pick(int count)");
	const FlowStep* first = StepWith(flow, "int total = 0;  (+ more)");   // two plain statements share a box
	const FlowStep* check = StepWith(flow, "if (count < 0)");
	const FlowStep* early = StepWith(flow, "return -1;");
	const FlowStep* loop = StepWith(flow, "for (int i = 0; i < count; ++i)");
	const FlowStep* skip = StepWith(flow, "continue;");
	const FlowStep* add = StepWith(flow, "total += i;");
	const FlowStep* choose = StepWith(flow, "switch (total)");
	const FlowStep* end = StepWith(flow, "end");
	ASSERT_NE(start, nullptr);
	ASSERT_NE(check, nullptr);
	ASSERT_NE(loop, nullptr);
	ASSERT_NE(choose, nullptr);
	EXPECT_EQ(check->kind, "decision");
	EXPECT_EQ(check->line, 14);
	EXPECT_TRUE(Linked(flow, start, first, ""));
	EXPECT_TRUE(Linked(flow, check, early, "yes"));
	EXPECT_TRUE(Linked(flow, check, loop, "no"));
	EXPECT_TRUE(Linked(flow, skip, loop, "repeat", true));
	EXPECT_TRUE(Linked(flow, add, loop, "", true));
	EXPECT_TRUE(Linked(flow, loop, choose, "done"));
	EXPECT_TRUE(Linked(flow, early, end, ""));
	EXPECT_FALSE(flow.cut);
	const GraphFigure figure = FigureOfFlow(flow);
	EXPECT_EQ(figure.nodes.size(), flow.steps.size());
}

// Like load_backend: every failed check returns nullptr. The ways out become one box beside the main path.
TEST(RedSquirrelFunctionFlow, RepeatedReturnsBecomeOneBox)
{
	FunctionFlow flow = BuildFunctionFlow("int* load(int a, int b) {\n  if (!a) {\n    return nullptr;\n  }\n  if (!b) {\n    return nullptr;\n  }\n"
		"  int* result = make(a, b);\n  return result;\n}\n", 1);
	const auto returns = [&] { return std::count_if(flow.steps.begin(), flow.steps.end(), [](const FlowStep& step) { return step.kind == "return"; }); };
	ASSERT_EQ(returns(), 3);
	JoinRepeatedReturns(flow);
	EXPECT_EQ(returns(), 2);
	const FlowStep* out = StepWith(flow, "return nullptr;  (2 places)");
	ASSERT_NE(out, nullptr);
	const int linksIn = static_cast<int>(std::count_if(flow.links.begin(), flow.links.end(), [&](const FlowLink& link) { return link.to == out->id; }));
	EXPECT_EQ(linksIn, 2);   // both checks lead to it
	EXPECT_NE(StepWith(flow, "return result;"), nullptr);
}
