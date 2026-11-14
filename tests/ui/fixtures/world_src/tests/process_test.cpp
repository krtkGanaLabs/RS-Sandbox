// Tests of the process module
#include <gtest/gtest.h>
#include "../process/ProcessFlow.h"
#include "../process/Recipe.h"
#include "../process/CycleRunner.h"

using namespace mach;

TEST(ProcessFlow, RunsAllSteps)
{
	ProcessFlow flow;
	int count = 0;
	for (int index = 0; index < 3; ++index)
	{
		Step step;
		step.Define("count", [&count] { ++count; return StepResult(); });
		flow.AddStep(step);
	}
	EXPECT_TRUE(flow.RunCycle());
	EXPECT_EQ(count, 3);
}

TEST(ProcessFlow, StopsAtTheFailedStep)
{
	ProcessFlow flow;
	Step good;
	good.Define("good", [] { return StepResult(); });
	Step bad;
	bad.Define("bad", [] { StepResult result; result.Fail("jam"); return result; });
	flow.AddStep(good);
	flow.AddStep(bad);
	flow.AddStep(good);
	EXPECT_FALSE(flow.RunCycle());
	EXPECT_EQ(flow.CurrentIndex(), 1u);
}

TEST(ProcessFlow, EmptyFlowIsDone)
{
	ProcessFlow flow;
	EXPECT_TRUE(flow.RunCycle());
}

TEST(Recipe, LoadsStepsAndSettings)
{
	Recipe recipe;
	ASSERT_TRUE(recipe.Load({ "step pick", "step place", "pressure=0.6" }));
	EXPECT_EQ(recipe.StepNames().size(), 2u);
	EXPECT_DOUBLE_EQ(recipe.Settings().GetNumber("pressure", 0.0), 0.6);
}

TEST(CycleRunner, CountsFailures)
{
	ProcessFlow flow;
	Step bad;
	bad.Define("bad", [] { StepResult result; result.Fail("jam"); return result; });
	flow.AddStep(bad);
	CycleRunner runner;
	runner.Attach(&flow);
	runner.RunOnce();
	runner.RunOnce();
	EXPECT_EQ(runner.Cycles(), 2);
	EXPECT_EQ(runner.Failures(), 2);
}
