#include <gtest/gtest.h>

#include <atomic>
#include <memory>

#include "RedSquirrelNightlyDemo.h"
#include "RedSquirrelNightlyNode.h"

using namespace redsquirrel;

namespace
{
	struct HostScope
	{
		std::shared_ptr<std::vector<NightlyReport>> kept = std::make_shared<std::vector<NightlyReport>>();
		std::shared_ptr<std::atomic<bool>> busy = std::make_shared<std::atomic<bool>>(false);
		HostScope()
		{
			NightlyFlowHost host;
			host.makePlan = [] { return NightlyDemoPlan([] { return 0.0; }); };
			host.previous = [] { return std::optional<NightlyReport>(); };
			const auto flag = busy;
			host.begin = [flag]() -> std::string { return flag->exchange(true) ? "A nightly run is already on." : std::string(); };
			const auto list = kept;
			host.keep = [list, flag](NightlyReport& report) { list->push_back(report); *flag = false; };
			host.release = [flag] { *flag = false; };
			SetNightlyFlowHost(std::move(host));
		}
		~HostScope() { ClearNightlyFlowHost(); }
	};

	NodeResult RunStep(const FlowRegistry& registry, const std::string& step, FlowContext& context)
	{
		std::unique_ptr<FlowNode> node = registry.Create("NodeNightlyStep");
		EXPECT_NE(node, nullptr);
		node->Property("step")->value = step;
		return node->Execute(context);
	}
}

TEST(NightlyNode, TheStepsOfAFlowRunAreOneCheckWithOneMorningReport)
{
	FlowRegistry registry;
	RegisterNightlyNodes(registry);
	HostScope host;
	std::atomic<bool> cancel{ false };
	FlowContext context;
	context.cancel = &cancel;
	for (const char* step : { "build", "suites", "static", "scale" })
	{
		const NodeResult result = RunStep(registry, step, context);
		EXPECT_EQ(result.state == NodeState::Done || result.state == NodeState::DoneAlt, true) << step << ": " << result.message;
	}
	EXPECT_TRUE(host.kept->empty());   // nothing is kept before the Morning report
	const NodeResult report = RunStep(registry, "report", context);
	EXPECT_EQ(report.state, NodeState::Done);
	ASSERT_EQ(host.kept->size(), 1u);
	EXPECT_EQ(host.kept->front().overall, kNightlyFailed);   // the demo set has a failing test
	EXPECT_EQ(host.kept->front().steps.size(), 5u);
	EXPECT_EQ(host.kept->front().suites.size(), 5u);
	EXPECT_NE(context.values["nightly"].find("Morning report"), std::string::npos);
	EXPECT_EQ(context.values["nightly.overall"], kNightlyFailed);
	EXPECT_FALSE(host.busy->load());
	EXPECT_FALSE(NightlyFlowIsLive());
}

TEST(NightlyNode, CancelStillWritesTheMorningReportAndSaysStoppedByYou)
{
	FlowRegistry registry;
	RegisterNightlyNodes(registry);
	HostScope host;
	std::atomic<bool> cancel{ false };
	FlowContext context;
	context.cancel = &cancel;
	EXPECT_NE(RunStep(registry, "build", context).state, NodeState::Error);
	cancel = true;   // the person presses Cancel while the next node is about to run
	RunStep(registry, "suites", context);
	ASSERT_EQ(host.kept->size(), 1u);   // the node that saw Cancel wrote the report
	EXPECT_EQ(host.kept->front().overall, kNightlyStopped);
	EXPECT_EQ(host.kept->front().steps.back().title, "Morning report");
	EXPECT_FALSE(NightlyFlowIsLive());
}

TEST(NightlyNode, ASecondCheckIsRefusedWhileOneIsOnAndWithoutTheAppItSaysSo)
{
	FlowRegistry registry;
	RegisterNightlyNodes(registry);
	std::atomic<bool> cancel{ false };
	FlowContext context;
	context.cancel = &cancel;
	const NodeResult noApp = RunStep(registry, "build", context);
	EXPECT_EQ(noApp.state, NodeState::Error);
	EXPECT_NE(noApp.message.find("inside the app"), std::string::npos);
	HostScope host;
	*host.busy = true;   // the window started a run
	const NodeResult busy = RunStep(registry, "build", context);
	EXPECT_EQ(busy.state, NodeState::Error);
	EXPECT_EQ(busy.message, "A nightly run is already on.");
}

TEST(NightlyNode, ADryRunSimulatesAndStartsNothing)
{
	FlowRegistry registry;
	RegisterNightlyNodes(registry);
	HostScope host;
	FlowContext context;
	context.dryRun = true;
	EXPECT_EQ(RunStep(registry, "suites", context).state, NodeState::Done);
	EXPECT_FALSE(host.busy->load());
	EXPECT_TRUE(host.kept->empty());
}
