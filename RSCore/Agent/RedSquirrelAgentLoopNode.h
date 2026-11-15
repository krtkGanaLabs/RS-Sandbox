#pragma once

// AI/Agent loop: plans a task, does each step with a model, checks every result and tries a failed step again. When the
// retries or the token budget run out it asks the person (the run waits like an Approval) to continue or stop.
// Offline the model slot is "stub" and nothing leaves the PC. The loop itself is in RedSquirrelAgentLoop.h.

#include <string_view>
#include <vector>

#include "RedSquirrelAgentLoop.h"
#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	void RegisterAgentLoopNode(FlowRegistry& registry);

	// The value under which a loop node keeps its state, for the run view and for carrying on after the person answered.
	std::string AgentLoopStateKey(NodeId node);

	class NodeAgentLoop : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Works on a task in small steps: it plans them, does each one with a model, checks the result and tries a failed "
			"step again up to the retry limit. When the retries or the token budget run out the run waits and asks a person to "
			"continue with one more try or to stop. The model slot stub plans and checks without any model and never uses the "
			"network. Writes the result, the journal (one line per try) and the status. Follows Done, or Stopped when the "
			"person stopped it.";
		static constexpr std::string_view typeSummary = "Works on a task in checked steps with retries";
		NodeAgentLoop();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return (Text("model") != "stub" && Text("model") != "local"); }   // local falls back to the rules
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Stopped" } }; }
		std::vector<std::string> Problems() const override;
		AgentLoopSettings Settings() const;
	};
}
