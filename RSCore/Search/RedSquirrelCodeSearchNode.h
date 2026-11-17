#pragma once

#include <string_view>

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"

namespace redsquirrel
{
	// Flow node Code/Grep ("Code search"): the text search of RSCore/Search (grep::CodeSearch) as a step, the same service the agent
	// tool code.grep uses. The pattern comes from a wired text (setting "from") or the Pattern setting; the options are settings.
	// It searches the run's repository folder (AgentServices::root), optionally only below a Scope folder, off the UI thread
	// (flows run on workers), and stops when the run is cancelled.
	class NodeGrep : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Searches the text of the repository's files for a word, a phrase or a regular expression (string literals, log texts, "
			"setting keys, comments, CMake, JSON, scripts, new code). Writes the hits one per line (path:line: text), as JSON with "
			"the enclosing symbol, a short summary for a packet and their count. No index and no model needed.";
		static constexpr std::string_view typeSummary = "Searches the text of the code";
		NodeGrep();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	void RegisterCodeSearchNode(FlowRegistry& registry);
	void RegisterCodeSearchSpec(NodeSpecRegistry& specs);
}
