#pragma once

#include <functional>
#include <optional>
#include <string_view>

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"
#include "RedSquirrelNightly.h"

namespace redsquirrel
{
	// The node of the flow preset "Nightly check" (Flows and the Home suggestions). Each node is one step of the same run the
	// Nightly section starts with Run now: Build, Run suites, Static analysis, Scale benchmark and the Morning report. The app tells
	// the flow how a run is made (the plan from the Nightly settings, the report before it, where the report is kept).

	struct NightlyFlowHost
	{
		std::function<NightlyPlan()> makePlan;                     // from the Nightly settings; blocks (finds the test programs)
		std::function<std::optional<NightlyReport>()> previous;    // the night before, for new failures and slow steps
		std::function<std::string()> begin;                        // empty: a run may start; else why not ("A nightly run is already on.")
		std::function<void(NightlyReport&)> keep;                  // saves the report and tells the window; also ends the run
		std::function<void()> release;                             // the run could not start after begin said yes
	};
	void SetNightlyFlowHost(NightlyFlowHost host);
	void ClearNightlyFlowHost();
	// Called now and then by the window: a check a stopped flow left behind ends as "Stopped by you" after a few quiet seconds.
	void NightlyFlowTick();
	bool NightlyFlowIsLive();   // a flow run's check is on (or waiting for its next node)

	class NodeNightlyStep : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"One step of the Nightly check: build, suites (unit tests, click-through tests, TestBench suites), static analysis, scale or "
			"report. The steps of one playbook run share one check, the same as Run now in Tests > Nightly. A step that fails does not stop "
			"the playbook: the Morning report still runs, also after Cancel. Everything stays on this PC.";
		static constexpr std::string_view typeSummary = "Runs one step of the Nightly check";
		NodeNightlyStep();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	void RegisterNightlyNodes(FlowRegistry& registry);
	void RegisterNightlySpecs(NodeSpecRegistry& specs);
}
