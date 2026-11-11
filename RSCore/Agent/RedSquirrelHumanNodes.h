#pragma once

// Nodes for a person in the loop: Human/Ask pauses the run until a person types a value, Human/Show puts a card
// (markdown, or a picture's path) in the chat and the run log. Neither needs a model.
// An AI caller (an agent, an MCP host) can start a run but cannot answer a question: Ask refuses it.

#include <string_view>
#include <vector>

#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	void RegisterHumanNodes(FlowRegistry& registry);

	// Waits for a typed answer, like an Approval waits for a decision (the answer travels as the decision's note), so the
	// run is saved at the question and carries on after a restart.
	class NodeAsk : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Pauses the run and asks a person a question; the run carries on when the person types an answer, which is "
			"written to the output value. A person only: an AI caller cannot answer it. Skipping follows Skipped.";
		static constexpr std::string_view typeSummary = "Asks a person for a value";
		NodeAsk();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Answered" }, { kPin2, "Skipped" } }; }
		std::vector<std::string> Problems() const override;
	};

	// Shows a card in the chat and the run log; nothing waits for it.
	class NodeShow : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Shows a card to the person: a title, markdown text (with {{name}} replaced by that value) and optionally the path of "
			"a picture. It goes to the chat and the run log; the run does not wait.";
		static constexpr std::string_view typeSummary = "Shows a card or picture to a person";
		NodeShow();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};
}
