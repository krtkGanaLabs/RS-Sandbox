#pragma once

// Model nodes without tools (Prompt, Classify, Extract, Summarize) and tool nodes for RedSquirrel's commands and
// PowerShell scripts (Command, Script).
//
// The model nodes make one model call each and choose the model like the Agent node: their own, else the one chosen
// in the chat for the run, else the default. A plain prompt is the smallest flow: Start -> Prompt -> End.
// Command runs a command through the command registry as the run's caller, so the tiers hold; Approve-tier commands
// and scripts run only after a person approved in the run.

#include <string_view>
#include <vector>

#include "RedSquirrelAgentNodes.h"

namespace redsquirrel
{
	void RegisterModelNodes(FlowRegistry& registry);

	class NodePrompt : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Sends one prompt to a model, without tools ({{name}} is replaced by that value), and writes the answer to a value.";
		static constexpr std::string_view typeSummary = "Asks a model one question";
		NodePrompt();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return true; }
		std::vector<std::string> Problems() const override;
	};

	// One output per label, and Unclear.
	class NodeClassify : public FlowNode
	{
	public:
		static constexpr int kMostLabels = 8;
		static constexpr std::string_view typeDescription =
			"Lets a model put a text into one of up to 8 labels and follows that label's output (Unclear when the answer is "
			"none of them). The label goes to a value.";
		static constexpr std::string_view typeSummary = "Sorts a text into labels with a model";
		NodeClassify();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return true; }
		std::vector<PinInfo> OutputPins() const override;
		std::vector<std::string> Problems() const override;
	};

	class NodeExtract : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Lets a model read named fields out of a text (one per line: name: what it is) and writes each to a value of that "
			"name. Follows Missing when a field was not found.";
		static constexpr std::string_view typeSummary = "Reads fields out of a text with a model";
		NodeExtract();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return true; }
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Missing" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeSummarize : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Lets a model shorten a text to about a number of words, keeping names, numbers and errors as they are.";
		static constexpr std::string_view typeSummary = "Shortens a text with a model";
		NodeSummarize();
		NodeResult Execute(FlowContext& context) override;
		bool NeedsModel() const override { return true; }
		std::vector<std::string> Problems() const override;
	};

	// app_start, app_stop and apace_process are steps of an approved test suite, never commands a flow or agent calls.
	bool IsSuiteStepOnly(const std::string& name);

	class NodeCommand : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs one RedSquirrel command with JSON arguments ({{name}} is replaced by a value) as the run's caller, so its "
			"tier applies; an Approve-tier command needs a person's approval earlier in the run. Follows Failed when the "
			"command reports an error.";
		static constexpr std::string_view typeSummary = "Runs a RedSquirrel command";
		NodeCommand();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	// Why the Run script step cannot run while Allow scripts (Settings > Run APACE) is off; shown in the palette, the inspector and the run.
	std::string ScriptsOffReason();

	class NodeScript : public FlowNode
	{
	public:
		static constexpr int kMostSeconds = 3600;
		static constexpr std::string_view typeDescription =
			"Runs a PowerShell script from the repository with arguments, after a person approved in the run, under this PC's "
			"script policy. Writes what it printed to a value; follows Failed when its exit code is not the expected one or it "
			"runs too long.";
		static constexpr std::string_view typeSummary = "Runs a PowerShell script";
		NodeScript();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Passed" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};
}
