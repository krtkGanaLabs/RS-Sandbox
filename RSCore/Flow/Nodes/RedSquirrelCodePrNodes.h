#pragma once

#include <string>
#include <string_view>

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"

namespace redsquirrel
{
	// Flow nodes for the Code and PR families. Code/Find, Callers, Callees and Explain run RedSquirrel's code commands through
	// AgentServices (as the Command node does); StaticChecks and Analysers call the engines directly on AgentServices::root.
	// Every input is read from the context value the setting "from"-style key names (a wire sets it), else from the node's own setting.

	class NodeCodeFind : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Searches the code index for functions and classes by name or words and writes one line per hit: kind, name, path:line.";
		static constexpr std::string_view typeSummary = "Finds symbols in the code index";
		NodeCodeFind();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	class NodeCodeCallers : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Lists the functions that call a function, from the call graph, one per line.";
		static constexpr std::string_view typeSummary = "Lists who calls a function";
		NodeCodeCallers();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	class NodeCodeCallees : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Lists the functions a function calls, from the call graph, one per line.";
		static constexpr std::string_view typeSummary = "Lists what a function calls";
		NodeCodeCallees();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	class NodeCodeExplain : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Explains a function or class (what it calls) or a file (what depends on it) from the index as short text. No model.";
		static constexpr std::string_view typeSummary = "Explains a symbol or file from the index";
		NodeCodeExplain();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	class NodeCodeStaticChecks : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs the static checks (no model, no build) on the given files, or the whole repository when none are given. "
			"Group team runs the essentials and the team's checks, style adds the style checks, other adds everything. "
			"Writes the findings as JSON and their count.";
		static constexpr std::string_view typeSummary = "Runs the static checks";
		NodeCodeStaticChecks();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeCodeAnalysers : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs the external analysers found on this PC (MSVC Code Analysis, clang-tidy, cppcheck) on the given files and "
			"writes the findings as JSON and their count. Without a tool it finishes with count 0 and says so. The run waits for the tools.";
		static constexpr std::string_view typeSummary = "Runs the external code analysers";
		NodeCodeAnalysers();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodePrBuildPacket : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Builds the packet of a branch or pull request in one text: the story, the diff, the changed code with callers and callees, "
			"the checks and the team guidelines. No model.";
		static constexpr std::string_view typeSummary = "Builds the PR context packet";
		NodePrBuildPacket();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodePrCopyToAgent : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Hands a text (a PR packet) to a coding agent: it is written to .redsquirrel/agent-packet.md in the repository, "
			"the only file this step changes, and the path is the output. The app can copy it from there.";
		static constexpr std::string_view typeSummary = "Saves a packet for a coding agent";
		NodePrCopyToAgent();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	void RegisterCodePrNodes(FlowRegistry& registry);
	void RegisterCodePrSpecs(NodeSpecRegistry& specs);
}
